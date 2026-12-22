#include "track/custom_track.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <sstream>

#include "track/track_field.h"

namespace offroad::track {

namespace {

int round_even(double v) { return int(std::nearbyint(v)); }

// --- the ground ---------------------------------------------------------------------------

using Surface = std::array<std::uint8_t, 4>;
constexpr int kSteepest = 0x26;  // a surface whose Z is below this is a wall

// A plane through three points (x, y in units 0-8 across the cell, height), as the game keeps
// it: the normal's X, Y and Z, length 127, and the height at the cell's near left corner.
Surface plane(std::array<double, 3> a, std::array<double, 3> b, std::array<double, 3> c) {
    const double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
    const double vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
    double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    if (nz <= 0) nx = -nx, ny = -ny, nz = -nz;
    const double l = std::sqrt(nx * nx + ny * ny + nz * nz);
    nx /= l, ny /= l, nz /= l;
    const double h0 = a[2] + (a[0] * nx + a[1] * ny) / nz;
    const int kx = round_even(nx * 127), ky = round_even(ny * 127), kz = std::max(1, round_even(nz * 127));
    return {std::uint8_t(kx & 255), std::uint8_t(ky & 255), std::uint8_t(kz),
            std::uint8_t(std::clamp(round_even(h0), -128, 127) & 255)};
}

// --- writing it into the ROM copy ---------------------------------------------------------

class Patcher {
public:
    explicit Patcher(std::vector<RomPatch>& out) : out_(out) {}
    // An address the master sees in bank 0 (or fixed), or in `bank`, as an offset in its ROM.
    static std::uint32_t offset(std::uint32_t a, int bank = 0) {
        static constexpr std::uint32_t kBank[8] = {0x02000, 0x02000, 0x10000, 0x18000, 0x20000, 0x28000, 0x30000, 0x38000};
        return a < 0x2000 || a >= 0xa000 ? a : a - 0x2000 + kBank[bank];
    }
    void put(std::uint32_t a, std::vector<std::uint8_t> b, int bank = 0) { out_.push_back({false, offset(a, bank), std::move(b)}); }
    void word(std::uint32_t a, int v) { put(a, {std::uint8_t(v & 255), std::uint8_t((v >> 8) & 255)}); }
    // A table of 16: the layout's entry and its reverse's.
    void both(std::uint32_t table, int v) {
        word(table + 2 * kSlot, v);
        word(table + 2 * (kSlot + 8), v);
    }
    // Unused ROM: from D200 in the fixed part, and from 8FF4 in bank 0 (research 20.1).
    int fresh(const std::vector<std::uint8_t>& b) { return take(high_, 0xe000, b); }
    int fresh_low(const std::vector<std::uint8_t>& b) { return take(low_, 0xa000, b); }
    bool full() const { return full_; }

private:
    int take(std::uint32_t& at, std::uint32_t end, const std::vector<std::uint8_t>& b) {
        const std::uint32_t a = at;
        if (a + b.size() > end) {
            full_ = true;
            return int(a);
        }
        put(a, b);
        at += std::uint32_t(b.size());
        return int(a);
    }
    std::vector<RomPatch>& out_;
    std::uint32_t high_ = 0xd200, low_ = 0x8ff4;
    bool full_ = false;
};

// --- walls at any angle -------------------------------------------------------------------

// Z80 code put together with labels, so that no jump is counted by hand.
class Code {
public:
    explicit Code(int at) : at_(at) {}
    Code& op(std::initializer_list<int> b) {
        for (const int v : b) bytes_.push_back(std::uint8_t(v));
        return *this;
    }
    Code& label(const char* name) { return labels_[name] = int(bytes_.size()), *this; }
    Code& near(int opcode, const char* to) { return refs_.push_back({bytes_.size() + 1, to, true}), op({opcode, 0}); }      // jr
    Code& far(int opcode, const char* to) { return refs_.push_back({bytes_.size() + 1, to, false}), op({opcode, 0, 0}); }  // jp, call, ld hl
    std::vector<std::uint8_t> done() {
        for (const Ref& r : refs_) {
            const int to = labels_.at(r.to);
            if (r.near) {
                bytes_[r.at] = std::uint8_t(to - int(r.at) - 1);
            } else {
                bytes_[r.at] = std::uint8_t((at_ + to) & 255);
                bytes_[r.at + 1] = std::uint8_t((at_ + to) >> 8);
            }
        }
        return bytes_;
    }
    int address(const char* name) const { return at_ + labels_.at(name); }

private:
    struct Ref {
        std::size_t at;
        std::string to;
        bool near;
    };
    int at_;
    std::vector<std::uint8_t> bytes_;
    std::map<std::string, int> labels_;
    std::vector<Ref> refs_;
};

// The game's answer to a wall (BC44) knows eight directions: it rounds the wall's slope to one,
// puts the truck at the edge or the diagonal of the cell, and turns it to run that way. Along a
// wall at any other angle, or round a bend, a truck is thrown about. This, in its place for a
// custom track, takes the wall's own direction, and the code that turns the truck (BDAB) works
// with that as it is: out from the wall an eighth of a cell at a time, which the game repeats
// until the truck is clear, and the angle, 256 to the turn, in B. B and C hold the surface's X
// and Y, 126 long.
Code wall_code(int at) {
    Code c(at);
    c.label("met").op({0x3a, 0x3e, 0xe7, 0xb7});      // ld a,($e73e); or a: met a wall already, this time?
    c.near(0x20, "wall");                             // jr nz,wall: then no second sound
    c.op({0xf5, 0xc5, 0xe5, 0xdd, 0xe5});             // push af; push bc; push hl; push ix
    c.op({0xc3, 0x49, 0xbc});                         // jp $bc49: the game's, with the sound; it ends at BCAD
    c.label("wall").op({0x2a, 0x88, 0xe6, 0x78});     // ld hl,($e688); ld a,b: the truck's X
    c.far(0xcd, "step").op({0x22, 0x88, 0xe6});       // call step; ld ($e688),hl
    c.op({0x2a, 0x8a, 0xe6, 0x79});                   // ld hl,($e68a); ld a,c: its Y
    c.far(0xcd, "step").op({0x22, 0x8a, 0xe6});       // call step; ld ($e68a),hl
    c.op({0x78, 0xb7}).far(0xf2, "x").op({0xed, 0x44});  // ld a,b; or a; jp p,x; neg
    c.label("x").op({0x57, 0x79, 0xb7});              // ld d,a; ld a,c; or a
    c.far(0xf2, "y").op({0xed, 0x44});                // jp p,y; neg
    c.label("y").op({0xba}).near(0x38, "flat");       // cp d; jr c,flat
    c.op({0x7a}).far(0xcd, "angle");                  // ld a,d; call angle
    c.op({0xed, 0x44, 0xc6, 0x40}).near(0x18, "half");  // neg; add a,$40; jr half
    c.label("flat").far(0xcd, "angle");               // call angle
    c.label("half").op({0xcb, 0x78}).near(0x28, "side");  // bit 7,b; jr z,side
    c.op({0xed, 0x44, 0xc6, 0x80});                   // neg; add a,$80
    c.label("side").op({0xcb, 0x79}).near(0x28, "out");   // bit 7,c; jr z,out
    c.op({0xed, 0x44});                               // neg
    c.label("out").op({0x47, 0xc3, 0xab, 0xbd});      // ld b,a; jp $bdab
    c.label("step").op({0xcb, 0x2f, 0xcb, 0x2f, 0x5f, 0x87, 0x9f, 0x57, 0x19, 0xc9});  // sra a; sra a; hl += a, signed; ret
    c.label("angle").far(0x21, "table").op({0x85, 0x6f});  // ld hl,table; add a,l; ld l,a
    c.near(0x30, "read").op({0x24});                  // jr nc,read; inc h
    c.label("read").op({0x7e, 0xc9}).label("table");  // ld a,(hl); ret; then the angle for each sine
    for (int i = 0; i < 128; ++i) c.op({std::min(32, round_even(std::asin(std::min(1.0, i / 126.0)) / 6.283185307 * 256))});
    return c;
}

std::vector<std::uint8_t> le16(const std::vector<int>& v) {
    std::vector<std::uint8_t> b;
    for (const int q : v) b.push_back(std::uint8_t(q & 255)), b.push_back(std::uint8_t((q >> 8) & 255));
    return b;
}

// --- the lap board and the name --------------------------------------------------------------

struct Rng {
    std::uint64_t s;
    double next() {
        s ^= s << 13, s ^= s >> 7, s ^= s << 17;
        return double(s >> 11) / double(1ull << 53);
    }
};

// The freest 71 by 46 piece of the screen, for the lap board and the name under it: in the
// part of a wide screen the game draws itself, its first 320 pixels.
void board_place(const std::vector<std::uint8_t>& kind, int W, int& bx, int& by) {
    constexpr int H = 240;
    std::vector<int> sum(std::size_t(W + 1) * (H + 1), 0);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            sum[std::size_t(y + 1) * (W + 1) + std::size_t(x + 1)] = (kind[std::size_t(y) * W + std::size_t(x)] >= 2) +
                sum[std::size_t(y) * (W + 1) + std::size_t(x + 1)] + sum[std::size_t(y + 1) * (W + 1) + std::size_t(x)] -
                sum[std::size_t(y) * (W + 1) + std::size_t(x)];
    // How far each pixel is from the road (a two-pass chamfer distance).
    std::vector<float> far(std::size_t(W) * H, 1e9f);
    for (std::size_t i = 0; i < far.size(); ++i)
        if (kind[i] >= 2) far[i] = 0;
    for (int pass = 0; pass < 2; ++pass)
        for (int k = 0; k < W * H; ++k) {
            const int i = pass ? W * H - 1 - k : k, x = i % W, y = i / W, s = pass ? 1 : -1;
            auto from = [&](int dx, int dy, float c) {
                const int xx = x + dx * s, yy = y + dy * s;
                if (xx >= 0 && yy >= 0 && xx < W && yy < H) far[std::size_t(i)] = std::min(far[std::size_t(i)], far[std::size_t(yy * W + xx)] + c);
            };
            from(-1, 0, 1), from(0, -1, 1), from(-1, -1, 1.414f), from(1, -1, 1.414f);
        }
    long best_n = -1;
    float best_far = 0;
    bx = 2, by = 3;
    for (int y = 3; y < H - 46; ++y)
        for (int x = 2; x < std::min(W, 320) - 74; x += 2) {  // the board is drawn with a gap at odd places
            auto at = [&](int xx, int yy) { return sum[std::size_t(yy) * (W + 1) + std::size_t(xx)]; };
            const long n = at(x + 72, y + 46) - at(x + 72, y) - at(x, y + 46) + at(x, y);
            const float f = far[std::size_t(y + 20) * W + std::size_t(x + 36)];
            if (best_n < 0 || n < best_n || (n == best_n && f > best_far)) best_n = n, best_far = f, bx = x, by = y;
        }
}

// The track's name as a sprite in the slave's ROM, as the game's own names are: red letters
// edged in black, 13 lines (research 20.2), placed by its middle. Returns its width.
constexpr int kNameRows = 13;
int name_sprite(const std::string& name, std::vector<RomPatch>& out) {
    constexpr int kRows = kNameRows, kAt = 0x4010;  // the sprite's address in the slave's bank 0, which is empty
    static constexpr int kRowOf[11] = {0, 1, 1, 2, 3, 3, 4, 5, 5, 6, 6};  // 7 lines drawn on 11
    constexpr int kPitch = 7;  // a letter is 6 pixels, its strokes 2 wide
    int w = int(name.size()) * kPitch - (name.empty() ? 0 : 1) + 4;
    w += w % 2;
    std::vector<std::uint8_t> ink(std::size_t(w) * kRows, 0);
    for (std::size_t i = 0; i < name.size(); ++i) {
        const std::uint8_t* g = glyph(name[i]);
        for (int r = 0; r < 11; ++r)
            for (int c = 0; c < 5; ++c)
                if (g[kRowOf[r]] & (0x10 >> c))
                    for (int k = 0; k < 2; ++k) ink[std::size_t(r + 1) * std::size_t(w) + std::size_t(2 + int(i) * kPitch + c + k)] = 1;
    }
    std::vector<std::uint8_t> pen(ink.size(), 0);
    for (int y = 0; y < kRows; ++y)
        for (int x = 0; x < w; ++x) {
            bool edge = false;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int xx = x + dx, yy = y + dy;
                    edge = edge || (xx >= 0 && yy >= 0 && xx < w && yy < kRows && ink[std::size_t(yy * w + xx)]);
                }
            pen[std::size_t(y * w + x)] = ink[std::size_t(y * w + x)] ? 9 : edge ? 1 : 0;
        }
    // Two copies, the second a pixel to the right, for odd and even screen places; two pixels a byte.
    auto pack = [&](int shift) {
        const int cw = w + 2 * shift;
        std::vector<std::uint8_t> b;
        for (int y = 0; y < kRows; ++y)
            for (int x = 0; x < cw; x += 2) {
                auto px = [&](int xx) { xx -= shift; return xx >= 0 && xx < w ? pen[std::size_t(y * w + xx)] : std::uint8_t(0); };
                b.push_back(std::uint8_t(px(x) << 4 | px(x + 1)));
            }
        return std::pair{b, cw / 2};
    };
    const auto [even, even_w] = pack(0);
    const auto [odd, odd_w] = pack(1);
    const int e0 = kAt + 16, o0 = e0 + int(even.size());
    // The header: 4 as the game's own have it, the middle across, the two copies, the top and
    // the height.
    std::vector<std::uint8_t> head = {4, std::uint8_t(w / 2), std::uint8_t(e0 & 255), std::uint8_t(e0 >> 8), std::uint8_t(even_w),
                                      std::uint8_t(o0 & 255), std::uint8_t(o0 >> 8), std::uint8_t(odd_w), 0, kRows, 0, 0, 0, 0, 0, 0};
    head.insert(head.end(), even.begin(), even.end());
    head.insert(head.end(), odd.begin(), odd.end());
    constexpr std::uint32_t kBank0 = 0x10000 - 0x4000;
    out.push_back({true, kBank0 + kAt, std::move(head)});
    return w;
}

std::uint32_t fnv(std::uint32_t h, const void* p, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) h = (h ^ static_cast<const std::uint8_t*>(p)[i]) * 16777619u;
    return h;
}

} // namespace

// --- building ----------------------------------------------------------------------------

bool build(const TrackDesc& t, BuiltTrack& out, std::string* error, Point* where) {
    Field field;
    return build(t, out, field, error, where);
}

bool build(const TrackDesc& t, BuiltTrack& out, Field& field, std::string* error, Point* where) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    auto fail_at = [&](const Point& p, const std::string& why) {
        if (where) *where = p;
        return fail(why);
    };
    out = BuiltTrack{};
    out.desc = t;
    if (t.path.size() < 3) return fail("the road needs at least three corners");
    if (t.world != kCells && t.world != kWideCells) return fail("the world is 44 or 62 cells across");
    const int WX = t.world, WY = kCells, PW = screen_width(t.world);
    out.world = WX;
    out.screen_w = PW;
    for (const Point& p : t.path)
        if (p.x < 0 || p.y < 0 || p.x > WX || p.y > WY) return fail_at(p, "a corner is off the world");
    std::vector<double> widths = t.widths;
    widths.push_back(t.half_width);
    for (const double w : widths) {
        if (w != 0 && w < 2.5) return fail("the road is too narrow: no truck gets round");
        if (w > 8) return fail("the road is too wide");
    }
    const Road road = make_road(t);
    if (road.length > 250) return fail("the lap is too long: at most 250 cells");
    if (road.length < 40) return fail("the lap is too short");
    const std::size_t n = road.c.size();
    const double half = road.half[0];  // at the start line
    field = make_field(t, road);
    // The game's picture doesn't scroll: the screen shows a slanted piece of the world, and
    // all of the road and its barriers must be in it.
    for (std::size_t i = 0; i < n; ++i)
        for (const double s : {road.half[i] + .4, -(road.half[i] + .4)}) {
            double sx, sy;
            const double x = road.c[i].x + road.nor[i].x * s, y = road.c[i].y + road.nor[i].y * s;
            screen_of(x, y, field.get(field.road, x, y), sx, sy);
            if (sx < 1 || sx > PW - 1 || sy < 2 || sy > 239) return fail_at({x, y}, "part of the road is off the screen");
        }

    // The game keeps trucks to 1..world-1 across and 1..44 away, wherever the road goes. A road
    // that runs a little past that has its walls inside it (below); more, and part of it would be
    // out of reach.
    for (std::size_t i = 0; i < n; ++i)
        for (const double s : {road.half[i], -road.half[i]}) {
            const double x = road.c[i].x + road.nor[i].x * s, y = road.c[i].y + road.nor[i].y * s;
            if (std::max({1 - x, x - (WX - 1), 1 - y, y - WY}) <= .75) continue;
            std::size_t near = 0;
            double best = 1e18;
            for (std::size_t q = 0; q < t.path.size(); ++q)
                if (const double d = std::hypot(t.path[q].x - x, t.path[q].y - y); d < best) best = d, near = q;
            return fail_at({std::clamp(x, 0.0, double(WX)), std::clamp(y, 0.0, double(WY))},
                           "the road at corner " + std::to_string(near + 1) + " runs past where trucks can go");
        }

    // The lap zones: about six cells of road each, the box round that piece of road; the
    // last a strip on the line.
    struct Zone { int x0, x1, y0, y1, kind; double length; };
    std::vector<Zone> zones;
    const double strip = 1.0;
    const int k = std::max(8, round_even((road.length - strip) / 6));
    std::vector<double> cut;
    for (int i = 0; i <= k; ++i) cut.push_back((road.length - strip) * i / k);
    for (int z = 0; z < k; ++z) {
        const double a = cut[std::size_t(z)], b = cut[std::size_t(z + 1)];
        const int i0 = int(a / road.ds), i1 = std::min(int(n), int(std::ceil(b / road.ds)) + 1);
        double lx = 1e9, ly = 1e9, hx = -1e9, hy = -1e9;
        for (int i = i0; i < i1; ++i)
            for (const double s : {road.half[std::size_t(i)] + 1, -(road.half[std::size_t(i)] + 1)}) {
                const double x = road.c[std::size_t(i)].x + road.nor[std::size_t(i)].x * s, y = road.c[std::size_t(i)].y + road.nor[std::size_t(i)].y * s;
                lx = std::min(lx, x), ly = std::min(ly, y), hx = std::max(hx, x), hy = std::max(hy, y);
            }
        Zone q{int(std::clamp(std::floor(lx), 0.0, WX - 1.0)), int(std::clamp(std::ceil(hx), 1.0, double(WX))),
               int(std::clamp(std::floor(ly), 0.0, WY - 1.0)), int(std::clamp(std::ceil(hy), 1.0, double(WY))), 0, b - a};
        const Point d{road.c[std::size_t(i1 - 1)].x - road.c[std::size_t(i0)].x, road.c[std::size_t(i1 - 1)].y - road.c[std::size_t(i0)].y};
        const double ax = std::abs(d.x), ay = std::abs(d.y);
        const bool px = d.x >= 0, py = d.y >= 0;
        if (ay < .45 * ax) q.kind = px ? 0 : 2;
        else if (ax < .45 * ay) q.kind = py ? 1 : 3;
        else {
            const Point t0 = road.tan[std::size_t(i0)];
            const bool first_x = std::abs(t0.x) >= std::abs(t0.y);
            static const std::map<std::array<int, 3>, int> kCorner = {{{1, 1, 1}, 4}, {{0, 0, 1}, 5}, {{1, 0, 0}, 6}, {{0, 1, 0}, 7},
                                                                      {{1, 1, 0}, 8}, {{0, 0, 0}, 9}, {{1, 0, 1}, 10}, {{0, 1, 1}, 11}};
            q.kind = kCorner.at({int(first_x), int(px), int(py)});
        }
        zones.push_back(q);
    }
    const bool east = road.tan[0].x > 0;
    if (std::abs(road.tan[0].y) > .2) return fail_at(road.c[0], "the start line needs a straight across the screen");
    const double fx = road.c[0].x;
    for (const double back : {-1.0, 0.0, 1.5, 3.0, 4.0})  // where the trucks wait
        for (const double side : {-1.3, 0.0, 1.3}) {
            const Point p{fx - (east ? back : -back), road.c[0].y + side};
            if (std::abs(field.get(field.road, p.x, p.y)) > 1.5 || field.get(field.wet, p.x, p.y) > 0)
                return fail_at(p, "the trucks wait here: keep the start line level and dry");
        }
    {
        const int y0 = int(std::max(0.0, std::floor(road.c[0].y - half - 1))), y1 = int(std::min(double(WY), std::ceil(road.c[0].y + half + 1)));
        const int rx = round_even(fx);
        zones.push_back(east ? Zone{rx - 1, rx, y0, y1, 0, 1} : Zone{rx, rx + 1, y0, y1, 2, 1});
    }
    out.zones = int(zones.size());
    out.lap = road.length;

    // The ground: the corners of every cell, the road's heights and walls round it.
    const int V = WX + 1, VY = WY + 1;  // corners across and away
    std::vector<double> h(std::size_t(V) * VY, 0);
    for (int y = 0; y < VY; ++y)
        for (int x = 0; x < V; ++x) {
            const std::size_t i = std::size_t(y * V + x), q = field.at(x * Field::kPer, y * Field::kPer);
            h[i] = std::nearbyint(field.road[q]);
        }

    // A wall leans the way the drawn one faces, to the nearest of 128 directions: out of it is
    // toward the nearest of the road.
    auto wall = [&](double x, double y) {
        double best = 1e18, ax = 1, ay = 0;
        for (std::size_t i = 0; i < road.c.size(); ++i) {
            const double dx = road.c[i].x - x, dy = road.c[i].y - y, d = std::sqrt(dx * dx + dy * dy) - road.half[i];
            if (d < best) best = d, ax = dx, ay = dy;
        }
        const double a = std::nearbyint(std::atan2(ay, ax) / 6.283185307 * 128) * 6.283185307 / 128;
        return Surface{std::uint8_t(round_even(std::cos(a) * 126) & 255), std::uint8_t(round_even(std::sin(a) * 126) & 255), 16, 64};
    };

    // Each cell a surface, or four, a quarter each: where its corners don't lie in a plane, and
    // along a wall, which follows the drawn one to the quarter. However thin a wall is, a truck
    // can't be pushed to and fro in it for ever: each step out of it is one nearer the road.
    std::vector<std::vector<Surface>> cells;
    for (int y = 0; y < WY; ++y)
        for (int x = 0; x < WX; ++x) {
            const double c0 = h[std::size_t(y * V + x)], c1 = h[std::size_t(y * V + x + 1)], c2 = h[std::size_t((y + 1) * V + x)], c3 = h[std::size_t((y + 1) * V + x + 1)];
            const std::size_t mid = field.at(x * Field::kPer + Field::kPer / 2, y * Field::kPer + Field::kPer / 2);
            const bool water = field.edge[mid] < 0 && field.wet[mid] > 0;
            std::vector<Surface> s;
            static constexpr Point kQuarter[4] = {{.5, 1 / 6.0}, {5 / 6.0, .5}, {1 / 6.0, .5}, {.5, 5 / 6.0}};
            bool off[4];
            int walls = 0;
            for (int q = 0; q < 4; ++q) {
                const double px = x + kQuarter[q].x, py = y + kQuarter[q].y;
                off[q] = px < 1 || px > WX - 1 || py < 1 || py > WY - .5 || field.get(field.edge, px, py) > 0;
                walls += off[q];
            }
            if (walls == 4 && field.get(field.edge, x + .5, y + .5) > 1.5) {
                s.push_back(wall(x + .5, y + .5));
            } else if (std::abs(c0 + c3 - c1 - c2) < .01 && !walls) {
                s.push_back(plane({0, 0, c0}, {8, 0, c1}, {0, 8, c2}));
            } else {
                const std::array<double, 3> m{4, 4, (c0 + c1 + c2 + c3) / 4}, A{0, 0, c0}, B{8, 0, c1}, C{0, 8, c2}, D{8, 8, c3};
                s = {plane(A, B, m), plane(B, D, m), plane(A, C, m), plane(C, D, m)};
            }
            for (std::size_t q = 0; q < s.size(); ++q) {
                if (walls == 4 && s.size() == 1) break;
                if (off[q] && walls) {
                    s[q] = wall(x + kQuarter[q].x, y + kQuarter[q].y);
                    continue;
                }
                if (s[q][2] < kSteepest) {  // steeper than this is a wall to the game: the road never is
                    const double nx = std::int8_t(s[q][0]), ny = std::int8_t(s[q][1]), flat = std::sqrt(127. * 127 - kSteepest * kSteepest) / std::hypot(nx, ny);
                    s[q][0] = std::uint8_t(int(nx * flat) & 255), s[q][1] = std::uint8_t(int(ny * flat) & 255), s[q][2] = kSteepest;
                }
                s[q][2] |= water ? 128 : 0;
            }
            cells.push_back(std::move(s));
        }

    // The ground's bytes: the grid of addresses; then, for split cells, tables of four
    // addresses (8 bytes, on 8); then the surfaces (4 bytes).
    constexpr std::uint32_t kBase = 0x2000;
    std::set<std::array<Surface, 4>> quads;
    std::set<Surface> surfaces;
    for (const auto& c : cells) {
        for (const Surface& s : c) surfaces.insert(s);
        if (c.size() == 4) quads.insert({c[0], c[1], c[2], c[3]});
    }
    const std::uint32_t q0 = (kBase + std::uint32_t(WX * WY * 2) + 7) & ~7u, r0 = q0 + 8 * std::uint32_t(quads.size());
    std::map<Surface, std::uint32_t> at_s;
    std::map<std::array<Surface, 4>, std::uint32_t> at_q;
    {
        std::uint32_t a = r0;
        for (const Surface& s : surfaces) at_s[s] = a, a += 4;
        a = q0;
        for (const auto& q : quads) at_q[q] = a, a += 8;
    }
    std::vector<std::uint8_t> bytes;
    for (const auto& c : cells) {
        const std::uint32_t a = c.size() == 4 ? at_q[{c[0], c[1], c[2], c[3]}] | 1 : at_s[c[0]];
        bytes.push_back(std::uint8_t(a & 255)), bytes.push_back(std::uint8_t(a >> 8));
    }
    bytes.resize(q0 - kBase, 0);
    for (const auto& q : quads)
        for (const Surface& s : q) bytes.push_back(std::uint8_t(at_s[s] & 255)), bytes.push_back(std::uint8_t(at_s[s] >> 8));
    for (const Surface& s : surfaces) bytes.insert(bytes.end(), s.begin(), s.end());
    out.terrain_bytes = int(bytes.size());
    if (bytes.size() > 0x978c - kBase) return fail("the ground is too detailed to fit; use fewer bumps");

    Patcher p(out.patches);
    {
        const int at = 0xd200;  // the first of the unused ROM
        Code c = wall_code(at);
        const std::vector<std::uint8_t> code = c.done();
        p.fresh(code);
        const int met = c.address("met"), wall_at = c.address("wall");
        p.put(0xbc44, {0xc3, std::uint8_t(met & 255), std::uint8_t(met >> 8)});
        p.put(0xbcad, {0xc3, std::uint8_t(wall_at & 255), std::uint8_t(wall_at >> 8)});
        for (std::uint32_t i = 0; i < 3; ++i) out.code_bytes.push_back(0xbc44 + i), out.code_bytes.push_back(0xbcad + i);
        for (std::uint32_t i = 0; i < code.size(); ++i) out.code_bytes.push_back(std::uint32_t(at) + i);
    }
    if (WX != kCells) {
        // The world's rows (A400: where each starts in the ground's grid), and the edges the
        // physics stops a truck at, in the code: X from 1 to 43 cells becomes 1 to WX - 1.
        std::vector<int> rows;
        for (int y = 0; y < WY; ++y) rows.push_back(WX * y);
        p.put(0xa400, le16(rows));
        p.put(0xb565, {std::uint8_t(WX - 1)});
        p.put(0xb56b, {std::uint8_t(WX - 2)});
        out.code_bytes.insert(out.code_bytes.end(), {0xb565, 0xb56b});
    }
    p.word(0x531e + 2 * kSlot, int(kBase));
    p.put(0x54c2 + kSlot, {7});
    p.put(kBase, std::move(bytes), 7);

    {
        std::vector<std::uint8_t> z;
        double prog = 0;
        for (std::size_t i = 0; i < zones.size(); ++i) {
            const Zone& q = zones[i];
            z.insert(z.end(), {std::uint8_t(q.x0), std::uint8_t(q.x1), std::uint8_t(q.y0), std::uint8_t(q.y1), std::uint8_t(round_even(prog)),
                               std::uint8_t(q.kind > 3 ? round_even(q.length) : 0), std::uint8_t(q.kind | (i + 1 == zones.size() ? 128 : 0))});
            prog += q.length;
        }
        p.both(0xa8f4, p.fresh(z));
    }
    {
        // The computer trucks' line: cells to steer for, zone by zone, then back to the start.
        constexpr std::uint32_t kLine = 0x8ff4;
        std::vector<std::uint8_t> s = {0x84, 0x7f, 0x83, 0x28};
        for (int q = 0; q < k; ++q) {
            std::vector<std::uint8_t> pts;
            for (double v = cut[std::size_t(q)] + 1; v < cut[std::size_t(q + 1)]; v += 3) {
                const Point c = road.c[std::size_t(int(v / road.ds)) % n];
                pts.push_back(std::uint8_t(std::clamp(int(std::floor(c.x)), 1, WX - 2)));
                pts.push_back(std::uint8_t(std::clamp(int(std::floor(c.y)), 1, WY - 2)));
            }
            if (pts.empty()) continue;
            s.insert(s.end(), {0x80, std::uint8_t(std::max(0, q - 1)), std::uint8_t(q)});
            s.insert(s.end(), pts.begin(), pts.end());
            s.insert(s.end(), {0x82, 0, 0});
        }
        const int go = int(kLine) + 4;
        s.insert(s.end(), {0x81, std::uint8_t(go & 255), std::uint8_t(go >> 8), 0x87});
        p.both(0x7b02, p.fresh_low(s));
    }
    {
        const double sg = east ? 1 : -1, gx = round_even(fx) - sg * .5, gy = road.c[0].y;
        const Point grid[4] = {{gx, gy + 1.3}, {gx, gy - 1.3}, {gx - sg * 2.5, gy + 1.3}, {gx - sg * 2.5, gy - 1.3}};
        std::vector<int> xs, ys;
        for (const Point& g : grid) xs.push_back(int(std::nearbyint(g.x * 256))), ys.push_back(int(std::nearbyint(g.y * 256)));
        p.both(0x5356, p.fresh(le16(xs)));
        p.both(0x53f6, p.fresh(le16(ys)));
        p.both(0x544e, p.fresh(le16({0, 0, 0, 0})));
        const std::uint8_t f = east ? 0 : 128;
        p.both(0x532e, p.fresh({f, f, f, f}));
    }
    p.both(0x4087, p.fresh({0, 0x80, 0, 0, 0, 0, 0, 0}));  // no scenery over the trucks
    {
        const int none = p.fresh(std::vector<std::uint8_t>(8, 255));  // no pennants or flags
        p.both(0xb1df, none);
        p.both(0xb30d, none);
    }
    {
        // Money and nitros, spread round the lap, on the road's middle or to either side.
        Rng rng{0x2545f4914f6cdd1dull ^ std::uint64_t(road.length * 1000)};
        std::vector<std::uint8_t> b;
        for (int i = 0; i < 9; ++i) {
            const double s = road.length * (.08 + (.95 - .08) * i / 8);
            const std::size_t j = std::size_t(int(s / road.ds)) % n;
            const double side = (int(rng.next() * 3) - 1) * 2.0;
            const Point c{road.c[j].x + road.nor[j].x * side, road.c[j].y + road.nor[j].y * side};
            double sx, sy;
            screen_of(c.x, c.y, field.get(field.road, c.x, c.y), sx, sy);
            if (sx >= 316) continue;  // the game draws them only on its own 320 pixels
            const int x = std::clamp(int(sx), 0, 319), y = std::clamp(int(sy), 0, 239);
            b.insert(b.end(), {std::uint8_t(x / 2), std::uint8_t(y), std::uint8_t(std::min(255, y + 18))});
        }
        b.push_back(255);
        p.both(0x3f06, p.fresh(b));
    }
    {
        // The starter, on the screen beside the start line, on the side nearer the viewer.
        double sx, sy;
        screen_of(fx, road.c[0].y - half - .5, 0, sx, sy);
        p.both(0x41a4, std::clamp(int(sx) - 4, 8, 312));
        p.both(0x41c4, std::clamp(int(sy) - 12, 16, 236));
    }
    if (p.full()) return fail("the track's tables don't fit in the room there is");

    // The picture, then the lap board and the name where they cover the least road.
    std::vector<std::uint8_t> kind;
    draw_picture(t, road, field, out.picture, kind);
    int bx, by;
    board_place(kind, PW, bx, by);
    out.board_x = bx, out.board_y = by;
    std::string name = t.name.empty() ? "MY TRACK" : t.name;
    if (name.size() > 12) name.resize(12);
    for (char& c : name) c = char(std::toupper(static_cast<unsigned char>(c)));
    const int w = name_sprite(name, out.patches);
    p.word(0x4d24 + 2 * kSlot, bx + 22);
    p.word(0x4d34 + 2 * kSlot, by + 30);
    p.word(0x4d44 + 2 * kSlot, std::clamp(bx + 35, w / 2 + 1, 319 - w / 2));  // the name's middle
    p.put(0x4d54 + kSlot, {std::uint8_t(by + 33)});
    p.put(0x4d5c + kSlot, {std::uint8_t(std::min(w, 255))});  // its size
    p.put(0x4d64 + kSlot, {std::uint8_t(kNameRows)});
    p.word(0x4d6c + 2 * kSlot, 0x4010);
    p.word(0x4d7c + 2 * kSlot, 0x4010);
    out.name = t.name.empty() ? "My Track" : t.name;

    std::uint32_t id = 2166136261u;
    for (const RomPatch& r : out.patches) {
        id = fnv(id, &r.offset, sizeof r.offset);
        id = fnv(id, r.bytes.data(), r.bytes.size());
    }
    out.id = id ? id : 1;
    return true;
}

// --- files ------------------------------------------------------------------------------

namespace {

std::string trim(const std::string& s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    return s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
}

std::vector<double> numbers(const std::string& s) {
    std::vector<double> v;
    std::string t = s;
    std::replace(t.begin(), t.end(), ',', ' ');
    std::istringstream in(t);
    double d;
    while (in >> d) v.push_back(d);
    return v;
}

const std::string kObjects[] = {"mound", "rocks", "crater", "pool", "hill"};  // in Object::Kind's order

std::string num(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.6g", v);
    return b;
}

} // namespace

bool parse(const std::string& text, TrackDesc& out, std::string* error) {
    out = TrackDesc{};
    std::istringstream in(text);
    std::string line;
    int no = 0;
    auto fail = [&](const std::string& why) {
        if (error) *error = "line " + std::to_string(no) + ": " + why;
        return false;
    };
    // Limits on what a file can ask for: a place far off the world, or a heap of a million
    // stones, would crash the drawing or keep it busy for ever.
    auto within = [](double v, double low, double high) { return v >= low && v <= high; };
    auto place = [&](double x, double y) { return within(x, -20, kWideCells + 20) && within(y, -20, kCells + 20); };
    auto pieces = [&] { return out.features.size() + out.objects.size() + out.signs.size(); };
    const std::string off_world = "that place is far off the world";
    bool has_start = false;
    while (std::getline(in, line)) {
        ++no;
        if (pieces() > kMostPieces) return fail("too many pieces: at most " + std::to_string(kMostPieces));
        if (const auto h = line.find('#'); h != std::string::npos) line.resize(h);
        const auto eq = line.find('=');
        if (trim(line).empty()) continue;
        if (eq == std::string::npos) return fail("expected key = value");
        const std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
        const std::vector<double> v = numbers(value);
        if (key == "name") {
            out.name = value;
        } else if (key == "world") {
            if (v.size() != 1 || (v[0] != kCells && v[0] != kWideCells)) return fail("world is 44, or 62 for widescreen");
            out.world = int(v[0]);
        } else if (key == "width") {
            if (v.size() != 1) return fail("width takes one number");
            if (!within(v[0], 0, 20)) return fail("the road's half width is at most 20");
            out.half_width = v[0];
        } else if (key == "start") {
            if (v.size() != 2) return fail("start takes x and y");
            if (!place(v[0], v[1])) return fail(off_world);
            out.start = {v[0], v[1]};
            has_start = true;
        } else if (key == "path") {
            std::istringstream corners(value);
            std::string corner;
            while (std::getline(corners, corner, ',')) {
                const std::vector<double> c = numbers(corner);
                if (c.size() != 2 && c.size() != 3) return fail("a corner of the path is x and y, and the half width there if it differs");
                if (!place(c[0], c[1])) return fail(off_world);
                if (c.size() == 3 && !within(c[2], 0, 20)) return fail("the road's half width is at most 20");
                if (out.path.size() >= kMostCorners) return fail("too many corners: at most " + std::to_string(kMostCorners));
                out.path.push_back({c[0], c[1]});
                out.widths.push_back(c.size() == 3 ? c[2] : 0);
            }
        } else if (key == "bump") {
            if (v.size() != 3) return fail("bump takes its middle, half its length and its height");
            out.features.push_back({Feature::Bump, v[0], v[1], v[2]});
        } else if (key == "table") {
            if (v.size() != 3) return fail("table takes where it begins and ends, and its height");
            out.features.push_back({Feature::Table, v[0], v[1], v[2]});
        } else if (key == "water") {
            if (v.size() != 2) return fail("water takes where it begins and ends");
            out.features.push_back({Feature::Water, v[0], v[1], 0});
        } else if (key == "whoops") {
            if (v.size() != 3) return fail("whoops takes where they begin and end, and their height");
            out.features.push_back({Feature::Whoops, v[0], v[1], v[2]});
        } else if (key == "round") {
            if (v.size() != 1 || !within(v[0], 1, 100)) return fail("round takes one number, from 1 to 100");
            out.round = v[0];
        } else if (key == "sign") {
            std::istringstream words(value);
            Sign q;
            if (!(words >> q.at.x >> q.at.y)) return fail("sign takes x, y and its text");
            if (!place(q.at.x, q.at.y)) return fail(off_world);
            std::getline(words, q.text);
            q.text = trim(q.text);
            if (q.text.empty() || q.text.size() > 10) return fail("a sign's text is 1 to 10 letters");
            out.signs.push_back(q);
        } else if (key == "pool") {
            if (v.size() != 3) return fail("pool takes x, y and its radius");
            out.objects.push_back({Object::Pool, {v[0], v[1]}, v[2], 0});
        } else if (const auto o = std::find(std::begin(kObjects), std::end(kObjects), key); o != std::end(kObjects)) {
            if (v.size() != 4) return fail(key + " takes x, y, its radius and its height");
            out.objects.push_back({Object::Kind(o - std::begin(kObjects)), {v[0], v[1]}, v[2], v[3]});
        } else {
            return fail("unknown key '" + key + "'");
        }
        // What the line added, whichever kind it was.
        if (!out.features.empty()) {
            const Feature& f = out.features.back();
            if (!within(f.from, -1000, 1000) || !within(f.to, -1000, 1000) || !within(f.height, -100, 100))
                return fail(key + " has a number no track can use");
        }
        if (!out.objects.empty()) {
            const Object& o = out.objects.back();
            if (!place(o.at.x, o.at.y)) return fail(off_world);
            const double widest = o.kind == Object::Rocks ? 8 : kCells;
            if (!within(o.radius, 0, widest)) return fail("the radius of " + key + " is at most " + num(widest));
            if (!within(o.height, -100, 100)) return fail(key + " has a number no track can use");
        }
    }
    if (pieces() > kMostPieces) return fail("too many pieces: at most " + std::to_string(kMostPieces));
    if (out.path.empty()) return fail("no path");
    if (!has_start) out.start = out.path[0];
    return true;
}

std::string write(const TrackDesc& t) {
    std::string s = "# A track for Super Off Road (arcade). Distances are in cells: the world is 44 by 44.\n";
    s += "name = " + t.name + "\n";
    if (t.world != kCells) s += "world = " + std::to_string(t.world) + "\n";
    s += "width = " + num(t.half_width) + "\n";
    s += "round = " + num(t.round) + "\n";
    s += "start = " + num(t.start.x) + " " + num(t.start.y) + "\n";
    s += "path =";
    for (std::size_t i = 0; i < t.path.size(); ++i) s += (i ? ", " : " ") + num(t.path[i].x) + " " + num(t.path[i].y) + (i < t.widths.size() && t.widths[i] > 0 ? " " + num(t.widths[i]) : "");
    s += "\n";
    for (const Feature& f : t.features) {
        if (f.kind == Feature::Bump) s += "bump = " + num(f.from) + " " + num(f.to) + " " + num(f.height) + "\n";
        if (f.kind == Feature::Table) s += "table = " + num(f.from) + " " + num(f.to) + " " + num(f.height) + "\n";
        if (f.kind == Feature::Whoops) s += "whoops = " + num(f.from) + " " + num(f.to) + " " + num(f.height) + "\n";
        if (f.kind == Feature::Water) s += "water = " + num(f.from) + " " + num(f.to) + "\n";
    }
    for (const Object& o : t.objects)
        s += kObjects[o.kind] + " = " + num(o.at.x) + " " + num(o.at.y) + " " + num(o.radius) + (o.kind == Object::Pool ? "" : " " + num(o.height)) + "\n";
    for (const Sign& q : t.signs) s += "sign = " + num(q.at.x) + " " + num(q.at.y) + " " + q.text + "\n";
    return s;
}

const std::vector<TrackDesc>& samples() {
    static const std::vector<TrackDesc> all = [] {
        static constexpr const char* kTracks[] = {
R"(name = Sidewinder
width = 3.4
round = 3.5
start = 24 5.2
path = 12.8 5.2, 41 5.2, 31 37.2, 21.5 37.2, 27 16.2, 17.4 16.2, 12.4 37.2, 9.5 37.2, 4.6 30, 8 18
bump = 6 1.8 9
bump = 10 1.8 9
table = 20 42 22
mound = 25 33 1.5 9
mound = 22.8 30.5 1.5 9
mound = 26 28 1.5 9
mound = 24 25 1.5 9
mound = 26.6 22.6 1.4 8
crater = 21.5 15.5 2.2 6
pool = 15.6 25 2
pool = 15.2 32 1.6
rocks = 8 31 2 5
whoops = 117 127 6
mound = 11 8 1.8 11
crater = 8 14 1.5 5
sign = 21 9.6 MUD KING
)",
R"(name = Bow Tie
world = 62
width = 3.7
round = 3.5
start = 20 5.4
path = 12.6 5.4, 27 5.4, 40 37, 44.5 37, 54.5 5.4, 43 5.4, 19 37, 5.6 37
hill = 33.8 19.6 8.5 18
whoops = 52 64 6
mound = 41 36 2 12
rocks = 45.5 33 2.2 5
crater = 52 9 2.2 6
pool = 47 5 2
bump = 92 2.5 10
mound = 20 38 1.5 9
mound = 17 35.5 1.5 9
mound = 14 38 1.5 9
mound = 11 35.5 1.5 9
rocks = 5.5 34 2 4
pool = 8 24 2.2
bump = 158 3 14
sign = 44 14 NITRO
sign = 19 19 JUMP!
)",
R"(name = Quarry Run
world = 62
width = 3.4
round = 3.5
start = 30 5.2
path = 13 5.2, 55 5.2, 44.6 37.2, 35 37.2, 40.5 16, 30.5 16, 25 37.2, 10.5 37.2, 4.8 31, 6.6 26.4, 17 26.6, 20 15.8, 9 15.8
bump = 8 2 10
bump = 12.5 2 10
whoops = 30 42 6
rocks = 45 35 2.5 6
table = 64 84 26
crater = 35.5 15 2.3 7
mound = 30.5 20 1.5 9
mound = 28 23 1.5 9
mound = 30 26.5 1.5 9
mound = 26.5 29 1.5 9
mound = 28 33 1.5 9
pool = 20 38 2
pool = 14.5 36.5 1.8
bump = 126 2.5 10
whoops = 144 150 6
pool = 18.5 21 2
crater = 12 15 1.8 5
rocks = 11 7.5 1.9 5
table = 166 176 14
sign = 28 10 QUARRY CO
sign = 44.5 14 DIG IN
)",
R"(name = Fish Hook
width = 3.4
round = 3.2
start = 20 5.2
path = 12.8 5.2, 28 5.2, 39 13, 32.5 22, 34.5 31, 30.5 37.4, 20 37.4, 10 37.4, 4.8 31.5, 5.6 25.2, 16 25.8, 22.5 21, 20 14.9, 8.6 14.9
bump = 14 2.5 12
table = 22 36 18
pool = 32.5 28.5 1.9
mound = 33 34.5 1.6 10
mound = 29 38.5 1.5 9
whoops = 54 60 5
rocks = 7 33.5 1.8 5
crater = 12 25 1.9 5
pool = 17.5 15 1.7
mound = 10 10 1.7 10
sign = 25.5 29.5 HOOKED
)"};
        std::vector<TrackDesc> v;
        for (const char* text : kTracks) {
            TrackDesc t;
            if (parse(text, t, nullptr)) v.push_back(std::move(t));
        }
        return v;
    }();
    return all;
}

} // namespace offroad::track
