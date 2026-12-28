#include "present/image_ops.h"

#include <algorithm>
#include <cmath>
#if defined(__APPLE__) && defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace offroad {

namespace {

// RGB to the eye's long, medium and short cone responses, and back.
constexpr float kToLms[3][3] = {{17.8824f, 43.5161f, 4.11935f},
                                {3.45565f, 27.1554f, 3.86714f},
                                {0.0299566f, 0.184309f, 1.46709f}};
constexpr float kFromLms[3][3] = {{0.0809444479f, -0.130504409f, 0.116721066f},
                                  {-0.0102485335f, 0.0540193266f, -0.113614708f},
                                  {-0.000365296938f, -0.00412161469f, 0.693511405f}};

void simulate(const float in[3], ColourFilter f, float out[3]) {
    float lms[3];
    for (int i = 0; i < 3; ++i) lms[i] = kToLms[i][0] * in[0] + kToLms[i][1] * in[1] + kToLms[i][2] * in[2];
    // The missing cone's response is rebuilt from the other two.
    switch (f) {
        case ColourFilter::Protan: lms[0] = 2.02344f * lms[1] - 2.52581f * lms[2]; break;
        case ColourFilter::Deutan: lms[1] = 0.494207f * lms[0] + 1.24827f * lms[2]; break;
        case ColourFilter::Tritan: lms[2] = -0.395913f * lms[0] + 0.801109f * lms[1]; break;
        case ColourFilter::None: break;
    }
    for (int i = 0; i < 3; ++i) out[i] = kFromLms[i][0] * lms[0] + kFromLms[i][1] * lms[1] + kFromLms[i][2] * lms[2];
}

std::uint32_t pack_f(const float c[3]) {
    std::uint32_t out = 0;
    for (int i = 0; i < 3; ++i) out = (out << 8) | std::uint32_t(std::clamp(std::lround(c[i]), 0L, 255L));
    return out;
}

void unpack_f(std::uint32_t xrgb, float c[3]) {
    c[0] = float((xrgb >> 16) & 0xff);
    c[1] = float((xrgb >> 8) & 0xff);
    c[2] = float(xrgb & 0xff);
}

} // namespace

std::uint32_t simulate_colour_blindness(std::uint32_t xrgb, ColourFilter f) {
    float c[3], o[3];
    unpack_f(xrgb, c);
    simulate(c, f, o);
    return pack_f(o);
}

std::uint32_t adjust_colour(std::uint32_t xrgb, const PresentSettings& s) {
    float c[3];
    unpack_f(xrgb, c);
    const float luma = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
    const float sat = float(s.saturation) / 100.0f, con = float(s.contrast) / 100.0f;
    const float bri = float(s.brightness) * 2.55f;
    const float inv_gamma = 100.0f / float(std::clamp(s.gamma, 50, 200));
    for (int i = 0; i < 3; ++i) {
        float v = luma + (c[i] - luma) * sat;
        v = std::clamp((v - 128.0f) * con + 128.0f + bri, 0.0f, 255.0f);
        if (s.gamma != 100) v = 255.0f * std::pow(v / 255.0f, inv_gamma);
        c[i] = v;
    }
    if (s.colour_filter != ColourFilter::None) {
        // Daltonize: what the eye loses is the difference from its simulated view. Move that
        // into green and blue, which protan and deutan eyes still see, plus red for tritan.
        float sim[3];
        simulate(c, s.colour_filter, sim);
        const float e[3] = {c[0] - sim[0], c[1] - sim[1], c[2] - sim[2]};
        if (s.colour_filter == ColourFilter::Tritan) {
            c[0] += 0.7f * e[2] + e[0];
            c[1] += 0.7f * e[2] + e[1];
        } else {
            c[1] += 0.7f * e[0] + e[1];
            c[2] += 0.7f * e[0] + e[2];
        }
    }
    return pack_f(c);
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
#if defined(__APPLE__) && defined(__aarch64__)
            if (block == 16) {
                uint16x8_t sums[3] = {};
                for (int y = 0; y < 16; ++y) {
                    const auto* row = src + std::size_t(by * 16 + y) * w + bx * 16;
                    auto bgra = vld4q_u8(reinterpret_cast<const uint8_t*>(row));
                    for (int c = 0; c < 3; c++)
                        sums[c] = vpadalq_u8(sums[c], bgra.val[c]);
                }
                // Each channel totals at most 65280.
                dst[std::size_t(by) * bw + bx] = (vaddvq_u16(sums[0]) >> 8) | (vaddvq_u16(sums[1]) & 0xff00u) |
                                                 ((vaddvq_u16(sums[2]) & 0xff00u) << 8);
                continue;
            }
#endif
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
