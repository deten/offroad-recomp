#include "present/image_ops.h"

#include <algorithm>
#include <cmath>

namespace offroad {

std::uint32_t adjust_colour(std::uint32_t xrgb, const PresentSettings& s) {
    float c[3] = {float((xrgb >> 16) & 0xff), float((xrgb >> 8) & 0xff), float(xrgb & 0xff)};
    const float luma = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
    const float sat = float(s.saturation) / 100.0f, con = float(s.contrast) / 100.0f;
    const float bri = float(s.brightness) * 2.55f;
    std::uint32_t out = 0;
    for (int i = 0; i < 3; ++i) {
        float v = luma + (c[i] - luma) * sat;
        v = (v - 128.0f) * con + 128.0f + bri;
        out = (out << 8) | std::uint32_t(std::clamp(std::lround(v), 0L, 255L));
    }
    return out;
}

namespace {
inline int ch(std::uint32_t p, int i) { return int((p >> (16 - 8 * i)) & 0xff); }
inline std::uint32_t pack(int r, int g, int b) {
    return (std::uint32_t(std::clamp(r, 0, 255)) << 16) | (std::uint32_t(std::clamp(g, 0, 255)) << 8) |
           std::uint32_t(std::clamp(b, 0, 255));
}
} // namespace

void crt_expand(const std::uint32_t* src, int w, int h, int scanlines, std::uint32_t* dst) {
    const int dw = w * kCrtScale;
    const int gap = 256 - std::clamp(scanlines, 0, 100) * 200 / 100;  // gap row brightness, /256
    constexpr int kMask = 80;   // the other two stripes keep (256 - kMask)/256 of their colour
    for (int y = 0; y < h; ++y) {
        const std::uint32_t* row = src + std::size_t(y) * std::size_t(w);
        const std::uint32_t* below = src + std::size_t(std::min(y + 1, h - 1)) * std::size_t(w);
        std::uint32_t* out[3];
        for (int r = 0; r < kCrtScale; ++r) out[r] = dst + std::size_t(y * kCrtScale + r) * std::size_t(dw);
        for (int x = 0; x < w; ++x) {
            const std::uint32_t p = row[x], q = below[x];
            // How lit the pixel is overall: bright pixels glow past their own stripe.
            const int lit = (ch(p, 0) + ch(p, 1) + ch(p, 2)) / 3;
            const int lit_gap = (lit + (ch(q, 0) + ch(q, 1) + ch(q, 2)) / 3) / 2;
            for (int col = 0; col < kCrtScale; ++col) {
                int v[3];
                for (int i = 0; i < 3; ++i) {
                    const int c = ch(p, i);
                    // Stripe `col` passes channel `col` whole; the others are dimmed, less so
                    // when the colour is bright (the phosphor glow spreading).
                    const int keep = i == col ? 256 : 256 - kMask * (255 - lit) / 255;
                    v[i] = c * keep / 256;
                }
                out[0][x * kCrtScale + col] = pack(v[0], v[1], v[2]);
                out[1][x * kCrtScale + col] = pack(v[0], v[1], v[2]);
                int g[3];
                for (int i = 0; i < 3; ++i) {
                    const int mid = (ch(p, i) + ch(q, i)) / 2;
                    const int keep = i == col ? 256 : 256 - kMask * (255 - lit_gap) / 255;
                    g[i] = (mid * keep / 256) * gap / 256;
                }
                out[2][x * kCrtScale + col] = pack(g[0], g[1], g[2]);
            }
        }
    }
}

void box_average(const std::uint32_t* src, int w, int h, int block, std::uint32_t* dst) {
    const int bw = w / block, bh = h / block, n = block * block;
    for (int by = 0; by < bh; ++by) {
        for (int bx = 0; bx < bw; ++bx) {
            unsigned r = 0, g = 0, b = 0;
            for (int y = by * block; y < (by + 1) * block; ++y) {
                const std::uint32_t* row = src + std::size_t(y) * std::size_t(w) + std::size_t(bx * block);
                for (int x = 0; x < block; ++x) {
                    r += (row[x] >> 16) & 0xff;
                    g += (row[x] >> 8) & 0xff;
                    b += row[x] & 0xff;
                }
            }
            dst[std::size_t(by) * std::size_t(bw) + std::size_t(bx)] = (r / unsigned(n)) << 16 | (g / unsigned(n)) << 8 | (b / unsigned(n));
        }
    }
}

} // namespace offroad
