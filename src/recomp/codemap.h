#pragma once
// Where a CPU's code lives, and which instructions of it are reachable.
//
// Code is identified by its place in a ROM image (region, offset), not by CPU address,
// because banked windows show different ROM at the same address. The machine describes
// each CPU's layout as placements: a ROM range and the address it appears at. A ROM
// offset belongs to exactly one placement, which gives the address its code runs at.
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "recomp/z80_decode.h"

namespace offroad::recomp {

struct CodeRegion {
    const std::uint8_t* data = nullptr;  // what the CPU's page table points into
    std::uint32_t size = 0;
    // What to compile from, when the machine may change `data`: the same bytes as the ROM came,
    // which nothing changes, so that another thread can read them. nullptr: `data` itself.
    std::shared_ptr<const std::vector<std::uint8_t>> original{};
    const std::uint8_t* bytes() const { return original ? original->data() : data; }
};

struct Placement {
    int region = 0;
    std::uint32_t rom_start = 0, rom_end = 0;  // [start, end) in the region
    std::uint16_t pc_start = 0;                // where rom_start appears
    // In a banked window: the bank shown after reset. Discovery follows jumps into the
    // window from elsewhere to this one; a wrong guess only costs compile time, since
    // the dispatcher looks code up by the ROM actually mapped.
    bool preferred = false;
};

struct CodeKey {
    int region = 0;
    std::uint32_t offset = 0;
    bool operator<(const CodeKey& o) const { return region != o.region ? region < o.region : offset < o.offset; }
    bool operator==(const CodeKey& o) const { return region == o.region && offset == o.offset; }
};

struct CpuLayout {
    std::vector<CodeRegion> regions;
    std::vector<Placement> placements;
    std::vector<std::uint16_t> vectors;  // addresses execution can start at in fixed code
    // The places in region 0 that a custom track writes to, [from, to) each. An instruction on
    // one is always left to the interpreter, so that the code around it stays compiled with a
    // track on.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> left;

    const Placement* placement_of(CodeKey k) const;
    // The only placement showing `pc`, or nullptr when none or several (banked) do.
    const Placement* fixed_at(std::uint32_t pc) const;
    // fixed_at(), or else the preferred bank showing `pc`.
    const Placement* likely_at(std::uint32_t pc) const;
    // The code a CPU would run at `pc` right now, from its bus's page table. False when
    // that is not in any region (RAM, unmapped).
    bool key_at(const std::uint8_t* const* read_pages, std::uint16_t pc, CodeKey* out) const {
        const std::uint8_t* page = read_pages[pc >> 8];
        for (std::size_t i = 0; i < regions.size(); ++i) {
            const CodeRegion& r = regions[i];
            if (page >= r.data && page < r.data + r.size) {
                *out = {int(i), std::uint32_t(page - r.data) + (pc & 0xffu)};
                return true;
            }
        }
        return false;
    }
};

// A run of code that stays inside one placement: everything reachable from its entries
// without leaving it. Control that leaves goes back through the dispatcher.
struct CodeUnit {
    const Placement* place = nullptr;
    std::vector<Insn> insns;  // sorted by pc; overlapping decodes are separate entries
    std::uint32_t offset_of(std::uint16_t pc) const { return place->rom_start + std::uint32_t(pc - place->pc_start); }
};

class CodeMap {
public:
    explicit CodeMap(CpuLayout layout) : layout_(std::move(layout)) {}

    const CpuLayout& layout() const { return layout_; }
    void add_entry(CodeKey k) { entries_.insert(k); }
    void add_vectors();
    const std::set<CodeKey>& entries() const { return entries_; }

    // Follow control flow from every entry. Calls and jumps that land in another
    // placement add entries there when the target is fixed code.
    void discover();
    const std::vector<CodeUnit>& units() const { return units_; }
    std::size_t instruction_count() const;
    bool contains(CodeKey k) const { return known_.count(k) != 0; }

    // Entries as text, one "region:offset" per line, for caching between runs.
    std::string save_entries() const;
    void load_entries(const std::string& text);

private:
    bool decodable(const Placement& p, std::uint16_t pc) const;
    CpuLayout layout_;
    std::set<CodeKey> entries_;
    std::set<CodeKey> known_;
    std::vector<CodeUnit> units_;
};

} // namespace offroad::recomp
