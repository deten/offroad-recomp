#pragma once
// A custom track's picture for the HD view, drawn on the player's computer from the ground the
// race is run on: the game's view of it, k times as large each way, lit as the HD scenes' 3D
// trucks are. With it, the height of what each pixel shows and how much sun falls there: an
// HD scene's background and depth (present/hd_scene.h), so that the trucks drive in it.
#include <atomic>
#include <cstdint>
#include <vector>

#include "track/custom_track.h"

namespace offroad::track {

struct HdTrack {
    int w = 0, h = 0;                  // screen_width(world) * k by 240 * k
    std::vector<std::uint32_t> back;   // 0xffRRGGBB
    std::vector<float> height;         // w by h: what each pixel shows, in track units
    std::vector<std::uint8_t> sunlit;  // w by h, 0-255
};

// The light it is drawn in: the arcade scenes' (sun, sun_light, sky_light, bounce_light,
// exposure and saturation in their scene.txt), which the trucks are drawn in too.
struct HdLight {
    double sun[3] = {.62, .30, .60};  // towards the sun: x right, y up the screen, z up
    double sun_light[3] = {4.3, 3.65, 2.85};
    double sky[3] = {.62, .74, .98};
    double bounce[3] = {.50, .27, .13};
    double exposure = .62, saturation = 1.12;
};

// False when the track can't be laid out (build() would say why), or `stop` turned true before
// the picture was done.
bool draw_hd(const TrackDesc& t, int k, HdTrack& out, const HdLight& light = {}, const std::atomic<bool>* stop = nullptr);

} // namespace offroad::track
