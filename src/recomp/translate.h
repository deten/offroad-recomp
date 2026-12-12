#pragma once
// Z80 to C. Each code unit becomes one C function over z80_sem.h:
//
//   int name(z80_regs* c, uint32_t entry, uint64_t target)
//
// `entry` is the ROM offset to start at. The function runs instructions exactly as the
// interpreter would until one of these, and returns with c->pc at the next instruction:
//   kExitDispatch  control left the unit, the cycle target was reached, or something
//                  changed that the dispatcher must look at (EI, HALT, a handler write);
//   kExitStep      the next instruction is one the interpreter runs (unusual prefixes);
//   kExitIo        the next instruction is I/O: the scheduler syncs the CPUs before it;
//   kExitBadEntry  `entry` is not an instruction of this unit.
#include <string>

#include "recomp/codemap.h"

namespace offroad::recomp {

enum : int { kExitDispatch = 0, kExitStep = 1, kExitIo = 2, kExitBadEntry = 3 };

// The C function for one unit. Needs z80_sem.h before it.
std::string translate_unit(const CodeUnit& unit, const std::string& name);

} // namespace offroad::recomp
