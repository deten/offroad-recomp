#include "recomp/m6502_runtime.h"

#include "recomp/m6502_translate.h"

namespace offroad::recomp::m65 {

static_assert(sizeof(bool) == 1, "the stop flag is read from C as one byte");

bool Runtime::build(Compiler& cc, const std::string& entries, std::string* error) {
    module_.reset();
    fns_.clear();
    slots_.clear();
    map_.add_vectors();
    map_.load_entries(entries);
    map_.discover();

    std::string src = m6502_sem_source();
    const auto& units = map_.units();
    auto unit_name = [](const Unit& u) { return "m65u" + std::to_string(u.base / kBankSize); };
    for (const Unit& u : units) src += translate_unit(u, rom_, unit_name(u));
    source_size_ = src.size();
    auto mod = cc.compile(src, {});
    if (!mod) {
        if (error) *error = cc.error();
        return false;
    }
    std::vector<UnitFn> fns(map_.size() / kBankSize, nullptr);
    std::vector<std::int32_t> slots(map_.size(), -1);
    for (const Unit& u : units) {
        auto fn = reinterpret_cast<UnitFn>(mod->symbol(unit_name(u).c_str()));
        if (!fn) {
            if (error) *error = "missing " + unit_name(u);
            return false;
        }
        fns[u.base / kBankSize] = fn;
        for (std::size_t k = 0; k < u.insns.size(); ++k) slots[u.insns[k].offset] = std::int32_t(k);
    }
    fns_ = std::move(fns);
    slots_ = std::move(slots);
    module_ = std::move(mod);
    return true;
}

void Runtime::run(m6502::Cpu& c, const bool* stop, const std::uint32_t* bank) {
    const auto* stop_byte = reinterpret_cast<const std::uint8_t*>(stop);
    while (!*stop) {
        // Interrupts stay with the interpreter (the handler's first instruction then comes
        // back here), and so does a jammed CPU.
        if (c.poll_before || c.jammed || c.pc < 0x8000 || !module_) {
            record_next_ = true;
            ++stats_.interpreted_steps;
            c.step();
            continue;
        }
        const std::uint32_t was = *bank, offset = was | (c.pc & (kBankSize - 1));
        const std::int32_t slot = slots_[offset];
        if (slot >= 0) {
            ++stats_.compiled_calls;
            fns_[was / kBankSize](&c, std::uint32_t(slot), stop_byte, bank);
            record_next_ = true;
            continue;
        }
        // Not compiled. Worth recording where control arrived from elsewhere: after compiled
        // code, an interrupt, a jump or a change of bank; not every step of a straight run.
        ++stats_.misses;
        if (record_next_ && decode(rom_, map_.size(), offset).len != 0) recorded_.insert(offset);
        ++stats_.interpreted_steps;
        c.step();
        record_next_ = transfers(rom_[offset]) || *bank != was;
    }
}

std::string Runtime::entries_text() const {
    CodeMap all = map_;
    for (const std::uint32_t k : recorded_) all.add_entry(k);
    return all.save_entries();
}

} // namespace offroad::recomp::m65
