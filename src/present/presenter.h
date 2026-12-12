#pragma once
#include <SDL3/SDL.h>

#include <vector>

#include "core/config.h"
#include "machine/machine.h"

namespace offroad {

// Turns the machine's original frame into what's on screen.
//
// Ground rule (docs §8): the machine always produces the original 320x240 frame;
// everything here is a read-only pass over it. That is why Original View can switch
// instantly: it just draws the same frame with PresentSettings::original().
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
    SDL_FRect compute_rect(ScaleMode mode, int out_w, int out_h) const;

    SDL_Renderer* r_;
    SDL_Texture* tex_[2] = {nullptr, nullptr};  // [cur], [prev]
    int cur_ = 0;
    bool have_prev_ = false;
    std::vector<std::uint32_t> staging_;
    std::vector<SDL_FRect> scanline_rects_;
    SDL_FRect last_rect_{};
};

} // namespace offroad
