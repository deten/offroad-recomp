#include "present/presenter.h"

#include <algorithm>
#include <cmath>

#include "present/image_ops.h"

namespace offroad {

namespace {
constexpr int kMaxW = 432;  // the widest picture: a widescreen custom track, 427
constexpr int kMaxH = FrameBuffer::kHeight;
// The longest a scene is held, in frames: the Track-Pak draws a new list of sprites only every
// 81 frames while its trucks wait for the start.
constexpr int kMostHeld = 90;

std::uint64_t settings_key(const PresentSettings& s) {
    return std::uint64_t(s.crt) | std::uint64_t(s.crt ? s.scanlines : 0) << 1 | std::uint64_t(s.brightness + 64) << 8 |
           std::uint64_t(s.contrast) << 16 | std::uint64_t(s.saturation) << 24 | std::uint64_t(s.gamma) << 32 |
           std::uint64_t(s.colour_filter) << 40 | std::uint64_t(s.hd_tiles) << 48;
}

// A texture of the given size in `tex`, made again when the size changes.
void ensure_texture(SDL_Renderer* r, SDL_Texture*& tex, int& tw, int& th, int w, int h) {
    if (tex && tw == w && th == h) return;
    if (tex) SDL_DestroyTexture(tex);
    tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
    if (!tex) SDL_Log("SDL_CreateTexture failed: %s", SDL_GetError());
    tw = w;
    th = h;
}
} // namespace

Presenter::Presenter(SDL_Renderer* r)
    : r_(r), pixels_(size_t(kMaxW) * kMaxH), crt_pixels_(size_t(kMaxW) * kMaxH * kCrtScale * kCrtScale) {
    for (auto& s : slot_) {
        s.pens.assign(size_t(kMaxW) * kMaxH, 0);
        ensure_texture(r_, s.tex, s.tex_w, s.tex_h, s.w, s.h);
    }
    scanline_rects_.resize(kMaxH);
}

Presenter::~Presenter() { remake(nullptr); }

void Presenter::remake(SDL_Renderer* r) {
    auto release = [](SDL_Texture*& t, int& w, int& h) {
        if (t) SDL_DestroyTexture(t);
        t = nullptr;
        w = h = 0;
    };
    for (auto& s : slot_) {
        release(s.tex, s.tex_w, s.tex_h);
        release(s.crt, s.crt_w, s.crt_h);
        release(s.hd, s.hd_w, s.hd_h);
        s.hd_shown = false;
        s.built_serial = 0;
    }
    for (int i = 0; i < 2; ++i) release(sharp_[i], sharp_w_[i], sharp_h_[i]);
    release(border_, border_w_, border_h_);
    r_ = r;
}

void Presenter::set_hd_pack(const HdPack* pack) {
    hd_pack_ = pack;
    for (auto& s : slot_) s.built_serial = 0;  // make them again
}

void Presenter::submit(const FrameBuffer& fb) {
    cur_ ^= 1;
    Slot& s = slot_[cur_];
    s.w = std::clamp(fb.width, 1, kMaxW);
    s.h = std::clamp(fb.height, 1, kMaxH);
    s.pixel_aspect = fb.pixel_aspect > 0.0f ? fb.pixel_aspect : 1.0f;
    s.direct = fb.direct && fb.xrgb.size() >= std::size_t(s.w) * std::size_t(s.h);
    if (s.direct) {
        s.xrgb.assign(fb.xrgb.begin(), fb.xrgb.begin() + std::ptrdiff_t(s.w) * s.h);
    } else {
        s.w = FrameBuffer::kWidth;
        s.h = FrameBuffer::kHeight;
        std::copy(fb.pens.begin(), fb.pens.end(), s.pens.begin());
        s.palette = fb.palette;
    }
    s.pixel_tiles = s.direct ? fb.pixel_tiles : nullptr;
    s.has_spans = !s.direct && fb.has_spans && fb.tiles;
    if (s.has_spans) {
        s.tiles = fb.tiles;
        s.spans = fb.spans;
        s.span_line = fb.span_line;
    }
    // A machine that names the scene gives its pens for the whole picture along with it.
    s.scene = s.direct && fb.has_sprites ? fb.scene : 0;
    if (s.scene) {
        const std::size_t n = std::size_t(s.w) * std::size_t(s.h);
        if (fb.scene_pens.size() >= n) std::copy(fb.scene_pens.begin(), fb.scene_pens.begin() + std::ptrdiff_t(n), s.pens.begin());
        else std::copy(fb.pens.begin(), fb.pens.begin() + std::ptrdiff_t(n), s.pens.begin());
        s.palette = fb.palette;
    }
    s.has_sprites = (s.has_spans || s.scene) && fb.has_sprites;
    if (s.has_sprites) {
        s.sprites = fb.sprites;
        s.sprite_at = fb.sprite_at;
        s.sprite_age = fb.sprite_age;
        s.sprite_period = fb.sprite_period;
        s.board = fb.board;
        s.board_x = fb.board_x;
        s.board_y = fb.board_y;
        s.light = fb.light;
    }
    // Scenes go by the background; so does knowing whether it is still the same place.
    s.ground = hd_scenes_ && !hd_scenes_->empty() && fb.has_spans && fb.tiles ? view_hash(*fb.tiles, fb.spans) : 0;
    s.serial = ++serial_;
    hold_scene(s, slot_[cur_ ^ 1]);
}

void Presenter::hold_scene(const Slot& now, const Slot& before) {
    if (now.has_sprites || !now.ground) {
        held_.serial = 0;
        return;
    }
    if (!held_.serial && before.has_sprites && before.serial) {
        held_ = before;
        held_.tex = held_.crt = held_.hd = nullptr;  // those stay the slot's
        held_for_ = 0;
    }
    if (!held_.serial) return;
    bool same = held_.ground == now.ground && held_.direct == now.direct && held_.w == now.w && held_.h == now.h;
    if (same && now.direct) {  // a custom track, on the ground of the one it stands in for: by its picture
        const std::size_t n = std::size_t(now.w) * std::size_t(now.h);
        std::size_t equal = 0;
        for (std::size_t i = 0; i < n; ++i) equal += held_.xrgb[i] == now.xrgb[i];
        same = equal * 10 > n * 7;
    }
    if (!same || ++held_for_ > kMostHeld) held_.serial = 0;
}

void Presenter::build(Slot& slot, const PresentSettings& s) {
    const std::uint64_t key = settings_key(s);
    if (slot.built_serial == slot.serial && slot.built_key == key) return;
    slot.built_serial = slot.serial;
    slot.built_key = key;
    const int w = slot.w, h = slot.h;
    const std::size_t n = std::size_t(w) * std::size_t(h);
    if (slot.direct) {
        if (s.neutral_colour()) {
            std::copy(slot.xrgb.begin(), slot.xrgb.end(), pixels_.begin());
        } else {
            if (colour_lut_key_ != key) {
                colour_lut_.resize(32768);
                for (std::uint32_t q = 0; q < 32768; ++q) {
                    auto expand = [](std::uint32_t v) { return (v << 3) | (v >> 2); };
                    const std::uint32_t c = expand(q >> 10) << 16 | expand((q >> 5) & 31) << 8 | expand(q & 31);
                    colour_lut_[q] = adjust_colour(c, s);
                }
                colour_lut_key_ = key;
            }
            for (std::size_t i = 0; i < n; ++i) {
                const std::uint32_t c = slot.xrgb[i];
                pixels_[i] = colour_lut_[(c >> 9 & 0x7c00) | (c >> 6 & 0x3e0) | (c >> 3 & 0x1f)];
            }
        }
    } else {
        // Colour adjustment works on the palette: 1024 colours, not 76,800 pixels.
        std::array<std::uint32_t, 1024> pal = slot.palette;
        if (!s.neutral_colour())
            for (auto& c : pal) c = adjust_colour(c, s);
        for (std::size_t i = 0; i < n; ++i) pixels_[i] = pal[slot.pens[i] & 0x3ff];
    }
    ensure_texture(r_, slot.tex, slot.tex_w, slot.tex_h, w, h);
    if (slot.tex) SDL_UpdateTexture(slot.tex, nullptr, pixels_.data(), w * int(sizeof(std::uint32_t)));
    // HD tile pack: the same picture, N times the size, with the pack's tiles in the background.
    slot.hd_shown = false;
    if (s.hd_tiles && !s.crt && hd_pack_ && !hd_pack_->empty() && (slot.has_spans || slot.pixel_tiles)) {
        const int k = hd_pack_->scale();
        if (slot.pixel_tiles) hd_pack_->compose_pixels(slot.xrgb.data(), w, h, *slot.pixel_tiles, hd_pixels_);
        else
            hd_pack_->compose(slot.pens.data(), w, h, slot.palette.data(), *slot.tiles, slot.spans,
                              slot.span_line.data(), hd_pixels_);
        if (!s.neutral_colour()) {
            make_hd_lut(s);
            for (auto& c : hd_pixels_) c = hd_lut_[(c >> 6 & 0x3f000) | (c >> 4 & 0xfc0) | (c >> 2 & 0x3f)];
        }
        ensure_texture(r_, slot.hd, slot.hd_w, slot.hd_h, w * k, h * k);
        if (slot.hd) {
            SDL_UpdateTexture(slot.hd, nullptr, hd_pixels_.data(), w * k * int(sizeof(std::uint32_t)));
            slot.hd_shown = true;
        }
    }
    if (s.crt) {
        ensure_texture(r_, slot.crt, slot.crt_w, slot.crt_h, w * kCrtScale, h * kCrtScale);
        crt_expand(pixels_.data(), w, h, s.scanlines, crt_pixels_.data());
        if (slot.crt) SDL_UpdateTexture(slot.crt, nullptr, crt_pixels_.data(), w * kCrtScale * int(sizeof(std::uint32_t)));
    }
}

// The colour settings as a table, for pictures with more colours than a palette.
void Presenter::make_hd_lut(const PresentSettings& s) {
    const std::uint64_t key = settings_key(s);
    if (hd_lut_key_ == key) return;
    hd_lut_.resize(std::size_t(1) << 18);
    for (std::uint32_t q = 0; q < (1u << 18); ++q) {
        auto expand = [](std::uint32_t v) { return (v << 2) | (v >> 4); };
        const std::uint32_t c = expand(q >> 12) << 16 | expand((q >> 6) & 63) << 8 | expand(q & 63);
        hd_lut_[q] = adjust_colour(c, s);
    }
    hd_lut_key_ = key;
}

// The frame as an HD scene, when the pack has one for it.
bool Presenter::draw_scene(const Slot& slot, const PresentSettings& s, const SDL_FRect& dst) {
    // A shader draws the picture itself; one that isn't there (it failed) is in no one's way.
    const bool shader = s.shader && shader_ && shader_->loaded();
    if (!s.hd_tiles || s.crt || shader || !hd_scenes_ || hd_scenes_->empty()) return false;
    if (!slot.has_sprites) return held_.serial && draw_scene(held_, s, dst);
    const bool neutral = s.neutral_colour();
    if (!neutral) make_hd_lut(s);
    HdScenes::Frame f;
    f.pens = slot.pens.data();
    f.palette = slot.palette.data();
    f.sprites = &slot.sprites;
    f.sprite_at = slot.sprite_at.data();
    f.age = slot.sprite_age;
    f.period = slot.sprite_period;
    f.board = slot.scene && slot.board_x < 0 ? nullptr : &slot.board;  // the arcade's lap board only
    board_at_ = BoardPlace{slot.board_x, slot.board_y, 0, 0, 0, 0, 0};
    f.board_at = slot.board_x >= 0 ? &board_at_ : nullptr;
    f.light = slot.light;
    f.view = slot.scene ? slot.scene : slot.ground ? slot.ground : view_hash(*slot.tiles, slot.spans);
    f.width = slot.w;
    f.height = slot.h;
    f.serial = slot.serial;
    return hd_scenes_->draw(r_, f, dst, neutral ? nullptr : hd_lut_.data(), settings_key(s) | 1);
}

SDL_FRect Presenter::compute_rect(ScaleMode mode, int out_w, int out_h, const Slot& slot) const {
    SDL_FRect d{0, 0, float(out_w), float(out_h)};
    if (mode == ScaleMode::Stretch) return d;
    // The picture's shape on the original screen: 4:3 for 320x240 square pixels, and for
    // the SNES's 256x224 with pixels 8/7 wide.
    const float shown_w = float(slot.w) * slot.pixel_aspect;
    const float aspect = shown_w / float(slot.h);

    if (mode == ScaleMode::Integer) {
        const int k = std::min(int(float(out_w) / shown_w), out_h / slot.h);
        if (k >= 1) {
            d.w = std::round(shown_w * float(k));
            d.h = float(slot.h * k);
            d.x = std::floor((float(out_w) - d.w) / 2);
            d.y = std::floor((float(out_h) - d.h) / 2);
            return d;
        }
        // Window smaller than the picture: fall through to fit.
    }
    if (float(out_w) / float(out_h) > aspect) {
        d.h = float(out_h);
        d.w = std::round(d.h * aspect);
    } else {
        d.w = float(out_w);
        d.h = std::round(d.w / aspect);
    }
    d.x = std::floor((float(out_w) - d.w) / 2);
    d.y = std::floor((float(out_h) - d.h) / 2);
    return d;
}

void Presenter::blit(SDL_Texture* src, int src_w, int src_h, const SDL_FRect& dst, FilterMode f, float alpha) {
    SDL_Texture* from = src;
    if (f == FilterMode::Sharp) {
        // Scale up by whole pixels to at least the shown size with nearest, then smooth the rest.
        const int k = std::max(1, int(std::ceil(std::max(dst.w / float(src_w), dst.h / float(src_h)))));
        const int i = sharp_next_;
        sharp_next_ ^= 1;
        if (!sharp_[i] || sharp_w_[i] != src_w * k || sharp_h_[i] != src_h * k) {
            if (sharp_[i]) SDL_DestroyTexture(sharp_[i]);
            sharp_[i] = SDL_CreateTexture(r_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_TARGET, src_w * k, src_h * k);
            sharp_w_[i] = src_w * k;
            sharp_h_[i] = src_h * k;
        }
        if (sharp_[i]) {
            SDL_Texture* old = SDL_GetRenderTarget(r_);
            SDL_SetRenderTarget(r_, sharp_[i]);
            SDL_SetTextureScaleMode(src, SDL_SCALEMODE_NEAREST);
            SDL_SetTextureBlendMode(src, SDL_BLENDMODE_NONE);
            SDL_SetTextureAlphaModFloat(src, 1.0f);
            SDL_RenderTexture(r_, src, nullptr, nullptr);
            SDL_SetRenderTarget(r_, old);
            from = sharp_[i];
        }
    }
    SDL_SetTextureScaleMode(from, f == FilterMode::Nearest ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR);
    SDL_SetTextureBlendMode(from, alpha < 1.0f ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
    SDL_SetTextureAlphaModFloat(from, alpha);
    SDL_RenderTexture(r_, from, nullptr, &dst);
    SDL_SetTextureAlphaModFloat(from, 1.0f);
}

void Presenter::draw(const PresentSettings& s, double blend_t, const SDL_FRect* into) {
    if (!r_) return;
    int out_w = 0, out_h = 0;
    SDL_GetCurrentRenderOutputSize(r_, &out_w, &out_h);
    Slot& cur = slot_[cur_];
    Slot& prev = slot_[cur_ ^ 1];
    const int w = cur.w, h = cur.h;
    SDL_FRect dst;
    if (into) {
        dst = compute_rect(ScaleMode::Fit, int(into->w), int(into->h), cur);
        dst.x += into->x;
        dst.y += into->y;
    } else {
        dst = compute_rect(s.scale, out_w, out_h, cur);
    }
    last_rect_ = dst;

    // No blending across a change of picture size (a switch between versions).
    const bool blend = s.frame_blend && prev.serial != 0 && prev.w == w && prev.h == h;
    build(cur, s);
    // Blurred border, behind the picture, when the picture leaves bars at the sides or top.
    if (s.blur_border && !into && (dst.w < float(out_w) || dst.h < float(out_h))) {
        constexpr int kBlock = 16;
        const int bw = w / kBlock, bh = h / kBlock;
        if (!border_ || border_w_ != bw || border_h_ != bh) {
            if (border_) SDL_DestroyTexture(border_);
            border_ = SDL_CreateTexture(r_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, bw, bh);
            if (border_) SDL_SetTextureScaleMode(border_, SDL_SCALEMODE_LINEAR);
            border_pixels_.assign(std::size_t(bw) * std::size_t(bh), 0);
            border_w_ = bw;
            border_h_ = bh;
            border_serial_ = 0;
        }
        // pixels_ holds the current frame here: build() just made it, or made it last time.
        if (border_ && (border_serial_ != cur.serial || border_key_ != cur.built_key)) {
            border_serial_ = cur.serial;
            border_key_ = cur.built_key;
            box_average(pixels_.data(), w, h, kBlock, border_pixels_.data());
            SDL_UpdateTexture(border_, nullptr, border_pixels_.data(), bw * int(sizeof(std::uint32_t)));
        }
        if (border_) {
            SDL_SetTextureColorMod(border_, 96, 96, 96);
            const SDL_FRect full{0, 0, float(out_w), float(out_h)};
            SDL_RenderTexture(r_, border_, nullptr, &full);
        }
    }
    // A slang shader draws the picture itself, at the size it is shown: the CRT look,
    // scanlines and frame blending are its to do or not.
    if (s.shader && shader_ && shader_->loaded()) {
        SDL_Texture* in = cur.hd_shown ? cur.hd : cur.tex;
        const int in_w = cur.hd_shown ? cur.hd_w : w, in_h = cur.hd_shown ? cur.hd_h : h;
        if (SDL_Texture* out = shader_->run(in, in_w, in_h, int(dst.w), int(dst.h), cur.serial)) {
            SDL_SetTextureBlendMode(out, SDL_BLENDMODE_NONE);
            SDL_SetTextureScaleMode(out, SDL_SCALEMODE_NEAREST);
            SDL_RenderTexture(r_, out, nullptr, &dst);
            return;
        }
    }
    const bool scene = draw_scene(cur, s, dst);
    if (blend && !scene) build(prev, s);
    // The CRT image is already 3x with its own pixel structure: always smooth it the rest of the way.
    auto image = [&](Slot& sl, float alpha) {
        if (s.crt && sl.crt) blit(sl.crt, sl.w * kCrtScale, sl.h * kCrtScale, dst, FilterMode::Smooth, alpha);
        else if (sl.hd_shown) blit(sl.hd, sl.hd_w, sl.hd_h, dst, s.filter, alpha);
        else if (sl.tex) blit(sl.tex, sl.w, sl.h, dst, s.filter, alpha);
    };
    if (scene) {
        // Already there.
    } else if (blend) {
        // Show prev -> cur as time advances toward the next emulated frame.
        // Smooths motion on displays that aren't a multiple of the game's frame rate,
        // at the cost of up to one emulated frame of latency.
        image(prev, 1.0f);
        image(cur, float(std::clamp(blend_t, 0.0, 1.0)));
    } else {
        image(cur, 1.0f);
    }

    if (s.scanlines > 0 && !s.crt && !scene) {  // an HD scene has no lines to darken
        // Plain scanlines: darken the lower part of each source line.
        const float line_h = dst.h / float(h);
        for (int y = 0; y < h; ++y)
            scanline_rects_[size_t(y)] = SDL_FRect{dst.x, dst.y + line_h * (float(y) + 0.55f), dst.w, line_h * 0.45f};
        SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(r_, 0, 0, 0, Uint8(std::clamp(s.scanlines, 0, 100) * 255 / 100));
        SDL_RenderFillRects(r_, scanline_rects_.data(), h);
    }
}

} // namespace offroad
