#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "audio/mixer.h"
#include "cpu/i186/i186.h"
#include "machine/leland/pit8254.h"
#include "machine/leland/sound_board.h"

namespace offroad::leland {

// Leland "3rd generation" 80186 sound board (Quarterback through Pigout, and
// Super Off-Road), after MAME's leland_80186_sound_device (BSD-3-Clause):
//  - 80186 at 8 MHz (16 MHz crystal), 16 KB RAM mirrored to 0x1ffff, ROM above 0x20000
//  - two 8254 PITs at 4 MHz: PIT0 OUT0/OUT1 request DMA for DACs 0/1, PIT0 OUT2 and
//    PIT1 OUT0-2 are the sample clocks for DACs 2-5, 80186 timer 0 clocks the 10-bit DAC
//  - six AD7524 8-bit DACs, each with an 8-bit volume DAC as its reference, plus an
//    AD7533 10-bit DAC
//  - peripheral block (status, latches, PITs, 10-bit DAC) placed by the 80186's
//    peripheral chip select, in memory or I/O space
// Time base: 80186 clocks. The master Z80 (6 MHz) drives it via run_until().
class LelandSoundBoard final : public SoundBoard {
public:
    LelandSoundBoard(const std::vector<std::uint8_t>& rom, audio::Mixer* mixer);

    void reset() override;
    void control_w(std::uint8_t v) override;
    void command_lo_w(std::uint8_t v) override;
    void command_hi_w(std::uint8_t v) override;
    std::uint8_t response_r() override { return response_; }
    void run_until(std::uint64_t master_cycles) override;
    void serialize(StateIO& s) override;
    bool state_ok(std::uint64_t master_cycles) const override;
    bool splits_sound() const override { return program_ != 0; }
    void set_sound_mix(float music, float effects) override;

    const i186::Cpu& cpu() const { return cpu_; }

private:
    void device_reset();
    void set_clock_line(int which, int state) {
        clock_active_ = state ? (clock_active_ | (1 << which)) : (clock_active_ & ~(1 << which));
    }
    void dac_w(std::uint32_t offset, std::uint16_t data, std::uint16_t mask);
    std::uint16_t peripheral_r(std::uint32_t offset, std::uint16_t mask);
    void peripheral_w(std::uint32_t offset, std::uint16_t data, std::uint16_t mask);
    void chip_select(int offset, std::uint16_t data);
    void map_memory();
    bool in_peripheral(std::uint32_t addr) const {
        return peripheral_active_ && addr >= peripheral_base_ && addr < peripheral_base_ + 0x300;
    }
    void emit_dac(int dac, bool starting = false);
    void emit_dac9();
    // The sound program's own records of what plays (docs/ram-map.md, "Sound program").
    std::uint16_t ram16(std::uint32_t a) const {
        return std::uint16_t(ram_[a & 0x3fff] | (ram_[(a + 1) & 0x3fff] << 8));
    }
    bool music_note(std::uint16_t note) const;
    struct Dac9 { int music = 0; bool effects = false; };  // the music's share, and if effects play
    Dac9 split_dac9() const;
    std::uint64_t mixer_tick() const { return cpu_.current_cycle() * 3; }  // 8 MHz -> 24 MHz

    // bus callbacks
    static std::uint8_t mem_r8(void* ctx, std::uint32_t a);
    static void mem_w8(void* ctx, std::uint32_t a, std::uint8_t v);
    static std::uint16_t mem_r16(void* ctx, std::uint32_t a, std::uint16_t mask);
    static void mem_w16(void* ctx, std::uint32_t a, std::uint16_t v, std::uint16_t mask);
    static std::uint16_t io_r16(void* ctx, std::uint16_t port, std::uint16_t mask);
    static void io_w16(void* ctx, std::uint16_t port, std::uint16_t v, std::uint16_t mask);
    static void chip_select_cb(void* ctx, int offset, std::uint16_t data);
    static void tmrout_cb(void* ctx, int which, int state);
    static void pit_out(void* ctx, int counter, int state);  // ctx = PitLink

    std::vector<std::uint8_t> rom_;  // full 1 MB audiocpu region
    std::array<std::uint8_t, 0x4000> ram_{};
    i186::Bus bus_;
    i186::Cpu cpu_;
    Pit8254 pit_[2];
    struct PitLink { LelandSoundBoard* board; int pit; } pit_link_[2]{};

    audio::Mixer* mixer_;
    // Each DAC is two mixer sources, one for while it plays an effect and one for music, so
    // the two have their own volumes. The 10-bit DAC can play both at once.
    int mix_dac_[6] = {}, mix_dac_music_[6] = {};
    int mix_dac9_ = 0, mix_dac9_music_ = 0;
    std::uint8_t first_effect_ = 0;
    std::uint32_t program_ = 0;  // where the sound program is, when it is one whose records are known

    std::uint8_t dac_value_[6] = {};
    std::uint8_t dac_volume_[6] = {};
    std::uint16_t dac9_value_ = 0;

    std::uint16_t peripheral_ = 0;
    std::uint32_t peripheral_base_ = 0;
    bool peripheral_active_ = false;
    bool peripheral_in_memory_ = false;
    std::uint8_t last_control_ = 0xf8;
    int clock_active_ = 0;
    std::uint16_t command_ = 0;
    std::uint8_t response_ = 0;
};

} // namespace offroad::leland
