#pragma once
#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <vector>

#include "core/config.h"
#include "machine/machine.h"
#include "present/hd_pack.h"
#include "present/hd_scene.h"
#include "present/shader_chain.h"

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

    // The HD tile pack to draw with when PresentSettings::hd_tiles is on (nullptr: none).
    // The pack must outlive its use here.
    void set_hd_pack(const HdPack* pack);
    // The pack's HD scenes, for the same setting (nullptr: none). Drawn in place of the whole
    // picture on the screens they cover, except under the CRT look or a shader.
    void set_hd_scenes(HdScenes* scenes) { hd_scenes_ = scenes; }
    // The slang shader to draw with when PresentSettings::shader is on (nullptr: none).
    void set_shader(ShaderChain* chain) { shader_ = chain; }

    // Lets go of every texture; they are made again as they are needed, with this renderer. Call
    // it when the graphics device or the contents of its textures are lost; when the renderer
    // itself has to be made again, once with nullptr before it is destroyed (nothing is drawn
    // then) and once with the new one.
    void remake(SDL_Renderer* r);

    // Call after every emulated frame. Keeps the last two frames for blending.
    void submit(const FrameBuffer& fb);

    // blend_t: SimClock::fraction(), progress toward the next emulated frame.
    // into: a box (window pixels) to fit the picture in, as the main menu's TV does; none,
    // the whole window.
    void draw(const PresentSettings& s, double blend_t, const SDL_FRect* into = nullptr);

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
        // The background tile layout, for HD tile packs (when the machine recorded it).
        std::shared_ptr<const TileSet> tiles;
        std::vector<TileSpan> spans;
        std::array<std::uint32_t, FrameBuffer::kHeight + 1> span_line{};
        bool has_spans = false;
        std::shared_ptr<const PixelTiles> pixel_tiles;  // a direct-colour frame's tiles
        // The foreground's sprites, for HD scenes (when the machine recorded them).
        std::vector<FrameSprite> sprites;
        std::vector<std::uint8_t> sprite_at;
        int sprite_age = 0, sprite_period = 1;
        RaceBoard board;
        int board_x = -1, board_y = -1;  // a custom track's
        float light = -1.0f;
        bool has_sprites = false;
        std::uint64_t scene = 0;  // the scene the machine says to show: see FrameBuffer::scene
        std::uint64_t ground = 0;  // view_hash() of the background, 0: not known
        SDL_Texture* hd = nullptr;  // w*N x h*N, made when an HD pack draws this frame
        int hd_w = 0, hd_h = 0;
        bool hd_shown = false;
        std::uint64_t serial = 0;        // which submit() this is
        std::uint64_t built_serial = 0;  // what the textures were made from...
        std::uint64_t built_key = 0;     // ...with which settings
        SDL_Texture* tex = nullptr;      // w x h
        SDL_Texture* crt = nullptr;      // 3w x 3h, made when the CRT look is on
        int tex_w = 0, tex_h = 0, crt_w = 0, crt_h = 0;
    };
    SDL_FRect compute_rect(ScaleMode mode, int out_w, int out_h, const Slot& slot) const;
    void build(Slot& slot, const PresentSettings& s);
    bool draw_scene(const Slot& slot, const PresentSettings& s, const SDL_FRect& dst);
    void hold_scene(const Slot& now, const Slot& before);
    void make_hd_lut(const PresentSettings& s);
    // Draws `src` into dst with the filter: for Sharp, scaled up whole into a target first.
    void blit(SDL_Texture* src, int src_w, int src_h, const SDL_FRect& dst, FilterMode f, float alpha);

    SDL_Renderer* r_;
    const HdPack* hd_pack_ = nullptr;
    HdScenes* hd_scenes_ = nullptr;
    BoardPlace board_at_{};  // a custom track's lap board, for the scene
    ShaderChain* shader_ = nullptr;
    std::vector<std::uint32_t> hd_pixels_;
    // Colour adjustment of HD pictures: a table of 262,144 colours (6 bits a channel).
    std::vector<std::uint32_t> hd_lut_;
    std::uint64_t hd_lut_key_ = ~0ull;
    Slot slot_[2];
    int cur_ = 0;
    // After a state is loaded the machine doesn't know its sprites until the game draws them
    // again, a few frames later. The last frame that had them is kept, for HD scenes to show
    // until then, while the game shows the same place.
    Slot held_;  // its serial is 0 when there is none
    int held_for_ = 0;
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
