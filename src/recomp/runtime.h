#pragma once
// Runs one Z80 on recompiled code where there is some and on the interpreter elsewhere.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "cpu/z80/z80.h"
#include "recomp/codemap.h"
#include "recomp/tcc.h"

namespace offroad::recomp {

class Runtime {
public:
    explicit Runtime(CpuLayout layout) : map_(std::move(layout)) {}

    // Discover code from the vectors and `entries` (text from entries_text() of an earlier
    // run, may be empty), translate it and compile it. On failure the runtime stays
    // usable and runs everything on the interpreter.
    bool build(Compiler& cc, const std::string& entries, std::string* error);
    bool built() const { return module_ != nullptr; }
    std::size_t instruction_count() const { return map_.instruction_count(); }
    std::size_t source_size() const { return source_size_; }

    // The interpreter's `while (cycles < target && !next_is_io()) step();`, with the
    // same result, running recompiled code where it can.
    void run(z80::Cpu& c, std::uint64_t target) { run(c, target, false); }
    // The scheduler's `step()` of the I/O instruction it stopped at, followed by run().
    void run_after_io(z80::Cpu& c, std::uint64_t target) { run(c, target, true); }

    // The bytes of region 0 that differ from what the code is compiled from (a custom track's
    // patches): code that has an instruction on one of them runs on the interpreter, which
    // reads the ROM as it is, until they are set again. Empty: everything compiled runs.
    void set_changed_bytes(const std::vector<std::uint32_t>& offsets);

    // Entry points met at run time that discovery had not found.
    bool has_new_entries() const { return !recorded_.empty(); }
    std::string entries_text() const;

    struct Stats {
        std::uint64_t compiled_calls = 0, interpreted_steps = 0, idle_steps = 0, misses = 0;
    };
    const Stats& stats() const { return stats_; }

private:
    using UnitFn = int (*)(z80_regs*, std::uint32_t, std::uint64_t, int);
    void run(z80::Cpu& c, std::uint64_t target, bool io);
    UnitFn lookup(const z80::Cpu& c, CodeKey* key, std::uint32_t* entry) const;

    CodeMap map_;
    std::unique_ptr<CompiledModule> module_;
    std::vector<UnitFn> fns_;
    struct Slot {
        std::uint32_t unit = 0;  // index + 1; 0: no compiled code here
        std::uint32_t insn = 0;  // entry index within the unit
    };
    std::vector<std::vector<Slot>> unit_at_;  // per region, per offset
    std::vector<std::uint8_t> unit_off_;      // per unit: left to the interpreter
    std::vector<std::uint32_t> changed_;      // set_changed_bytes(), applied after a build too
    void apply_changed();
    std::set<CodeKey> recorded_;
    bool last_hit_ = true;
    std::size_t source_size_ = 0;
    Stats stats_;
};

} // namespace offroad::recomp
