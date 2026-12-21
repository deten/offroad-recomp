#include "track/track_field.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <map>
#include <thread>

namespace offroad::track {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Corner {
    Point p;
    double half;
};

// Each drawn corner cut by `round` cells (less where the next corner is near) and bent: the
// straights stay straight, as the game's own roads are.
std::vector<Corner> bend(const TrackDesc& t) {
    const std::size_t n = t.path.size();
    std::vector<Corner> out;
    auto width = [&](std::size_t i) { return i < t.widths.size() && t.widths[i] > 0 ? t.widths[i] : t.half_width; };
    for (std::size_t i = 0; i < n; ++i) {
        const Point a = t.path[(i + n - 1) % n], b = t.path[i], c = t.path[(i + 1) % n];
        const double la = std::hypot(a.x - b.x, a.y - b.y), lc = std::hypot(c.x - b.x, c.y - b.y);
        const double cut = std::min({t.round, la * .48, lc * .48});
        if (la < 1e-6 || lc < 1e-6) continue;
        const Point p{b.x + (a.x - b.x) * cut / la, b.y + (a.y - b.y) * cut / la};
        const Point q{b.x + (c.x - b.x) * cut / lc, b.y + (c.y - b.y) * cut / lc};
        for (int k = 0; k <= 8; ++k) {
            const double s = k / 8.0, u = (1 - s) * (1 - s), v = 2 * s * (1 - s), w = s * s;
            out.push_back({{u * p.x + v * b.x + w * q.x, u * p.y + v * b.y + w * q.y}, width(i)});
        }
    }
    return out;
}

double along_height(const TrackDesc& t, double a) {
    double h = 0;
    for (const Feature& f : t.features) {
        if (f.kind == Feature::Bump) {
            const double d = std::abs(a - f.from);
            if (d < f.to) h += f.height * (1 - d / f.to);
        } else if (f.kind == Feature::Table) {
            h += std::clamp(std::min((a - f.from) / 3, (f.to - a) / 3), 0.0, 1.0) * f.height;
        } else if (f.kind == Feature::Whoops && f.from < a && a < f.to) {
            const double s = std::fmod(a - f.from, 2.0) / 2;  // a log every two cells
            h += f.height * (1 - std::abs(2 * s - 1));
        }
    }
    return h;
}

// What an object adds to the ground at a distance of q (1: its rim).
double object_height(const Object& o, double q) {
    switch (o.kind) {
        case Object::Mound: return q < 1 ? o.height * .5 * (1 + std::cos(kPi * std::pow(q, .85))) : 0;
        case Object::Hill: return q < 1 ? o.height * std::clamp((1 - q) / .45, 0.0, 1.0) : 0;
        case Object::Crater:
            if (q < .75) return o.height * (.35 - 1.35 * (1 - q / .75 * (q / .75)));
            return q < 1.15 ? o.height * .35 * (1.15 - q) / .4 : 0;
        case Object::Pool: return q < 1 ? -3 * std::min(1.0, (1 - q) * 4) : 0;
        default: return 0;
    }
}

// A repeatable number from 0 to 1 for a place.
double pick(int a, int b) {
    std::uint32_t h = std::uint32_t(a) * 374761393u + std::uint32_t(b) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return double((h ^ (h >> 16)) & 0xffffff) / double(0x1000000);
}

} // namespace

void each_row(int n, const std::function<void(int)>& row) {
    std::atomic<int> next{0};
    auto work = [&] {
        for (int i; (i = next++) < n;) row(i);
    };
    std::vector<std::thread> others;
    const int count = std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 6);
    for (int k = 1; k < count; ++k) others.emplace_back(work);
    work();
    for (std::thread& t : others) t.join();
}

const std::uint8_t* glyph(char c) {
    static const std::map<char, std::array<std::uint8_t, 7>> kFont = {
        {'A', {0x0e, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11}}, {'B', {0x1e, 0x11, 0x11, 0x1e, 0x11, 0x11, 0x1e}},
        {'C', {0x0e, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0e}}, {'D', {0x1e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1e}},
        {'E', {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f}}, {'F', {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x10}},
        {'G', {0x0e, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0f}}, {'H', {0x11, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11}},
        {'I', {0x0e, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0e}}, {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0c}},
        {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}}, {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1f}},
        {'M', {0x11, 0x1b, 0x15, 0x15, 0x11, 0x11, 0x11}}, {'N', {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11}},
        {'O', {0x0e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e}}, {'P', {0x1e, 0x11, 0x11, 0x1e, 0x10, 0x10, 0x10}},
        {'Q', {0x0e, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0d}}, {'R', {0x1e, 0x11, 0x11, 0x1e, 0x14, 0x12, 0x11}},
        {'S', {0x0f, 0x10, 0x10, 0x0e, 0x01, 0x01, 0x1e}}, {'T', {0x1f, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
        {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e}}, {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0a, 0x04}},
        {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0a}}, {'X', {0x11, 0x11, 0x0a, 0x04, 0x0a, 0x11, 0x11}},
        {'Y', {0x11, 0x11, 0x0a, 0x04, 0x04, 0x04, 0x04}}, {'Z', {0x1f, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1f}},
        {'0', {0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e}}, {'1', {0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e}},
        {'2', {0x0e, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1f}}, {'3', {0x1f, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0e}},
        {'4', {0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02}}, {'5', {0x1f, 0x10, 0x1e, 0x01, 0x01, 0x11, 0x0e}},
        {'6', {0x06, 0x08, 0x10, 0x1e, 0x11, 0x11, 0x0e}}, {'7', {0x1f, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
        {'8', {0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e}}, {'9', {0x0e, 0x11, 0x11, 0x0f, 0x01, 0x02, 0x0c}},
        {'-', {0x00, 0x00, 0x00, 0x1f, 0x00, 0x00, 0x00}}, {'!', {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}},
        {'\'', {0x04, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00}}, {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0c, 0x0c}},
        {'&', {0x0c, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0d}}, {' ', {0, 0, 0, 0, 0, 0, 0}},
    };
    const auto it = kFont.find(char(std::toupper(static_cast<unsigned char>(c))));
    return it == kFont.end() ? kFont.at(' ').data() : it->second.data();
}

Pts resample(const Pts& p, double step, double& length) {
    std::vector<double> at{0};
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Point a = p[i], b = p[(i + 1) % p.size()];
        at.push_back(at.back() + std::hypot(b.x - a.x, b.y - a.y));
    }
    length = at.back();
    const int n = std::max(1, int(length / step));
    Pts out;
    out.reserve(std::size_t(n));
    std::size_t j = 0;
    for (int i = 0; i < n; ++i) {
        const double s = double(i) * length / double(n);
        while (j + 1 < at.size() - 1 && at[j + 1] < s) ++j;
        const Point a = p[j], b = p[(j + 1) % p.size()];
        const double seg = at[j + 1] - at[j], u = seg > 0 ? (s - at[j]) / seg : 0;
        out.push_back({a.x + (b.x - a.x) * u, a.y + (b.y - a.y) * u});
    }
    return out;
}

Road make_road(const TrackDesc& t) {
    Road r;
    const std::vector<Corner> bent = bend(t);
    Pts p;
    for (const Corner& c : bent) p.push_back(c.p);
    if (p.size() < 3) return r;
    Pts c = resample(p, .25, r.length);
    std::size_t first = 0;
    double best = 1e18;
    for (std::size_t i = 0; i < c.size(); ++i) {
        const double d = std::hypot(c[i].x - t.start.x, c[i].y - t.start.y);
        if (d < best) best = d, first = i;
    }
    std::rotate(c.begin(), c.begin() + std::ptrdiff_t(first), c.end());
    const std::size_t n = c.size();
    r.ds = r.length / double(n);
    // The width goes evenly from one corner's to the next's.
    std::vector<double> at{0};
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Point a = p[i], b = p[(i + 1) % p.size()];
        at.push_back(at.back() + std::hypot(b.x - a.x, b.y - a.y));
    }
    for (std::size_t i = 0; i < n; ++i) {
        const double s = double((i + first) % n) * r.ds;
        const std::size_t j = std::size_t(std::clamp<std::ptrdiff_t>(std::upper_bound(at.begin(), at.end(), s) - at.begin() - 1, 0, std::ptrdiff_t(p.size()) - 1));
        const double seg = at[j + 1] - at[j], u = seg > 0 ? (s - at[j]) / seg : 0;
        r.half.push_back(bent[j].half * (1 - u) + bent[(j + 1) % bent.size()].half * u);
        const Point a = c[(i + n - 2) % n], b = c[(i + 2) % n];
        const double dx = b.x - a.x, dy = b.y - a.y, l = std::max(1e-9, std::hypot(dx, dy));
        r.tan.push_back({dx / l, dy / l});
        r.nor.push_back({-dy / l, dx / l});
    }
    r.c = std::move(c);
    return r;
}

float Field::get(const std::vector<float>& g, double x, double y) const {
    const double u = std::clamp(x * kPer, 0.0, nx - 1.001), v = std::clamp(y * kPer, 0.0, ny - 1.001);
    const int i = int(u), j = int(v);
    const float a = float(u - i), b = float(v - j);
    const float* p = &g[at(i, j)];
    return (p[0] * (1 - a) + p[1] * a) * (1 - b) + (p[nx] * (1 - a) + p[nx + 1] * a) * b;
}

// Strewn over the heap, a little smaller to the outside, and the same every time.
std::vector<Stone> stones_of(const Object& o) {
    std::vector<Stone> v;
    if (o.kind != Object::Rocks) return v;
    const int s = int(o.at.x * 7 + o.at.y * 131), count = std::max(3, int(o.radius * o.radius * 1.6));
    for (int k = 0; k < count; ++k) {
        const double a = pick(s, k) * 2 * kPi, r = std::sqrt(pick(s + 1, k)) * o.radius;
        v.push_back({std::cos(a) * r, std::sin(a) * r, .45 + .5 * pick(s + 2, k), o.height * (.5 + .5 * pick(s + 3, k))});
    }
    return v;
}

Field make_field(const TrackDesc& t, const Road& road) {
    Field f;
    f.nx = t.world * Field::kPer + 1;
    f.ny = kCells * Field::kPer + 1;
    const std::size_t size = std::size_t(f.nx) * std::size_t(f.ny);
    constexpr float kFar = 9;
    f.edge.assign(size, kFar);
    f.along.assign(size, 0);
    each_row(f.ny, [&](int y) {
        for (std::size_t i = 0; i < road.c.size(); ++i) {
            const double reach = road.half[i] + 3;
            const Point c = road.c[i];
            if (y < int((c.y - reach) * Field::kPer) || y > int((c.y + reach) * Field::kPer) + 1) continue;
            const int x0 = std::max(0, int((c.x - reach) * Field::kPer)), x1 = std::min(f.nx - 1, int((c.x + reach) * Field::kPer) + 1);
            for (int x = x0; x <= x1; ++x) {
                const double dx = double(x) / Field::kPer - c.x, dy = double(y) / Field::kPer - c.y;
                const float e = float(std::sqrt(dx * dx + dy * dy) - road.half[i]);
                const std::size_t q = f.at(x, y);
                if (e < f.edge[q]) {
                    f.edge[q] = e;
                    f.along[q] = float(double(i) * road.ds + std::clamp(dx * road.tan[i].x + dy * road.tan[i].y, -.125, .125));
                }
            }
        }
    });
    std::vector<std::vector<Stone>> stones;
    for (const Object& o : t.objects) stones.push_back(stones_of(o));
    f.road.assign(size, 0);
    f.land.assign(size, 0);
    f.wet.assign(size, -1);
    each_row(f.ny, [&](int y) {
        for (int x = 0; x < f.nx; ++x) {
            const std::size_t q = f.at(x, y);
            const double wx = double(x) / Field::kPer, wy = double(y) / Field::kPer;
            double land = 0, road_h = along_height(t, f.along[q]);
            for (std::size_t i = 0; i < t.objects.size(); ++i) {
                const Object& o = t.objects[i];
                const double dx = wx - o.at.x, dy = wy - o.at.y, d = std::hypot(dx, dy);
                if (d > o.radius * 1.4) continue;
                double h = 0;
                if (o.kind == Object::Rocks) {
                    for (const Stone& stone : stones[i])
                        if (const double v = stone.away(dx, dy); v < 1) h = std::max(h, stone.tall * (1 - v * v));
                } else {
                    // An uneven rim: no two are the same shape.
                    const double a = std::atan2(dy, dx), s = o.at.x + 3 * o.at.y;
                    const double rim = o.kind == Object::Hill ? 1 : 1 + .10 * std::sin(2 * a + s) + .06 * std::sin(5 * a + 2 * s);
                    h = object_height(o, d / (o.radius * rim));
                    if (o.kind == Object::Pool) f.wet[q] = std::max(f.wet[q], float(1 - d / (o.radius * rim * .88)));
                }
                road_h += h;
                land += h;
            }
            for (const Feature& w : t.features)
                if (w.kind == Feature::Water && w.from < f.along[q] && f.along[q] < w.to)
                    f.wet[q] = std::max(f.wet[q], float(std::min({f.along[q] - w.from, w.to - f.along[q], -double(f.edge[q])}) * .5));
            f.road[q] = float(std::clamp(road_h, -40.0, 45.0));
            f.land[q] = float(std::clamp(land, -100.0, 150.0));  // however many hills are piled up
        }
    });
    return f;
}

} // namespace offroad::track
