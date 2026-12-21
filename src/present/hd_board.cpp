#include "present/hd_board.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>

namespace offroad {

const BoardPlace kBoardPlace[kBoards] = {
    {8, 182, 18, 215, 54, 9, 184},    // Blaster
    {4, 168, 2, 201, 69, 10, 243},    // Big Dukes
    {226, 5, 141, 4, 81, 9, 293},     // Sidewinder
    {4, 110, 122, 4, 84, 10, 303},    // Cliffhanger
    {16, 98, 20, 131, 65, 10, 227},   // Fandango
    {122, 4, 200, 219, 71, 17, 379},  // Hurricane Gulch
    {82, 148, 165, 158, 55, 17, 349}, // Huevos Grande
    {234, 98, 241, 131, 65, 10, 233}, // Wipeout
    {252, 204, 116, 88, 57, 17, 222}, // Cutoff Pass: the board runs off the screen's edge
    {2, 6, 73, 5, 58, 17, 236},       // Boulder Hill
    {224, 104, 3, 7, 63, 18, 278},    // Redoubt-about
    {2, 96, 72, 108, 62, 9, 145},     // Rio Trio
    {0, 103, 90, 172, 61, 17, 274},   // Leapin' Lizards
    {142, 148, 56, 101, 63, 9, 167},  // Shortcut
    {0, 2, 254, 228, 59, 10, 147},    // Pig Bog
    {98, 122, 108, 158, 57, 19, 273}, // Volcano Valley
};

void BoardFinder::update(const std::uint16_t* pens, int stride, const BoardPlace* own) {
    auto is = [&](int x, int y, int colour) { return x >= 0 && y >= 0 && x < 320 && y < 240 && (pens[y * stride + x] >> 6) == colour; };
    // The board: three lines of its panel that nothing is written on.
    constexpr int kPanel = 4, kRed = 9, kLines = 157;
    auto board = [&](int i) {
        const BoardPlace& p = place(i);
        int n = 0;
        for (int x = 1; x < kBoardW - 1; ++x) n += is(p.x + x, p.y + 9, kPanel) + is(p.x + x, p.y + 29, kPanel) + (x < 20 && is(p.x + x, p.y + 19, kPanel));
        return n;
    };
    if (own) {
        own_ = *own;
        if (board_ != kBoards) board_ = name_ = -1;
    } else if (board_ == kBoards) {
        board_ = name_ = -1;
    }
    if (board_ >= 0 && board(board_) < kLines / 7) board_ = -1;
    if (own) {
        if (board_ < 0 && board(kBoards) >= kLines / 2) board_ = kBoards;
        return;
    }
    // Where two places overlap, the one that fits best.
    int most = board_ >= 0 ? std::max(board(board_), kLines / 2) : kLines / 2 - 1;
    for (int i = 0; i < kBoards; ++i)
        if (const int n = board(i); n > most) most = n, board_ = i;

    auto name = [&](int i) {
        const BoardPlace& p = kBoardPlace[i];
        int n = 0;
        for (int y = p.name_y; y < p.name_y + p.name_h; ++y)
            for (int x = p.name_x; x < p.name_x + p.name_w; ++x) n += is(x, y, kRed);
        return n;
    };
    if (name_ >= 0 && (name_ != board_ && board_ >= 0)) name_ = -1;
    if (name_ >= 0 && name(name_) < kBoardPlace[name_].name_ink / 8) name_ = -1;
    if (board_ >= 0 && name_ < 0 && name(board_) >= kBoardPlace[board_].name_ink / 2) name_ = board_;
}

namespace {

struct P2 { float x, y; };
struct Colour { float r, g, b; };
constexpr Colour kBlack{0, 0, 0}, kWhite{255, 255, 255};

// A picture being painted, in the game's pixels from (-kBoardEdge, -kBoardEdge).
class Painter {
public:
    Painter(Picture& p, float k) : p_(p), k_(k) {}

    // Paints where `inside` (how far in from the edge a point is, in the game's pixels, less
    // than 0 outside) says, within a box; `shade` gives the colour by the height in it, 0-1.
    template <typename Inside, typename Shade>
    void fill(float x0, float y0, float x1, float y1, const Inside& inside, const Shade& shade, float alpha = 1, float soft = 0) {
        const float e = kBoardEdge, pad = soft + 1.5f / k_;
        const int left = std::max(int((x0 - pad + e) * k_), 0), right = std::min(int(std::ceil((x1 + pad + e) * k_)), p_.w);
        const int top = std::max(int((y0 - pad + e) * k_), 0), bottom = std::min(int(std::ceil((y1 + pad + e) * k_)), p_.h);
        const float sharp = soft > 0 ? 1 / (2 * soft) : k_;
        for (int py = top; py < bottom; ++py) {
            const float y = (float(py) + 0.5f) / k_ - e;
            const Colour c = shade(std::clamp((y - y0) / std::max(y1 - y0, 0.001f), 0.0f, 1.0f));
            std::uint32_t* row = &p_.px[std::size_t(py) * std::size_t(p_.w)];
            for (int px = left; px < right; ++px) {
                const float a = std::clamp(inside((float(px) + 0.5f) / k_ - e, y) * sharp + 0.5f, 0.0f, 1.0f) * alpha;
                if (a > 0) over(row[px], c, a);
            }
        }
    }

private:
    static void over(std::uint32_t& d, Colour c, float a) {
        const float under = float(d >> 24) / 255 * (1 - a), all = a + under;
        auto mix = [&](float n, int shift) {
            return std::uint32_t(std::clamp((n * a + float(d >> shift & 255) * under) / all, 0.0f, 255.0f) + 0.5f) << shift;
        };
        d = std::uint32_t(all * 255 + 0.5f) << 24 | mix(c.r, 16) | mix(c.g, 8) | mix(c.b, 0);
    }
    Picture& p_;
    float k_;
};

auto flat(Colour c) {
    return [c](float) { return c; };
}
// Lighter at the top, darker at the foot, by so much.
auto shaded(Colour c, float by) {
    return [c, by](float t) {
        const float m = 1 + by * (1 - 2 * t);
        const float lift = std::max(m - 1, 0.0f) * 70;  // so that a full colour gets lighter, too
        return Colour{std::min(c.r * m + lift, 255.0f), std::min(c.g * m + lift, 255.0f), std::min(c.b * m + lift, 255.0f)};
    };
}

// A convex shape, its corners clockwise on the screen.
auto polygon(std::vector<P2> p) {
    return [p = std::move(p)](float x, float y) {
        float in = 1e9f;
        for (std::size_t i = 0; i < p.size(); ++i) {
            const P2 a = p[i], b = p[(i + 1) % p.size()];
            const float dx = b.x - a.x, dy = b.y - a.y;
            in = std::min(in, (dx * (y - a.y) - dy * (x - a.x)) / std::hypot(dx, dy));
        }
        return in;
    };
}
auto box(float x, float y, float w, float h, float round) {
    return [=](float px, float py) {
        const float dx = std::abs(px - x - w / 2) - w / 2 + round, dy = std::abs(py - y - h / 2) - h / 2 + round;
        return round - std::min(std::max(dx, dy), 0.0f) - std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f));
    };
}

// Pen strokes: lines drawn with an oval pen, `wide` by `high`.
struct Segment { P2 a, b; };
struct Ink {
    std::vector<Segment> lines;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    void add(P2 a, P2 b) {
        lines.push_back({a, b});
        for (const P2 p : {a, b}) {
            x0 = std::min(x0, p.x);
            x1 = std::max(x1, p.x);
            y0 = std::min(y0, p.y);
            y1 = std::max(y1, p.y);
        }
    }
    void add(std::vector<P2> p, bool curved) {
        // Corners cut three times over: a smooth curve from the same end to the same end.
        for (int n = 0; curved && n < 3; ++n) {
            std::vector<P2> q{p.front()};
            for (std::size_t i = 0; i + 1 < p.size(); ++i) {
                const P2 a = p[i], b = p[i + 1];
                if (i) q.push_back({a.x * .75f + b.x * .25f, a.y * .75f + b.y * .25f});
                if (i + 2 < p.size()) q.push_back({a.x * .25f + b.x * .75f, a.y * .25f + b.y * .75f});
            }
            q.push_back(p.back());
            p = std::move(q);
        }
        for (std::size_t i = 0; i + 1 < p.size(); ++i) add(p[i], p[i + 1]);
    }
};
auto strokes(const Ink& ink, float wide, float high, float grow = 0) {
    return [&ink, wide, high, grow](float x, float y) {
        const float s = high / wide;  // measured where the pen is round
        float best = 1e9f, nx = 0, ny = 1;
        for (const Segment& l : ink.lines) {
            const float ax = l.a.x * s, bx = l.b.x * s, dx = bx - ax, dy = l.b.y - l.a.y, px = x * s - ax, py = y - l.a.y;
            const float t = std::clamp((px * dx + py * dy) / std::max(dx * dx + dy * dy, 1e-9f), 0.0f, 1.0f);
            const float ox = px - dx * t, oy = py - dy * t, d = ox * ox + oy * oy;
            if (d < best) best = d, nx = ox, ny = oy;
        }
        const float d = std::sqrt(best);
        const float slope = d > 1e-6f ? std::hypot(nx / d * s, ny / d) : s;
        return (high / 2 - d) / slope + grow;
    };
}

void paint_ink(Painter& to, const Ink& ink, float wide, float high, Colour c, float grow = 0) {
    const float ex = wide / 2 + grow, ey = high / 2 + grow;
    to.fill(ink.x0 - ex, ink.y0 - ey, ink.x1 + ex, ink.y1 + ey, strokes(ink, wide, high, grow), flat(c));
}

// The board's figures: 3 wide and 4 high between the middles of their strokes, from the top left.
using Lines = std::vector<std::vector<P2>>;
const Lines& figure(int n) {
    static const std::vector<Lines> all = {
        {{{.6f, 0}, {2.4f, 0}, {3, .6f}, {3, 3.4f}, {2.4f, 4}, {.6f, 4}, {0, 3.4f}, {0, .6f}, {.6f, 0}}},
        {{{.5f, .9f}, {1.6f, 0}, {1.6f, 4}}, {{.4f, 4}, {2.8f, 4}}},
        {{{0, .7f}, {.6f, 0}, {2.4f, 0}, {3, .6f}, {3, 1.5f}, {.1f, 4}, {3, 4}}},
        {{{0, .5f}, {.6f, 0}, {2.4f, 0}, {3, .5f}, {3, 1.4f}, {2.4f, 1.95f}, {1.1f, 1.95f}}, {{2.4f, 1.95f}, {3, 2.5f}, {3, 3.4f}, {2.4f, 4}, {.6f, 4}, {0, 3.5f}}},
        {{{2.3f, 4}, {2.3f, 0}, {0, 2.8f}, {3.1f, 2.8f}}},
        {{{2.9f, 0}, {.2f, 0}, {.1f, 1.7f}, {2.3f, 1.7f}, {3, 2.3f}, {3, 3.3f}, {2.3f, 4}, {.6f, 4}, {0, 3.5f}}},
        {{{2.8f, 0}, {1.3f, 0}, {0, 1.3f}, {0, 3.4f}, {.6f, 4}, {2.4f, 4}, {3, 3.4f}, {3, 2.4f}, {2.4f, 1.8f}, {0, 1.8f}}},
        {{{0, 0}, {3, 0}, {1.2f, 4}}},
        {{{.6f, 0}, {2.4f, 0}, {2.9f, .5f}, {2.9f, 1.4f}, {2.4f, 1.9f}, {.6f, 1.9f}, {.1f, 1.4f}, {.1f, .5f}, {.6f, 0}},
         {{2.4f, 1.9f}, {3, 2.5f}, {3, 3.4f}, {2.4f, 4}, {.6f, 4}, {0, 3.4f}, {0, 2.5f}, {.6f, 1.9f}}},
        {{{.2f, 4}, {1.7f, 4}, {3, 2.7f}, {3, .6f}, {2.4f, 0}, {.6f, 0}, {0, .6f}, {0, 1.6f}, {.6f, 2.2f}, {3, 2.2f}}},
    };
    return all[std::size_t(std::clamp(n, 0, 9))];
}
void write(Ink& ink, const Lines& lines, float x, float y, float w = 1) {
    for (const auto& l : lines) {
        std::vector<P2> p;
        for (const P2 q : l) p.push_back({x + q.x * w, y + q.y});
        ink.add(std::move(p), false);
    }
}

// The letters of the tracks' names: upright here, and leant over as they are written. From the
// left foot, y up; capitals 6 high, small letters 4.
struct Stroke { bool curved; std::vector<P2> p; };
struct Letter { float width; std::vector<Stroke> strokes; };
const Letter& letter(char c) {
    static const Letter none{2.2f, {}};
    switch (c) {
    case 'B': { static const Letter l{8.2f, {{false, {{-1, 6}, {0, 6}, {0, 0}}}, {true, {{0, 6}, {3.2f, 6}, {4.2f, 5.6f}, {4.2f, 3.6f}, {3.2f, 3.1f}, {0, 3.1f}}}, {true, {{2, 3.1f}, {3.4f, 3.1f}, {4.4f, 2.6f}, {4.4f, .4f}, {3.2f, 0}, {-1, 0}}}}}; return l; }
    case 'C': { static const Letter l{7.6f, {{true, {{4.6f, 4.4f}, {4.6f, 6}, {2.6f, 6}, {0, 6}, {0, 3}, {0, 0}, {2.4f, 0}, {4.2f, 0}, {4.6f, .9f}}}}}; return l; }
    case 'D': { static const Letter l{8.6f, {{false, {{-1, 6}, {0, 6}, {0, 0}}}, {true, {{-.5f, 6}, {2.4f, 6}, {4.6f, 6}, {4.6f, 3}, {4.6f, 0}, {2.4f, 0}, {-1, 0}}}}}; return l; }
    case 'F': { static const Letter l{7.8f, {{false, {{-1, 6}, {5, 6}, {5, 5.2f}}}, {false, {{0, 6}, {0, 0}}}, {false, {{0, 3.1f}, {3, 3.1f}}}, {false, {{-1.2f, 0}, {1.2f, 0}}}}}; return l; }
    case 'G': { static const Letter l{8.6f, {{true, {{4.6f, 4.6f}, {4.6f, 6}, {2.6f, 6}, {0, 6}, {0, 3}, {0, 0}, {2.2f, 0}, {4.6f, 0}}}, {false, {{4.6f, 0}, {4.6f, 2.6f}, {2.8f, 2.6f}}}}}; return l; }
    case 'H': { static const Letter l{8.8f, {{false, {{-.8f, 6}, {0, 6}, {0, 0}, {-.8f, 0}}}, {false, {{5, 6}, {4.4f, 6}, {4.4f, 0}, {5.2f, 0}}}, {false, {{0, 3}, {4.4f, 3}}}}}; return l; }
    case 'L': { static const Letter l{7.6f, {{false, {{-1, 6}, {1, 6}}}, {false, {{0, 6}, {0, 0}, {4.6f, 0}, {4.6f, 1}}}}}; return l; }
    case 'P': { static const Letter l{7.8f, {{false, {{-1, 6}, {0, 6}, {0, 0}}}, {false, {{-1.2f, 0}, {1.2f, 0}}}, {true, {{0, 6}, {3.2f, 6}, {4.4f, 5.4f}, {4.4f, 3.8f}, {3.2f, 3.1f}, {0, 3.1f}}}}}; return l; }
    case 'R': { static const Letter l{8.2f, {{false, {{-1, 6}, {0, 6}, {0, 0}, {-1, 0}}}, {true, {{0, 6}, {3.2f, 6}, {4.4f, 5.4f}, {4.4f, 3.8f}, {3.2f, 3.1f}, {0, 3.1f}}}, {false, {{2.2f, 3.1f}, {4.2f, 0}, {5, 0}}}}}; return l; }
    case 'S': { static const Letter l{7.8f, {{true, {{4.6f, 4.8f}, {4.6f, 6}, {2.6f, 6}, {0, 6}, {0, 4.4f}, {0, 3.3f}, {2.2f, 3.1f}, {4.4f, 2.8f}, {4.4f, 1.5f}, {4.4f, 0}, {1.9f, 0}, {-.4f, 0}, {-.4f, 1.1f}}}}}; return l; }
    case 'T': { static const Letter l{7.6f, {{false, {{-.4f, 5.2f}, {-.4f, 6}, {5.2f, 6}, {5.2f, 5.2f}}}, {false, {{2.4f, 6}, {2.4f, 0}}}, {false, {{1.2f, 0}, {3.6f, 0}}}}}; return l; }
    case 'V': { static const Letter l{8.6f, {{false, {{-1, 6}, {.2f, 6}, {2.2f, 0}, {2.8f, 0}, {5.2f, 6}, {6, 6}}}}}; return l; }
    case 'W': { static const Letter l{10.4f, {{false, {{-1, 6}, {.6f, 6}}}, {false, {{0, 6}, {.6f, 0}, {1.2f, 0}, {3.6f, 5}, {4.2f, 0}, {4.8f, 0}, {7.2f, 6}, {7.8f, 6}}}}}; return l; }
    case 'a': { static const Letter l{7.1f, {{true, {{.5f, 4}, {2.4f, 4}, {3.6f, 4}, {3.6f, 2.8f}, {3.6f, 1.2f}, {3.6f, 0}, {4.9f, 0}}}, {true, {{3.6f, 2.2f}, {1.6f, 2.2f}, {0, 2.2f}, {0, 1.1f}, {0, 0}, {1.4f, 0}, {2.8f, 0}, {3.6f, 1}}}}}; return l; }
    case 'b': { static const Letter l{7.0f, {{false, {{-.8f, 6}, {0, 6}, {0, 0}}}, {true, {{0, 2.6f}, {1, 4}, {2.2f, 4}, {3.8f, 4}, {3.8f, 2}, {3.8f, 0}, {2.2f, 0}, {1, 0}, {0, 1}}}}}; return l; }
    case 'c': { static const Letter l{6.1f, {{true, {{3.6f, 2.9f}, {3.6f, 4}, {2, 4}, {0, 4}, {0, 2}, {0, 0}, {1.8f, 0}, {3.4f, 0}, {3.7f, .7f}}}}}; return l; }
    case 'd': { static const Letter l{7.3f, {{true, {{3.6f, 3}, {2.8f, 4}, {1.6f, 4}, {0, 4}, {0, 2}, {0, 0}, {1.6f, 0}, {2.8f, 0}, {3.6f, 1}}}, {false, {{2.8f, 6}, {3.6f, 6}, {3.6f, .8f}}}, {true, {{3.6f, 1.2f}, {3.6f, 0}, {4.9f, 0}}}}}; return l; }
    case 'e': { static const Letter l{6.5f, {{false, {{0, 2}, {3.6f, 2}}}, {true, {{3.6f, 2}, {3.6f, 4}, {1.9f, 4}, {0, 4}, {0, 2}, {0, 0}, {1.9f, 0}, {3.4f, 0}, {3.8f, .6f}}}}}; return l; }
    case 'f': { static const Letter l{5.2f, {{true, {{4, 5.2f}, {3.9f, 6}, {2.9f, 6}, {1.5f, 6}, {1.5f, 4.4f}, {1.5f, 2}, {1.5f, 0}}}, {false, {{0, 3.5f}, {3.2f, 3.5f}}}, {false, {{.3f, 0}, {2.6f, 0}}}}}; return l; }
    case 'g': { static const Letter l{7.2f, {{true, {{3.6f, 3.2f}, {2.8f, 4}, {1.6f, 4}, {0, 4}, {0, 2.2f}, {0, .7f}, {1.6f, .7f}, {2.8f, .7f}, {3.6f, 1.5f}}}, {true, {{3.6f, 4}, {3.6f, 1}, {3.6f, -1.3f}, {1.8f, -1.3f}, {0, -1.3f}}}, {false, {{3.6f, 4}, {4.2f, 4}}}}}; return l; }
    case 'h': { static const Letter l{7.0f, {{false, {{-.8f, 6}, {0, 6}, {0, 0}}}, {true, {{0, 2.2f}, {1, 4}, {2.3f, 4}, {3.7f, 4}, {3.7f, 2.4f}, {3.7f, 0}}}}}; return l; }
    case 'i': { static const Letter l{4.3f, {{false, {{-.4f, 4}, {.5f, 4}}}, {true, {{.5f, 4}, {.5f, 1.2f}, {.5f, 0}, {1.9f, 0}}}, {false, {{.2f, 6}, {.8f, 6}}}}}; return l; }
    case 'k': { static const Letter l{6.5f, {{false, {{-.8f, 6}, {0, 6}, {0, 0}}}, {false, {{0, 1.7f}, {3.4f, 4}}}, {false, {{1.3f, 2.5f}, {3.2f, 0}, {4, 0}}}}}; return l; }
    case 'l': { static const Letter l{4.3f, {{false, {{-.4f, 6}, {.5f, 6}}}, {true, {{.5f, 6}, {.5f, 1.2f}, {.5f, 0}, {1.9f, 0}}}}}; return l; }
    case 'n': { static const Letter l{7.0f, {{false, {{-.8f, 4}, {0, 4}, {0, 0}}}, {true, {{0, 2.2f}, {1, 4}, {2.3f, 4}, {3.7f, 4}, {3.7f, 2.4f}, {3.7f, 0}}}}}; return l; }
    case 'o': { static const Letter l{6.8f, {{true, {{1.9f, 4}, {3.8f, 4}, {3.8f, 2}, {3.8f, 0}, {1.9f, 0}}}, {true, {{1.9f, 0}, {0, 0}, {0, 2}, {0, 4}, {1.9f, 4}}}}}; return l; }
    case 'p': { static const Letter l{7.0f, {{false, {{-.8f, 4}, {0, 4}, {0, -1.3f}}}, {false, {{-.9f, -1.3f}, {.9f, -1.3f}}}, {true, {{0, 2.6f}, {1, 4}, {2.2f, 4}, {3.8f, 4}, {3.8f, 2}, {3.8f, 0}, {2.2f, 0}, {1, 0}, {0, 1}}}}}; return l; }
    case 'r': { static const Letter l{6.0f, {{false, {{-.8f, 4}, {0, 4}, {0, 0}}}, {false, {{-.9f, 0}, {.9f, 0}}}, {true, {{0, 2.2f}, {1, 4}, {2.3f, 4}, {3.6f, 4}, {3.6f, 2.9f}}}}}; return l; }
    case 's': { static const Letter l{6.5f, {{true, {{3.6f, 3.4f}, {3.5f, 4}, {1.9f, 4}, {.1f, 4}, {.1f, 3}, {.1f, 2.1f}, {1.8f, 2}, {3.6f, 1.9f}, {3.6f, 1}, {3.6f, 0}, {1.6f, 0}, {0, 0}, {-.3f, .5f}}}}}; return l; }
    case 't': { static const Letter l{5.2f, {{true, {{1, 5.6f}, {1, 1.6f}, {1, 0}, {3, 0}}}, {false, {{-.5f, 4}, {2.8f, 4}}}}}; return l; }
    case 'u': { static const Letter l{7.4f, {{false, {{-.6f, 4}, {0, 4}}}, {true, {{0, 4}, {0, 1.6f}, {0, 0}, {1.4f, 0}, {2.7f, 0}, {3.7f, 1.6f}}}, {true, {{3.7f, 4}, {3.7f, 1.2f}, {3.7f, 0}, {5, 0}}}}}; return l; }
    case 'v': { static const Letter l{6.2f, {{false, {{-.7f, 4}, {.1f, 4}, {1.3f, 0}, {1.7f, 0}, {3.9f, 4}}}}}; return l; }
    case 'w': { static const Letter l{8.8f, {{false, {{-.6f, 4}, {0, 4}}}, {true, {{0, 4}, {0, 1.6f}, {0, 0}, {1.2f, 0}, {2.2f, 0}, {2.9f, 1.4f}}}, {true, {{2.9f, 4}, {2.9f, 1.6f}, {2.9f, 0}, {4.1f, 0}, {5.7f, 0}, {5.7f, 4}}}}}; return l; }
    case 'y': { static const Letter l{7.2f, {{false, {{-.6f, 4}, {0, 4}}}, {true, {{0, 4}, {0, 1.6f}, {0, .3f}, {1.4f, .3f}, {2.7f, .3f}, {3.7f, 1.6f}}}, {true, {{3.7f, 4}, {3.7f, 1}, {3.7f, -1.3f}, {1.8f, -1.3f}, {0, -1.3f}}}}}; return l; }
    case 'z': { static const Letter l{6.4f, {{false, {{0, 4}, {3.8f, 4}, {0, 0}, {3.8f, 0}}}}}; return l; }
    case '\'': { static const Letter l{3.0f, {{false, {{.9f, 6.2f}, {.3f, 4.6f}}}}}; return l; }
    case '-': { static const Letter l{5.0f, {{false, {{0, 2.6f}, {3, 2.6f}}}}}; return l; }
    default: return none;
    }
}
struct NameLine { const char* text; float left, right, foot; };  // where its red begins and ends, and the foot of its letters
const std::vector<NameLine>& name_lines(int layout) {
    static const std::vector<NameLine> all[kBoards] = {
        {{"Blaster", 1, 53, 7.5f}},
        {{"Big Dukes", 1, 68, 7.5f}},
        {{"Sidewinder", 1, 80, 7.5f}},
        {{"Cliffhanger", 1, 83, 7.5f}},
        {{"Fandango", 1, 64, 7.5f}},
        {{"Hurricane", 1, 70, 7.5f}, {"Gulch", 16, 57, 15.5f}},
        {{"Huevos", 2, 53, 7.5f}, {"Grande", 1, 50, 15.5f}},
        {{"Wipeout", 1, 64, 7.5f}},
        {{"Cuttoff", 1, 56, 7.5f}, {"Pass", 10, 41, 15.5f}},  // so spelled on the screen
        {{"Boulder", 1, 57, 7.5f}, {"Hill", 12, 39, 15.5f}},
        {{"Redoubt-", 1, 62, 7.5f}, {"about", 8, 48, 16.5f}},
        {{"Rio Trio", 1, 61, 7.5f}},
        {{"Leapin'", 5, 60, 7.5f}, {"Lizards", 1, 57, 15.5f}},
        {{"Shortcut", 1, 62, 7.5f}},
        {{"Pig Bog", 1, 58, 7.5f}},
        {{"Volcano", 1, 56, 7.5f}, {"Valley", 4, 52, 16.5f}},
    };
    return all[std::size_t(std::clamp(layout, 0, kBoards - 1))];
}

Picture blank(int w, int h, float k) {
    Picture p;
    p.w = int(std::ceil(float(w + 2 * kBoardEdge) * k));
    p.h = int(std::ceil(float(h + 2 * kBoardEdge) * k));
    p.px.assign(std::size_t(p.w) * std::size_t(p.h), 0);
    return p;
}

// The trucks' colours, left to right.
constexpr Colour kTeam[4] = {{255, 0, 0}, {146, 146, 0}, {73, 73, 255}, {109, 109, 170}};
constexpr Colour kPanelColour{182, 182, 255};
constexpr float kFigure = 1.1f;  // the pen of the figures

} // namespace

Picture draw_board(float k) {
    Picture p = blank(kBoardW, kBoardH, k);
    Painter to(p, k);
    const float w = kBoardW, h = kBoardH;
    // The panel and the tab on top of it, in black and then, a pixel in, in their colour.
    auto shape = [&](float in) {
        const auto panel = box(in, 2 + in, w - 2 * in, h - 2 - 2 * in, 1.2f - in * .6f);
        const auto tab = polygon({{24.6f + in * .4f, in}, {47.4f - in * .4f, in}, {49.6f - in * .6f, 2.2f + in * .9f}, {49.6f - in * .6f, 5}, {22.4f + in * .6f, 5}, {22.4f + in * .6f, 2.2f + in * .9f}});
        return [=](float x, float y) { return std::max(panel(x, y), tab(x, y)); };
    };
    const auto outer = shape(0);
    to.fill(0, 0, w + 1, h + 1, [&](float x, float y) { return outer(x - .7f, y - .9f); }, flat(kBlack), .5f, 1.4f);
    to.fill(0, 0, w, h, outer, flat(kBlack));
    to.fill(1, 1, w - 1, h - 1, shape(1), shaded(kPanelColour, .07f));
    // A fine light edge along its top and left.
    const auto inner = shape(1);
    to.fill(1, 1, w - 1, h - 1, [&](float x, float y) { return std::min(inner(x, y), .22f - inner(x - .25f, y - .25f)); }, flat(kWhite), .55f);

    // The four stripes, each shorter than the one above.
    constexpr Colour kStripe[4] = {{255, 0, 0}, {219, 182, 0}, {73, 73, 255}, {109, 109, 170}};
    for (int i = 0; i < 4; ++i) {
        const float y = float(4 + i), x = float(2 + i);
        to.fill(x - .5f, y, w - x + .5f, y + 1, polygon({{x - .5f, y}, {w - x + .5f, y}, {w - x - .5f, y + 1}, {x + .5f, y + 1}}), flat(kStripe[i]));
    }
    // The clock's window.
    to.fill(24, 2, 48, 9, polygon({{26, 2}, {46, 2}, {48, 4}, {48, 7}, {46, 9}, {26, 9}, {24, 7}, {24, 4}}), flat(kBlack));

    for (const float y : {10.0f, 20.0f}) {
        to.fill(20, y, 69, y + 9, box(20, y, 49, 9, .5f), flat(kBlack));
        for (int i = 0; i < 4; ++i) {
            const float x = float(21 + 12 * i);
            to.fill(x, y + 1, x + 11, y + 8, box(x, y + 1, 11, 7, .35f), shaded(kTeam[i], .09f));
        }
    }
    static const Lines kLap = {{{0, 0}, {0, 4}, {3, 4}},
                               {{5, 4}, {5, .5f}, {5.5f, 0}, {7.5f, 0}, {8, .5f}, {8, 4}}, {{5, 2.2f}, {8, 2.2f}},
                               {{10, 4}, {10, 0}, {12.5f, 0}, {13, .5f}, {13, 1.9f}, {12.5f, 2.4f}, {10, 2.4f}}};
    static const Lines kNitro = {{{0, 4}, {0, 0}, {1.5f, 0}, {2, .5f}, {2, 4}}, {{4, 0}, {4, 4}}, {{6, 0}, {8, 0}}, {{7, 0}, {7, 4}},
                                 {{10, 4}, {10, 0}, {11.5f, 0}, {12, .5f}, {12, 1.6f}, {11.5f, 2.1f}, {10, 2.1f}}, {{11.2f, 2.1f}, {12, 2.9f}, {12, 4}},
                                 {{14.4f, 0}, {15.6f, 0}, {16, .4f}, {16, 3.6f}, {15.6f, 4}, {14.4f, 4}, {14, 3.6f}, {14, .4f}, {14.4f, 0}}};
    Ink label;
    write(label, kLap, 4.5f, 12.5f);
    write(label, kNitro, 2.5f, 22.5f);
    paint_ink(to, label, 1.05f, 1.0f, kBlack);
    return p;
}

void draw_board_numbers(Picture& board, float k, const RaceBoard& b) {
    Painter to(board, k);
    // The clock: tenths on the right, and nothing for the places the game leaves out.
    Ink clock;
    constexpr float kClockX[3] = {40.5f, 33.5f, 28.5f};
    for (int i = 0; i < 3; ++i)
        if (b.clock[i] <= 9) write(clock, figure(b.clock[i]), kClockX[i], 3.5f);
    clock.add({38.4f, 7.45f}, {38.4f, 7.5f});
    paint_ink(to, clock, kFigure, kFigure, kWhite);

    auto number = [&](int n, int truck, float y) {
        n = std::clamp(n, 0, 255);
        const int digits = n > 99 ? 3 : n > 9 ? 2 : 1;
        const float step = digits > 2 ? 3.3f : 4.8f, narrow = digits > 2 ? .7f : 1;
        float x = float(21 + 12 * truck) + 5.5f - (step * float(digits - 1) + 3 * narrow) / 2;
        Ink ink, shadow;
        for (int d = digits == 3 ? 100 : digits == 2 ? 10 : 1; d; d /= 10, x += step) {
            write(ink, figure(n / d % 10), x, y, narrow);
            write(shadow, figure(n / d % 10), x + .75f, y + .75f, narrow);
        }
        paint_ink(to, shadow, kFigure + .1f, kFigure + .1f, kBlack);
        paint_ink(to, ink, kFigure, kFigure, kWhite);
    };
    for (int i = 0; i < 4; ++i) {
        number(b.laps[i] + 1, i, 12.4f);
        number(b.nitro[i], i, 22.4f);
    }
}

Picture draw_track_name(int layout, float k) {
    const BoardPlace& at = kBoardPlace[std::clamp(layout, 0, kBoards - 1)];
    Picture p = blank(at.name_w, at.name_h, k);
    Painter to(p, k);
    constexpr float kWide = 2.45f, kHigh = 1.4f, kLean = .42f;
    struct Written { Ink ink; float foot; };
    std::vector<Written> all;  // a letter each
    for (const NameLine& line : name_lines(layout)) {
        // Once to see how long it comes out, and again to fill the original's length.
        float x0 = 0, x1 = 1;
        for (const bool fit : {false, true}) {
            const float s = fit ? (line.right - line.left - kWide) / (x1 - x0) : 1, from = fit ? line.left + kWide / 2 - x0 * s : 0;
            float x = 0, least = 1e9f, most = -1e9f;
            for (const char* c = line.text; *c; ++c) {
                const Letter& l = letter(*c);
                Ink ink;
                for (const Stroke& st : l.strokes) {
                    std::vector<P2> q;
                    for (const P2 v : st.p) q.push_back({from + (x + v.x + v.y * kLean) * s, line.foot - v.y});
                    ink.add(std::move(q), st.curved);
                }
                x += l.width;
                if (l.strokes.empty()) continue;
                least = std::min(least, ink.x0);
                most = std::max(most, ink.x1);
                if (fit) all.push_back({std::move(ink), line.foot});
            }
            x0 = least;
            x1 = most;
        }
    }
    for (const Written& w : all) {
        const auto s = strokes(w.ink, kWide, kHigh, .9f);
        const float ex = kWide / 2 + .9f, ey = kHigh / 2 + .9f;
        to.fill(w.ink.x0 - ex + .6f, w.ink.y0 - ey + .8f, w.ink.x1 + ex + .6f, w.ink.y1 + ey + .8f, [&](float x, float y) { return s(x - .6f, y - .8f); }, flat(kBlack), .28f, 1.2f);
    }
    for (const Written& w : all) paint_ink(to, w.ink, kWide, kHigh, kBlack, 1.0f);
    // Red, lighter at the top of the line; a fine dark gap keeps a letter off the one before.
    for (const Written& w : all) {
        paint_ink(to, w.ink, kWide, kHigh, kBlack, .36f);
        const auto s = strokes(w.ink, kWide, kHigh);
        const float top = w.foot - 6.6f, tall = 7.2f;
        to.fill(w.ink.x0 - kWide / 2, w.ink.y0 - kHigh / 2, w.ink.x1 + kWide / 2, w.ink.y1 + kHigh / 2, s, [&](float t) {
            const float y = w.ink.y0 - kHigh / 2 + t * (w.ink.y1 - w.ink.y0 + kHigh), d = std::clamp((y - top) / tall, 0.0f, 1.0f);
            return Colour{255 - 18 * d, 26 - 26 * d, 14 - 14 * d};
        });
    }
    return p;
}

} // namespace offroad
