#pragma once
// Z80 instruction decoding for code discovery and translation: length, operands and how
// control leaves the instruction. Execution semantics live in cpu/z80/z80_sem.h.
#include <cstdint>

namespace offroad::recomp {

enum class Flow : std::uint8_t {
    Next,        // falls through
    Jump,        // JP nn / JR d: always to `target`
    CondJump,    // JP cc / JR cc / DJNZ: `target` or fall through
    Call,        // CALL nn / RST: to `target`, returns to the next instruction
    CondCall,    // CALL cc
    Ret,         // RET / RETN / RETI
    CondRet,     // RET cc
    Indirect,    // JP (HL) / (IX) / (IY): target known only at run time
    Halt,
    Repeat,      // LDIR and friends: may run again, else falls through
};

struct Insn {
    std::uint16_t pc = 0;
    std::uint8_t len = 0;        // bytes, prefixes included
    std::uint8_t pfx = 0;        // 0 none, 1 DD (IX), 2 FD (IY)
    std::uint8_t op = 0;         // main opcode (after a DD/FD prefix, or 0xCB/0xED)
    std::uint8_t op2 = 0;        // second opcode for CB, ED and DD CB d xx
    std::int8_t disp = 0;        // (IX+d) displacement
    std::uint16_t imm = 0;       // n or nn (for JP/CALL nn, the same as target)
    std::uint16_t target = 0;    // for jumps and calls
    Flow flow = Flow::Next;
    bool io = false;             // IN/OUT and the block I/O instructions
    bool ei = false;             // EI: interrupts are checked again after the next instruction
    bool odd = false;            // prefix forms the translator leaves to the interpreter
};

// Decode the instruction at `pc` whose bytes start at `p` (at least 4 bytes readable).
Insn decode(const std::uint8_t* p, std::uint16_t pc);

} // namespace offroad::recomp
