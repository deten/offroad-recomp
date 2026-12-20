#include "ui/symbols.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <map>
#include <utility>

#include "input/bindings.h"

namespace offroad {

namespace {

constexpr char kOpen = '\x01', kClose = '\x02';

std::string upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// --- shapes -------------------------------------------------------------------------------
// A symbol is drawn on a canvas 100 units tall. Each shape is the distance to its edge,
// negative inside, so any size comes out with smooth edges.

struct P { float x, y; };
using Shape = std::function<float(float, float)>;
struct Ink { float r, g, b; };
constexpr Ink rgb(int r, int g, int b) { return {float(r) / 255, float(g) / 255, float(b) / 255}; }

constexpr Ink kDark = rgb(22, 23, 29), kPad = rgb(38, 40, 49), kRing = rgb(176, 180, 194), kWhite = rgb(250, 249, 245),
              kFace = rgb(250, 248, 241), kSide = rgb(160, 156, 148), kLit = rgb(255, 210, 31);

Shape circle(float cx, float cy, float r) {
    return [=](float x, float y) { return std::hypot(x - cx, y - cy) - r; };
}
// Corner radii: top left, top right, bottom right, bottom left.
Shape rounded(float x0, float y0, float x1, float y1, float tl, float tr, float br, float bl) {
    return [=](float x, float y) {
        const float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
        const float r = x < cx ? (y < cy ? tl : bl) : (y < cy ? tr : br);
        const float qx = std::abs(x - cx) - (x1 - x0) / 2 + r, qy = std::abs(y - cy) - (y1 - y0) / 2 + r;
        return std::min(std::max(qx, qy), 0.0f) + std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) - r;
    };
}
Shape rounded(float x0, float y0, float x1, float y1, float r) { return rounded(x0, y0, x1, y1, r, r, r, r); }
Shape polygon(std::vector<P> v, float round = 0) {
    return [v = std::move(v), round](float x, float y) {
        float d = 1e9f;
        bool in = false;
        for (std::size_t i = 0, j = v.size() - 1; i < v.size(); j = i++) {
            const float ex = v[j].x - v[i].x, ey = v[j].y - v[i].y, wx = x - v[i].x, wy = y - v[i].y;
            const float t = std::clamp((wx * ex + wy * ey) / (ex * ex + ey * ey), 0.0f, 1.0f);
            d = std::min(d, std::hypot(wx - ex * t, wy - ey * t));
            if ((v[i].y > y) != (v[j].y > y) && x < ex * (y - v[i].y) / ey + v[i].x) in = !in;
        }
        return (in ? -d : d) - round;
    };
}
// Lines of one width through the points of each path.
Shape strokes(std::vector<std::vector<P>> paths, float width) {
    return [paths = std::move(paths), width](float x, float y) {
        float d = 1e9f;
        for (const auto& v : paths)
            for (std::size_t i = 0; i + 1 < v.size(); ++i) {
                const float ex = v[i + 1].x - v[i].x, ey = v[i + 1].y - v[i].y, wx = x - v[i].x, wy = y - v[i].y;
                const float n = ex * ex + ey * ey;
                const float t = n > 0 ? std::clamp((wx * ex + wy * ey) / n, 0.0f, 1.0f) : 0.0f;
                d = std::min(d, std::hypot(wx - ex * t, wy - ey * t));
            }
        return d - width / 2;
    };
}
Shape either(Shape a, Shape b) {
    return [a = std::move(a), b = std::move(b)](float x, float y) { return std::min(a(x, y), b(x, y)); };
}
Shape triangle(float cx, float cy, float r, int dir) {  // 0 up, 1 right, 2 down, 3 left
    const P p[3] = {{0, -r}, {r, r * 0.75f}, {-r, r * 0.75f}};
    std::vector<P> v;
    for (P q : p) {
        for (int i = 0; i < dir; ++i) q = {-q.y, q.x};
        v.push_back({cx + q.x, cy + q.y});
    }
    return polygon(std::move(v), r * 0.12f);
}

// --- letters ------------------------------------------------------------------------------
// Each is a few lines on a grid 4 wide and 6 tall; '|' lifts the pen.

const std::map<char, const char*>& letters() {
    static const std::map<char, const char*> m = {
        {'A', "0,6 2,0 4,6|0.7,4 3.3,4"},
        {'B', "2.6,3 0,3 0,0 2.6,0 3.5,0.4 3.8,1.5 3.5,2.6 2.6,3 3.7,3.4 4,4.5 3.7,5.6 2.6,6 0,6 0,3"},
        {'C', "4,1.2 3.4,0.3 2.3,0 1.2,0.3 0.3,1.4 0,3 0.3,4.6 1.2,5.7 2.3,6 3.4,5.7 4,4.8"},
        {'D', "0,0 0,6 2,6 3.3,5.4 4,4.2 4,1.8 3.3,0.6 2,0 0,0"},
        {'E', "3.8,0 0,0 0,6 3.8,6|0,3 3.2,3"},
        {'F', "3.8,0 0,0 0,6|0,3 3.2,3"},
        {'G', "4,1.2 3.4,0.3 2.3,0 1.2,0.3 0.3,1.4 0,3 0.3,4.6 1.2,5.7 2.3,6 3.4,5.7 4,4.8 4,3.2 2.4,3.2"},
        {'H', "0,0 0,6|4,0 4,6|0,3 4,3"},
        {'I', "2,0 2,6|0.8,0 3.2,0|0.8,6 3.2,6"},
        {'J', "3.4,0 3.4,4.4 2.9,5.6 1.8,6 0.7,5.6 0.2,4.6"},
        {'K', "0,0 0,6|4,0 0,3.6|1.4,2.5 4,6"},
        {'L', "0,0 0,6 3.6,6"},
        {'M', "0,6 0,0 2,3.6 4,0 4,6"},
        {'N', "0,6 0,0 4,6 4,0"},
        {'O', "2,0 0.7,0.5 0,1.8 0,4.2 0.7,5.5 2,6 3.3,5.5 4,4.2 4,1.8 3.3,0.5 2,0"},
        {'P', "0,6 0,0 2.6,0 3.7,0.5 4,1.7 3.7,2.9 2.6,3.4 0,3.4"},
        {'Q', "2,0 0.7,0.5 0,1.8 0,4.2 0.7,5.5 2,6 3.3,5.5 4,4.2 4,1.8 3.3,0.5 2,0|2.5,4.3 4.2,6.3"},
        {'R', "0,6 0,0 2.6,0 3.7,0.5 4,1.7 3.7,2.9 2.6,3.4 0,3.4|2.2,3.4 4,6"},
        {'S', "3.8,1 3,0.2 2,0 0.9,0.3 0.3,1.4 0.9,2.5 2,3 3.2,3.4 3.9,4.6 3.2,5.7 2,6 0.9,5.8 0.1,4.9"},
        {'T', "0,0 4,0|2,0 2,6"},
        {'U', "0,0 0,4.2 0.6,5.5 2,6 3.4,5.5 4,4.2 4,0"},
        {'V', "0,0 2,6 4,0"},
        {'W', "0,0 0.9,6 2,2 3.1,6 4,0"},
        {'X', "0,0 4,6|4,0 0,6"},
        {'Y', "0,0 2,3.1 4,0|2,3.1 2,6"},
        {'Z', "0,0 4,0 0,6 4,6"},
        {'0', "2,0 0.7,0.5 0.1,1.8 0.1,4.2 0.7,5.5 2,6 3.3,5.5 3.9,4.2 3.9,1.8 3.3,0.5 2,0|2.6,2.2 1.4,3.8"},
        {'1', "0.6,1.2 2.1,0 2.1,6|0.6,6 3.6,6"},
        {'2', "0.1,1.5 0.7,0.4 2,0 3.3,0.4 3.8,1.6 3.4,2.9 0,6 4,6"},
        {'3', "0.2,0.8 1.2,0.1 2.6,0.1 3.6,0.9 3.5,2.1 2.6,2.9 1.5,2.9|2.6,2.9 3.7,3.5 3.9,4.7 3.2,5.7 2,6 0.9,5.8 0.1,5"},
        {'4', "3,6 3,0 0,4.2 4,4.2"},
        {'5', "3.7,0 0.6,0 0.3,2.7 1.8,2.3 3.3,2.8 3.9,4.1 3.4,5.4 2,6 0.9,5.8 0.1,5"},
        {'6', "3.5,0.5 2.3,0 1,0.5 0.2,2 0.1,4 0.6,5.5 2,6 3.4,5.5 3.9,4.1 3.3,2.8 2,2.4 0.7,2.9 0.1,4"},
        {'7', "0,0 4,0 1.4,6"},
        {'8', "2,2.8 0.8,2.3 0.4,1.4 0.8,0.4 2,0 3.2,0.4 3.6,1.4 3.2,2.3 2,2.8 0.6,3.4 0,4.5 0.6,5.6 2,6 3.4,5.6 4,4.5 3.4,3.4 2,2.8"},
        {'9', "0.5,5.5 1.7,6 3,5.5 3.8,4 3.9,2 3.4,0.5 2,0 0.6,0.5 0.1,1.9 0.7,3.2 2,3.6 3.3,3.1 3.9,2"},
        {'-', "0.4,3 3.6,3"},
        {'+', "0.2,3 3.8,3|2,1.2 2,4.8"},
        {'=', "0.4,2 3.6,2|0.4,4 3.6,4"},
        {'*', "2,1.2 2,4.8|0.4,2.1 3.6,3.9|3.6,2.1 0.4,3.9"},
        {'/', "0.4,6 3.6,0"},
        {'\\', "0.4,0 3.6,6"},
        {'.', "2,5.8 2,5.9"},
        {',', "2.1,5.2 1.6,6.8"},
        {';', "2.1,2 2.1,2.1|2.1,5.2 1.6,6.8"},
        {'\'', "2,0 2,1.6"},
        {'`', "1.4,0 2.4,1.4"},
        {'[', "3,0 1.2,0 1.2,6 3,6"},
        {']', "1,0 2.8,0 2.8,6 1,6"},
        {'<', "3.6,0.8 0.4,3 3.6,5.2"},
        {'>', "0.4,0.8 3.6,3 0.4,5.2"},
        {'#', "1.2,0.4 1.2,5.6|2.8,0.4 2.8,5.6|0,2 4,2|0,4 4,4"},
        {'?', "0.2,1.4 0.8,0.4 2,0 3.2,0.4 3.8,1.5 3.4,2.6 2,3.4 2,4.2|2,5.8 2,5.9"},
        {' ', ""},
    };
    return m;
}

constexpr float kAdvance = 5.7f / 6;  // from one letter to the next, as a part of their height
float word_width(std::size_t n, float h) { return n ? (float(n) * kAdvance - 1.7f / 6) * h : 0; }

Shape word(const std::string& s, float cx, float cy, float h, float width) {
    std::vector<std::vector<P>> paths;
    float x = cx - word_width(s.size(), h) / 2;
    for (char c : s) {
        auto it = letters().find(c);
        if (it == letters().end()) it = letters().find('?');
        std::vector<P> path;
        for (const char* p = it->second; *p;) {
            char* end = nullptr;
            const float a = std::strtof(p, &end);
            const float b = std::strtof(end + 1, &end);
            path.push_back({x + a / 6 * h, cy - h / 2 + b / 6 * h});
            p = end;
            if (*p == '|') paths.push_back(std::exchange(path, {}));
            if (*p) ++p;
        }
        if (!path.empty()) paths.push_back(std::move(path));
        x += kAdvance * h;
    }
    return strokes(std::move(paths), width);
}

// --- the canvas ---------------------------------------------------------------------------

struct Canvas {
    SymbolPicture pic;
    float scale;  // pixels per unit

    Canvas(float aspect, int height) : scale(float(height) / 100) {
        pic.h = height;
        pic.w = std::max(1, int(std::ceil(aspect * float(height))));
        pic.rgba.resize(std::size_t(pic.w) * std::size_t(pic.h) * 4);
    }
    void fill(const Shape& s, Ink c) {
        for (int y = 0; y < pic.h; ++y)
            for (int x = 0; x < pic.w; ++x) {
                const float d = s((float(x) + 0.5f) / scale, (float(y) + 0.5f) / scale) * scale;
                const float a = std::clamp(0.5f - d, 0.0f, 1.0f);
                if (a <= 0) continue;
                std::uint8_t* p = &pic.rgba[(std::size_t(y) * std::size_t(pic.w) + std::size_t(x)) * 4];
                const float b = float(p[3]) / 255, out = a + b * (1 - a);
                const float in[3] = {c.r, c.g, c.b};
                for (int i = 0; i < 3; ++i)
                    p[i] = std::uint8_t(std::lround((in[i] * a + float(p[i]) / 255 * b * (1 - a)) / out * 255));
                p[3] = std::uint8_t(std::lround(out * 255));
            }
    }
    // A body with a light rim and a dark edge, so it stands out on light and dark alike.
    void body(const Shape& s, Ink c, Ink rim = kRing) {
        fill(s, kDark);
        fill([&](float x, float y) { return s(x, y) + 4; }, rim);
        fill([&](float x, float y) { return s(x, y) + 9; }, c);
    }
};

// --- keys ---------------------------------------------------------------------------------

float key_aspect(const std::string& k) {
    if (k == "@space") return 2.1f;
    if (k == "@return" || k == "@backspace" || k == "@tab" || k == "@shift") return 1.4f;
    if (!k.empty() && k[0] == '@') return 1.0f;
    return std::max(1.0f, (word_width(k.size(), k.size() > 1 ? 34.0f : 44.0f) + 42) / 100);
}

void key_cap(Canvas& c, float x0, float y0, float x1, float y1, float r) {
    const float lip = (y1 - y0) * 0.14f, e = (y1 - y0) * 0.05f;
    c.fill(rounded(x0, y0, x1, y1, r), kDark);
    c.fill(rounded(x0 + e, y0 + e, x1 - e, y1 - e, r - e), kSide);
    c.fill(rounded(x0 + e, y0 + e, x1 - e, y1 - e - lip, r - e), kFace);
}

Shape arrow(float cx, float cy, float r, int dir) {
    auto turn = [&](float x, float y) {
        for (int i = 0; i < dir; ++i) { const float t = x; x = -y; y = t; }
        return P{cx + x, cy + y};
    };
    return strokes({{turn(0, r), turn(0, -r)}, {turn(-r * 0.8f, -r * 0.2f), turn(0, -r), turn(r * 0.8f, -r * 0.2f)}}, r * 0.42f);
}

void draw_key(Canvas& c, const std::string& k) {
    const float w = key_aspect(k) * 100, cx = w / 2, cy = 44;
    key_cap(c, 3, 3, w - 3, 97, 18);
    static const std::map<std::string, int> arrows = {{"@up", 0}, {"@right", 1}, {"@down", 2}, {"@left", 3}};
    if (auto it = arrows.find(k); it != arrows.end()) c.fill(arrow(cx, cy, 23, it->second), kDark);
    else if (k == "@return")
        c.fill(strokes({{{cx + 28, cy - 20}, {cx + 28, cy + 8}, {cx - 28, cy + 8}}, {{cx - 11, cy - 9}, {cx - 28, cy + 8}, {cx - 11, cy + 25}}}, 9), kDark);
    else if (k == "@backspace") {
        c.fill(strokes({{{cx - 36, cy}, {cx - 14, cy - 22}, {cx + 34, cy - 22}, {cx + 34, cy + 22}, {cx - 14, cy + 22}, {cx - 36, cy}}}, 8), kDark);
        c.fill(strokes({{{cx, cy - 9}, {cx + 18, cy + 9}}, {{cx + 18, cy - 9}, {cx, cy + 9}}}, 8), kDark);
    } else if (k == "@space")
        c.fill(strokes({{{cx - 44, cy - 2}, {cx - 44, cy + 15}, {cx + 44, cy + 15}, {cx + 44, cy - 2}}}, 9), kDark);
    else if (k == "@tab")
        c.fill(strokes({{{cx - 30, cy}, {cx + 22, cy}}, {{cx + 6, cy - 16}, {cx + 22, cy}, {cx + 6, cy + 16}}, {{cx + 32, cy - 18}, {cx + 32, cy + 18}}}, 8), kDark);
    else if (k == "@shift")
        c.fill(strokes({{{cx, cy - 27}, {cx + 27, cy + 2}, {cx + 12, cy + 2}, {cx + 12, cy + 24}, {cx - 12, cy + 24}, {cx - 12, cy + 2}, {cx - 27, cy + 2}, {cx, cy - 27}}}, 8), kDark);
    else c.fill(word(k, cx, cy, k.size() > 1 ? 34.0f : 44.0f, k.size() > 1 ? 7.0f : 8.5f), kDark);
}

// --- controllers --------------------------------------------------------------------------

// Families of controllers whose buttons look alike.
const char* family(SDL_GamepadType t) {
    switch (t) {
        case SDL_GAMEPAD_TYPE_XBOXONE: return "xbox";
        case SDL_GAMEPAD_TYPE_PS3: return "ps3";
        case SDL_GAMEPAD_TYPE_PS4: return "ps4";
        case SDL_GAMEPAD_TYPE_PS5: return "ps5";
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return "switch";
        case SDL_GAMEPAD_TYPE_GAMECUBE: return "gamecube";
        case SDL_GAMEPAD_TYPE_STEAM: return "steam";
        default: return "xbox360";  // and any pad laid out like one
    }
}

struct PadLook {
    std::string fam, what;
    bool ps() const { return fam[0] == 'p'; }
};
PadLook pad_look(const std::string& name) {
    const std::size_t at = name.find('/');
    return {name.substr(0, at), name.substr(at + 1)};
}

// What is written on a shoulder, trigger, paddle or stick; empty for buttons with a picture.
std::string pad_word(const PadLook& p) {
    const std::string& f = p.fam;
    const bool numbered = p.ps() || f == "steam", nin = f == "switch", gc = f == "gamecube";
    const std::string& w = p.what;
    if (w == "leftshoulder") return numbered ? "L1" : nin ? "L" : gc ? "L" : "LB";
    if (w == "rightshoulder") return numbered ? "R1" : nin ? "R" : gc ? "Z" : "RB";
    if (w == "lefttrigger") return numbered ? "L2" : nin ? "ZL" : gc ? "L" : "LT";
    if (w == "righttrigger") return numbered ? "R2" : nin ? "ZR" : gc ? "R" : "RT";
    if (w == "leftstick") return numbered ? "L3" : nin || gc ? "L" : "LS";
    if (w == "rightstick") return numbered ? "R3" : nin || gc ? "R" : "RS";
    if (w == "right-stick") return "R";
    if (w == "paddle1") return f == "steam" ? "R4" : "P1";
    if (w == "paddle2") return f == "steam" ? "L4" : "P3";
    if (w == "paddle3") return f == "steam" ? "R5" : "P2";
    if (w == "paddle4") return f == "steam" ? "L5" : "P4";
    if (w == "back" && f == "ps3") return "SELECT";
    if (w == "back" && f == "ps4") return "SHARE";
    if (w == "start" && f == "ps4") return "OPTIONS";
    if (w == "start" && (f == "ps3" || gc)) return "START";
    return {};
}

bool face(const std::string& w) { return w == "a" || w == "b" || w == "x" || w == "y"; }

// Buttons drawn as a circle or another square picture; everything else is as wide as its word.
float pad_aspect(const PadLook& p) {
    const std::string& w = p.what;
    if (face(w) || w == "guide" || w == "leftstick" || w == "rightstick" || w == "stick" || w == "right-stick" || w.rfind("dpad", 0) == 0) return 1;
    if (w == "steer") return 1.7f;
    if (w == "touchpad") return 1.6f;
    if (w == "leftshoulder" || w == "rightshoulder") return 1.5f;
    if (w == "lefttrigger" || w == "righttrigger") return 1.2f;
    if (w.rfind("paddle", 0) == 0) return 1.1f;
    const std::string s = pad_word(p);
    if (!s.empty()) return (word_width(s.size(), 28) + 56) / 100;
    if (w == "back" || w == "start") return p.fam == "xbox" || p.fam == "switch" ? 1.0f : 1.35f;
    return (word_width(w.size(), 28) + 56) / 100;
}

void draw_face(Canvas& c, const PadLook& p) {
    const std::string& f = p.fam;
    // By place: a south, b east, x west, y north.
    const int at = p.what == "a" ? 0 : p.what == "b" ? 1 : p.what == "x" ? 2 : 3;
    const Shape round = circle(50, 50, 48);
    if (p.ps()) {
        static const Ink colour[] = {rgb(130, 178, 240), rgb(255, 104, 104), rgb(238, 150, 208), rgb(66, 208, 168)};
        const bool white = f == "ps5";  // the DualSense's are grey on white
        c.body(round, white ? kWhite : kPad, white ? rgb(206, 208, 216) : kRing);
        const Ink ink = white ? rgb(70, 73, 86) : colour[at];
        const float w = 8;
        if (at == 0) c.fill(strokes({{{31, 31}, {69, 69}}, {{69, 31}, {31, 69}}}, w), ink);
        if (at == 1) c.fill([](float x, float y) { return std::abs(std::hypot(x - 50, y - 50) - 21) - 4; }, ink);
        if (at == 2) c.fill(strokes({{{32, 32}, {68, 32}, {68, 68}, {32, 68}, {32, 32}}}, w), ink);
        if (at == 3) c.fill(strokes({{{50, 26}, {73, 64}, {27, 64}, {50, 26}}}, w), ink);
        return;
    }
    static const char* xbox[] = {"A", "B", "X", "Y"};
    static const char* nintendo[] = {"B", "A", "Y", "X"};
    static const char* cube[] = {"A", "X", "B", "Y"};
    const std::string s = f == "switch" ? nintendo[at] : f == "gamecube" ? cube[at] : xbox[at];
    static const Ink vivid[] = {rgb(62, 168, 62), rgb(218, 48, 44), rgb(38, 112, 208), rgb(245, 182, 32)};
    static const Ink bright[] = {rgb(124, 222, 92), rgb(255, 100, 92), rgb(96, 172, 255), rgb(255, 212, 70)};
    Ink ground = kPad, ink = kWhite;
    if (f == "xbox360") {
        ground = vivid[at];
        if (at == 3) ink = kDark;
    } else if (f == "xbox") ink = bright[at];
    else if (f == "gamecube") {
        static const Ink colour[] = {rgb(28, 158, 134), rgb(150, 154, 166), rgb(206, 44, 52), rgb(150, 154, 166)};
        ground = colour[at];
        if (at == 1 || at == 3) ink = kDark;
    }
    c.body(round, ground);
    c.fill(word(s, 50, 50, 44, 10), ink);
}

void draw_pad(Canvas& c, const PadLook& p) {
    const std::string& f = p.fam;
    const std::string& w = p.what;
    const float wide = pad_aspect(p) * 100, cx = wide / 2;
    const std::string s = pad_word(p);
    if (face(w)) return draw_face(c, p);
    if (w.rfind("dpad", 0) == 0) {
        const Shape cross = either(rounded(33, 2, 67, 98, 9), rounded(2, 33, 98, 67, 9));
        c.body(cross, kPad);
        const bool all = w == "dpad";
        const char* arms[] = {"up", "right", "down", "left"};
        for (int i = 0; i < 4; ++i) {
            const bool on = all || w.find(arms[i]) != std::string::npos;
            const P at[] = {{50, 22}, {78, 50}, {50, 78}, {22, 50}};
            if (on) c.fill(triangle(at[i].x, at[i].y, 12, i), kLit);
        }
        return;
    }
    if (w == "stick" || w == "right-stick" || w == "steer" || w == "leftstick" || w == "rightstick") {
        if (w == "steer") {
            for (const auto& [x, dir] : {std::pair<float, int>{16.0f, 3}, {wide - 16, 1}}) {
                c.fill([t = triangle(x, 50, 17, dir)](float px, float py) { return t(px, py) - 4; }, kDark);
                c.fill(triangle(x, 50, 16, dir), kLit);
            }
            c.body(circle(cx, 50, 46), kPad);
            c.fill(circle(cx, 50, 24), kRing);
            return;
        }
        c.body(circle(50, 50, 48), kPad);
        if (s.empty() || w == "stick" || w == "right-stick") c.fill(circle(50, 50, w == "stick" ? 25.0f : 34.0f), kRing);
        if (!s.empty() && w != "stick") c.fill(word(s, 50, 50, s.size() > 1 ? 32.0f : 40.0f, 8), kWhite);
        return;
    }
    if (w == "leftshoulder" || w == "rightshoulder") {
        const bool left = w[0] == 'l';
        c.body(rounded(2, 16, wide - 2, 84, left ? 34.0f : 12.0f, left ? 12.0f : 34.0f, 12, 12), kPad);
        c.fill(word(s, cx, 51, 34, 8), kWhite);
        return;
    }
    if (w == "lefttrigger" || w == "righttrigger") {
        const bool left = w[0] == 'l';
        c.body(rounded(2, 2, wide - 2, 98, left ? 52.0f : 24.0f, left ? 24.0f : 52.0f, 14, 14), kPad);
        c.fill(word(s, cx + (s.size() == 1 ? 0.0f : left ? 3.0f : -3.0f), 60, 34, 8), kWhite);
        return;
    }
    if (w == "guide") {
        c.body(circle(50, 50, 48), kPad);
        c.fill(polygon({{50, 24}, {77, 48}, {68, 48}, {68, 72}, {32, 72}, {32, 48}, {23, 48}}, 2), kWhite);
        return;
    }
    if (w == "touchpad") {
        c.body(rounded(2, 8, wide - 2, 92, 18), kPad);
        c.fill(circle(cx, 50, 13), kLit);
        return;
    }
    const Shape pill = wide <= 100 ? circle(50, 50, 44) : rounded(2, 18, wide - 2, 82, 30);
    c.body(pill, kPad);
    if (!s.empty()) {
        c.fill(word(s, cx, 50, s.size() > 2 ? 28.0f : 34.0f, s.size() > 2 ? 6.5f : 8.0f), kWhite);
    } else if (w == "back" && f == "xbox360") c.fill(triangle(cx - 2, 50, 18, 3), kWhite);
    else if (w == "start" && f == "xbox360") c.fill(triangle(cx + 2, 50, 18, 1), kWhite);
    else if (w == "back" && f == "switch") c.fill(strokes({{{32, 50}, {68, 50}}}, 11), kWhite);
    else if (w == "start" && f == "switch") c.fill(strokes({{{32, 50}, {68, 50}}, {{50, 32}, {50, 68}}}, 11), kWhite);
    else if (w == "back" && f == "ps5")  // Create: three short rays
        c.fill(strokes({{{cx, 36}, {cx, 64}}, {{cx - 27, 41}, {cx - 17, 64}}, {{cx + 27, 41}, {cx + 17, 64}}}, 8), kWhite);
    else if (w == "start")  // the three lines of a menu
        c.fill(strokes({{{cx - 19, 36}, {cx + 19, 36}}, {{cx - 19, 50}, {cx + 19, 50}}, {{cx - 19, 64}, {cx + 19, 64}}}, 7), kWhite);
    else if (w == "back") {  // View: one window over another
        c.fill(strokes({{{cx - 17, 33}, {cx + 7, 33}, {cx + 7, 55}, {cx - 17, 55}, {cx - 17, 33}}}, 6), kWhite);
        c.fill(rounded(cx - 10, 42, cx + 22, 72, 4), kPad);
        c.fill(strokes({{{cx - 6, 46}, {cx + 18, 46}, {cx + 18, 68}, {cx - 6, 68}, {cx - 6, 46}}}, 6), kWhite);
    } else c.fill(word(upper(w), cx, 50, 28, 6.5f), kWhite);
}

bool is_key(const std::string& name) { return name.rfind("key/", 0) == 0; }

} // namespace

std::string symbol(const std::string& name) { return kOpen + name + kClose; }

std::string key_symbol(SDL_Scancode key) {
    static const std::map<SDL_Scancode, const char*> special = {
        {SDL_SCANCODE_UP, "@up"}, {SDL_SCANCODE_DOWN, "@down"}, {SDL_SCANCODE_LEFT, "@left"}, {SDL_SCANCODE_RIGHT, "@right"},
        {SDL_SCANCODE_RETURN, "@return"}, {SDL_SCANCODE_SPACE, "@space"}, {SDL_SCANCODE_BACKSPACE, "@backspace"},
        {SDL_SCANCODE_TAB, "@tab"}, {SDL_SCANCODE_LSHIFT, "@shift"}, {SDL_SCANCODE_RSHIFT, "@shift"},
        {SDL_SCANCODE_ESCAPE, "ESC"}, {SDL_SCANCODE_LCTRL, "CTRL"}, {SDL_SCANCODE_RCTRL, "R CTRL"},
        {SDL_SCANCODE_LALT, "ALT"}, {SDL_SCANCODE_RALT, "R ALT"}, {SDL_SCANCODE_LGUI, "WIN"}, {SDL_SCANCODE_RGUI, "WIN"},
        {SDL_SCANCODE_CAPSLOCK, "CAPS"}, {SDL_SCANCODE_PAGEUP, "PGUP"}, {SDL_SCANCODE_PAGEDOWN, "PGDN"},
        {SDL_SCANCODE_INSERT, "INS"}, {SDL_SCANCODE_DELETE, "DEL"}, {SDL_SCANCODE_PRINTSCREEN, "PRTSC"},
        {SDL_SCANCODE_SCROLLLOCK, "SCRLK"}, {SDL_SCANCODE_NUMLOCKCLEAR, "NUMLK"}, {SDL_SCANCODE_APPLICATION, "MENU"}};
    if (auto it = special.find(key); it != special.end()) return symbol(std::string("key/") + it->second);
    std::string name = SDL_GetScancodeName(key);
    if (name.empty()) return "None";
    if (name.rfind("Keypad ", 0) == 0) name = "NUM " + name.substr(7);
    else {
        // The letter printed there: a French keyboard has A where an English one has Q.
        const SDL_Keycode k = SDL_GetKeyFromScancode(key, SDL_KMOD_NONE, false);
        if (k > ' ' && k < 127) name = std::string(1, char(k));
    }
    return symbol("key/" + upper(name));
}

std::string keys_symbols(const std::string& list) {
    const auto keys = parse_keys(list);
    if (keys.empty()) return "None";
    std::string out;
    for (std::size_t i = 0; i < keys.size(); ++i) out += (i == 0 ? "" : i + 1 == keys.size() ? " or " : " ") + key_symbol(keys[i]);
    return out;
}

std::string first_key_symbol(const std::string& list) {
    const auto keys = parse_keys(list);
    return keys.empty() ? "None" : key_symbol(keys[0]);
}

std::string arrow_keys_symbols() {
    return key_symbol(SDL_SCANCODE_LEFT) + key_symbol(SDL_SCANCODE_UP) + key_symbol(SDL_SCANCODE_DOWN) + key_symbol(SDL_SCANCODE_RIGHT);
}

std::string pad_symbol(const std::string& binding, SDL_GamepadType type) {
    const PadBinding p = parse_pad(binding);
    if (!p.valid) return "None";
    std::string what;
    if (p.trigger) what = p.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? "lefttrigger" : "righttrigger";
    else switch (p.button) {
        case SDL_GAMEPAD_BUTTON_SOUTH: what = "a"; break;
        case SDL_GAMEPAD_BUTTON_EAST: what = "b"; break;
        case SDL_GAMEPAD_BUTTON_WEST: what = "x"; break;
        case SDL_GAMEPAD_BUTTON_NORTH: what = "y"; break;
        case SDL_GAMEPAD_BUTTON_DPAD_UP: what = "dpad-up"; break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: what = "dpad-down"; break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: what = "dpad-left"; break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: what = "dpad-right"; break;
        default: what = SDL_GetGamepadStringForButton(p.button); break;  // "back", "leftshoulder", "paddle1"...
    }
    return symbol(std::string(family(type)) + "/" + what);
}

std::string pad_move_symbol(PadMove m, SDL_GamepadType type) {
    static const char* what[] = {"dpad", "dpad-up-down", "dpad-left-right", "stick", "right-stick", "steer"};
    return symbol(std::string(family(type)) + "/" + what[int(m)]);
}

std::vector<TextPiece> text_pieces(const std::string& s) {
    std::vector<TextPiece> out;
    for (std::size_t pos = 0; pos < s.size();) {
        const std::size_t open = s.find(kOpen, pos), close = open == std::string::npos ? open : s.find(kClose, open);
        if (close == std::string::npos) {
            out.push_back({s.substr(pos), false});
            break;
        }
        if (open > pos) out.push_back({s.substr(pos, open - pos), false});
        out.push_back({s.substr(open + 1, close - open - 1), true});
        pos = close + 1;
    }
    return out;
}

float text_cells(const std::string& s) {
    if (s.find(kOpen) == std::string::npos) return float(s.size());
    float n = 0;
    for (const auto& p : text_pieces(s)) n += p.symbol ? symbol_aspect(p.text) * kSymbolHeight + 0.25f : float(p.text.size());
    return n;
}

std::string upper_text(const std::string& s) {
    std::string out;
    for (const auto& p : text_pieces(s)) out += p.symbol ? symbol(p.text) : upper(p.text);
    return out;
}

float symbol_aspect(const std::string& name) { return is_key(name) ? key_aspect(name.substr(4)) : pad_aspect(pad_look(name)); }

SymbolPicture draw_symbol(const std::string& name, int height) {
    Canvas c(symbol_aspect(name), std::max(1, height));
    if (is_key(name)) draw_key(c, name.substr(4));
    else draw_pad(c, pad_look(name));
    return std::move(c.pic);
}

} // namespace offroad
