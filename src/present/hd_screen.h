#pragma once
#include <SDL3/SDL.h>

#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <vector>

namespace offroad {

// HD screens: the title, the Speed Shop, the winners' stage and the list of scores, drawn from
// pictures of any size in place of the game's own.
//
// The game draws these screens in its front layer, which has 16 colours. A screen is told by
// how much of a colour some places hold, and so is what changes on it: each part is a picture
// shown while its conditions hold. Text stays the game's own, picked out by place and colour.
//
// A screen is a folder under a pack's `scenes` whose scene.txt has at least one `screen` line:
//   view       = which background is behind it: 16 hex digits (view_hash()). More than one
//                line: any of them
//   screen     = x y w h colour count    this is the screen when the rectangle holds at least
//                `count` pixels of the colour, or fewer than that when count is negative.
//                Several lines: all must hold
//   background = background.png          the whole screen, 4:3
//   part       = file.png x y w h [if x y w h colour count ...]   drawn over it, in order,
//                while every condition holds
//   text       = x y w h colours [if ...]   the game's pixels that stay. Colours are 1-15, or
//                with a minus all but those; 0 is nothing
//   light      = palette_light() as the screen normally is: brighter is a camera's flash
class HdScreens {
public:
    HdScreens();
    ~HdScreens();
    HdScreens(const HdScreens&) = delete;
    HdScreens& operator=(const HdScreens&) = delete;

    // A folder of the pack; false: it holds no screen.
    bool add(const std::filesystem::path& pack, const std::filesystem::path& dir);
    void preload();                              // reads every screen's pictures, on a thread each
    void wait();                                 // ...until all are there, for tests
    void clear();
    void release_textures();
    bool empty() const { return screens_.empty(); }
    std::size_t size() const { return screens_.size(); }

    struct Frame {
        const std::uint16_t* pens = nullptr;  // 320x240
        const std::uint32_t* palette = nullptr;
        std::uint64_t view = 0, serial = 0;
        const std::uint32_t* adjust = nullptr;  // as for HdScenes::draw()
        std::uint64_t adjust_key = 0;
    };
    // Draws the frame into dst; false when no screen fits it. The game draws a screen over the
    // last one in steps: until it is known, what was shown stays, or black.
    bool draw(SDL_Renderer* r, const Frame& f, const SDL_FRect& dst);

private:
    struct Screen;
    Screen* find(const Frame& f);

    std::vector<std::unique_ptr<Screen>> screens_;
    Screen* shown_ = nullptr;
    int held_ = 0;  // frames since a screen was last known

    SDL_Renderer* renderer_ = nullptr;
    std::uint64_t key_ = 0;
    SDL_Texture* text_ = nullptr;
    SDL_Rect text_at_{};
    std::vector<std::uint32_t> ink_;
    std::uint64_t drawn_serial_ = 0;
    std::vector<int> parts_;  // the parts shown
    float flash_ = 0;
};

} // namespace offroad
