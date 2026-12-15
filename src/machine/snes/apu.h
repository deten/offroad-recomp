#pragma once
// The SNES sound unit: an SPC700 (spc700.h) with 64 KB of RAM, three timers, four ports
// to the main CPU, and the sound chip (dsp.h), producing 32 kHz stereo.
//
// The unit's boot ROM is not used (no console firmware is needed). Its job, receiving the
// sound program from the game over the ports, is done here in C++ with the same protocol,
// and whenever the SPC700 jumps back to the ROM's entry at $FFC0 (how a game sends a second
// upload) the C++ loader takes over again until the next program starts.
#include <array>
#include <cstdint>
#include <vector>

#include "core/state_io.h"
#include "cpu/spc700/spc700.h"
#include "machine/snes/dsp.h"

namespace offroad::snes {

class Apu {
public:
    static constexpr int kClockHz = 1024000;  // SPC700 cycles per second
    static constexpr int kSampleRate = 32000;

    Apu();
    Apu(const Apu&) = delete;
    Apu& operator=(const Apu&) = delete;

    void reset();
    // Runs the unit up to the given time, in its own cycles since reset.
    void run_until(std::uint64_t cycle);

    // The main CPU's side of the ports ($2140-$2143).
    std::uint8_t cpu_read(int port) const { return to_cpu_[port & 3]; }
    void cpu_write(int port, std::uint8_t v) { to_apu_[port & 3] = v; }

    // Stereo samples produced so far (left, right, left, ...), appended to `out`.
    void drain(std::vector<std::int16_t>& out);

    std::array<std::uint8_t, 0x10000>& ram() { return ram_; }
    const std::array<std::uint8_t, 0x10000>& ram() const { return ram_; }
    const spc700::Cpu& cpu() const { return cpu_; }
    const Dsp& dsp() const { return dsp_; }
    std::uint64_t cycle() const { return cycle_; }
    bool loading() const { return loader_ != Loader::Off; }
    std::uint16_t program_start() const { return start_; }
    std::uint32_t uploaded() const { return uploaded_; }
    std::uint32_t uploads() const { return uploads_; }

    void serialize(StateIO& st);

    // Music and effects volumes (linear, 1 = as they are), when the sound program running is
    // the game's, whose records tell the two apart (docs/snes-ram-map.md, "Sound program").
    void set_sound_mix(float music, float effects);
    bool splits_sound() const;

private:
    std::uint8_t effect_voices() const;
    static std::uint8_t bus_read(void* ctx, std::uint16_t a);
    static void bus_write(void* ctx, std::uint16_t a, std::uint8_t v);
    std::uint8_t read(std::uint16_t a);
    void write(std::uint16_t a, std::uint8_t v);
    void tick(int cycles);   // timers and the sound chip
    void loader_step(int cycles);  // the boot ROM's protocol, one poll
    void enter_loader();

    struct Timer {
        bool on = false;
        std::uint8_t target = 0;
        std::uint8_t stage = 0;    // counts up to the target
        std::uint8_t counter = 0;  // the 4-bit count the program reads
        int divider = 0;           // cycles until the next stage tick
    };

    std::array<std::uint8_t, 0x10000> ram_{};
    spc700::Cpu cpu_;
    spc700::Bus bus_;
    Dsp dsp_;
    Timer timers_[3];
    std::uint8_t control_ = 0xb0, dsp_addr_ = 0;
    std::uint8_t to_apu_[4] = {}, to_cpu_[4] = {};
    std::uint64_t cycle_ = 0;
    int sample_phase_ = 0;  // cycles towards the next 32 kHz sample
    std::vector<std::int16_t> out_;
    int music_gain_ = 256, effects_gain_ = 256;  // settings, not saved

    enum class Loader : std::uint8_t { Off, Clearing, Ready, Block, Receiving, Byte } loader_ = Loader::Clearing;
    int clear_left_ = 0;  // cycles left in the current wait
    std::uint16_t address_ = 0;
    std::uint8_t expected_ = 0;
    std::uint16_t start_ = 0;
    std::uint32_t uploaded_ = 0, uploads_ = 0;
};

} // namespace offroad::snes
