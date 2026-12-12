#pragma once
#include <cstdint>

#include "core/state_io.h"

// Z80 CPU core.
//
// Two layers:
//  - z80_ops.h: the semantics of every instruction as small inline functions over Cpu.
//    The interpreter (z80.cpp) uses them today; the static recompiler will emit calls
//    to the very same functions, so interpreted and recompiled code cannot disagree.
//  - z80.cpp: decoder + dispatcher, interrupts, cycle counting.
//
// Accuracy target: instruction-level timing (T-states per instruction), documented and
// undocumented flags (X/Y), MEMPTR (WZ), R register, interrupt modes 0/1/2, NMI, HALT,
// EI shadow. Bus is a 256-byte page table with handler fallback for I/O-mapped regions.
namespace offroad::z80 {

enum : std::uint8_t {
    CF = 0x01, NF = 0x02, PF = 0x04, VF = 0x04, XF = 0x08, HF = 0x10, YF = 0x20, ZF = 0x40, SF = 0x80,
};

struct Bus {
    const std::uint8_t* rd[256] = {};  // page base pointers; nullptr = call read()
    std::uint8_t* wr[256] = {};        // nullptr = call write()
    void* ctx = nullptr;
    std::uint8_t (*read)(void* ctx, std::uint16_t addr) = nullptr;
    void (*write)(void* ctx, std::uint16_t addr, std::uint8_t v) = nullptr;
    std::uint8_t (*in)(void* ctx, std::uint16_t port) = nullptr;
    void (*out)(void* ctx, std::uint16_t port, std::uint8_t v) = nullptr;

    // Map [start, start+len) to memory (both must be multiples of 256). nullptr unmaps.
    void map_read(std::uint32_t start, std::uint32_t len, const std::uint8_t* mem);
    void map_write(std::uint32_t start, std::uint32_t len, std::uint8_t* mem);
};

struct Cpu {
    // --- registers -------------------------------------------------------------
    std::uint8_t a = 0xff, f = 0xff, b = 0, c = 0, d = 0, e = 0, h = 0, l = 0;
    std::uint8_t ixh = 0xff, ixl = 0xff, iyh = 0xff, iyl = 0xff;
    std::uint16_t sp = 0xffff, pc = 0, wz = 0;
    std::uint16_t af_ = 0xffff, bc_ = 0, de_ = 0, hl_ = 0;
    std::uint8_t i = 0, r = 0;
    bool iff1 = false, iff2 = false;
    std::uint8_t im = 0;
    bool halted = false;
    bool ei_shadow = false;  // no maskable interrupt right after EI

    // --- input lines -----------------------------------------------------------
    bool irq_level = false;     // level-sensitive INT (ASSERT/CLEAR)
    bool irq_hold = false;      // pulsed INT, cleared when acknowledged (MAME HOLD_LINE)
    bool nmi_line = false;
    bool nmi_pending = false;   // NMI is edge-triggered
    bool reset_line = false;    // held in reset while true
    std::uint8_t irq_vector = 0xff;  // data bus value during interrupt acknowledge

    std::uint64_t cycles = 0;   // total T-states executed (including idle/reset time)
    Bus* bus = nullptr;

    void reset();
    // Registers, lines and the cycle count; not the bus, which belongs to the machine.
    void serialize(StateIO& s) {
        s.io(a, f, b, c, d, e, h, l, ixh, ixl, iyh, iyl, sp, pc, wz, af_, bc_, de_, hl_, i, r, iff1, iff2, im,
             halted, ei_shadow, irq_level, irq_hold, nmi_line, nmi_pending, reset_line, irq_vector, cycles);
    }
    void set_irq(bool asserted) { irq_level = asserted; }
    void hold_irq() { irq_hold = true; }
    void set_nmi(bool asserted) {
        if (asserted && !nmi_line) nmi_pending = true;
        nmi_line = asserted;
    }
    void set_reset(bool asserted) {
        if (asserted && !reset_line) reset();
        reset_line = asserted;
    }

    // Execute one instruction (or accept one interrupt). Returns T-states.
    int step();
    // True if the instruction at PC accesses I/O space (IN, OUT, INI/OUTI and their
    // repeats). Schedulers use it to stop a CPU before an access another CPU may see.
    // Code fetched through the read() callback cannot be peeked and counts as I/O.
    bool next_is_io() const;
    // Execute until at least `budget` T-states have run. Returns T-states run.
    int run(int budget) {
        int done = 0;
        while (done < budget) done += step();
        return done;
    }

    // --- register pair helpers -------------------------------------------------
    std::uint16_t af() const { return std::uint16_t(a << 8 | f); }
    std::uint16_t bc() const { return std::uint16_t(b << 8 | c); }
    std::uint16_t de() const { return std::uint16_t(d << 8 | e); }
    std::uint16_t hl() const { return std::uint16_t(h << 8 | l); }
    std::uint16_t ix() const { return std::uint16_t(ixh << 8 | ixl); }
    std::uint16_t iy() const { return std::uint16_t(iyh << 8 | iyl); }
    void set_af(std::uint16_t v) { a = std::uint8_t(v >> 8); f = std::uint8_t(v); }
    void set_bc(std::uint16_t v) { b = std::uint8_t(v >> 8); c = std::uint8_t(v); }
    void set_de(std::uint16_t v) { d = std::uint8_t(v >> 8); e = std::uint8_t(v); }
    void set_hl(std::uint16_t v) { h = std::uint8_t(v >> 8); l = std::uint8_t(v); }
    void set_ix(std::uint16_t v) { ixh = std::uint8_t(v >> 8); ixl = std::uint8_t(v); }
    void set_iy(std::uint16_t v) { iyh = std::uint8_t(v >> 8); iyl = std::uint8_t(v); }

private:
    int take_interrupt();
    int exec_main(std::uint8_t op, int pfx);
    int exec_cb(std::uint8_t op);
    int exec_index_cb(int pfx);
    int exec_ed(std::uint8_t op);
};

} // namespace offroad::z80
