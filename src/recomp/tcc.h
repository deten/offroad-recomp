#pragma once
// The embedded C compiler (TinyCC), loaded from its shared library at run time.
// Recompiled game code is C generated on the player's machine and compiled in memory here;
// if the library is missing or fails, callers fall back to the interpreter.
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace offroad::recomp {

struct TccApi;

// One compiled unit, alive as long as this object.
class CompiledModule {
public:
    ~CompiledModule();
    CompiledModule(const CompiledModule&) = delete;
    CompiledModule& operator=(const CompiledModule&) = delete;
    void* symbol(const char* name) const;

private:
    friend class Compiler;
    CompiledModule(const TccApi* api, void* state) : api_(api), state_(state) {}
    const TccApi* api_;
    void* state_;
};

class Compiler {
public:
    Compiler();
    ~Compiler();
    // Load the library from `dir` (with a trailing separator), or next to the executable
    // when empty. Returns false and sets error() if it cannot be used.
    bool load(const std::string& dir = {});
    bool loaded() const { return api_ != nullptr; }
    const std::string& error() const { return error_; }

    // Compile C source in memory. `symbols` are host objects and functions the code may
    // refer to by name. Returns nullptr and sets error() on failure.
    std::unique_ptr<CompiledModule> compile(const std::string& source,
                                            const std::vector<std::pair<const char*, const void*>>& symbols);

private:
    void* lib_ = nullptr;
    std::unique_ptr<TccApi> api_;
    std::string error_;
};

// The text of z80_sem.h, for generated code to start with.
const char* z80_sem_source();

} // namespace offroad::recomp
