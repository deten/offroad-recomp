#pragma once
#include <cstdint>

#include "core/state_io.h"
#include "cpu/z80/z80_sem.h"

// Z80 CPU core.
//
// Two layers:
//  - z80_sem.h: state and the semantics of every instruction, in C. The interpreter uses
//    it through z80_ops.h; recompiled game code is C that includes the very same header,
//    so interpreted and recompiled code cannot disagree on what an instruction does.
//  - z80.cpp: decoder + dispatcher, interrupts, cycle counting.
//
// Accuracy target: instruction-level timing (T-states per instruction), documented and
// undocumented flags (X/Y), MEMPTR (WZ), R register, interrupt modes 0/1/2, NMI, HALT,
// EI shadow. Bus is a 256-byte page table with handler fallback for I/O-mapped regions.
namespace offroad::z80 {

enum : std::uint8_t {
    CF = Z80_CF, NF = Z80_NF, PF = Z80_PF, VF = Z80_VF, XF = Z80_XF, HF = Z80_HF, YF = Z80_YF, ZF = Z80_ZF, SF = Z80_SF,
};

// The C bus and register structs (z80_sem.h) with C++ helpers. They add no data, so a
// Cpu is a z80_regs that recompiled C code can work on directly.
struct Bus : z80_bus {
    Bus() : z80_bus{} {}
    // Map [start, start+len) to memory (both must be multiples of 256). nullptr unmaps.
    void map_read(std::uint32_t start, std::uint32_t len, const std::uint8_t* mem);
    void map_write(std::uint32_t start, std::uint32_t len, std::uint8_t* mem);
};

struct Cpu : z80_regs {
    Cpu() : z80_regs{} {
        a = f = 0xff;
        ixh = ixl = iyh = iyl = 0xff;
        sp = 0xffff;
        af_ = 0xffff;
        irq_vector = 0xff;
    }

    void reset();
    // Registers, lines and the cycle count; not the bus, which belongs to the machine.
    void serialize(StateIO& s) {
        s.io(a, f, b, c, d, e, h, l, ixh, ixl, iyh, iyl, sp, pc, wz, af_, bc_, de_, hl_, i, r, iff1, iff2, im,
             halted, ei_shadow, irq_level, irq_hold, nmi_line, nmi_pending, reset_line, irq_vector, cycles);
        s.check(im <= 2 && (iff1 | iff2 | halted | ei_shadow | irq_level | irq_hold | nmi_line | nmi_pending | reset_line) <= 1 &&
                cycles < kStateMaxClock);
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
