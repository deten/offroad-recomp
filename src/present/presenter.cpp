#include "present/presenter.h"

#include <algorithm>
#include <cmath>

namespace offroad {

namespace {
constexpr int W = FrameBuffer::kWidth;
constexpr int H = FrameBuffer::kHeight;
constexpr float kAspect = 4.0f / 3.0f;  // 320x240 on a 4:3 monitor: square pixels
} // namespace

Presenter::Presenter(SDL_Renderer* r) : r_(r), staging_(size_t(W) * H) {
    for (auto& t : tex_) {
        t = SDL_CreateTexture(r_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, W, H);
        if (!t) SDL_Log("SDL_CreateTexture failed: %s", SDL_GetError());
    }
    scanline_rects_.resize(H);
}

Presenter::~Presenter() {
    for (auto* t : tex_)
        if (t) SDL_DestroyTexture(t);
}

void Presenter::submit(const FrameBuffer& fb) {
    for (size_t i = 0; i < staging_.size(); ++i) staging_[i] = fb.palette[fb.pens[i] & 0x3ff];
    cur_ ^= 1;
    have_prev_ = true;
    SDL_UpdateTexture(tex_[cur_], nullptr, staging_.data(), W * int(sizeof(std::uint32_t)));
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

void Presenter::draw(const PresentSettings& s, double blend_t) {
    int out_w = 0, out_h = 0;
    SDL_GetCurrentRenderOutputSize(r_, &out_w, &out_h);
    const SDL_FRect dst = compute_rect(s.scale, out_w, out_h);
    last_rect_ = dst;

    const SDL_ScaleMode sm = s.linear_filter ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST;
    SDL_Texture* cur = tex_[cur_];
    SDL_Texture* prev = tex_[cur_ ^ 1];
    SDL_SetTextureScaleMode(cur, sm);
    SDL_SetTextureScaleMode(prev, sm);

    if (s.frame_blend && have_prev_) {
        // Show prev -> cur as time advances toward the next emulated frame.
        // Smooths motion on displays that aren't a multiple of 65.956 Hz,
        // at the cost of up to one emulated frame of latency.
        const float t = float(std::clamp(blend_t, 0.0, 1.0));
        SDL_SetTextureBlendMode(prev, SDL_BLENDMODE_NONE);
        SDL_RenderTexture(r_, prev, nullptr, &dst);
        SDL_SetTextureBlendMode(cur, SDL_BLENDMODE_BLEND);
        SDL_SetTextureAlphaModFloat(cur, t);
        SDL_RenderTexture(r_, cur, nullptr, &dst);
        SDL_SetTextureAlphaModFloat(cur, 1.0f);
    } else {
        SDL_SetTextureBlendMode(cur, SDL_BLENDMODE_NONE);
        SDL_RenderTexture(r_, cur, nullptr, &dst);
    }

    if (s.scanlines > 0) {
        // Darken the lower part of each source line. A placeholder until the GPU
        // shader pipeline (CRT masks, curvature, bloom) lands in phase 5.
        const float line_h = dst.h / float(H);
        for (int y = 0; y < H; ++y)
            scanline_rects_[size_t(y)] = SDL_FRect{dst.x, dst.y + line_h * (float(y) + 0.55f), dst.w, line_h * 0.45f};
        SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(r_, 0, 0, 0, Uint8(std::clamp(s.scanlines, 0, 100) * 255 / 100));
        SDL_RenderFillRects(r_, scanline_rects_.data(), int(scanline_rects_.size()));
    }
}

} // namespace offroad
