#pragma once
// Runs the NES's 6502 on recompiled code where there is some and on the interpreter
// elsewhere: code in RAM, interrupts, and code not compiled yet. Entry points met at run
// time are recorded, so the next build covers them.
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "cpu/m6502/m6502.h"
#include "recomp/m6502_map.h"
#include "recomp/tcc.h"

namespace offroad::recomp::m65 {

// The text of m6502_sem.h, for generated code to start with.
const char* m6502_sem_source();

class Runtime {
public:
    // Keeps a copy of the ROM: build() may run on another thread while the machine changes its
    // own (Time Trial's order of races). `size` is a whole number of 32 KB banks.
    Runtime(const std::uint8_t* rom, std::size_t size) : copy_(rom, rom + size), map_(copy_.data(), size), rom_(copy_.data()) {}
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // Discover code from the vectors and `entries` (text from entries_text() of an earlier
    // run, may be empty), translate and compile it. On failure the runtime stays usable and
    // runs everything on the interpreter.
    bool build(Compiler& cc, const std::string& entries, std::string* error);
    bool built() const { return module_ != nullptr; }
    std::size_t instruction_count() const { return map_.instruction_count(); }
    std::size_t source_size() const { return source_size_; }

    // The interpreter's `while (!*stop) c.step();`, with the same result. `bank` is the ROM
    // offset of the bank now at $8000, which the machine keeps up to date as the code runs.
    void run(m6502::Cpu& c, const bool* stop, const std::uint32_t* bank);

    bool has_new_entries() const { return !recorded_.empty(); }
    std::string entries_text() const;

    struct Stats {
        std::uint64_t compiled_calls = 0, interpreted_steps = 0, misses = 0;
    };
    const Stats& stats() const { return stats_; }

private:
    using UnitFn = int (*)(m6502_regs*, std::uint32_t, const std::uint8_t*, const std::uint32_t*);

    std::vector<std::uint8_t> copy_;  // before map_, which reads it
    CodeMap map_;
    const std::uint8_t* rom_;
    std::unique_ptr<CompiledModule> module_;
    std::vector<UnitFn> fns_;        // by bank
    std::vector<std::int32_t> slots_;  // by ROM offset: the entry in its bank's function, or -1
    std::set<std::uint32_t> recorded_;
    bool record_next_ = true;
    std::size_t source_size_ = 0;
    Stats stats_;
};

} // namespace offroad::recomp::m65
