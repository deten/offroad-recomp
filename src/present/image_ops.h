#pragma once
// Pixel work for the presenter that needs no GPU: colour adjustment of the palette and the
// CRT look. Kept apart from SDL so the tests can check it.
#include <cstdint>
#include <vector>

#include "core/config.h"

namespace offroad {

// Saturation, contrast, brightness, gamma and the colour-blind filter, in that order,
// applied to one 0x00RRGGBB colour.
std::uint32_t adjust_colour(std::uint32_t xrgb, const PresentSettings& s);

// How a colour looks with the given colour blindness (Vienot, Brettel and Mollon's model).
// The filter in adjust_colour moves what this loses into colours the eye still separates.
std::uint32_t simulate_colour_blindness(std::uint32_t xrgb, ColourFilter f);

// The CRT look at 3x: every source pixel becomes 3x3. Columns take the red, green and blue
// stripes of an aperture grille; the third row of each line is the gap between scanlines,
// darkened by `scanlines` (0..100) and lit a little by the lines either side. The mask fades
// as a pixel gets brighter overall, the way a glowing phosphor spreads, so white stays white.
constexpr int kCrtScale = 3;
void crt_expand(const std::uint32_t* src, int w, int h, int scanlines, std::uint32_t* dst);

// Averages each block x block square of an XRGB image into one pixel: dst is
// (w / block) x (h / block). Upscaled with a linear filter, it is a cheap heavy blur, used
// for the border beside the picture.
void box_average(const std::uint32_t* src, int w, int h, int block, std::uint32_t* dst);

} // namespace offroad
