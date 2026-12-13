#pragma once
// The SNES around a LoROM cartridge: the 5A22's bus, registers, DMA, HDMA and timing, the
// picture processor (ppu.h), and the sound unit's upload protocol. The SNES plan is in
// docs/phase0-research.md §14; the sound processor itself (7d) is still to come.
#include <array>
#include <cstdint>
#include <vector>

#include "cpu/w65816/w65816.h"
#include "machine/snes/cart.h"
#include "machine/snes/ppu.h"

namespace offroad::snes {

// NTSC timing, in master clocks (21.477 MHz).
constexpr std::uint32_t kMasterHz = 21477272;
constexpr int kDotsPerLine = 1364;
constexpr int kLinesPerFrame = 262;
constexpr int kVblankLine = 225;

// The sound unit, until the SPC700 runs (stage 7d). Its boot ROM's upload protocol is done
// here in C++ (no console firmware is needed): the game sends its sound program into the
// unit's 64 KB of RAM and names where it starts. After that the ports echo what the game
// last wrote, which is how a sound program usually acknowledges commands.
struct ApuStub {
    std::array<std::uint8_t, 0x10000> ram{};
    std::uint8_t to_apu[4] = {};    // last written by the CPU
    std::uint8_t to_cpu[4] = {0xaa, 0xbb, 0, 0};
    enum State : std::uint8_t { Ready, Receiving, Restarting, Running } state = Ready;
    std::uint16_t address = 0;      // where the next byte goes
    std::uint8_t expected = 0;      // the byte counter the CPU sends next
    std::uint16_t start = 0;        // where the uploaded program starts
    std::uint32_t uploaded = 0;     // bytes received, for reports

    void cpu_write(int port, std::uint8_t v);
    void poll();  // acts on what the game has written, before it reads

private:
    void begin(std::uint16_t at);
};

class Snes {
public:
    explicit Snes(Cartridge cart);

    void reset();
    // Runs until the end of the current frame (the start of line 0 of the next). The
    // picture is drawn line by line as it goes.
    void run_frame();

    // Controllers in the SNES's own bit order: B Y Select Start Up Down Left Right in the
    // high byte, A X L R in the top half of the low byte.
    void set_pad(int port, std::uint16_t buttons) { pads_[port & 1] = buttons; }

    const Ppu& ppu() const { return ppu_; }
    const std::vector<std::uint8_t>& rom() const { return cart_.rom; }
    const std::array<std::uint8_t, 0x20000>& wram() const { return wram_; }
    const ApuStub& apu() const { return apu_; }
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

    Cartridge cart_;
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
    ApuStub apu_;
    std::uint8_t mdr_ = 0;                  // open bus: the last value on the data bus

    std::uint64_t master_ = 0;
    int line_ = 0, dot_ = 0;                // position in the frame, in master clocks along the line
    std::uint64_t frame_ = 0;
    bool frame_done_ = false;
    std::uint32_t nmi_count_ = 0;
    std::uint8_t hdma_seen_ = 0;
    int joy_busy_until_ = -1;
};

} // namespace offroad::snes
