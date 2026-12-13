#include "present/presenter.h"

#include <algorithm>
#include <cmath>

#include "present/image_ops.h"

namespace offroad {

namespace {
constexpr int W = FrameBuffer::kWidth;
constexpr int H = FrameBuffer::kHeight;
constexpr float kAspect = 4.0f / 3.0f;  // 320x240 on a 4:3 monitor: square pixels

std::uint64_t settings_key(const PresentSettings& s) {
    return std::uint64_t(s.crt) | std::uint64_t(s.crt ? s.scanlines : 0) << 1 | std::uint64_t(s.brightness + 64) << 8 |
           std::uint64_t(s.contrast) << 16 | std::uint64_t(s.saturation) << 24 | std::uint64_t(s.gamma) << 32 |
           std::uint64_t(s.colour_filter) << 40;
}
} // namespace

Presenter::Presenter(SDL_Renderer* r) : r_(r), pixels_(size_t(W) * H), crt_pixels_(size_t(W) * H * kCrtScale * kCrtScale) {
    for (auto& s : slot_) {
        s.pens.assign(size_t(W) * H, 0);
        s.tex = SDL_CreateTexture(r_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, W, H);
        if (!s.tex) SDL_Log("SDL_CreateTexture failed: %s", SDL_GetError());
    }
    scanline_rects_.resize(H);
}

Presenter::~Presenter() {
    for (auto& s : slot_) {
        if (s.tex) SDL_DestroyTexture(s.tex);
        if (s.crt) SDL_DestroyTexture(s.crt);
    }
    for (auto* t : sharp_)
        if (t) SDL_DestroyTexture(t);
    if (border_) SDL_DestroyTexture(border_);
}

void Presenter::submit(const FrameBuffer& fb) {
    cur_ ^= 1;
    Slot& s = slot_[cur_];
    std::copy(fb.pens.begin(), fb.pens.end(), s.pens.begin());
    s.palette = fb.palette;
    s.serial = ++serial_;
}

void Presenter::build(Slot& slot, const PresentSettings& s) {
    const std::uint64_t key = settings_key(s);
    if (slot.built_serial == slot.serial && slot.built_key == key) return;
    slot.built_serial = slot.serial;
    slot.built_key = key;
    // Colour adjustment works on the palette: 1024 colours, not 76,800 pixels.
    std::array<std::uint32_t, 1024> pal = slot.palette;
    if (!s.neutral_colour())
        for (auto& c : pal) c = adjust_colour(c, s);
    for (size_t i = 0; i < pixels_.size(); ++i) pixels_[i] = pal[slot.pens[i] & 0x3ff];
    SDL_UpdateTexture(slot.tex, nullptr, pixels_.data(), W * int(sizeof(std::uint32_t)));
    if (s.crt) {
        if (!slot.crt)
            slot.crt = SDL_CreateTexture(r_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, W * kCrtScale, H * kCrtScale);
        crt_expand(pixels_.data(), W, H, s.scanlines, crt_pixels_.data());
        if (slot.crt) SDL_UpdateTexture(slot.crt, nullptr, crt_pixels_.data(), W * kCrtScale * int(sizeof(std::uint32_t)));
    }
}

SDL_FRect Presenter::compute_rect(ScaleMode mode, int out_w, int out_h) const {
    SDL_FRect d{0, 0, float(out_w), float(out_h)};
    if (mode == ScaleMode::Stretch) return d;

    if (mode == ScaleMode::Integer) {
        const int k = std::min(out_w / W, out_h / H);
        if (k >= 1) {
            d.w = float(W * k);
            d.h = float(H * k);
            d.x = std::floor((float(out_w) - d.w) / 2);
            d.y = std::floor((float(out_h) - d.h) / 2);
            return d;
        }
        // Window smaller than 320x240: fall through to fit.
    }
    if (float(out_w) / float(out_h) > kAspect) {
        d.h = float(out_h);
        d.w = std::round(d.h * kAspect);
    } else {
        d.w = float(out_w);
        d.h = std::round(d.w / kAspect);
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

void Presenter::draw(const PresentSettings& s, double blend_t) {
    int out_w = 0, out_h = 0;
    SDL_GetCurrentRenderOutputSize(r_, &out_w, &out_h);
    const SDL_FRect dst = compute_rect(s.scale, out_w, out_h);
    last_rect_ = dst;

    Slot& cur = slot_[cur_];
    Slot& prev = slot_[cur_ ^ 1];
    const bool blend = s.frame_blend && prev.serial != 0;
    build(cur, s);
    // Blurred border, behind the picture, when the picture leaves bars at the sides or top.
    if (s.blur_border && (dst.w < float(out_w) || dst.h < float(out_h))) {
        constexpr int kBlock = 16, BW = W / kBlock, BH = H / kBlock;
        if (!border_) {
            border_ = SDL_CreateTexture(r_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, BW, BH);
            if (border_) SDL_SetTextureScaleMode(border_, SDL_SCALEMODE_LINEAR);
            border_pixels_.assign(std::size_t(BW) * BH, 0);
        }
        // pixels_ holds the current frame here: build() just made it, or made it last time.
        if (border_ && (border_serial_ != cur.serial || border_key_ != cur.built_key)) {
            border_serial_ = cur.serial;
            border_key_ = cur.built_key;
            box_average(pixels_.data(), W, H, kBlock, border_pixels_.data());
            SDL_UpdateTexture(border_, nullptr, border_pixels_.data(), BW * int(sizeof(std::uint32_t)));
        }
        if (border_) {
            SDL_SetTextureColorMod(border_, 96, 96, 96);
            const SDL_FRect full{0, 0, float(out_w), float(out_h)};
            SDL_RenderTexture(r_, border_, nullptr, &full);
        }
    }
    if (blend) build(prev, s);
    // The CRT image is already 3x with its own pixel structure: always smooth it the rest of the way.
    auto image = [&](Slot& sl, float alpha) {
        if (s.crt && sl.crt) blit(sl.crt, W * kCrtScale, H * kCrtScale, dst, FilterMode::Smooth, alpha);
        else blit(sl.tex, W, H, dst, s.filter, alpha);
    };
    if (blend) {
        // Show prev -> cur as time advances toward the next emulated frame.
        // Smooths motion on displays that aren't a multiple of 65.956 Hz,
        // at the cost of up to one emulated frame of latency.
        image(prev, 1.0f);
        image(cur, float(std::clamp(blend_t, 0.0, 1.0)));
    } else {
        image(cur, 1.0f);
    }

    if (s.scanlines > 0 && !s.crt) {
        // Plain scanlines: darken the lower part of each source line.
        const float line_h = dst.h / float(H);
        for (int y = 0; y < H; ++y)
            scanline_rects_[size_t(y)] = SDL_FRect{dst.x, dst.y + line_h * (float(y) + 0.55f), dst.w, line_h * 0.45f};
        SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(r_, 0, 0, 0, Uint8(std::clamp(s.scanlines, 0, 100) * 255 / 100));
        SDL_RenderFillRects(r_, scanline_rects_.data(), int(scanline_rects_.size()));
    }
}

} // namespace offroad
