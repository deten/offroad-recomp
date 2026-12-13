#include "recomp/w65816_runtime.h"

#include "recomp/w65816_translate.h"

namespace offroad::recomp::w65 {

static_assert(sizeof(bool) == 1, "the stop flag is read from C as one byte");

bool Runtime::build(Compiler& cc, const std::string& entries, std::string* error) {
    module_.reset();
    fns_.clear();
    slots_.clear();
    map_.add_vectors();
    map_.load_entries(entries);
    map_.discover();

    std::string src = w65816_sem_source();
    src += translate_prelude();
    const auto& units = map_.units();
    for (std::size_t i = 0; i < units.size(); ++i) src += translate_unit(units[i], rom_, "w65u" + std::to_string(i));
    source_size_ = src.size();
    auto mod = cc.compile(src, {});
    if (!mod) {
        if (error) *error = cc.error();
        return false;
    }
    std::vector<UnitFn> fns;
    for (std::size_t i = 0; i < units.size(); ++i) {
        auto fn = reinterpret_cast<UnitFn>(mod->symbol(("w65u" + std::to_string(i)).c_str()));
        if (!fn) {
            if (error) *error = "missing w65u" + std::to_string(i);
            return false;
        }
        fns.push_back(fn);
    }
    for (std::size_t u = 0; u < units.size(); ++u)
        for (std::size_t k = 0; k < units[u].insns.size(); ++k) {
            const Insn& in = units[u].insns[k];
            slots_[Key{in.offset, in.mode}.packed()] = Slot{std::uint32_t(u), std::uint32_t(k)};
        }
    fns_ = std::move(fns);
    module_ = std::move(mod);
    return true;
}

void Runtime::run(w65816::Cpu& c, const bool* stop) {
    const auto* stop_byte = reinterpret_cast<const std::uint8_t*>(stop);
    while (!*stop) {
        // What the interpreter treats specially stays with it: stopped, waiting, and taking
        // an interrupt (the handler's first instruction then comes back here).
        const bool special = c.stopped || c.waiting || c.nmi_pending || (c.irq_line && !(c.p & W65_I));
        if (special) {
            record_next_ = true;
            ++stats_.interpreted_steps;
            c.step();
            continue;
        }
        // Compiled code is ROM in its bank's upper half.
        std::int64_t offset = -1;
        if (c.pc >= 0x8000) offset = map_.offset_of(std::uint32_t(c.pb) << 16 | c.pc);
        if (offset >= 0 && module_) {
            const Key key{std::uint32_t(offset), mode_of(c)};
            auto it = slots_.find(key.packed());
            if (it != slots_.end()) {
                ++stats_.compiled_calls;
                fns_[it->second.unit](&c, it->second.insn, stop_byte);
                record_next_ = true;
                continue;
            }
            // Not compiled. Worth recording where control arrived from elsewhere: after
            // compiled code, an interrupt, or a jump; not every step of a straight run.
            ++stats_.misses;
            if (record_next_ && !map_.contains(key)) recorded_.insert(key);
            record_next_ = transfers(rom_[offset]);
        } else {
            record_next_ = true;
        }
        ++stats_.interpreted_steps;
        c.step();
    }
}

std::string Runtime::entries_text() const {
    CodeMap all = map_;
    for (const Key& k : recorded_) all.add_entry(k);
    return all.save_entries();
}

} // namespace offroad::recomp::w65
