#pragma once
#include <SDL3/SDL.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace offroad {

// A slang shader preset (.slangp, the format RetroArch's shaders use), drawn with librashader.
//
// librashader is loaded at run time (librashader.dll next to the game or on the system's path
// on Windows, librashader.so on Linux); without it there are no shaders and nothing else
// changes. It draws with the renderer's own device: Direct3D 11 (Windows' default) or OpenGL
// (Linux's). Other renderers have no shaders.
class ShaderChain {
public:
    explicit ShaderChain(SDL_Renderer* r);
    ~ShaderChain();
    ShaderChain(const ShaderChain&) = delete;
    ShaderChain& operator=(const ShaderChain&) = delete;

    // Loads a preset, replacing the one loaded. On failure nothing is loaded and error says why.
    bool load(const std::filesystem::path& preset, std::string& error);
    void unload();
    bool loaded() const;

    // Draws src (src_w x src_h) through the chain at out_w x out_h, `frame` counting up by one
    // for each new picture. Returns the result, a texture of that size, or nullptr.
    SDL_Texture* run(SDL_Texture* src, int src_w, int src_h, int out_w, int out_h, std::uint64_t frame);

    // Whether librashader can be loaded; when not, why says what is missing.
    static bool library_found(std::string& why);

    struct Impl;

private:
    SDL_Renderer* r_;
    std::unique_ptr<Impl> impl_;
    SDL_Texture* out_ = nullptr;
    int out_w_ = 0, out_h_ = 0;
};

} // namespace offroad
