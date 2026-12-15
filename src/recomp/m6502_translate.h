#pragma once
// 6502 to C. Each bank of code (m6502_map.h) becomes one C function over m6502_sem.h:
//
//   int name(m6502_regs* r, uint32_t entry, const uint8_t* stop, const uint32_t* bank)
//
// `entry` is the index in unit.insns of the instruction to start at; the caller has checked
// that the bank is the one in place and that the CPU has no interrupt to take. Instructions
// run exactly as the interpreter's Cpu::step() runs them: the same calls into m6502_sem.h,
// so the same bus cycles in the same order, with the interrupt lines looked at after each.
// Decoding is done ahead of time, the operands are constants, and an instruction's reads of
// its own code are one m65_fetch_known.
//
// After each instruction the function returns, with PC where the CPU is, if *stop is set,
// an interrupt is due, the instruction changed the bank in place (*bank), the CPU has
// jammed, or control goes where the unit doesn't know. It returns 0, or 1 for an `entry`
// out of range.
#include <cstdint>
#include <string>

#include "recomp/m6502_map.h"

namespace offroad::recomp::m65 {

// C statements for the instruction `op` at `pc`, as the interpreter's step() runs it, but
// that PC is only set by those that transfer control (sets_pc). `bytes` are the
// instruction's bytes (opcode first) and the one after, compiled in as constants; with
// nullptr the code reads them at run time from `const uint8_t* k`.
std::string instruction_body(std::uint8_t op, std::uint16_t pc, const std::uint8_t* bytes);
bool sets_pc(std::uint8_t op);
// Whether the instruction could write to the ROM's addresses, where the bank register is.
bool may_switch_bank(const std::uint8_t* bytes);
// The C function for one unit of the ROM `rom`.
std::string translate_unit(const Unit& unit, const std::uint8_t* rom, const std::string& name);

} // namespace offroad::recomp::m65
