#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace offroad::arcade_hd {
using Pixel = std::uint32_t;
struct Soil {
    int red = 150, green = 78, blue = 12;
    bool sampled = false;
};

// Take a stable reference from the arcade ground plane, masking off the overlay bits.
// Reject dark fades and sparse highlights. Never sample moving HD objects.
inline Soil sample(const std::uint16_t* pens, const Pixel* pal, int size) {
    if (!pens || !pal || size <= 0)
        return {};
    std::array<int, 64> count{};
    for (int i = 0; i < size; i += 7)
        ++count[pens[i] & 63];
    int best = size / 280;
    Soil soil;
    for (int i = 0; i < 64; i++) {
        const int r = (pal[i] >> 16) & 255, g = (pal[i] >> 8) & 255, b = pal[i] & 255;
        if (count[i] > best && r >= 105 && r <= 214 && r - g >= 24 && g - b >= 22 && g >= 50) {
            best = count[i];
            soil = {std::clamp(r, 124, 186), std::clamp(g, 60, 114), std::min(b, 52), true};
        }
    }
    return soil;
}
inline Pixel rgb(Pixel c, int r, int g, int b) {
    return (c & 0xff000000u) | (Pixel(std::clamp(r, 0, 255)) << 16) | (Pixel(std::clamp(g, 0, 255)) << 8) |
           Pixel(std::clamp(b, 0, 255));
}
inline Pixel terrain(Pixel c, Soil ref) {
    const int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    // Use the gap between channels to soften the boundary of the dirt mask.
    const int earth = std::clamp(std::min({(r - g) * 3, (g - b) * 4, (g * 2 - r) * 2, r - 35}), 0, 96);
    if (earth) {
        // Blend at most 75% of the difference from a sunlit sand reference.
        const int w = earth * std::min(192, r);
        return rgb(c, r + (ref.red - 218) * w / 24576, g + (ref.green - 169) * w / 24576, b + (ref.blue - 110) * w / 24576);
    }
    // Cooler shaded concrete, without tinting black or white.
    const int shade = std::clamp(36 - (std::max({r, g, b}) - std::min({r, g, b})), 0, 36);
    const int cool = shade * std::min({r, 255 - r, 88}) / 144;
    if (r > g + 60 && r > b + 60)
        return rgb(c, r + (255 - r) / 5, g * 7 / 8, b * 7 / 8);
    return rgb(c, r - cool, g - cool / 2, b + cool);
}
// Inset ink on the truck silhouette, preserving coverage and every transparent texel.
// Only neighbour alpha is read, so this also works in place on one patch per worker.
inline void truck(Pixel* p, int w, int h) {
    if (!p || w < 3 || h < 3)
        return;
    for (int y = 1; y < h - 1; y++)
        for (int x = 1; x < w - 1; x++) {
            auto* q = p + std::size_t(y) * w + x;
            const Pixel c = *q;
            if (!(c >> 24))
                continue;
            const int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
            const int lum = (r + 2 * g + b) / 4;
            const int a = int(std::min({q[-1], q[1], q[-w], q[w]}) >> 24);
            const int k = 192 + a / 4;
            auto channel = [&](int v) { return (v + (v - lum) / 4 + (v - 90) / 9) * k / 255; };
            *q = rgb(c, channel(r), channel(g), channel(b));
        }
}
} // namespace offroad::arcade_hd
