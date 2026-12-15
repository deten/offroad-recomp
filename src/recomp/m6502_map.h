#pragma once
// Where the NES game's 6502 code is, for the recompiler.
//
// The cartridge shows the CPU one 32 KB bank of its ROM at a time, at $8000-$FFFF, so code
// is known by its place in the ROM and a bank is one unit of compiled code. Discovery
// follows control flow from each bank's vectors and from entries met while playing: where a
// jump goes through memory, or the game changes banks, the path stops, the dispatcher finds
// out at run time and the entry is recorded.
//
// Data decoded as code by mistake does no harm: it is compiled to what the CPU would do
// with it, and never run.
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace offroad::recomp::m65 {

constexpr std::uint32_t kBankSize = 0x8000;

enum class Flow : std::uint8_t {
    Next,    // falls through
    Branch,  // conditional: `target` or the next instruction
    Jump,    // JMP abs: always `target`
    Call,    // JSR: to `target`; the return point is an entry
    Leave,   // control goes where only run time knows, or out of the ROM
};

struct Insn {
    std::uint32_t offset = 0;  // in the ROM
    std::uint16_t pc = 0;      // $8000-$FFFF
    std::uint8_t op = 0, len = 0;
    Flow flow = Flow::Next;
    std::uint16_t target = 0;  // Branch, Jump, Call
};

// The instruction at ROM `offset`. len is 0 if it and the byte after it (which one-byte
// instructions read too) don't lie inside its bank.
Insn decode(const std::uint8_t* rom, std::size_t size, std::uint32_t offset);
// Whether control may not simply go on to the next instruction after `op`.
bool transfers(std::uint8_t op);

// One bank's code: every instruction reachable inside it, by pc.
struct Unit {
    std::uint32_t base = 0;  // the bank's offset in the ROM
    std::vector<Insn> insns;
};

class CodeMap {
public:
    // `size` is a whole number of banks.
    CodeMap(const std::uint8_t* rom, std::size_t size) : rom_(rom), size_(size) {}

    void add_entry(std::uint32_t offset) { entries_.insert(offset); }
    void add_vectors();  // NMI, reset and IRQ of every bank

    // Follow control flow from every entry.
    void discover();
    const std::vector<Unit>& units() const { return units_; }
    std::size_t instruction_count() const { return known_.size(); }
    bool contains(std::uint32_t offset) const { return known_.count(offset) != 0; }
    std::size_t size() const { return size_; }

    // Entries as text, one offset per line in hex, for keeping between runs.
    std::string save_entries() const;
    void load_entries(const std::string& text);

private:
    const std::uint8_t* rom_;
    std::size_t size_;
    std::set<std::uint32_t> entries_;
    std::set<std::uint32_t> known_;
    std::vector<Unit> units_;
};

} // namespace offroad::recomp::m65
