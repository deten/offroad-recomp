#pragma once
// Z80 to C. Each code unit becomes one C function over z80_sem.h:
//
//   int name(z80_regs* c, uint32_t entry, uint64_t target, int io)
//
// `entry` is the index in unit.insns of the instruction to start at. With `io` set and an
// I/O instruction there, that one instruction is run too (the scheduler has synced the
// CPUs); any other I/O instruction stops the function in front of it. The function runs instructions exactly as the
// interpreter would until one of these, and returns with c->pc at the next instruction:
//   kExitDispatch  control left the unit, the cycle target was reached, or something
//                  changed that the dispatcher must look at (EI, HALT, a handler write);
//   kExitStep      the next instruction is one the interpreter runs (unusual prefixes);
//   kExitIo        the next instruction is I/O: the scheduler syncs the CPUs before it;
//   kExitBadEntry  `entry` is out of range.
#include <string>

#include "recomp/codemap.h"

namespace offroad::recomp {

enum : int { kExitDispatch = 0, kExitStep = 1, kExitIo = 2, kExitBadEntry = 3 };

// Macros the units use; goes once after z80_sem.h, before the units.
const char* translate_prelude();
// The C function for one unit.
std::string translate_unit(const CodeUnit& unit, const std::string& name);

} // namespace offroad::recomp
