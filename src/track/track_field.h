#pragma once
// A custom track worked out on a fine grid: where the road is, how high the ground is, and
// the walls. The game's ground (custom_track.cpp) and the picture (track_picture.cpp) both
// come from it, so what is drawn is what the trucks drive on.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

#include "track/custom_track.h"

namespace offroad::track {

using Pts = std::vector<Point>;

// Points the same distance apart round the closed loop; its length in `length`.
Pts resample(const Pts& p, double step, double& length);

struct Road {
    Pts c;                     // the middle of the road, every quarter cell, from the start line
    Pts tan, nor;              // its direction, and square to it
    std::vector<double> half;  // half its width there
    double length = 0, ds = 0;
};
Road make_road(const TrackDesc& t);

// Where a point of the world (in cells, and a height) is on the screen.
inline void screen_of(double x, double y, double h, double& sx, double& sy) {
    sx = x * 8 + .33203 * y * 8 - 71;
    sy = 241 - .66406 * y * 8 - .75 * h;
}

struct Field {
    static constexpr int kPer = 8;  // points to a cell
    int nx = 0, ny = 0;             // points across and away: the world's corners included
    std::vector<float> edge;        // distance outside the road's edge; negative on the road
    std::vector<float> along;       // how far along the lap the nearest road is
    std::vector<float> road;        // the road's height, carried on past its edge
    std::vector<float> land;        // the height of what isn't road
    std::vector<float> wet;         // above 0: under water
    std::size_t at(int x, int y) const { return std::size_t(y) * std::size_t(nx) + std::size_t(x); }
    // Between the points, for the picture.
    float get(const std::vector<float>& g, double x, double y) const;
};
Field make_field(const TrackDesc& t, const Road& road);

// The stones of a heap of rocks, from the heap's middle, in cells; `tall` in units. None for
// other objects.
struct Stone {
    double x = 0, y = 0, size = 0, tall = 0;
    // How far a place is from its middle: 1 at its rim, and more outside.
    double away(double dx, double dy) const {
        dx -= x, dy -= y;
        return std::abs(dx) > size || std::abs(dy) > size ? 2 : std::hypot(dx, dy) / size;
    }
};
std::vector<Stone> stones_of(const Object& o);

// build(), keeping the field it worked out (the track builder places its marks with it).
bool build(const TrackDesc& t, BuiltTrack& out, Field& field, std::string* error, Point* where);

// Calls `row` for every number from 0 to n - 1, shared between a few threads.
void each_row(int n, const std::function<void(int)>& row);

// Capitals, figures and a few marks, 5 by 7: seven rows, the left pixel in bit 4.
const std::uint8_t* glyph(char c);

// The walls' middle lines, each a closed loop; and how many red and white blocks one of this
// length has (an even number, about 4.2 cells long each).
constexpr double kWallHeight = 9, kWallThick = .24;  // in units, and cells
std::vector<Pts> wall_loops(const Field& f);
inline int wall_block_count(double length) { return std::max(2, 2 * int(std::nearbyint(length / 4.2))); }

// The picture in the arcade's colours, and what each pixel shows (0 the stadium, 1 land,
// 2 road, 3 water, 4 a wall) for placing the lap board.
void draw_picture(const TrackDesc& t, const Road& road, const Field& f, std::vector<std::uint32_t>& out,
                  std::vector<std::uint8_t>& kind);

} // namespace offroad::track
