#include "recomp/runtime.h"

#include <algorithm>

#include "recomp/translate.h"

namespace offroad::recomp {

bool Runtime::build(Compiler& cc, const std::string& entries, std::string* error) {
    module_.reset();
    fns_.clear();
    unit_at_.clear();
    map_.add_vectors();
    map_.load_entries(entries);
    map_.discover();

    std::string src = z80_sem_source();
    src += translate_prelude();
    const auto& units = map_.units();
    for (std::size_t i = 0; i < units.size(); ++i) src += translate_unit(units[i], "unit" + std::to_string(i));
    source_size_ = src.size();
    auto mod = cc.compile(src, {{"z80_sz", z80_sz}, {"z80_szp", z80_szp}});
    if (!mod) {
        if (error) *error = cc.error();
        return false;
    }
    std::vector<UnitFn> fns;
    for (std::size_t i = 0; i < units.size(); ++i) {
        auto fn = reinterpret_cast<UnitFn>(mod->symbol(("unit" + std::to_string(i)).c_str()));
        if (!fn) {
            if (error) *error = "missing unit" + std::to_string(i);
            return false;
        }
        fns.push_back(fn);
    }
    const auto& regions = map_.layout().regions;
    unit_at_.assign(regions.size(), {});
    for (std::size_t r = 0; r < regions.size(); ++r) unit_at_[r].assign(regions[r].size, Slot{});
    for (std::size_t i = 0; i < units.size(); ++i)
        for (std::size_t k = 0; k < units[i].insns.size(); ++k)
            unit_at_[std::size_t(units[i].place->region)][units[i].offset_of(units[i].insns[k].pc)] =
                Slot{std::uint32_t(i + 1), std::uint32_t(k)};
    fns_ = std::move(fns);
    module_ = std::move(mod);
    apply_changed();
    return true;
}

void Runtime::set_changed_bytes(const std::vector<std::uint32_t>& offsets) {
    changed_ = offsets;
    std::sort(changed_.begin(), changed_.end());
    apply_changed();
}

void Runtime::apply_changed() {
    const auto& units = map_.units();
    unit_off_.assign(units.size(), 0);
    if (changed_.empty()) return;
    for (std::size_t i = 0; i < units.size(); ++i) {
        if (units[i].place->region != 0) continue;
        for (const Insn& in : units[i].insns) {
            if (in.odd) continue;  // the interpreter's already
            const std::uint32_t at = units[i].offset_of(in.pc);
            const auto c = std::lower_bound(changed_.begin(), changed_.end(), at);
            if (c != changed_.end() && *c < at + in.len) unit_off_[i] = 1;
        }
    }
}

Runtime::UnitFn Runtime::lookup(const z80::Cpu& c, CodeKey* key, std::uint32_t* entry) const {
    if (!map_.layout().key_at(c.bus->rd, c.pc, key)) return nullptr;
    if (unit_at_.empty()) return nullptr;
    const Slot s = unit_at_[std::size_t(key->region)][key->offset];
    *entry = s.insn;
    return s.unit && !unit_off_[s.unit - 1] ? fns_[s.unit - 1] : nullptr;
}

void Runtime::run(z80::Cpu& c, std::uint64_t target, bool io) {
    // With `io`, the first instruction is the I/O one the scheduler stopped at, now due
    // whatever the cycle count says.
    while (io || c.cycles < target) {
        // Idling in reset or HALT with no interrupt to take: the interpreter would add 4
        // T-states per step (and count R while halted) until the target.
        if (!io && (c.reset_line || c.halted) && !c.nmi_pending && !((c.irq_level || c.irq_hold) && c.iff1)) {
            const std::uint64_t n = (target - c.cycles + 3) / 4;
            if (!c.reset_line) {
                c.ei_shadow = false;
                c.r = std::uint8_t((c.r & 0x80) | ((c.r + n) & 0x7f));
            }
            c.cycles += 4 * n;
            stats_.idle_steps += n;
            return;
        }
        // What the interpreter treats specially stays with it: reset, HALT, the
        // instruction after EI, and taking an interrupt.
        const bool special = c.reset_line || c.halted || c.ei_shadow || c.nmi_pending ||
                             ((c.irq_level || c.irq_hold) && c.iff1);
        if (!special && module_) {
            CodeKey key;
            std::uint32_t entry = 0;
            if (UnitFn fn = lookup(c, &key, &entry)) {
                last_hit_ = true;
                ++stats_.compiled_calls;
                const int r = fn(&c, entry, target, io ? 1 : 0);
                io = false;
                if (r == kExitIo) return;
                if (r == kExitDispatch) continue;
                // kExitStep and kExitBadEntry: one instruction on the interpreter, if the
                // target allows one
                if (c.cycles >= target) return;
            } else if (map_.layout().key_at(c.bus->rd, c.pc, &key)) {
                ++stats_.misses;
                // A custom track's own code isn't the game's: not worth compiling next time.
                const bool changed = !changed_.empty() && key.region == 0 && std::binary_search(changed_.begin(), changed_.end(), key.offset);
                if (last_hit_ && !changed && !map_.contains(key)) recorded_.insert(key);
                last_hit_ = false;
            }
        }
        if (!io && c.next_is_io()) return;
        io = false;
        ++stats_.interpreted_steps;
        c.step();
    }
}

std::string Runtime::entries_text() const {
    CodeMap all(map_.layout());
    for (const CodeKey& k : map_.entries()) all.add_entry(k);
    for (const CodeKey& k : recorded_) all.add_entry(k);
    return all.save_entries();
}

} // namespace offroad::recomp
