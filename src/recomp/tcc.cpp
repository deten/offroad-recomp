#include "recomp/tcc.h"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_loadso.h>

namespace offroad::recomp {

// The handful of libtcc entry points used, resolved by name so the game does not link
// against the library and still runs without it.
struct TccApi {
    void* (*tcc_new)();
    void (*tcc_delete)(void*);
    void (*tcc_set_error_func)(void*, void*, void (*)(void*, const char*));
    int (*tcc_set_options)(void*, const char*);
    int (*tcc_set_output_type)(void*, int);
    int (*tcc_compile_string)(void*, const char*);
    int (*tcc_add_symbol)(void*, const char*, const void*);
    int (*tcc_relocate)(void*);
    void* (*tcc_get_symbol)(void*, const char*);
};

namespace {
constexpr int kOutputMemory = 1;

#if defined(_WIN32)
constexpr const char* kLibraryName = "libtcc.dll";
#elif defined(__APPLE__)
constexpr const char* kLibraryName = "libtcc.dylib";
#else
constexpr const char* kLibraryName = "libtcc.so";
#endif

void collect_error(void* opaque, const char* msg) {
    auto* out = static_cast<std::string*>(opaque);
    if (!out->empty()) *out += '\n';
    *out += msg;
}
} // namespace

CompiledModule::~CompiledModule() {
    if (state_) api_->tcc_delete(state_);
}

void* CompiledModule::symbol(const char* name) const { return api_->tcc_get_symbol(state_, name); }

Compiler::Compiler() = default;

Compiler::~Compiler() {
    if (lib_) SDL_UnloadObject(static_cast<SDL_SharedObject*>(lib_));
}

bool Compiler::load(const std::string& dir) {
    std::string path = dir;
#ifndef __ANDROID__  // there libraries are found by name, often still inside the APK
    if (path.empty()) {
        const char* base = SDL_GetBasePath();
        if (base) path = base;
    }
#endif
    path += kLibraryName;
    SDL_SharedObject* lib = SDL_LoadObject(path.c_str());
    if (!lib) {
        error_ = std::string("cannot load ") + path + ": " + SDL_GetError();
        return false;
    }
    auto api = std::make_unique<TccApi>();
    bool ok = true;
    auto get = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(SDL_LoadFunction(lib, name));
        if (!fn) { ok = false; error_ = std::string(path) + " has no " + name; }
    };
    get(api->tcc_new, "tcc_new");
    get(api->tcc_delete, "tcc_delete");
    get(api->tcc_set_error_func, "tcc_set_error_func");
    get(api->tcc_set_options, "tcc_set_options");
    get(api->tcc_set_output_type, "tcc_set_output_type");
    get(api->tcc_compile_string, "tcc_compile_string");
    get(api->tcc_add_symbol, "tcc_add_symbol");
    get(api->tcc_relocate, "tcc_relocate");
    get(api->tcc_get_symbol, "tcc_get_symbol");
    if (!ok) {
        SDL_UnloadObject(lib);
        return false;
    }
    lib_ = lib;
    api_ = std::move(api);
    return true;
}

std::unique_ptr<CompiledModule> Compiler::compile(
    const std::string& source, const std::vector<std::pair<const char*, const void*>>& symbols) {
    error_.clear();
    if (!api_) { error_ = "compiler not loaded"; return nullptr; }
    void* s = api_->tcc_new();
    if (!s) { error_ = "out of memory"; return nullptr; }
    std::unique_ptr<CompiledModule> mod(new CompiledModule(api_.get(), s));
    api_->tcc_set_error_func(s, &error_, collect_error);
    // No system headers or libraries: the code only uses what it is handed here.
    api_->tcc_set_options(s, "-nostdinc -nostdlib -Werror -DOFFROAD_SEM_NO_STDINT");
    api_->tcc_set_output_type(s, kOutputMemory);
    if (api_->tcc_compile_string(s, source.c_str()) != 0) return nullptr;
    for (const auto& [name, addr] : symbols) api_->tcc_add_symbol(s, name, addr);
    if (api_->tcc_relocate(s) < 0) {
        if (error_.empty()) error_ = "relocation failed";
        return nullptr;
    }
    error_.clear();
    return mod;
}

} // namespace offroad::recomp
