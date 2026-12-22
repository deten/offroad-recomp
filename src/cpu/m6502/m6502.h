#pragma once
#include <cstdint>

#include "core/state_io.h"
#include "cpu/m6502/m6502_sem.h"

// MOS 6502 CPU core as in the NES's 2A03: no decimal arithmetic (the D flag is only kept).
//
// Two layers, like the Z80 and 65816 cores: m6502_sem.h holds the state and what each
// instruction does, in C, for the interpreter here and for recompiled code (recomp/m6502_*); m6502.cpp
// decodes and dispatches, and takes interrupts.
//
// Accuracy target: every opcode, the undocumented ones included, with each of its bus cycles
// in order, and interrupts taken at the instruction the chip takes them at.
namespace offroad::m6502 {

struct Bus : m6502_bus {
    Bus() : m6502_bus{} {}
};

struct Cpu : m6502_regs {
    Cpu() : m6502_regs{} { s = 0; p = M65_I | M65_U; }

    // The reset line (or power-on): seven cycles, three of them pushes that don't write, and
    // PC from the vector at $FFFC.
    void reset();
    // Runs one instruction, or takes one interrupt.
    void step();

    void serialize(StateIO& st) {
        st.io(instructions, pc, a, x, y, s, p, jammed, nmi_pending, irq_line, poll, poll_before);
        st.check((jammed | nmi_pending | irq_line | poll | poll_before) <= 1);
    }

private:
    void execute(std::uint8_t op);
};

enum class Mode : std::uint8_t {
    kImp, kAcc, kImm, kZp, kZpx, kZpy, kAbs, kAbx, kAby, kIzx, kIzy, kRel, kInd, kJsr
};
Mode addressing_mode(std::uint8_t op);
int instruction_length(std::uint8_t op);  // in bytes: 1 to 3
const char* mnemonic(std::uint8_t op);    // "LDA"; undocumented ones by their usual names

} // namespace offroad::m6502
