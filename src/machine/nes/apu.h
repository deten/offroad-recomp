#pragma once
// The NES's sound (in the 2A03): two pulse channels, a triangle, noise and the sample
// channel (DMC), with the frame counter that steps their envelopes, sweeps and lengths.
// Clocked once a CPU cycle; the output is made at 48 kHz with band-limited steps.
#include <array>
#include <cstdint>
#include <vector>

#include "core/state_io.h"

namespace offroad::nes {

struct Rates;

class Apu {
public:
    Apu() { set_pal(false); }
    // The European chip runs slower (1.663 MHz): its own tables keep the notes and the frame
    // counter about where they were. Set once, before anything runs.
    void set_pal(bool on);
    void reset();
    void tick();  // one CPU cycle
    // `n` cycles, as that many ticks would leave it, going from one change to the next:
    // nothing reads or writes the chip in between.
    void run(std::uint32_t n);
    // Cycles to the next one that may move irq() or wants_sample(), counting it.
    std::uint32_t until_event() const;

    void write(std::uint16_t addr, std::uint8_t v);  // $4000-$4013, $4015, $4017
    std::uint8_t read_status();                      // $4015
    bool irq() const { return frame_irq_ || dmc_.irq; }

    // The sample channel wants a byte: the console fetches it, stopping the CPU meanwhile.
    bool wants_sample() const { return dmc_.left > 0 && !dmc_.full; }
    std::uint16_t sample_address() const { return dmc_.addr; }
    void give_sample(std::uint8_t v);

    // Mono, 48 kHz, -1 to 1, appended to `out`.
    void drain(std::vector<float>& out);

    // Music and effects volumes (1: as the console mixes). The game says which channels play an
    // effect now, a bit each (pulse 1, pulse 2, triangle, noise); the rest is music. The mixer
    // isn't a plain sum, so effects are what the whole has over the music alone: at 1 and 1
    // the two make exactly the whole. Not part of the state.
    void set_sound_mix(float music, float effects) { music_ = music, effects_ = effects; }
    void serialize_effects(StateIO& s) { s.io(effect_); s.check(effect_ <= 0x0f); }
    void set_effect(int channel, bool on) { effect_ = std::uint8_t(on ? effect_ | 1u << channel : effect_ & ~(1u << channel)); }

    // For tests and research: what each channel puts out now (pulse 1, pulse 2, triangle,
    // noise: 0-15; samples: 0-127), and whether its length counter runs.
    std::array<int, 5> levels() const;
    std::uint8_t lengths_running() const;

    void serialize(StateIO& st);

private:
    struct Envelope {
        std::uint8_t start, divider, decay, volume;
        std::uint8_t loop, constant;
        void clock();
        int out() const { return constant ? volume : decay; }
    };
    struct Pulse {
        Envelope env;
        std::uint16_t period, timer;
        std::uint8_t duty, step, length;
        std::uint8_t sweep_on, sweep_period, sweep_down, sweep_shift, sweep_divider, sweep_reload;
        std::uint8_t second;  // pulse 2 subtracts without the extra one
        int target() const;
        void clock_sweep();
        int out() const;
    };
    struct Triangle {
        std::uint16_t period, timer;
        std::uint8_t step, length, linear, linear_load, control, reload;
    };
    struct Noise {
        Envelope env;
        std::uint16_t period, timer, shift;
        std::uint8_t length, short_mode;
    };
    struct Dmc {
        std::uint16_t period, timer, addr, start, left, size;
        std::uint8_t irq_on, loop, irq, level, shift, bits, silent, buffer, full;
        std::uint8_t reserved = 0;  // StateIO copies the entire struct, including its last byte.
    };
    static_assert(sizeof(Dmc) == 22);
    std::uint32_t quiet() const;
    void quarter();
    void half();
    void step_to(const std::array<int, 5>& levels);
    void mix();

    const Rates* rates_;
    std::array<Pulse, 2> pulse_{};
    Triangle tri_{};
    Noise noise_{};
    Dmc dmc_{};
    std::uint8_t enabled_ = 0;
    std::uint8_t five_step_ = 0, irq_off_ = 0, frame_irq_ = 0;
    std::uint8_t odd_ = 0;                 // pulses and the rest step every other cycle
    std::uint32_t frame_pos_ = 0;
    std::uint8_t frame_reset_ = 0;         // cycles until a write to $4017 takes hold

    // Making 48 kHz from 1.79 MHz: each change of level adds a smooth step to the samples
    // around its moment. The moment is counted in parts of a sample (Rates, in apu.cpp).
    static constexpr int kTaps = 16;
    std::uint8_t changed_ = 0;             // something that could move the level happened
    float level_ = 0;                      // what the steps so far add up to
    std::uint32_t moment_ = 0;
    std::array<float, kTaps> ahead_{};     // the steps' parts in the samples to come
    float sum_ = 0;                        // their running sum
    float high_in_ = 0, high_out_ = 0, low_ = 0;  // the console's output filters
    std::vector<float> out_;
    float music_ = 1, effects_ = 1;
    std::uint8_t effect_ = 0;
};

} // namespace offroad::nes
