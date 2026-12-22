#pragma once
// The NES around an AxROM cartridge: the 2A03's bus, its sprite and sample DMA, up to four
// controllers through the Four Score adapter, the picture processor (ppu.h) and the sound
// (apu.h). The NES plan is in docs/phase0-research.md §18.
#include <array>
#include <cstdint>
#include <vector>

#include "cpu/m6502/m6502.h"
#include "machine/nes/apu.h"
#include "machine/nes/cart.h"
#include "machine/nes/ppu.h"

namespace offroad::recomp::m65 { class Runtime; }

namespace offroad::nes {

// Timing, in master clocks. The American console (NTSC): 12 to a CPU cycle, 4 to a dot, and a
// frame is 89,341.5 dots, as every other one drops a dot while the picture is on. The European
// one (PAL): 16 to a cycle, 5 to a dot, so 3.2 dots a cycle, and a frame is always 106,392 dots.
constexpr std::uint32_t kMasterHz = 21477272, kPalMasterHz = 26601712;
constexpr std::uint32_t kFrameMasterClocks = 357366, kPalFrameMasterClocks = 531960;

class Nes {
public:
    explicit Nes(Cartridge cart);
    Nes(const Nes&) = delete;
    Nes& operator=(const Nes&) = delete;

    void reset();
    // Runs to the end of the next picture, just before its vertical blank. Games read the
    // controllers in the blank, so the pads set before this are the ones the picture shows.
    void run_frame();
    // Recompiled code for the CPU (recomp/m6502_runtime.h), or nullptr for the interpreter.
    // Either runs the game the same; the runtime must outlive its use here.
    void set_runtime(recomp::m65::Runtime* rt) { runtime_ = rt; }

    // Controllers 0-3, a bit a button in the order the console reads them: bit 0 is A, then
    // B, Select, Start, Up, Down, Left, Right.
    void set_pad(int pad, std::uint8_t buttons) { pads_[std::size_t(pad & 3)] = buttons; }

    bool pal() const { return pal_; }  // the console the cartridge was made for

    const Ppu& ppu() const { return ppu_; }
    const Apu& apu() const { return apu_; }
    void record_tiles(const std::array<std::uint32_t, 512>* colours) { ppu_.record_tiles(colours); }  // see Ppu
    const m6502::Cpu& cpu() const { return cpu_; }
    const std::vector<std::uint8_t>& prg() const { return cart_.prg; }
    void patch_prg(std::size_t at, std::uint8_t v) { if (at < cart_.prg.size()) cart_.prg[at] = v; }  // data, not code: recompiled code isn't remade
    const std::array<std::uint8_t, 0x800>& ram() const { return ram_; }
    void poke_ram(int addr, std::uint8_t v) { ram_[std::size_t(addr & 0x7ff)] = v; }
    int bank() const { return int(bank_ / 0x8000); }  // the 32 KB of ROM the CPU sees
    std::uint64_t cycles() const { return cycles_ + quick_.owed; }
    std::uint64_t frame() const { return ppu_.frames(); }

    void drain_audio(std::vector<float>& out) { apu_.drain(out); }
    // Music and effects volumes, for a sound driver that keeps a byte per channel in RAM, 4
    // apart from `effects_at`, that is set while an effect has the channel; see Apu.
    void set_effects_at(int addr) { effects_at_ = addr; }
    // Which channels it last heard an effect on, after serialize(): RAM can already say otherwise.
    void serialize_effects(StateIO& s) { apu_.serialize_effects(s); }
    void set_sound_mix(float music, float effects) { apu_.set_sound_mix(music, effects); }
    void serialize(StateIO& st);

    // Research hooks, for the interpreter only (no runtime set): before each instruction, and on each write below $8000, with the CPU as
    // it is then.
    void (*step_hook)(void* ctx, const Nes& nes) = nullptr;
    void (*write_hook)(void* ctx, std::uint16_t addr, std::uint8_t v, const Nes& nes) = nullptr;
    void* hook_ctx = nullptr;

private:
    std::uint8_t read(std::uint16_t a);
    void fetch(std::uint16_t a, std::uint32_t n);  // n reads of recompiled code's own bytes
    void write(std::uint16_t a, std::uint8_t v);
    std::uint8_t peek(std::uint16_t a);  // an access without its time
    void load_pads();
    std::uint8_t read_pad(int port);
    void tick();
    void catch_up();  // the picture and the sound, to the CPU's cycle
    void plan();
    void lines();  // the interrupt lines, as they are at the end of a cycle
    void run_dma();
    void mark_effect(int channel) { apu_.set_effect(channel, ram_[std::size_t(effects_at_ + 4 * channel) & 0x7ff] != 0); }

    // The dots the picture has drawn by the end of `cycles` CPU cycles.
    std::uint64_t dots_at(std::uint64_t cycles) const { return pal_ ? cycles * 16 / 5 : cycles * 3; }

    Cartridge cart_;
    bool pal_ = false;
    m6502::Cpu cpu_;
    m6502::Bus bus_;
    Ppu ppu_;
    Apu apu_;

    std::array<std::uint8_t, 0x800> ram_{};
    std::uint32_t bank_ = 0;
    std::array<std::uint8_t, 4> pads_{};
    std::array<std::uint32_t, 2> serial_{};
    std::uint8_t strobe_ = 0;
    std::int16_t sprite_page_ = -1;  // a sprite DMA waiting to start
    std::uint8_t nmi_was_ = 0;
    std::uint64_t cycles_ = 0;  // those the picture and the sound have run
    // The picture and the sound run behind the CPU, by quick_.owed cycles, and catch up when
    // the CPU reads or writes them, or after quick_.due: the next cycle that could move an
    // interrupt line, ask for a sample or finish the picture. Nothing is owed between frames.
    // quick_.busy: the lines may have moved in this cycle, or a DMA is to start.
    m6502_quick quick_{};
    recomp::m65::Runtime* runtime_ = nullptr;
    int effects_at_ = -1;
};

} // namespace offroad::nes
