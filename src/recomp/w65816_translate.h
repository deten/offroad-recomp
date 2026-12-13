#pragma once
// 65816 to C. Each bank of code (w65816_map.h) becomes one C function over w65816_sem.h:
//
//   int name(w65816_regs* r, uint32_t entry, const uint8_t* stop)
//
// `entry` is the index in unit.insns of the instruction to start at; the caller has checked
// that the CPU is in that instruction's mode and has no interrupt to take. Instructions run
// exactly as the interpreter's Cpu::step() runs them: the same calls into w65816_sem.h, so
// the same bus cycles in the same order (fetches included: they cost time and set the open
// bus). Decoding is done ahead of time, with the register widths and operands fixed, and an
// instruction's code fetches go to the bus as one `fetch` (their time and the open bus).
//
// After each instruction the function returns (with PC, as always, where the CPU is) if
// *stop is set, an interrupt is due, the CPU waits or stops, or control goes where the
// unit doesn't know. It returns 0, or 1 for an `entry` out of range.
#include <cstdint>
#include <string>

#include "recomp/w65816_map.h"

namespace offroad::recomp::w65 {

// Helpers the units use; goes once after w65816_sem.h, before the units.
const char* translate_prelude();
// C statements for one instruction, its code fetches included, as the interpreter's step()
// runs it in `mode`. `bytes` are the instruction's bytes (opcode first), compiled in as
// constants; with nullptr the code reads them at run time from `const uint8_t* k`.
std::string instruction_body(std::uint8_t op, Mode mode, const std::uint8_t* bytes);
// The C function for one unit of the ROM `rom`.
std::string translate_unit(const Unit& unit, const std::uint8_t* rom, const std::string& name);

} // namespace offroad::recomp::w65
