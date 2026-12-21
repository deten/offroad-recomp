// The picture of a custom track, in the arcade's sixteen-odd colours and its manner: the sun
// low in the east, stippled dirt, red and white walls in blocks of one length, a stadium.
// Every pixel is traced to the ground of track_field.cpp, so near walls and hills hide what
// is behind them.
#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

#include "track/track_field.h"

namespace offroad::track {

namespace {

constexpr double kWall = kWallHeight, kThick = kWallThick;
constexpr double kStand = 24;              // the stadium wall's height

// The stadium: a side wall along X 0, a back wall at the far end.
constexpr double kBack = kCells - .5;

double cell_noise(int x, int y, int seed) {
    std::uint32_t h = std::uint32_t(x) * 374761393u + std::uint32_t(y) * 668265263u + std::uint32_t(seed) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return double((h ^ (h >> 16)) & 0xffffff) / double(0x1000000);
}

double noise(double x, double y, int seed) {
    const int i = int(std::floor(x)), j = int(std::floor(y));
    double a = x - i, b = y - j;
    a = a * a * (3 - 2 * a), b = b * b * (3 - 2 * b);
    return (cell_noise(i, j, seed) * (1 - a) + cell_noise(i + 1, j, seed) * a) * (1 - b) +
           (cell_noise(i, j + 1, seed) * (1 - a) + cell_noise(i + 1, j + 1, seed) * a) * b;
}

} // namespace

// The walls' middle lines, each a closed loop: where the distance from the road's edge is half
// their thickness.
std::vector<Pts> wall_loops(const Field& f) {
    const float level = float(kThick / 2);
    struct Link { int to[2] = {-1, -1}; Point p; };
    std::unordered_map<int, Link> line;  // by the grid edge it crosses: 2 * point, + 1 for the edge away
    auto cross = [&](int x, int y, bool away) {
        const std::size_t a = f.at(x, y), b = away ? a + std::size_t(f.nx) : a + 1;
        const float u = (level - f.edge[a]) / (f.edge[b] - f.edge[a]);
        Link& l = line[int(a) * 2 + away];
        l.p = {(x + (away ? 0 : u)) / Field::kPer, (y + (away ? u : 0)) / Field::kPer};
        return int(a) * 2 + away;
    };
    auto join = [&](int a, int b) {
        Link &p = line[a], &q = line[b];
        (p.to[0] < 0 ? p.to[0] : p.to[1]) = b;
        (q.to[0] < 0 ? q.to[0] : q.to[1]) = a;
    };
    for (int y = 0; y + 1 < f.ny; ++y)
        for (int x = 0; x + 1 < f.nx; ++x) {
            const bool a = f.edge[f.at(x, y)] < level, b = f.edge[f.at(x + 1, y)] < level;
            const bool c = f.edge[f.at(x, y + 1)] < level, d = f.edge[f.at(x + 1, y + 1)] < level;
            int e[4], n = 0;
            if (a != b) e[n++] = cross(x, y, false);
            if (b != d) e[n++] = cross(x + 1, y, true);
            if (c != d) e[n++] = cross(x, y + 1, false);
            if (a != c) e[n++] = cross(x, y, true);
            if (n >= 2) join(e[0], e[1]);
            if (n == 4) join(e[2], e[3]);
        }
    std::vector<Pts> loops;
    std::vector<int> keys;
    for (const auto& [k, l] : line) keys.push_back(k);
    std::sort(keys.begin(), keys.end());
    std::unordered_map<int, bool> done;
    for (const int k0 : keys) {
        if (done[k0]) continue;
        Pts loop;
        int from = -1, k = k0;
        while (k >= 0 && !done[k]) {
            done[k] = true;
            const Link& l = line[k];
            loop.push_back(l.p);
            const int next = l.to[0] != from ? l.to[0] : l.to[1];
            from = k, k = next;
        }
        if (loop.size() >= 8) loops.push_back(std::move(loop));
    }
    return loops;
}

namespace {

// Which colour the wall is at each point near one: blocks of one length all along every wall,
// an even number of them to each closed loop. 0 or 1.
std::vector<std::uint8_t> wall_blocks(const Field& f) {
    std::vector<std::uint8_t> block(f.edge.size(), 0);
    std::vector<float> near(f.edge.size(), 1e9f);
    for (const Pts& loop : wall_loops(f)) {
        double length = 0;
        const Pts even = resample(loop, .1, length);
        const int count = wall_block_count(length);
        for (std::size_t i = 0; i < even.size(); ++i) {
            const std::uint8_t colour = std::uint8_t(int(double(i) / double(even.size()) * count) & 1);
            const int cx = int(even[i].x * Field::kPer + .5), cy = int(even[i].y * Field::kPer + .5);
            for (int y = std::max(0, cy - 6); y <= std::min(f.ny - 1, cy + 6); ++y)
                for (int x = std::max(0, cx - 6); x <= std::min(f.nx - 1, cx + 6); ++x) {
                    const float d = float(std::hypot(double(x) / Field::kPer - even[i].x, double(y) / Field::kPer - even[i].y));
                    if (d < near[f.at(x, y)]) near[f.at(x, y)] = d, block[f.at(x, y)] = colour;
                }
        }
    }
    return block;
}

} // namespace

void draw_picture(const TrackDesc& t, const Road& road, const Field& f, std::vector<std::uint32_t>& out, std::vector<std::uint8_t>& kind) {
    const int W = screen_width(t.world);
    constexpr int H = 240;
    const std::vector<std::uint8_t> block = wall_blocks(f);
    static constexpr std::uint32_t kDirt[5] = {0x240000, 0x490000, 0x6d2400, 0x924900, 0xb66d55};
    static constexpr int kBayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

    enum Hit { Ground, Land, Top, Side, Stand, Crowd };
    // How high things stand at a place, and what is there.
    auto solid = [&](double x, double y, Hit& what) {
        if (y > kBack) { what = y > kBack + .5 ? Crowd : Stand; return kStand + std::max(0.0, y - kBack - .5) * 6; }
        if (x < 0) { what = x < -.5 ? Crowd : Stand; return kStand + std::max(0.0, -x - .5) * 6; }
        const double e = f.get(f.edge, x, y);
        if (e < 0) { what = Ground; return double(f.get(f.road, x, y)); }
        const double land = f.get(f.land, x, y);
        if (e < kThick) { what = Top; return std::max(land, double(f.get(f.road, x, y))) + kWall; }
        what = Land;
        return land;
    };
    double ground_high = 0;  // nothing stands higher than this but the stadium
    for (const float h : f.road) ground_high = std::max(ground_high, h + kWall + 1);
    for (const float h : f.land) ground_high = std::max(ground_high, h + kWall + 1);
    const double high = std::max(kStand + 40, ground_high);

    out.assign(std::size_t(W) * H, 0);
    kind.assign(out.size(), 0);
    const double fx = road.c[0].x;
    each_row(H, [&](int py) {
        for (int px = 0; px < W; ++px) {
            // Down the line of sight, from above to the first thing it meets.
            double x = 0, y = 0, h = high, top = 0;
            Hit what = Land;
            for (; h > -60; h -= .5) {
                y = (241 - (py + .5) - .75 * h) / 5.3125;
                x = (px + .5 + 71) / 8 - .33203 * y;
                if (h > ground_high && y <= kBack && x >= 0) continue;
                top = solid(x, y, what);
                if (h <= top) break;
            }
            const std::size_t p = std::size_t(py) * std::size_t(W) + std::size_t(px);
            const double grain = cell_noise(px, py, 1), dither = (kBayer[(py & 3) * 4 + (px & 3)] + .5) / 16;
            if (what == Crowd) {
                static constexpr std::uint32_t kPeople[6] = {0xff0000, 0xffffff, 0x6d6daa, 0x920000, 0xb6dbff, 0x490000};
                out[p] = kPeople[int(grain * 6)];
                continue;
            }
            if (what == Stand) {
                const bool back = y > kBack;
                out[p] = top - h < 2.5 ? 0xffffff : back ? 0x6d6daa : 0xb6dbff;
                continue;
            }
            const std::size_t g = f.at(std::clamp(int(x * Field::kPer + .5), 0, f.nx - 1), std::clamp(int(y * Field::kPer + .5), 0, f.ny - 1));
            constexpr double s = .16;
            if (what == Top) {
                kind[p] = 4;
                const bool red = block[g] != 0;
                if (top - h < 1) {
                    out[p] = red ? 0xff0000 : 0xffffff;
                    continue;
                }
                // Which way the side in view looks: the sun is in the east.
                double nx = f.get(f.edge, x + s, y) - f.get(f.edge, x - s, y), ny = f.get(f.edge, x, y + s) - f.get(f.edge, x, y - s);
                const double l = std::max(1e-6, std::hypot(nx, ny));
                nx /= l, ny /= l;
                if (nx * .32 - ny * .95 < 0) nx = -nx;
                out[p] = nx > .5 ? (red ? 0xff0000 : 0xb6dbff) : (red ? 0x920000 : 0x6d6daa);
                continue;
            }
            const bool on = what == Ground;
            kind[p] = on ? 2 : 1;
            const double edge = f.get(f.edge, x, y);
            const std::vector<float>& ground = on ? f.road : f.land;
            const double wet = f.get(f.wet, x, y);
            if (wet > 0) {
                if (on) kind[p] = 3;
                const bool rim = wet < .05 + .12 * noise(x * 2, y * 2, 5);
                out[p] = rim ? (dither < .5 ? 0x490000 : 0x242455) : grain > .985 ? 0x6d6dff : 0x2424aa;
                continue;
            }
            const double lap_at = on ? double(f.along[g]) : 0;
            if (on && std::abs(x - fx) < .5 && (lap_at < 3 || lap_at > road.length - 3)) {  // the start line
                const bool white = (int(std::floor((x - fx) * 2)) + int(std::floor(y * 1.333))) & 1;
                out[p] = white ? 0xffffff : 0x000000;
                continue;
            }
            const double gx = (f.get(ground, x + s, y) - f.get(ground, x - s, y)) / (2 * s * 8);
            const double gy = (f.get(ground, x, y + s) - f.get(ground, x, y - s)) / (2 * s * 8);
            double level = 3 - gx * 2.6 - gy * 2.2;
            // Hills and mounds throw shadows west.
            const double here = f.get(ground, x, y);
            for (double d = .25; d < 4; d += .25)
                if (f.get(ground, x + d * .93, y + d * .37) > here + d * 8 * .62 + .5) {
                    level -= 1.1;
                    break;
                }
            if (on) {
                if (edge > -.42) level -= .9;  // the foot of a wall
                if (here < -5) level -= .5;
                // Worn dirt: broken lines that follow the walls and go round whatever stands there.
                const double swirl = edge * 1.15 + here * .17 + noise(x * .3, y * .3, 2) * 1.8;
                const double patch = noise(x * .22 + 9, y * .22, 3);
                const double line = swirl * 1.7 - std::floor(swirl * 1.7);
                if (line < .30 && patch > .30 && ((px + py) & 1 || patch > .72)) level -= .95;
                if (grain > .988) level -= 1.5;
            } else if (grain > .985) level -= 1;
            level += (dither - .5) * .7;
            out[p] = kDirt[std::clamp(int(std::lround(level)), 0, 4)];
        }
    });

    // Billboards, the farthest first.
    auto dot = [&](int x, int y, std::uint32_t c) {
        if (x >= 0 && y >= 0 && x < W && y < H) out[std::size_t(y) * std::size_t(W) + std::size_t(x)] = c;
    };
    std::vector<Sign> signs = t.signs;
    std::stable_sort(signs.begin(), signs.end(), [](const Sign& a, const Sign& b) { return a.at.y > b.at.y; });
    for (const Sign& q : signs) {
        double bx, by;
        screen_of(q.at.x, q.at.y, f.get(f.land, q.at.x, q.at.y), bx, by);
        const int w = int(q.text.size()) * 6 + 7, x0 = int(bx) - w / 2, y0 = int(by) - 17;
        for (const int leg : {x0 + 3, x0 + w - 5})
            for (int y = y0 + 13; y < y0 + 17; ++y) dot(leg, y, 0x000000), dot(leg + 1, y, 0x6d6daa);
        for (int y = 0; y < 13; ++y)
            for (int x = 0; x < w; ++x)
            {
                dot(x0 + x, y0 + y, y == 0 || x == w - 1 ? 0xffffff : y == 12 || x == 0 ? 0x242455 : 0x6d6daa);
                if (x0 + x >= 0 && y0 + y >= 0 && x0 + x < W && y0 + y < H)  // the lap board keeps clear of it
                    kind[std::size_t(y0 + y) * std::size_t(W) + std::size_t(x0 + x)] = 4;
            }
        for (std::size_t i = 0; i < q.text.size(); ++i)
            for (int y = 0; y < 7; ++y)
                for (int x = 0; x < 5; ++x)
                    if (glyph(q.text[i])[y] & (0x10 >> x)) {
                        dot(x0 + 5 + int(i) * 6 + x, y0 + 4 + y, 0x490000);
                        dot(x0 + 4 + int(i) * 6 + x, y0 + 3 + y, 0xffffff);
                    }
    }

    // The starter's stand, beside the line on the viewer's side.
    double sx, sy;
    screen_of(fx, road.c[0].y - road.half[0] - .5, 0, sx, sy);
    static constexpr const char* kStandArt[18] = {
        "wwwwwwwwwwww", "wbbbbbbbbbbg", "wbbbbbbbbbbg", "gggggggggggg", "kgk......kgk", "wgkkkkkkkkwg", "wg.kk..kk.wg", "wg..kkkk..wg", "wgkkkkkkkkwg",
        "wg........wg", "wgkkkkkkkkwg", "wg........wg", "wgkkkkkkkkwg", "wg........wg", "wgkkkkkkkkwg", "wg........wg", "wgkkkkkkkkwg", "wg........wg"};
    for (int r = 0; r < 18; ++r)
        for (int c = 0; c < 12; ++c) {
            const char a = kStandArt[r][c];
            const int x = int(sx) - 6 + c, y = int(sy) - 6 + r;
            if (a == '.' || x < 0 || y < 0 || x >= W || y >= H) continue;
            out[std::size_t(y) * std::size_t(W) + std::size_t(x)] = a == 'w' ? 0xffffff : a == 'b' ? 0xb6dbff : a == 'g' ? 0x6d6daa : 0x000000;
        }
}

} // namespace offroad::track
