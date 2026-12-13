#pragma once
// Where the SNES game's 65816 code is, for the recompiler.
//
// An instruction's length depends on the register widths it runs with (an immediate
// operand is one byte or two), so code is known by its place in the ROM *and* its mode:
// emulation mode, or native mode with 8- or 16-bit A and X/Y. Discovery follows control
// flow from the reset vector and from entries met while playing, tracking the mode through
// REP and SEP. Where the mode can't be known (after PLP, XCE, RTI, or at an interrupt
// handler) the path stops; the dispatcher finds out at run time and records the entry.
//
// The cartridge is LoROM: each 32 KB bank of ROM appears at $8000-$FFFF. Branches and
// absolute jumps stay in their bank, so a bank is one unit of compiled code.
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "cpu/w65816/w65816_sem.h"

namespace offroad::recomp::w65 {

// Bit 0: 8-bit X and Y; bit 1: 8-bit A; bit 2: emulation mode (both 8-bit, so always 7).
using Mode = std::uint8_t;
constexpr Mode kEmulation = 7;
inline Mode mode_of(const w65816_regs& r) { return r.e ? kEmulation : Mode((r.p >> 4) & 3); }
inline bool m8(Mode m) { return (m & 2) != 0; }
inline bool x8(Mode m) { return (m & 1) != 0; }

constexpr std::uint32_t kBankSize = 0x8000;

enum class Flow : std::uint8_t {
    Next,    // falls through (REP and SEP too, into mode_after)
    Branch,  // conditional: `target` or the next instruction
    Jump,    // BRA, BRL, JMP abs: always `target`
    Call,    // JSR abs: to `target`; the return point is an entry
    Repeat,  // MVN, MVP: itself again until the count runs out, then the next
    Leave,   // control goes where only run time knows, to another bank, or into an unknown mode
};

struct Insn {
    std::uint32_t offset = 0;  // in the ROM
    std::uint16_t pc = 0;      // $8000-$FFFF
    std::uint8_t op = 0, len = 0;
    Mode mode = kEmulation, mode_after = kEmulation;
    Flow flow = Flow::Next;
    std::uint16_t target = 0;  // Branch, Jump, Call: in the same bank
};

// The instruction at ROM `offset` in `mode`. len is 0 if it runs past its bank.
Insn decode(const std::uint8_t* rom, std::size_t size, std::uint32_t offset, Mode mode);
// Whether control may not simply go on to the next instruction after `op`.
bool transfers(std::uint8_t op);

struct Key {
    std::uint32_t offset = 0;
    Mode mode = kEmulation;
    std::uint32_t packed() const { return offset << 3 | mode; }
    bool operator<(const Key& o) const { return packed() < o.packed(); }
    bool operator==(const Key& o) const { return packed() == o.packed(); }
};

// One bank's code: every instruction reachable inside it, sorted by pc then mode.
struct Unit {
    std::uint32_t bank = 0;  // ROM offset / kBankSize
    std::vector<Insn> insns;
};

class CodeMap {
public:
    CodeMap(const std::uint8_t* rom, std::size_t size) : rom_(rom), size_(size) {}

    // The ROM offset that the CPU reads at 24-bit `address`, or -1 if it isn't ROM.
    std::int64_t offset_of(std::uint32_t address) const;

    void add_entry(Key k) { entries_.insert(k); }
    void add_vectors();  // reset, in emulation mode
    const std::set<Key>& entries() const { return entries_; }

    // Follow control flow from every entry; calls and long jumps add entries elsewhere.
    void discover();
    const std::vector<Unit>& units() const { return units_; }
    std::size_t instruction_count() const;
    bool contains(Key k) const { return known_.count(k) != 0; }

    // Entries as text, one "offset mode" per line in hex, for keeping between runs.
    std::string save_entries() const;
    void load_entries(const std::string& text);

private:
    const std::uint8_t* rom_;
    std::size_t size_;
    std::set<Key> entries_;
    std::set<Key> known_;
    std::vector<Unit> units_;
};

} // namespace offroad::recomp::w65
