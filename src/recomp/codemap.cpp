#include "recomp/codemap.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <sstream>

namespace offroad::recomp {

const Placement* CpuLayout::placement_of(CodeKey k) const {
    for (const Placement& p : placements)
        if (p.region == k.region && k.offset >= p.rom_start && k.offset < p.rom_end) return &p;
    return nullptr;
}

const Placement* CpuLayout::fixed_at(std::uint32_t pc) const {
    const Placement* found = nullptr;
    for (const Placement& p : placements) {
        if (pc >= p.pc_start && pc < p.pc_start + (p.rom_end - p.rom_start)) {
            if (found) return nullptr;
            found = &p;
        }
    }
    return found;
}

const Placement* CpuLayout::likely_at(std::uint32_t pc) const {
    if (const Placement* p = fixed_at(pc)) return p;
    for (const Placement& p : placements)
        if (p.preferred && pc >= p.pc_start && pc < p.pc_start + (p.rom_end - p.rom_start)) return &p;
    return nullptr;
}

void CodeMap::add_vectors() {
    for (std::uint16_t v : layout_.vectors)
        if (const Placement* p = layout_.fixed_at(v))
            entries_.insert({p->region, p->rom_start + std::uint32_t(v - p->pc_start)});
}

bool CodeMap::decodable(const Placement& p, std::uint16_t pc) const {
    const std::uint32_t span = p.rom_end - p.rom_start;
    const std::uint32_t rel = std::uint32_t(pc) - p.pc_start;
    return pc >= p.pc_start && rel < span && p.rom_start + rel + 4 <= layout_.regions[std::size_t(p.region)].size;
}

void CodeMap::discover() {
    known_.clear();
    units_.clear();
    std::map<const Placement*, std::map<std::uint16_t, Insn>> found;
    std::vector<CodeKey> work(entries_.begin(), entries_.end());
    std::set<CodeKey> seen_entries(entries_.begin(), entries_.end());

    while (!work.empty()) {
        const CodeKey start = work.back();
        work.pop_back();
        const Placement* place = layout_.placement_of(start);
        if (!place) continue;
        auto& insns = found[place];
        const CodeRegion& reg = layout_.regions[std::size_t(place->region)];
        std::vector<std::uint16_t> todo{std::uint16_t(place->pc_start + (start.offset - place->rom_start))};

        auto follow = [&](std::uint16_t target) {
            if (decodable(*place, target)) { todo.push_back(target); return; }
            if (const Placement* other = layout_.likely_at(target)) {
                const CodeKey k{other->region, other->rom_start + std::uint32_t(target - other->pc_start)};
                if (seen_entries.insert(k).second) {
                    entries_.insert(k);
                    work.push_back(k);
                }
            }
            // Unmapped, or another bank: found at run time by the dispatcher.
        };

        while (!todo.empty()) {
            const std::uint16_t pc = todo.back();
            todo.pop_back();
            if (insns.count(pc) || !decodable(*place, pc)) continue;
            const std::uint32_t off = place->rom_start + std::uint32_t(pc - place->pc_start);
            Insn in = decode(reg.bytes() + off, pc);
            // An instruction running past the end of its placement reads another one's
            // bytes; leave it to the interpreter.
            if (std::uint32_t(pc - place->pc_start) + in.len > place->rom_end - place->rom_start) in.odd = true;
            const bool left = place->region == 0 && std::any_of(layout_.left.begin(), layout_.left.end(), [&](const auto& r) {
                return r.first < off + in.len && off < r.second;
            });
            Insn& kept = insns.emplace(pc, in).first->second;
            known_.insert({place->region, off});
            if (in.odd) continue;
            kept.odd = left;  // but what follows it is compiled
            const std::uint16_t next = std::uint16_t(pc + in.len);
            switch (in.flow) {
            case Flow::Next:
            case Flow::Repeat:
            case Flow::CondRet:
                todo.push_back(next);
                break;
            case Flow::Jump:
                follow(in.target);
                break;
            case Flow::CondJump:
            case Flow::Call:
            case Flow::CondCall:
                follow(in.target);
                todo.push_back(next);
                break;
            case Flow::Ret:
            case Flow::Indirect:
            case Flow::Halt:
                break;
            }
        }
    }

    for (auto& [place, insns] : found) {
        if (insns.empty()) continue;
        CodeUnit u;
        u.place = place;
        u.insns.reserve(insns.size());
        for (auto& [pc, in] : insns) u.insns.push_back(in);
        units_.push_back(std::move(u));
    }
}

std::size_t CodeMap::instruction_count() const {
    std::size_t n = 0;
    for (const CodeUnit& u : units_) n += u.insns.size();
    return n;
}

std::string CodeMap::save_entries() const {
    std::string out;
    char line[32];
    for (const CodeKey& k : entries_) {
        std::snprintf(line, sizeof line, "%d:%05x\n", k.region, unsigned(k.offset));
        out += line;
    }
    return out;
}

void CodeMap::load_entries(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        int region = 0;
        unsigned offset = 0;
        if (std::sscanf(line.c_str(), "%d:%x", &region, &offset) == 2 && region >= 0 &&
            std::size_t(region) < layout_.regions.size() && offset < layout_.regions[std::size_t(region)].size)
            entries_.insert({region, offset});
    }
}

} // namespace offroad::recomp
