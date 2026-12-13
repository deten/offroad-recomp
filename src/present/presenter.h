#pragma once
#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <vector>

#include "core/config.h"
#include "machine/machine.h"

namespace offroad {

// Turns the machine's original frame into what's on screen.
//
// Ground rule (docs §8): the machine always produces its original frame (320x240 for the
// arcade, 256x224 for the SNES); everything here is a read-only pass over it. That is why
// Original View can switch instantly: it just draws the same frame with
// PresentSettings::original().
class Presenter {
public:
    explicit Presenter(SDL_Renderer* r);
    ~Presenter();
    Presenter(const Presenter&) = delete;
    Presenter& operator=(const Presenter&) = delete;

    // Call after every emulated frame. Keeps the last two frames for blending.
    void submit(const FrameBuffer& fb);

    // blend_t: SimClock::fraction(), progress toward the next emulated frame.
    void draw(const PresentSettings& s, double blend_t);

    // Where the game image landed last draw (window pixels), for overlays.
    SDL_FRect game_rect() const { return last_rect_; }

private:
    // One kept frame: its pens and palette (or its colours), and the textures made from it so far.
    struct Slot {
        int w = FrameBuffer::kWidth, h = FrameBuffer::kHeight;
        float pixel_aspect = 1.0f;
        bool direct = false;
        std::vector<std::uint16_t> pens;
        std::array<std::uint32_t, 1024> palette{};
        std::vector<std::uint32_t> xrgb;
        std::uint64_t serial = 0;        // which submit() this is
        std::uint64_t built_serial = 0;  // what the textures were made from...
        std::uint64_t built_key = 0;     // ...with which settings
        SDL_Texture* tex = nullptr;      // w x h
        SDL_Texture* crt = nullptr;      // 3w x 3h, made when the CRT look is on
        int tex_w = 0, tex_h = 0, crt_w = 0, crt_h = 0;
    };
    SDL_FRect compute_rect(ScaleMode mode, int out_w, int out_h, const Slot& slot) const;
    void build(Slot& slot, const PresentSettings& s);
    // Draws `src` into dst with the filter: for Sharp, scaled up whole into a target first.
    void blit(SDL_Texture* src, int src_w, int src_h, const SDL_FRect& dst, FilterMode f, float alpha);

    SDL_Renderer* r_;
    Slot slot_[2];
    int cur_ = 0;
    std::uint64_t serial_ = 0;
    std::vector<std::uint32_t> pixels_, crt_pixels_;
    // Colour adjustment of direct-colour frames goes through a table of 32,768 colours
    // (5 bits a channel), made again when the settings change.
    std::vector<std::uint32_t> colour_lut_;
    std::uint64_t colour_lut_key_ = ~0ull;
    SDL_Texture* sharp_[2] = {nullptr, nullptr};  // whole-number upscales for Sharp, per slot
    int sharp_w_[2] = {0, 0}, sharp_h_[2] = {0, 0};
    int sharp_next_ = 0;
    std::vector<SDL_FRect> scanline_rects_;
    // Blurred border: the picture averaged down to 20x15, drawn stretched and dimmed.
    SDL_Texture* border_ = nullptr;
    int border_w_ = 0, border_h_ = 0;
    std::vector<std::uint32_t> border_pixels_;
    std::uint64_t border_serial_ = 0, border_key_ = 0;
    SDL_FRect last_rect_{};
};

} // namespace offroad
