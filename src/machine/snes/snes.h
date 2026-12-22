#pragma once
// The SNES around a LoROM cartridge: the 5A22's bus, registers, DMA, HDMA and timing, the
// picture processor (ppu.h) and the sound unit (apu.h). The SNES plan is in
// docs/phase0-research.md §14.
#include <array>
#include <cstdint>
#include <vector>

#include "cpu/w65816/w65816.h"
#include "machine/snes/apu.h"
#include "machine/snes/cart.h"
#include "machine/snes/ppu.h"

namespace offroad::recomp::w65 {
class Runtime;
}

namespace offroad::snes {

// Timing, in master clocks: 21.477 MHz on the American and Japanese consoles (NTSC), 21.281
// on the European one (PAL), whose frames are 50 more lines of blank long.
constexpr std::uint32_t kMasterHz = 21477272, kPalMasterHz = 21281370;
constexpr int kDotsPerLine = 1364;
constexpr int kLinesPerFrame = 262, kPalLinesPerFrame = 312;
constexpr int kVblankLine = 225;

class Snes {
public:
    explicit Snes(Cartridge cart);
    Snes(const Snes&) = delete;
    Snes& operator=(const Snes&) = delete;

    void reset();
    // Runs until the end of the current frame (the start of line 0 of the next). The
    // picture is drawn line by line as it goes.
    void run_frame();
    // Recompiled code for the CPU (recomp/w65816_runtime.h), or nullptr for the interpreter.
    // Either runs the game the same; the runtime must outlive its use here.
    void set_runtime(recomp::w65::Runtime* rt) { runtime_ = rt; }
    // Research hooks, for the interpreter only (no runtime set): before each instruction, and
    // on each write to WRAM (its 17-bit address), with the CPU as it is then.
    void (*step_hook)(void* ctx, const w65816::Cpu& c) = nullptr;
    void (*wram_write_hook)(void* ctx, std::uint32_t addr, std::uint8_t v, const w65816::Cpu& c) = nullptr;
    void* hook_ctx = nullptr;

    // Controllers in the SNES's own bit order: B Y Select Start Up Down Left Right in the
    // high byte, A X L R in the top half of the low byte.
    void set_pad(int port, std::uint16_t buttons) { pads_[port & 1] = buttons; }

    // The console the cartridge was made for.
    bool pal() const { return lines_ == kPalLinesPerFrame; }
    std::uint32_t master_hz() const { return master_hz_; }
    int lines_per_frame() const { return lines_; }

    const Ppu& ppu() const { return ppu_; }
    void record_tiles(bool on) { ppu_.record_tiles = on; }
    void record_layers(bool on) { ppu_.record_layers = on; }
    const std::vector<std::uint8_t>& rom() const { return cart_.rom; }
    // Changes a byte of the port's copy of the ROM. Only for data the game reads: recompiled
    // code keeps its instructions' own bytes.
    void patch_rom(std::size_t offset, std::uint8_t v) {
        if (offset < cart_.rom.size()) cart_.rom[offset] = v;
    }
    const std::array<std::uint8_t, 0x20000>& wram() const { return wram_; }
    // Writes one byte of WRAM, as the tests do to set up a situation.
    void poke_wram(std::uint32_t addr, std::uint8_t value) { wram_[addr & 0x1ffff] = value; }
    const Apu& apu() const { return apu_; }
    void set_sound_mix(float music, float effects) { apu_.set_sound_mix(music, effects); }

    // The whole console, for save states, rewind and run-ahead. The cartridge isn't in it.
    void serialize(StateIO& st);
    // Sound so far: 32 kHz stereo, left then right, appended to `out`.
    void drain_audio(std::vector<std::int16_t>& out) { apu_.drain(out); }
    const w65816::Cpu& cpu() const { return cpu_; }
    std::uint64_t frame() const { return frame_; }
    std::uint64_t master_clock() const { return master_; }
    std::uint32_t nmi_count() const { return nmi_count_; }
    bool hdma_used() const { return hdma_seen_ != 0; }
    std::uint8_t nmitimen() const { return nmitimen_; }

private:
    static std::uint8_t bus_read(void* ctx, std::uint32_t a);
    static void bus_write(void* ctx, std::uint32_t a, std::uint8_t v);
    static void bus_io(void* ctx);
    static void bus_fetch(void* ctx, std::uint32_t a, std::uint32_t count, std::uint8_t last);

    std::uint8_t read(std::uint32_t a);
    void write(std::uint32_t a, std::uint8_t v);
    std::uint8_t peek_a(std::uint32_t a);  // an A-bus access without its time (also DMA's)
    void poke_a(std::uint32_t a, std::uint8_t v);
    int access_cost(std::uint32_t a) const;
    void advance(int clocks);
    void start_line();

    std::uint8_t read_b(std::uint8_t reg);         // $21xx
    void write_b(std::uint8_t reg, std::uint8_t v);
    std::uint8_t read_cpu_reg(std::uint16_t addr);
    void write_cpu_reg(std::uint16_t addr, std::uint8_t v);
    void run_dma(std::uint8_t channels);
    void hdma_start_frame();
    int hdma_line();                               // returns the clocks it took
    void hdma_load(int channel);
    void auto_joypad();
    void sync_apu();                               // brings the sound unit up to now
    std::uint64_t apu_time() const;                // now, in the sound unit's cycles

    Cartridge cart_;
    std::uint32_t master_hz_ = kMasterHz;
    int lines_ = kLinesPerFrame;
    w65816::Cpu cpu_;
    w65816::Bus bus_;
    Ppu ppu_;

    std::array<std::uint8_t, 0x20000> wram_{};
    std::uint32_t wram_port_ = 0;
    std::uint16_t mult_ = 0;        // $4216/7: product or remainder
    std::uint16_t quot_ = 0;        // $4214/5
    std::uint8_t wrmpya_ = 0xff;
    std::uint16_t wrdiv_ = 0xffff;
    std::uint8_t nmitimen_ = 0, wrio_ = 0xff, memsel_ = 0, hdmaen_ = 0;
    std::uint16_t htime_ = 0x1ff, vtime_ = 0x1ff;
    std::uint8_t rdnmi_ = 0, timeup_ = 0;
    std::array<std::uint8_t, 0x80> dma_{};  // $4300-$437F
    std::uint8_t hdma_active_ = 0;          // channels still running this frame
    std::uint8_t hdma_transfer_ = 0;        // channels that transfer on the next line
    std::uint16_t pads_[2] = {};
    std::uint16_t joy_[4] = {};             // $4218-$421F
    std::uint32_t serial_[2] = {};          // $4016/$4017 shift registers
    std::uint8_t strobe_ = 0;
    Apu apu_;
    std::uint8_t mdr_ = 0;                  // open bus: the last value on the data bus

    std::uint64_t master_ = 0;
    int line_ = 0, dot_ = 0;                // position in the frame, in master clocks along the line
    std::uint64_t frame_ = 0;
    bool frame_done_ = false;
    std::uint32_t nmi_count_ = 0;
    std::uint8_t hdma_seen_ = 0;
    int joy_busy_until_ = -1;
    recomp::w65::Runtime* runtime_ = nullptr;
};

} // namespace offroad::snes
