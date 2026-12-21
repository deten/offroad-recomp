// The HD picture of a custom track (track_hd.h). Every pixel is traced down the game's line of
// sight to the ground of track_field.cpp, as the arcade picture's are (track_picture.cpp), and
// lit by the sun and the sky: packed dirt with tyre marks and stones on the road, grass off it,
// rounded red and white walls, water, and a stadium full of people round the far sides.
#include "track/track_hd.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "track/track_field.h"

namespace offroad::track {

namespace {

constexpr double kPi = 3.14159265358979323846;
// The walls stand where the game has them, from the road's edge out, a little thicker than the
// game draws them so their round tops show.
constexpr double kWall = kWallHeight, kThick = .34;
constexpr double kRound = kThick * 8 / 2;  // a wall's top is round: half a circle across it, in units
constexpr double kStand = 7;               // the stadium's wall, then rows of seats going up
constexpr double kBack = kCells - .5;

struct V {
    double x = 0, y = 0, z = 0;
};
V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(V a, double s) { return {a.x * s, a.y * s, a.z * s}; }
V operator*(V a, V b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
double dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V unit(V a) { return a * (1 / std::sqrt(std::max(dot(a, a), 1e-12))); }
V mix(V a, V b, double t) { return a * (1 - t) + b * t; }
double smooth(double a, double b, double x) {
    const double t = std::clamp((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

double hash(int x, int y, int seed) {
    std::uint32_t h = std::uint32_t(x) * 374761393u + std::uint32_t(y) * 668265263u + std::uint32_t(seed) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return double((h ^ (h >> 16)) & 0xffffff) / double(0x1000000);
}
double noise(double x, double y, int seed) {
    const double fx = std::floor(x), fy = std::floor(y);
    const int i = int(fx), j = int(fy);
    double a = x - fx, b = y - fy;
    a = a * a * (3 - 2 * a), b = b * b * (3 - 2 * b);
    return (hash(i, j, seed) * (1 - a) + hash(i + 1, j, seed) * a) * (1 - b) + (hash(i, j + 1, seed) * (1 - a) + hash(i + 1, j + 1, seed) * a) * b;
}
// A few octaves, about -1 to 1.
double fbm(double x, double y, int seed, int octaves) {
    double sum = 0, amp = 1, total = 0;
    for (int o = 0; o < octaves; ++o) {
        sum += (noise(x, y, seed + o) * 2 - 1) * amp;
        total += amp;
        x = x * 2.03 + 17.1, y = y * 2.03 - 9.4, amp *= .5;
    }
    return sum / total * 1.6;
}

// A repeatable number from 0 to 1, as make_field() picks its stones.
double pick(int a, int b) {
    std::uint32_t h = std::uint32_t(a) * 374761393u + std::uint32_t(b) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return double((h ^ (h >> 16)) & 0xffffff) / double(0x1000000);
}

class Painter {
public:
    Painter(const TrackDesc& t, const Road& road, const Field& f, const HdLight& light) : t_(t), road_(road), f_(f) {
        sun_ = unit({light.sun[0], light.sun[1], light.sun[2]});
        if (sun_.z < .1) sun_ = unit({sun_.x, sun_.y, .1});
        sun_light_ = {light.sun_light[0], light.sun_light[1], light.sun_light[2]};
        sky_ = {light.sky[0], light.sky[1], light.sky[2]};
        bounce_ = {light.bounce[0], light.bounce[1], light.bounce[2]};
        exposure_ = light.exposure;
        saturation_ = light.saturation;
        for (int i = 0; i <= 1024; ++i) {
            const double v = i / 1024.0;
            srgb_[std::size_t(i)] = std::uint8_t((v <= .0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - .055) * 255 + .5);
        }
        // Colours, as they show on flat ground in the sun.
        const V flat = sun_light_ * std::max(sun_.z, 0.0) + sky_;
        auto paint = [&](std::uint32_t c) { return albedo(c, flat); };
        dirt_ = paint(0xc4894a), dirt_dark_ = paint(0x8f5a2c), dirt_loose_ = paint(0xd9a36a);
        grass_ = paint(0x4f6e10), grass_light_ = paint(0x7c9420), grass_dry_ = paint(0x8a7a3a);
        red_ = paint(0xc41e18), white_ = paint(0xeeece8);
        stone_ = paint(0x9c958a);
        mud_ = paint(0x3a2c20), shallow_ = paint(0x4a90b8), deep_ = paint(0x1a4c88);
        stand_top_ = paint(0xf2f2f2), concrete_ = paint(0x9a9a9e);
        line_white_ = paint(0xf0f0ea), line_black_ = paint(0x202020);
        make_grids();
    }

    double world_x(double gx, double y) const { return (gx + 71) / 8 - .33203 * y; }

    struct Hit {
        enum What { Road, Land, Wall, Stand, Crowd } what = Land;
        double x = 0, y = 0, h = 0, base = 0;
        bool side = false;  // on a wall's upright face
    };

    // Down the line of sight of the game's pixel (gx, gy) to the first thing it meets.
    Hit trace(double gx, double gy) const {
        Hit hit;
        auto place = [&](double h, double& x, double& y) {
            y = (241 - gy - .75 * h) / 5.3125;
            x = world_x(gx, y);
        };
        double prev = high_, x = 0, y = 0;
        for (double h = high_; h > low_; h -= 1) {
            place(h, x, y);
            if (h > ground_high_ && y <= kBack && x >= 0) {
                prev = h;
                continue;
            }
            Hit at;
            if (h > solid(x, y, at)) {
                prev = h;
                continue;
            }
            double lo = h, hi = prev;  // under, over
            for (int i = 0; i < 9 && hi > lo; ++i) {
                const double mid = (lo + hi) / 2;
                place(mid, x, y);
                (mid <= solid(x, y, at) ? lo : hi) = mid;
            }
            place(lo, x, y);
            const double top = solid(x, y, hit);
            hit.x = x, hit.y = y;
            hit.h = std::min(lo, top);
            hit.side = (hit.what == Hit::Wall && hit.h < hit.base + kWall - kRound - .05) || (hit.what >= Hit::Stand && hit.h < top - .3);
            return hit;
        }
        place(low_, x, y);
        solid(x, y, hit);
        hit.x = x, hit.y = y, hit.h = low_;
        return hit;
    }

    // The colour of what the pixel shows, in light (before display()), and how sunlit it is.
    V shade(const Hit& p, double footprint, double& lit) const {
        lit = 1;
        if (p.what == Hit::Stand || p.what == Hit::Crowd) return stadium(p);
        const double x = p.x, y = p.y;
        const double s = .2;
        V n{0, 0, 1};
        V base = dirt_;
        double rough = 0;  // how much the grain tilts the surface
        double wet = -1;
        if (p.what == Hit::Wall) {
            const double ex = f_.get(f_.edge, x + s, y) - f_.get(f_.edge, x - s, y), ey = f_.get(f_.edge, x, y + s) - f_.get(f_.edge, x, y - s);
            const double l = std::max(1e-9, std::hypot(ex, ey));
            const V away{ex / l, ey / l, 0};
            const double d = (f_.get(f_.edge, x, y) - kThick / 2) * 8;
            if (p.side) {
                n = away * (d < 0 ? -1.0 : 1.0);
            } else {
                const double c = std::clamp(d / kRound, -1.0, 1.0);
                n = unit(away * c + V{0, 0, std::sqrt(1 - c * c)});
            }
            // Red and white blocks, softened over a pixel's width.
            const double sn = f_.get(phase_sin_, x, y), cs = f_.get(phase_cos_, x, y);
            const double a = std::atan2(sn, cs);  // the block's colour changes at 0 and pi
            const double edge_width = std::max(footprint * 2.2, .02);
            const double red = smooth(-edge_width, edge_width, -std::sin(a)) * (std::abs(std::cos(a)) < .999 ? 1 : 1);
            base = mix(white_, red_, red);
            // Scuffed and splashed with dirt low down, and here and there.
            const double low = 1 - smooth(0, 4.5, p.h - p.base);
            const double scuff = std::max(0.0, fbm(x * 3.1, y * 3.1 + p.h * .15, 41, 3) - .3) * .35 + low * (.3 + .2 * fbm(x * 9, p.h * .9, 43, 2));
            base = mix(base, dirt_, std::clamp(scuff, 0.0, .5));
            rough = .05;
        } else {
            const bool road = p.what == Hit::Road;
            const std::vector<float>& g = road ? f_.road : f_.land;
            const double gx = (f_.get(g, x + s, y) - f_.get(g, x - s, y)) / (2 * s * 8);
            const double gy = (f_.get(g, x, y + s) - f_.get(g, x, y - s)) / (2 * s * 8);
            n = unit({-gx, -gy, 1});
            const double slope = std::hypot(gx, gy);
            wet = f_.get(f_.wet, x, y);
            if (road) {
                base = road_colour(p, slope, rough);
            } else {
                base = land_colour(p, slope, rough);
            }
            if (const double stone = stones(x, y, road); stone > 0) {
                base = mix(base, stone_ * (.75 + .5 * hash(int(x * 40), int(y * 40), 9)), stone);
                rough = std::max(rough, .25 * stone);
            }
        }
        // The grain of the ground: small bumps that catch the sun.
        if (rough > 0) {
            const double e = .015;
            const double b0 = fbm(x * 22, y * 22, 61, 3);
            const double bx = (fbm((x + e) * 22, y * 22, 61, 3) - b0) / e, by = (fbm(x * 22, (y + e) * 22, 61, 3) - b0) / e;
            n = unit(n - V{bx, by, 0} * (rough * .006));
        }
        if (wet > 0) return water(p, wet, n, lit);
        lit = sunlit(p, n);
        const double ao = std::clamp(f_.get(ao_, p.x, p.y) + (p.what == Hit::Wall ? smooth(0, kWall, p.h - p.base) * .4 : 0), 0.0, 1.0);
        if (wet > -.06 && p.what != Hit::Wall) base = mix(base, mud_, smooth(-.06, 0, wet) * .8);  // the wet rim
        const double ndl = std::max(dot(n, sun_), 0.0), up = n.z * .5 + .5;
        const V around = sky_ * (up * ao) + bounce_ * ((1 - up) * (.35 + .65 * lit) * (.4 + .6 * ao));
        return base * (sun_light_ * (ndl * lit) + around);
    }

    std::uint32_t display(V c) const {
        auto curve = [](double v) { return std::clamp((v * (2.51 * v + .03)) / (v * (2.43 * v + .59) + .14), 0.0, 1.0); };
        c = {curve(c.x * exposure_), curve(c.y * exposure_), curve(c.z * exposure_)};
        const double l = .2126 * c.x + .7152 * c.y + .0722 * c.z;
        auto out = [&](double v) { return std::uint32_t(srgb_[std::size_t(std::clamp(l + (v - l) * saturation_, 0.0, 1.0) * 1024)]); };
        return 0xff000000u | out(c.x) << 16 | out(c.y) << 8 | out(c.z);
    }

    // People along the walls, on the grass, and bushes further off: each with its shadow,
    // hidden where the picture stands in front of it.
    void props(HdTrack& out, int k) const {
        struct Prop {
            double x, y, h;  // its foot, in cells and units
            bool bush;
            double size;     // a bush's radius, in units
            std::uint32_t colour;
            int seed;
        };
        std::vector<Prop> all;
        auto clear_at = [&](double x, double y, double room) {
            if (x < .4 || y < .4 || x > t_.world - .4 || y > kBack - .4) return false;
            if (f_.get(f_.edge, x, y) < kThick + room || f_.get(f_.wet, x, y) > -.2) return false;
            for (const Sign& s : t_.signs)
                if (std::abs(x - s.at.x) < double(s.text.size()) * .4 + 1.2 && y > s.at.y - 1 && y < s.at.y + 1.2) return false;
            const double fx = road_.c[0].x, fy = road_.c[0].y - road_.half[0] - .5;
            return std::hypot(x - fx, y - fy) > 1.6;
        };
        static constexpr std::uint32_t kShirts[10] = {0xd02020, 0xf0f0f0, 0x2040c0, 0xf0c020, 0x20a040,
                                                     0xe060a0, 0x303030, 0x60a0e0, 0xf08020, 0x8040a0};
        int seed = 0;
        for (const Pts& loop : wall_loops(f_)) {
            double length = 0;
            const Pts even = resample(loop, .3, length);
            for (std::size_t i = 0; i < even.size(); ++i) {
                const Point c = even[i];
                ++seed;
                // In groups, here and there.
                if (noise(double(i) * .09, c.x * .05 + c.y * .07, 31) < .52 || hash(int(i), seed, 32) < .3) continue;
                const double s = .2;
                const double ex = f_.get(f_.edge, c.x + s, c.y) - f_.get(f_.edge, c.x - s, c.y), ey = f_.get(f_.edge, c.x, c.y + s) - f_.get(f_.edge, c.x, c.y - s);
                const double l = std::hypot(ex, ey);
                if (l < 1e-6) continue;
                for (int row = 0; row < 2; ++row) {
                    if (row && hash(int(i), seed, 33) < .6) break;
                    const double out_by = kThick - .12 + .32 + row * .45 + .12 * hash(int(i), seed + row, 34);
                    const double along = (hash(int(i), seed + row, 35) - .5) * .2;
                    const double x = c.x + ex / l * out_by - ey / l * along, y = c.y + ey / l * out_by + ex / l * along;
                    if (!clear_at(x, y, .2)) continue;
                    all.push_back({x, y, f_.get(f_.land, x, y), false, 0, kShirts[int(hash(int(i), seed + row, 36) * 10)], seed * 3 + row});
                }
            }
        }
        // Bushes, in clumps well away from the road.
        for (double y = .8; y < kBack - .5; y += 1.3)
            for (double x = .8; x < t_.world - .5; x += 1.3) {
                const int i = int(x * 10), j = int(y * 10);
                const double px = x + (hash(i, j, 41) - .5) * 1.1, py = y + (hash(i, j, 42) - .5) * 1.1;
                if (noise(px * .18, py * .18, 43) < .5 || hash(i, j, 44) < .25) continue;
                if (!clear_at(px, py, 1.4) || std::hypot(f_.get(f_.land, px + .3, py) - f_.get(f_.land, px - .3, py), f_.get(f_.land, px, py + .3) - f_.get(f_.land, px, py - .3)) > 3)
                    continue;
                all.push_back({px, py, f_.get(f_.land, px, py), true, 3.2 + 3.2 * hash(i, j, 45), 0, i * 977 + j});
            }
        std::stable_sort(all.begin(), all.end(), [](const Prop& a, const Prop& b) { return a.y > b.y; });

        const double kk = k;
        auto index = [&](int px, int py) { return std::size_t(py) * std::size_t(out.w) + std::size_t(px); };
        // Shadows first, on the ground round about: long and soft, away from the sun.
        const double sx = -sun_.x / sun_.z, sy = -sun_.y / sun_.z;  // ground units a unit of height throws its shadow
        for (const Prop& p : all) {
            const double tall = p.bush ? p.size * 1.5 : 5.2, wide = p.bush ? p.size : 1.2;
            double gx, gy;
            screen_of(p.x, p.y, p.h, gx, gy);
            // From the foot along the shadow's line, as screen offsets in the game's pixels.
            const double dx = (sx + .33203 * sy) * tall * .5, dy = -.66406 * sy * tall * .5;
            const double cx = (gx + dx) * kk, cy = (gy + dy) * kk;
            const double rx = (std::abs(dx) + wide) * kk, ry = (std::abs(dy) + wide * .6) * kk;
            for (int py = int(cy - ry - 1); py <= int(cy + ry + 1); ++py)
                for (int px = int(cx - rx - 1); px <= int(cx + rx + 1); ++px) {
                    if (px < 0 || py < 0 || px >= out.w || py >= out.h) continue;
                    const double u = (px + .5 - cx) / rx, v = (py + .5 - cy) / ry;
                    const double d = u * u + v * v;
                    if (d >= 1) continue;
                    const std::size_t i = index(px, py);
                    if (std::abs(out.height[i] - p.h) > 2) continue;  // not on the ground there
                    const double dark = (1 - d) * (p.bush ? .5 : .38);
                    std::uint32_t& c = out.back[i];
                    auto ch = [&](int s) { return std::uint32_t(double(c >> s & 255) * (1 - dark) + .5) << s; };
                    c = 0xff000000u | ch(16) | ch(8) | ch(0);
                }
        }
        const V flat = sun_light_ * std::max(sun_.z, 0.0) + sky_;
        const V skin_a = albedo(0xe0b090, flat), skin_b = albedo(0x8a5a3a, flat), leaf = albedo(0x3a5a14, flat), leaf_lit = albedo(0x6a8a24, flat);
        for (const Prop& p : all) {
            double gx, gy;
            screen_of(p.x, p.y, p.h, gx, gy);
            const std::size_t foot = index(std::clamp(int(gx * kk), 0, out.w - 1), std::clamp(int(gy * kk), 0, out.h - 1));
            const double lit = out.sunlit[foot] / 255.0;
            // Each part: a round shape round (cx, cy) in the game's pixels, standing at height top.
            auto part = [&](double cx, double cy, double rx, double ry, double low, double high, V colour, double shine) {
                for (int py = int((cy - ry) * kk) - 1; py <= int((cy + ry) * kk) + 1; ++py)
                    for (int px = int((cx - rx) * kk) - 1; px <= int((cx + rx) * kk) + 1; ++px) {
                        if (px < 0 || py < 0 || px >= out.w || py >= out.h) continue;
                        const double u = ((px + .5) / kk - cx) / rx, v = ((py + .5) / kk - cy) / ry;
                        const double d = std::sqrt(u * u + v * v);
                        const double cover = std::clamp((1 - d) * std::min(rx, ry) * kk, 0.0, 1.0);
                        if (cover <= 0) continue;
                        // Its height at this pixel, for what stands in front of it.
                        const double at = low + (high - low) * std::clamp(.5 - v * .5, 0.0, 1.0);
                        const std::size_t i = index(px, py);
                        if (out.height[i] > at + 1) continue;
                        const V n = unit({u, -.35 - v * .4, std::sqrt(std::max(0.0, 1 - u * u - v * v)) + .2});
                        const double ndl = std::max(dot(n, sun_), 0.0), up = n.z * .5 + .5;
                        const V light = sun_light_ * (ndl * lit) + sky_ * up + bounce_ * ((1 - up) * .5);
                        V c = colour * light;
                        if (shine > 0) c = c * (1 + shine * (hash(px / 2, py / 2, p.seed) - .5));
                        const std::uint32_t shown = display(c), was = out.back[i];
                        auto ch = [&](int s) { return std::uint32_t(double(was >> s & 255) * (1 - cover) + double(shown >> s & 255) * cover + .5) << s; };
                        out.back[i] = 0xff000000u | ch(16) | ch(8) | ch(0);
                        if (cover > .5) out.height[i] = float(at);
                    }
            };
            if (p.bush) {
                const double r = p.size;
                // A few clumps of leaves, the top one in the sun.
                for (int b = 0; b < 4; ++b) {
                    const double a = hash(p.seed, b, 51) * 2 * kPi, o = b ? r * .45 : 0;
                    const double bx = gx + std::cos(a) * o * .8, by = gy - r * .55 * .75 - std::sin(a) * o * .35 - (b ? 0 : r * .25);
                    part(bx, by, r * (b ? .62 : .75), r * (b ? .5 : .6), p.h, p.h + r * 1.5, mix(leaf, leaf_lit, b ? .25 : .5), .9);
                }
            } else {
                const double top = gy - 5.2 * .75;
                part(gx, gy - 1.5, .82, 1.45, p.h, p.h + 3.8, albedo(p.colour, flat), 0);
                part(gx, top + .62, .6, .6, p.h + 3.8, p.h + 5.2, hash(p.seed, 7, 52) < .7 ? skin_a : skin_b, 0);
            }
        }
    }

private:
    // The colour that shows as `c` under light `e`: the inverse of display(), channel by channel.
    V albedo(std::uint32_t c, V e) const {
        auto one = [&](int shift, double light) {
            const double want = c >> shift & 255;
            double lo = 0, hi = 4;
            for (int i = 0; i < 40; ++i) {
                const double mid = (lo + hi) / 2;
                const double v = std::clamp((mid * exposure_ * (2.51 * mid * exposure_ + .03)) / (mid * exposure_ * (2.43 * mid * exposure_ + .59) + .14), 0.0, 1.0);
                const double shown = (v <= .0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - .055) * 255;
                (shown < want ? lo : hi) = mid;
            }
            return lo / light;
        };
        return {one(16, e.x), one(8, e.y), one(0, e.z)};
    }

    // How high things stand at a place, and what is there.
    double solid(double x, double y, Hit& what) const {
        if (y > kBack || x < 0) {
            const double d = y > kBack ? y - kBack : -x;
            what.what = d < .5 ? Hit::Stand : Hit::Crowd;
            what.base = kStand;
            return d < .5 ? kStand : kStand + 3 * std::floor((d - .5) * 2 + 1);
        }
        if (x > t_.world) {  // past the world's edge: the land goes on
            what.what = Hit::Land;
            return what.base = f_.get(f_.land, x, y);
        }
        const double e = f_.get(f_.edge, x, y);
        if (e < 0) {
            what.what = Hit::Road;
            return what.base = f_.get(f_.road, x, y);
        }
        const double land = f_.get(f_.land, x, y);
        if (e < kThick) {
            what.what = Hit::Wall;
            what.base = f_.get(wall_base_, x, y);
            const double d = (e - kThick / 2) * 8;
            return what.base + kWall - kRound + std::sqrt(std::max(0.0, kRound * kRound - d * d));
        }
        what.what = Hit::Land;
        return what.base = land;
    }

    V road_colour(const Hit& p, double slope, double& rough) const {
        const double x = p.x, y = p.y;
        const double edge = f_.get(f_.edge, x, y), along = f_.get(f_.along, x, y);
        const double in = -edge;  // how far in from the road's edge, in cells
        V c = dirt_ * (1 + .10 * fbm(x * .35, y * .35, 1, 3) + .06 * fbm(x * 2.2, y * 2.2, 2, 2));
        // The line the trucks take is packed down and darker; the edges stay loose.
        const double packed = smooth(.6, 2.2, in) * (.55 + .45 * noise(along * .08, 3.3, 4));
        c = mix(c, dirt_dark_ * 1.25, packed * .32);
        // Tyre marks, along the road: dark lines that wander a little and come and go.
        const double wander = in + .35 * fbm(along * .09, in * .2, 5, 2);
        const double lane = wander * 1.3;
        const double mark = std::abs(lane - std::floor(lane) - .5) * 2;  // 0 in the middle of a mark
        const double fade = smooth(.45, .75, noise(along * .25 + std::floor(lane) * 3.7, std::floor(lane), 6)) * smooth(.4, 1.0, in);
        c = mix(c, dirt_dark_, (1 - smooth(.05, .30, mark)) * fade * .4);
        // Ruts worn by the trucks, as the arcade picture draws them: broken lines that follow
        // the walls and go round whatever stands there, in patches; deeper in the hollows.
        const double here = f_.get(f_.road, x, y);
        const double swirl = (edge * 1.15 + here * .17 + noise(x * .3, y * .3, 2) * 1.8) * 1.7;
        const double line = swirl - std::floor(swirl);
        const double rut = smooth(0, .05, line) * (1 - smooth(.2, .3, line)) * smooth(.3, .5, noise(x * .22 + 9, y * .22, 3));
        c = mix(c, dirt_dark_ * .9, rut * (.22 + .12 * noise(x * 4, y * 4, 10)));
        c = c * (1 - .1 * smooth(-3, -7, here));
        // Dirt thrown up against the walls: loose, lighter and lumpy.
        const double berm = smooth(-1.1, -.15, edge);
        c = mix(c, dirt_loose_, berm * .55);
        // Slopes show the drier crust.
        c = mix(c, dirt_loose_, smooth(.25, .9, slope) * .35);
        // Fine grain and specks.
        const double g = hash(int(std::floor(x * 48)), int(std::floor(y * 48)), 7);
        c = c * (.9 + .2 * g);
        if (g > .985) c = mix(c, dirt_loose_ * 1.2, .8);
        else if (g < .012) c = mix(c, dirt_dark_ * .7, .8);
        rough = .55 + .5 * berm;
        // The start line: chequered, worn by the trucks.
        const double fx = road_.c[0].x;
        if (std::abs(x - fx) < .5 && (along < 3 || along > road_.length - 3)) {
            const bool white = (int(std::floor((x - fx) * 2)) + int(std::floor(y * 1.333))) & 1;
            const double worn = smooth(.1, .6, noise(x * 9, y * 9, 8)) * .35;
            c = mix(white ? line_white_ : line_black_, c, worn);
            rough = .15;
        }
        return c;
    }

    V land_colour(const Hit& p, double slope, double& rough) const {
        const double x = p.x, y = p.y;
        const double edge = f_.get(f_.edge, x, y);
        V c = mix(grass_, grass_light_, std::clamp(.5 + .5 * fbm(x * .3, y * .3, 21, 3), 0.0, 1.0));
        c = mix(c, grass_dry_, std::clamp(fbm(x * .12 + 4, y * .12, 22, 2), 0.0, 1.0) * .35);
        // Mown in stripes.
        const double stripe = std::sin((x + y * .6) * kPi / 1.6);
        c = c * (1 + .07 * stripe);
        // Blades: a lighter or darker green from one pixel to the next.
        c = c * (.78 + .44 * hash(int(std::floor(x * 64)), int(std::floor(y * 64)), 23));
        // Worn to dirt at the foot of the walls, and on steep sides.
        const double worn = std::max(smooth(kThick + .55, kThick + .05, edge) * (.7 + .3 * noise(x * 3, y * 3, 24)), smooth(.55, 1.1, slope));
        c = mix(c, dirt_ * (.95 + .1 * noise(x * 5, y * 5, 25)), worn);
        rough = .35 + .3 * worn;
        return c;
    }

    // How much of the place is a stone of a heap of rocks, 0 to 1.
    double stones(double x, double y, bool road) const {
        double most = 0;
        for (const Object& o : t_.objects) {
            if (o.kind != Object::Rocks) continue;
            const double dx = x - o.at.x, dy = y - o.at.y;
            if (std::hypot(dx, dy) > o.radius * 1.4) continue;
            const int s = int(o.at.x * 7 + o.at.y * 131), count = std::max(3, int(o.radius * o.radius * 1.6));
            for (int k = 0; k < count; ++k) {
                const double a = pick(s, k) * 2 * kPi, r = std::sqrt(pick(s + 1, k)) * o.radius;
                const double size = .45 + .5 * pick(s + 2, k);
                const double v = std::hypot(dx - std::cos(a) * r, dy - std::sin(a) * r) / size;
                most = std::max(most, smooth(1.0, .82, v));
            }
        }
        (void)road;
        return most;
    }

    V water(const Hit& p, double wet, V n, double& lit) const {
        lit = 1;
        // Ripples, and the sky in them.
        const double r = fbm(p.x * 6, p.y * 6, 71, 3);
        n = unit(V{fbm(p.x * 4 + 5, p.y * 4, 72, 2) * .06, r * .06, 1});
        const V eye = unit({.375, -1.1294, 1});
        const double nv = std::max(dot(n, eye), 0.0), fresnel = .03 + .97 * std::pow(1 - nv, 5);
        const V mirror = n * (2 * dot(n, eye)) - eye;
        const double glint = std::pow(std::max(dot(unit(mirror), sun_), 0.0), 300) * 6;
        // Blue, deeper in the middle, with a lighter band where it is shallow at the rim.
        const double deep = smooth(.02, .55, wet) * (.85 + .15 * r);
        V under = mix(shallow_, deep_, deep);
        under = mix(dirt_ * .8, under, smooth(0, .07, wet));  // the bottom shows through at the very edge
        lit = sunlit({Hit::Road, p.x, p.y, p.h, p.base, false}, {0, 0, 1});
        const V body = under * (sun_light_ * (sun_.z * lit) + sky_);
        // Bright ripples here and there, as the game's water sparkles.
        const double sparkle = smooth(.55, .8, fbm(p.x * 9, p.y * 9, 73, 2)) * .35;
        return body * (1 - fresnel) + sky_ * (fresnel * .9 + .02 + sparkle * .25) + sun_light_ * (glint * lit);
    }

    V stadium(const Hit& p) const {
        const bool back = p.y > kBack;
        const double d = back ? p.y - kBack : -p.x;
        const double along = back ? p.x : p.y;
        const V face = back ? V{0, -1, 0} : V{1, 0, 0};
        if (p.what == Hit::Stand) {
            V n = p.side ? face : V{0, 0, 1};
            V c = stand_top_;
            // Boards along it, in a few colours, under a white rail.
            if (p.side && kStand - p.h > 1.2) {
                static constexpr std::uint32_t kBoards[4] = {0xd02a20, 0xf2f2f2, 0x2050c8, 0xf0c020};
                const int b = int(std::floor(along / 3.5));
                c = albedo(kBoards[std::size_t(b & 3)], sun_light_ * std::max(sun_.z, 0.0) + sky_);
                if (along / 3.5 - b < .04) c = concrete_ * .5;
            }
            const double ndl = std::max(dot(n, sun_), 0.0), up = n.z * .5 + .5;
            return c * (sun_light_ * ndl + sky_ * up + bounce_ * (1 - up));
        }
        // Rows of people, each with a seat a quarter of a cell wide.
        const double row = std::floor((d - .5) * 2), in_row = (d - .5) * 2 - row;
        const double seat = along * 4;
        const int si = int(std::floor(seat)), ri = int(row);
        const double u = seat - si;
        V n = p.side ? face : V{0, 0, 1};
        V c = concrete_;
        const double here = hash(si, ri, back ? 81 : 82);
        if (here < .86 && std::abs(u - .5) < .32) {
            static constexpr std::uint32_t kShirts[10] = {0xd02020, 0xf0f0f0, 0x2040c0, 0xf0c020, 0x20a040,
                                                         0xe060a0, 0x202020, 0x60a0e0, 0xf08020, 0x8040a0};
            const int pick_shirt = int(hash(si, ri, 83) * 10);
            const std::uint32_t sh = kShirts[pick_shirt];
            const V flat = sun_light_ * std::max(sun_.z, 0.0) + sky_;
            c = mix(albedo(sh, flat), concrete_, .25);
            const bool head = p.side ? (p.h > p.base + 3 * (row + 1) - 1.1) : in_row > .55;
            if (head && std::abs(u - .5) < .22) c = albedo(hash(si, ri, 84) < .7 ? 0xe0b090 : 0x8a5a3a, flat);
            n = unit(n + V{(u - .5) * .8, 0, .3});
        }
        const double ndl = std::max(dot(n, sun_), 0.0), up = n.z * .5 + .5;
        const double shade = p.side ? .8 : 1;
        return c * (sun_light_ * (ndl * shade) + sky_ * up + bounce_ * (1 - up));
    }

    // How much sun reaches the place, 0-1: a soft edge to the shadows of walls and hills.
    double sunlit(const Hit& p, V n) const {
        if (dot(n, sun_) <= 0) return 0;
        V at{p.x * 8, p.y * 8, p.h};
        at = at + n * .35;
        double lit = 1;
        for (double t = .5; t < 160; t += .35 + t * .05) {
            const V q = at + sun_ * t;
            const double x = q.x / 8, y = q.y / 8;
            if (q.z > solid_high_ || x < 0 || y < 0 || x > t_.world || y > kCells) break;
            const double e = f_.get(f_.edge, x, y);
            const double top = e < 0 ? f_.get(f_.road, x, y) : e < kThick ? f_.get(wall_base_, x, y) + kWall : f_.get(f_.land, x, y);
            lit = std::min(lit, std::clamp(.5 + (q.z - top) / (.05 * t + .25), 0.0, 1.0));
            if (lit <= 0) break;
        }
        return lit;
    }

    void make_grids() {
        const std::size_t size = f_.edge.size();
        // The foot of the walls: the ground under them, smoothed over two cells so that a wall
        // runs level past a row of logs instead of going up and down with each one.
        wall_base_.resize(size);
        for (std::size_t q = 0; q < size; ++q) wall_base_[q] = std::max(f_.land[q], f_.road[q]);
        {
            constexpr int kR = 8;  // two cells across: a log every two cells evens out
            std::vector<float> line;
            for (int pass = 0; pass < 2; ++pass)
                for (const bool across : {true, false}) {
                    const int n = across ? f_.nx : f_.ny, m = across ? f_.ny : f_.nx;
                    line.resize(std::size_t(n));
                    for (int j = 0; j < m; ++j) {
                        auto at = [&](int i) { return across ? f_.at(i, j) : f_.at(j, i); };
                        for (int i = 0; i < n; ++i) line[std::size_t(i)] = wall_base_[at(i)];
                        for (int i = 0; i < n; ++i) {
                            double sum = 0;
                            for (int d = -kR; d <= kR; ++d)
                                sum += line[std::size_t(std::clamp(i + d, 0, n - 1))] * (std::abs(d) == kR ? .5 : 1);
                            wall_base_[at(i)] = float(sum / (2 * kR));
                        }
                    }
                }
        }
        // What stands at each point, walls and all, for shadows and the sky's light.
        solid_.resize(size);
        low_ = 0, ground_high_ = 0;
        for (std::size_t q = 0; q < size; ++q) {
            const double e = f_.edge[q];
            const double top = e < 0 ? f_.road[q] : e < kThick ? wall_base_[q] + kWall : f_.land[q];
            solid_[q] = float(top);
            low_ = std::min(low_, double(std::min(f_.road[q], f_.land[q])));
            ground_high_ = std::max(ground_high_, double(std::max(f_.road[q], f_.land[q])) + kWall + 1);
        }
        low_ -= 2;
        solid_high_ = ground_high_;
        high_ = std::max(kStand + 48, ground_high_);
        // The sky seen from each point: what stands round about hides some of it.
        ao_.assign(size, 1);
        constexpr int kDirs = 12;
        static constexpr int kSteps[8] = {1, 2, 3, 4, 6, 8, 12, 17};
        each_row(f_.ny, [&](int y) {
            for (int x = 0; x < f_.nx; ++x) {
                const double here = solid_[f_.at(x, y)];
                double hidden = 0;
                for (int k = 0; k < kDirs; ++k) {
                    const double a = 2 * kPi * (k + .5) / kDirs, dx = std::cos(a), dy = std::sin(a);
                    double most = 0;
                    for (const int s : kSteps) {
                        const int px = x + int(std::lround(dx * s)), py = y + int(std::lround(dy * s));
                        if (px < 0 || py < 0 || px >= f_.nx || py >= f_.ny) break;
                        most = std::max(most, (solid_[f_.at(px, py)] - here) / s);
                    }
                    hidden += most / std::sqrt(1 + most * most);
                }
                ao_[f_.at(x, y)] = float(std::clamp(1 - hidden / kDirs * 1.15, .15, 1.0));
            }
        });
        // Which block of its wall each point near one is in, as an angle: pi to a block.
        phase_sin_.assign(size, 0);
        phase_cos_.assign(size, 1);
        std::vector<float> near(size, 1e9f);
        for (const Pts& loop : wall_loops(f_)) {
            double length = 0;
            const Pts even = resample(loop, .1, length);
            const int count = wall_block_count(length);
            for (std::size_t i = 0; i < even.size(); ++i) {
                const double a = kPi * double(i) / double(even.size()) * count;
                const int cx = int(even[i].x * Field::kPer + .5), cy = int(even[i].y * Field::kPer + .5);
                for (int y = std::max(0, cy - 6); y <= std::min(f_.ny - 1, cy + 6); ++y)
                    for (int x = std::max(0, cx - 6); x <= std::min(f_.nx - 1, cx + 6); ++x) {
                        const float d = float(std::hypot(double(x) / Field::kPer - even[i].x, double(y) / Field::kPer - even[i].y));
                        const std::size_t q = f_.at(x, y);
                        if (d < near[q]) {
                            near[q] = d;
                            phase_sin_[q] = float(std::sin(a));
                            phase_cos_[q] = float(std::cos(a));
                        }
                    }
            }
        }
    }

    const TrackDesc& t_;
    const Road& road_;
    const Field& f_;
    V sun_, sun_light_, sky_, bounce_;
    double exposure_ = .62, saturation_ = 1.12;
    std::array<std::uint8_t, 1025> srgb_{};
    V dirt_, dirt_dark_, dirt_loose_, grass_, grass_light_, grass_dry_, red_, white_, stone_, mud_, shallow_, deep_, stand_top_, concrete_,
        line_white_, line_black_;
    std::vector<float> wall_base_, solid_, ao_, phase_sin_, phase_cos_;
    double low_ = 0, ground_high_ = 0, solid_high_ = 0, high_ = 0;
};

// The billboards and the starter's stand, as track_picture.cpp puts them, k times larger.
void draw_extras(const TrackDesc& t, const Road& road, const Field& f, int k, HdTrack& out) {
    auto put = [&](double x, double y, std::uint32_t c, double alpha = 1) {
        const int px = int(x), py = int(y);
        if (px < 0 || py < 0 || px >= out.w || py >= out.h) return;
        std::uint32_t& d = out.back[std::size_t(py) * std::size_t(out.w) + std::size_t(px)];
        auto ch = [&](int s) { return std::uint32_t(double(d >> s & 255) * (1 - alpha) + double(c >> s & 255) * alpha + .5) << s; };
        d = 0xff000000u | ch(16) | ch(8) | ch(0);
    };
    auto box = [&](double x0, double y0, double w, double h, std::uint32_t c) {
        for (int y = int(y0 * k); y < int((y0 + h) * k); ++y)
            for (int x = int(x0 * k); x < int((x0 + w) * k); ++x) put(x, y, c);
    };
    std::vector<Sign> signs = t.signs;
    std::stable_sort(signs.begin(), signs.end(), [](const Sign& a, const Sign& b) { return a.at.y > b.at.y; });
    for (const Sign& q : signs) {
        double bx, by;
        screen_of(q.at.x, q.at.y, f.get(f.land, q.at.x, q.at.y), bx, by);
        const double w = double(q.text.size()) * 6 + 7, x0 = std::floor(bx) - std::floor(w / 2), y0 = std::floor(by) - 17;
        // A shadow on the grass, the legs, the board with a darker rim.
        for (int y = int((y0 + 15) * k); y < int((y0 + 18) * k); ++y)
            for (int x = int((x0 - 2) * k); x < int((x0 + w - 3) * k); ++x) put(x, y, 0x000000, .28);
        box(x0 + 3, y0 + 12, .7, 5, 0x2a2a30), box(x0 + w - 4.7, y0 + 12, .7, 5, 0x2a2a30);
        box(x0, y0, w, 13, 0x1c2a6a);
        box(x0 + .5, y0 + .5, w - 1, 12, 0xf4f4f0);
        box(x0 + 1.2, y0 + 1.2, w - 2.4, 10.6, 0x2050c8);
        for (std::size_t i = 0; i < q.text.size(); ++i)
            for (int y = 0; y < 7; ++y)
                for (int x = 0; x < 5; ++x)
                    if (glyph(q.text[i])[y] & (0x10 >> x)) box(x0 + 4 + double(i) * 6 + x, y0 + 3 + y, 1, 1, 0xf8e040);
    }
    // The starter's stand, beside the line on the viewer's side.
    const double fx = road.c[0].x;
    double sx, sy;
    screen_of(fx, road.c[0].y - road.half[0] - .5, 0, sx, sy);
    const double x0 = std::floor(sx) - 6, y0 = std::floor(sy) - 6;
    for (int y = int((y0 + 17) * k); y < int((y0 + 19.5) * k); ++y)
        for (int x = int((x0 - 1) * k); x < int((x0 + 15) * k); ++x) put(x, y, 0x000000, .3);
    box(x0 + 1, y0 + 4, 1.2, 14, 0x707078), box(x0 + 9.8, y0 + 4, 1.2, 14, 0x707078);
    for (int r = 0; r < 4; ++r) box(x0 + 1, y0 + 6 + r * 3.2, 10, .8, 0x9a9aa2);
    box(x0, y0 + 2.5, 12, 1.6, 0x6a6a74);
    box(x0, y0, 12, 2.6, 0xf4f4f0);
    box(x0 + .5, y0 + .5, 11, 1.6, 0x2050c8);
}

} // namespace

bool draw_hd(const TrackDesc& t, int k, HdTrack& out, const HdLight& light) {
    if (t.path.size() < 3 || k < 1) return false;
    const Road road = make_road(t);
    if (road.c.empty()) return false;
    const Field f = make_field(t, road);
    const Painter paint(t, road, f, light);
    const int W = screen_width(t.world);
    out.w = W * k, out.h = 240 * k;
    const std::size_t size = std::size_t(out.w) * std::size_t(out.h);
    out.back.assign(size, 0xff000000u);
    out.height.assign(size, 0);
    out.sunlit.assign(size, 255);
    std::vector<std::uint8_t> what(size, 0);
    const double step = 1.0 / k;
    each_row(out.h, [&](int py) {
        for (int px = 0; px < out.w; ++px) {
            const Painter::Hit hit = paint.trace((px + .5) * step, (py + .5) * step);
            double lit = 1;
            const std::size_t i = std::size_t(py) * std::size_t(out.w) + std::size_t(px);
            out.back[i] = paint.display(paint.shade(hit, step, lit));
            out.height[i] = float(hit.h);
            out.sunlit[i] = std::uint8_t(std::lround(lit * 255));
            what[i] = std::uint8_t(hit.what * 2 + hit.side);
        }
    });
    // Where what is seen changes, four looks a pixel, for smooth edges.
    each_row(out.h, [&](int py) {
        for (int px = 0; px < out.w; ++px) {
            const std::size_t i = std::size_t(py) * std::size_t(out.w) + std::size_t(px);
            bool edge = false;
            for (const auto [dx, dy] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
                const int x = px + dx, y = py + dy;
                if (x < 0 || y < 0 || x >= out.w || y >= out.h) continue;
                const std::size_t j = std::size_t(y) * std::size_t(out.w) + std::size_t(x);
                if (what[j] != what[i] || std::abs(out.height[j] - out.height[i]) > 1.5f) edge = true;
            }
            if (!edge) continue;
            double r = 0, g = 0, b = 0;
            for (const auto [ox, oy] : {std::pair{.25, .25}, std::pair{.75, .25}, std::pair{.25, .75}, std::pair{.75, .75}}) {
                const Painter::Hit hit = paint.trace((px + ox) * step, (py + oy) * step);
                double lit = 1;
                const std::uint32_t c = paint.display(paint.shade(hit, step * .5, lit));
                r += c >> 16 & 255, g += c >> 8 & 255, b += c & 255;
            }
            out.back[i] = 0xff000000u | std::uint32_t(r / 4 + .5) << 16 | std::uint32_t(g / 4 + .5) << 8 | std::uint32_t(b / 4 + .5);
        }
    });
    paint.props(out, k);
    draw_extras(t, road, f, k, out);
    return true;
}

} // namespace offroad::track
