#pragma once
// Runs the SNES's 65816 on recompiled code where there is some and on the interpreter
// elsewhere: code in RAM, interrupts, WAI and STP, and code not compiled yet. Entry points
// met at run time are recorded, so the next build covers them.
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "cpu/w65816/w65816.h"
#include "recomp/tcc.h"
#include "recomp/w65816_map.h"

namespace offroad::recomp::w65 {

// The text of w65816_sem.h, for generated code to start with.
const char* w65816_sem_source();

class Runtime {
public:
    // Keeps a copy of the ROM: build() may run on another thread while the machine changes its
    // own (Time Trial's order of races). Its code never changes.
    Runtime(const std::uint8_t* rom, std::size_t size) : copy_(rom, rom + size), map_(copy_.data(), size), rom_(copy_.data()) {}
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // Discover code from the reset vector and `entries` (text from entries_text() of an
    // earlier run, may be empty), translate and compile it. On failure the runtime stays
    // usable and runs everything on the interpreter.
    bool build(Compiler& cc, const std::string& entries, std::string* error);
    bool built() const { return module_ != nullptr; }
    std::size_t instruction_count() const { return map_.instruction_count(); }
    std::size_t source_size() const { return source_size_; }

    // The interpreter's `while (!*stop) c.step();`, with the same result.
    void run(w65816::Cpu& c, const bool* stop);

    bool has_new_entries() const { return !recorded_.empty(); }
    std::string entries_text() const;

    struct Stats {
        std::uint64_t compiled_calls = 0, interpreted_steps = 0, misses = 0;
    };
    const Stats& stats() const { return stats_; }

private:
    using UnitFn = int (*)(w65816_regs*, std::uint32_t, const std::uint8_t*);
    struct Slot {
        std::uint32_t unit = 0;  // index into fns_
        std::uint32_t insn = 0;  // entry index within the unit
    };

    std::vector<std::uint8_t> copy_;  // before map_, which reads it
    CodeMap map_;
    const std::uint8_t* rom_;
    std::unique_ptr<CompiledModule> module_;
    std::vector<UnitFn> fns_;
    std::unordered_map<std::uint32_t, Slot> slots_;  // Key::packed()
    std::set<Key> recorded_;
    bool record_next_ = true;
    std::size_t source_size_ = 0;
    Stats stats_;
};

} // namespace offroad::recomp::w65
