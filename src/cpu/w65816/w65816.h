#pragma once
#include <cstdint>

#include "core/state_io.h"
#include "cpu/w65816/w65816_sem.h"

// WDC 65C816 CPU core, the heart of the SNES's 5A22.
//
// Two layers, like the Z80 core: w65816_sem.h holds the state and what each instruction does,
// in C, for the interpreter here and for recompiled code later; w65816.cpp decodes and
// dispatches, and takes interrupts.
//
// Accuracy target: every documented instruction in native and emulation mode, 8- and 16-bit
// widths, decimal mode with the 65C816's flags, the 6502 page wraps of emulation mode, and
// the datasheet's bus cycles per instruction (each read, write and internal cycle goes to
// the bus, which charges its own clock cost).
namespace offroad::w65816 {

struct Bus : w65816_bus {
    Bus() : w65816_bus{} {}
};

struct Cpu : w65816_regs {
    Cpu() : w65816_regs{} { e = 1; p = W65_M | W65_X | W65_I; s = 0x01ff; }

    // Power-on or the reset line: emulation mode, and PC from the vector at $FFFC.
    void reset();
    // Run one instruction, or take one interrupt, or spend one cycle stopped or waiting.
    void step();

    void nmi() { nmi_pending = 1; }               // a falling edge on /NMI
    void set_irq(bool asserted) { irq_line = asserted ? 1 : 0; }

    void serialize(StateIO& st) {
        st.io(instructions, a, x, y, s, d, pc, pb, db, p, e, stopped, waiting, nmi_pending, irq_line);
        st.check((e | stopped | waiting | nmi_pending | irq_line) <= 1);
    }

private:
    void execute(std::uint8_t op);
};

// Instruction length in bytes for opcode `op` with the given M and X widths (8-bit when set).
// Used by disassembly, tests and, later, the recompiler's decoder.
int instruction_length(std::uint8_t op, bool m8, bool x8);
// Mnemonic of an opcode ("LDA", "MVN"...).
const char* mnemonic(std::uint8_t op);

} // namespace offroad::w65816
