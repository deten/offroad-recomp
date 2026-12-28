// Unit tests for the HD view and what it is made from: where things are drawn in a picture of
// any shape, textures made again after a device is lost, pictures made on a thread, scenes held
// while a state loads, what a pack may say, and the limits of a custom track's road. Everything
// they need is made here.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

#if defined(__APPLE__) && defined(__aarch64__) && !defined(OFFROAD_SCALAR_SCANLINE)
#include "machine/leland/scanline_neon.h"
#endif
#include "core/paths.h"
#include "present/hd_picture.h"
#include "present/hd_scene.h"
#include "present/presenter.h"
#include "present/shader_chain.h"
#include "track/custom_track.h"
#include "track/track_hd.h"

const std::filesystem::path& test_temp();  // in test_main.cpp

using namespace offroad;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            ++failures;                                                  \
        }                                                                \
    } while (0)

namespace {

using Pixels = std::vector<std::uint32_t>;

// Exercise full vector blocks, mixed alpha fallback, clamped edges and an odd tail.
static void test_picture_scaling() {
    Picture pic;
    pic.w = 35;
    pic.h = 3;
    pic.px.resize(105);
    for (int i = 0; i < 105; ++i) pic.px[i] = 0xff000000u | ((i % 5) * 0x050301u);
    pic.px[35 + 17] = 0x00ffffffu;
    const auto levels = with_halves(pic, 1);
    CHECK(levels.size() == 2);
    if (levels.size() != 2) return;
    CHECK(levels[1].px.size() == 17);
    for (int x = 0; x < 17; ++x) {
        const auto v = (2 * x) % 5;
        const auto u = (v + 1) % 5;
        const auto expected = x == 8 ? 0xbf070401u : 0xff000000u |
            ((v + u + 1) / 2) | (((v + u) * 3 + 1) / 2 << 8) | (((v + u) * 5 + 1) / 2 << 16);
        CHECK(levels[1].px.at(x) == expected);
    }
    Pixels out;
    pic.px[36] = pic.px[2];
    twice(pic.px, pic.w, pic.h, out);
    CHECK(out.size() == 420);
    auto at = [&](int x, int y) { return pic.px[std::clamp(y, 0, 2) * 35 + std::clamp(x, 0, 34)]; };
    for (int y = 0; y < 6; ++y) {
        for (int x = 0; x < 70; ++x) {
            const int i = x / 2, j = y / 2, dx = x % 2 ? 1 : -1, dy = y % 2 ? 1 : -1;
            const auto a = at(i + dx, j), b = at(i, j + dy);
            const bool corner = a == b && a != at(i - dx, j) && b != at(i, j - dy);
            CHECK(out.at(y * 70 + x) == (corner ? a : at(i, j)));
        }
    }
}

// A picture in memory and a renderer that draws to it.
struct Screen {
    SDL_Surface* surface;
    SDL_Renderer* r;
    Screen(int w, int h) : surface(SDL_CreateSurface(w, h, SDL_PIXELFORMAT_XRGB8888)), r(SDL_CreateSoftwareRenderer(surface)) { CHECK(r != nullptr); }
    ~Screen() {
        close();
        SDL_DestroySurface(surface);
    }
    Screen(const Screen&) = delete;
    Screen& operator=(const Screen&) = delete;
    void close() {
        if (r) SDL_DestroyRenderer(r);
        r = nullptr;
    }
    void clear() {
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_RenderClear(r);
    }
    Pixels read() {
        SDL_RenderPresent(r);
        Pixels out(std::size_t(surface->w) * std::size_t(surface->h));
        for (int y = 0; y < surface->h; ++y) {
            const auto* row = reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(surface->pixels) + y * surface->pitch);
            for (int x = 0; x < surface->w; ++x) out[std::size_t(y) * std::size_t(surface->w) + std::size_t(x)] = row[x] & 0xffffff;
        }
        return out;
    }
};

void write(const fs::path& file, const std::string& text) { std::ofstream(file, std::ios::binary) << text; }

void write_png(const fs::path& file, int w, int h, std::uint32_t argb) {
    SDL_Surface* s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_ARGB8888);
    SDL_FillSurfaceRect(s, nullptr, argb);
    CHECK(SDL_SavePNG(s, path_to_utf8(file).c_str()));
    SDL_DestroySurface(s);
}

constexpr const char* kBox =
    "mtllib box.mtl\nusemtl team\n"
    "v -12 -6 0\nv 12 -6 0\nv 12 6 0\nv -12 6 0\nv -12 -6 8\nv 12 -6 8\nv 12 6 8\nv -12 6 8\n"
    "f 5 6 7 8\nf 1 2 6 5\nf 2 3 7 6\nf 3 4 8 7\nf 4 1 5 8\nf 4 3 2 1\n";

// A pack with one scene, of level green ground: a box for a truck and for the pickups.
fs::path make_pack(const std::string& name, const std::string& view, const std::string& more = "") {
    const fs::path pack = test_temp() / ("hd-" + name), dir = pack / "scenes" / "one";
    std::error_code ec;
    fs::remove_all(pack, ec);
    fs::create_directories(dir, ec);
    write_png(dir / "background.png", 320, 240, 0xff20a040u);
    write_png(dir / "depth.png", 320, 240, 0xff8000ffu);
    write_png(dir / "puff.png", 16, 16, 0xffffffffu);
    write(dir / "box.mtl", "newmtl team\nKd 1 1 1\n");
    write(dir / "box.obj", kBox);
    write(dir / "scene.txt", "view = " + view + "\nbackground = background.png\ndepth = depth.png\ntruck = box.obj\nmoney = box.obj\npuff = puff.png\n" + more);
    return pack;
}

// What a game's frame holds, to draw a scene from.
struct Game {
    int w = 320, h = 240;
    std::vector<std::uint16_t> pens;
    std::vector<std::uint8_t> owner;
    std::array<std::uint32_t, 1024> palette{};
    std::vector<FrameSprite> sprites;
    RaceBoard board;
    BoardPlace place{};
    HdScenes::Frame f;
    Game(int width, int height) : w(width), h(height), pens(std::size_t(width * height), 0), owner(pens.size(), 0) {
        palette.fill(0xffffff);
        f.view = 0xab;
        f.serial = 1;
    }
    std::size_t at(int x, int y) const { return std::size_t(y) * std::size_t(w) + std::size_t(x); }
    void ink(int x0, int y0, int width, int height, std::uint8_t who = 0) {
        for (int y = std::max(y0, 0); y < std::min(y0 + height, h); ++y)
            for (int x = std::max(x0, 0); x < std::min(x0 + width, w); ++x) pens[at(x, y)] = 0x40, owner[at(x, y)] = who;
    }
    FrameSprite& add(std::uint16_t id, int x, int y, int size) {
        FrameSprite s;
        s.id = id;
        s.x = s.left = std::int16_t(x);
        s.y = s.top = std::int16_t(y);
        s.width = s.height = std::int16_t(size);
        sprites.push_back(s);
        ink(x, y, size, size, std::uint8_t(sprites.size()));
        return sprites.back();
    }
    const HdScenes::Frame& frame() {
        f.width = w;
        f.height = h;
        f.pens = pens.data();
        f.palette = palette.data();
        f.sprites = &sprites;
        f.sprite_at = owner.data();
        return f;
    }
};

struct Box {  // of what changed, as parts of the whole picture
    double x0 = 9, y0 = 9, x1 = -9, y1 = -9;
    int count = 0;
};
Box changed(const Pixels& a, const Pixels& b, int w, int h) {
    Box q;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const std::uint32_t p = a[std::size_t(y * w + x)], o = b[std::size_t(y * w + x)];
            int most = 0;
            for (int s = 0; s <= 16; s += 8) most = std::max(most, std::abs(int(p >> s & 255) - int(o >> s & 255)));
            if (most < 40) continue;
            ++q.count;
            q.x0 = std::min(q.x0, double(x) / w), q.x1 = std::max(q.x1, double(x + 1) / w);
            q.y0 = std::min(q.y0, double(y) / h), q.y1 = std::max(q.y1, double(y + 1) / h);
        }
    return q;
}

// Everything the scene draws keeps its place on the ground when the picture is stretched to the
// window: it covers the same part of a picture of any shape.
void test_stretch() {
    struct View { const char* name; const char* more; int w, h; double shown_w; };
    static constexpr View kViews[] = {{"arcade", "", 320, 240, 320},
                                      {"snes", "camera = snes\n", 256, 224, 256 * 8.0 / 7},
                                      {"nes", "camera = nes\n", 256, 240, 256 * 8.0 / 7},
                                      {"wide", "", 427, 240, 427}};
    static constexpr const char* kThings[] = {"truck", "flag", "money", "dust", "text", "board"};
    for (const View& v : kViews) {
        const fs::path pack = make_pack(std::string("stretch-") + v.name, "00000000000000ab", v.more);
        const bool wide = v.w > 320;
        auto draw = [&](int thing, int w, int h) {
            HdScenes scenes;
            CHECK(scenes.load(pack) == 1);
            if (wide) {
                CHECK(scenes.make(0xcd, 0xab, [&](HdScenes::Made& m) {
                    m.width = v.w;
                    m.back = {v.w, 240, Pixels(std::size_t(v.w) * 240, 0xff20a040u)};
                    m.dw = m.dh = 1;
                    m.height = {0};
                    m.sunlit = {255};
                    return true;
                }));
            }
            CHECK(scenes.wait(wide ? 0xcd : 0xab));
            Game g(v.w, v.h);
            if (wide) g.f.view = 0xcd;
            if (thing == 0) {
                FrameSprite& s = g.add(0x400b, 0, 0, 0);
                s.posed = true;
                s.pose.x = 200 * 32;
                s.pose.y = 100 * 32;
            }
            if (thing == 1) g.add(0x4147, 150, 120, 8);
            if (thing == 2) g.add(0x4007, 60, 150, 12).flags = 0x0a;
            if (thing == 3) g.add(0x4177, 200, 60, 14);
            if (thing == 4) g.ink(180, 40, 30, 8);
            if (thing == 5 && v.w >= 320) {
                g.place = {v.w - 90, 20, 0, 0, 0, 0, 0};
                g.f.board = &g.board;
                g.f.board_at = &g.place;
                g.ink(v.w - 90, 20, kBoardW, kBoardH);
            }
            Screen s(w, h);
            s.clear();
            CHECK(scenes.draw(s.r, g.frame(), {0, 0, float(w), float(h)}, nullptr, 0));
            return s.read();
        };
        const int uw = int(std::lround(v.shown_w * 3)), uh = v.h * 3;
        const Pixels empty = draw(-1, uw, uh);
        for (int thing = 0; thing < 6; ++thing) {
            if (thing == 5 && v.w < 320) continue;  // the consoles have no such board
            const Box even = changed(draw(thing, uw, uh), empty, uw, uh);
            CHECK(even.count > 100);
            for (const auto [w, h] : {std::pair{1280, 480}, std::pair{600, 900}, std::pair{1280, 800}, std::pair{500, 480}}) {
                const Box q = changed(draw(thing, w, h), draw(-1, w, h), w, h);
                const double ox = 2.5 / w + 1.5 / uw, oy = 2.5 / h + 1.5 / uh;
                const bool same = std::abs(q.x0 - even.x0) < ox && std::abs(q.x1 - even.x1) < ox && std::abs(q.y0 - even.y0) < oy && std::abs(q.y1 - even.y1) < oy;
                if (!same)
                    std::printf("  %s, %s at %dx%d: %.4f-%.4f, %.4f-%.4f, not %.4f-%.4f, %.4f-%.4f\n", v.name, kThings[thing], w, h, q.x0, q.x1, q.y0, q.y1,
                                even.x0, even.x1, even.y0, even.y1);
                CHECK(same);
            }
        }
    }
}

FrameSprite truck_at(int x, int y) {
    FrameSprite s;
    s.id = 0x400b;
    s.posed = true;
    s.pose.x = std::int16_t(x * 32);
    s.pose.y = std::int16_t(y * 32);
    s.x = std::int16_t(x + 0.33203 * y - 71);
    s.y = std::int16_t(241 - 0.6640625 * y);
    s.left = std::int16_t(s.x - 10);
    s.top = std::int16_t(s.y - 10);
    s.width = s.height = 20;
    return s;
}

// The renderer is destroyed and made again: the same picture, from textures of the new one.
void test_scene_remake() {
    const fs::path pack = make_pack("remake", "00000000000000ab");
    HdScenes scenes;
    CHECK(scenes.load(pack) == 1 && scenes.wait(0xab));
    Game g(320, 240);
    g.sprites.push_back(truck_at(200, 100));
    g.add(0x4147, 100, 100, 8);
    g.add(0x4177, 60, 60, 14);
    g.ink(20, 20, 20, 10);
    const SDL_FRect all{0, 0, 640, 480};
    Screen a(640, 480), b(640, 480);
    a.clear();
    CHECK(scenes.draw(a.r, g.frame(), all, nullptr, 0));
    const Pixels before = a.read();
    scenes.remake(nullptr);
    a.close();
    scenes.remake(b.r);
    b.clear();
    CHECK(scenes.draw(b.r, g.frame(), all, nullptr, 0));
    CHECK(b.read() == before);
    scenes.remake(b.r);  // the device alone was reset
    b.clear();
    CHECK(scenes.draw(b.r, g.frame(), all, nullptr, 0));
    CHECK(b.read() == before);
    scenes.clear();  // before the renderer goes
}

// Loose pieces of a truck beside it, there for a frame, are not shown as text; text is.
void test_loose_ink() {
    const fs::path pack = make_pack("loose", "00000000000000ab");
    HdScenes scenes;
    CHECK(scenes.load(pack) == 1 && scenes.wait(0xab));
    Screen s(640, 480);
    Game g(320, 240);
    g.sprites.push_back(truck_at(200, 100));
    const FrameSprite t = g.sprites[0];
    g.palette[0x40] = 0x0000ff;
    auto blue = [&](int x, int y) {
        s.clear();
        CHECK(scenes.draw(s.r, g.frame(), {0, 0, 640, 480}, nullptr, 0));
        const std::uint32_t c = s.read()[std::size_t(y * 2 * 640 + x * 2)];
        ++g.f.serial;
        return (c & 255) > 200 && (c >> 16) < 60;
    };
    const int bx = t.left - 8, by = t.top - 8;  // beside it
    CHECK(!blue(bx + 2, by + 2));
    g.ink(bx, by, 5, 5);
    CHECK(!blue(bx + 2, by + 2));  // new: may be a scrap
    CHECK(!blue(bx + 2, by + 2));
    CHECK(blue(bx + 2, by + 2));  // it stayed
    g.ink(20, 20, 5, 5);
    CHECK(blue(22, 22));  // far from any truck: at once
    g.sprites.push_back(t);  // a number over the truck, which is a sprite: at once
    g.sprites.back().posed = false;
    g.sprites.back().id = 0x4003;
    g.ink(t.left + 2, t.top - 6, 5, 5, 2);
    CHECK(blue(t.left + 4, t.top - 4));
}

// A picture still being made holds nothing up: neither the next one nor the end of the game.
void test_make() {
    const fs::path pack = make_pack("make", "00000000000000ab");
    using Clock = std::chrono::steady_clock;
    auto ms = [](Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); };
    std::atomic<int> running{0}, told{0};
    auto slow = [&](HdScenes::Made& m) {  // as a painting is: it looks up now and then
        ++running;
        for (int i = 0; i < 400 && !*m.stop; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (*m.stop) ++told;
        --running;
        return false;
    };
    auto quick = [](HdScenes::Made& m) {
        m.back = {320, 240, Pixels(320 * 240, 0xff102030u)};
        m.dw = m.dh = 1;
        m.height = {0};
        m.sunlit = {255};
        return true;
    };
    {
        HdScenes scenes;
        CHECK(scenes.load(pack) == 1);
        CHECK(!scenes.make(1, 0x99, quick));  // no such scene to be like
        CHECK(scenes.make(1, 0xab, slow));
        while (!running) std::this_thread::yield();
        const auto start = Clock::now();
        CHECK(scenes.make(1, 0xab, slow));
        CHECK(scenes.make(2, 0xab, quick));
        CHECK(ms(start) < 200);  // the slow ones would take two seconds each
        CHECK(!scenes.has(1) && scenes.wait(2) && scenes.has(2));
        CHECK(scenes.make(3, 0xab, [](HdScenes::Made&) -> bool { throw std::bad_alloc(); }));
        CHECK(!scenes.wait(3));
        CHECK(scenes.make(4, 0xab, slow));
    }
    CHECK(running == 0 && told >= 1);  // no thread outlives the scenes

    // The painter of custom tracks does stop when told.
    const track::TrackDesc desc = track::samples()[0];
    track::HdTrack picture;
    std::atomic<bool> stop{true};
    CHECK(!track::draw_hd(desc, 6, picture, {}, &stop));
    stop = false;
    std::thread later([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        stop = true;
    });
    CHECK(!track::draw_hd(desc, 24, picture, {}, &stop));  // sixteen times the game's size: seconds
    later.join();
    CHECK(track::draw_hd(desc, 1, picture) && picture.w == 320);
}

// A frame of the arcade's as the machine gives it, with one truck.
struct Arcade {
    FrameBuffer fb;
    Arcade() {
        auto tiles = std::make_shared<TileSet>();
        tiles->count = 2;
        tiles->pixels.assign(128, 0);
        tiles->hashes = {11, 22};
        fb.tiles = tiles;
        fb.palette.fill(0xffffff);
        fb.palette[0] = 0x803020;  // the game's own ground: nothing of the scene's
        fb.palette[0x40] = 0x0000ff;
        ground(0);
        fb.sprites.push_back(truck_at(200, 100));
        fb.sprite_at.assign(320 * 240, 0);
        fb.has_sprites = true;
    }
    void ground(int tile) {
        fb.spans.clear();
        TileSpan s;
        s.len = 8;
        s.tile = std::uint16_t(tile);
        fb.spans.push_back(s);
        fb.span_line.fill(1);
        fb.span_line[0] = 0;
        fb.has_spans = true;
    }
};

std::string hex(std::uint64_t v) {
    char s[17];
    std::snprintf(s, sizeof s, "%016llx", static_cast<unsigned long long>(v));
    return s;
}

PresentSettings hd_look() {
    PresentSettings s;
    s.scale = ScaleMode::Fit;
    s.hd_tiles = true;
    return s;
}

// The presenter: scenes held while a state loads, a shader that isn't there, everything made again.
void test_presenter() {
    Arcade game;
    const fs::path pack = make_pack("presenter", hex(view_hash(*game.fb.tiles, game.fb.spans)));
    HdScenes scenes;
    CHECK(scenes.load(pack) == 1 && scenes.wait(view_hash(*game.fb.tiles, game.fb.spans)));
    Screen s(640, 480);
    ShaderChain shader(s.r);
    Presenter p(s.r);
    p.set_hd_scenes(&scenes);
    p.set_shader(&shader);
    auto draw = [&](const PresentSettings& look, double t = 0) {
        s.clear();
        p.draw(look, t);
        return s.read();
    };
    auto in_hd = [&](const Pixels& px) { return (px[5 * 640 + 5] >> 8 & 255) > 140; };  // the scene is green, the game's ground isn't
    p.submit(game.fb);
    const Pixels with = draw(hd_look());
    CHECK(in_hd(with));

    // Frame blending, scanlines and the shader setting change nothing about a scene; the CRT look has none.
    PresentSettings look = hd_look();
    look.frame_blend = true;
    look.scanlines = 50;
    look.shader = true;
    CHECK(!shader.loaded() && shader.take_failure().empty());
    CHECK(draw(look, 0.5) == with);
    look = hd_look();
    look.crt = true;
    CHECK(!in_hd(draw(look)));
    look = hd_look();
    look.colour_filter = ColourFilter::Deutan;
    const Pixels filtered = draw(look);
    CHECK(filtered != with && filtered != draw(PresentSettings::original()));
    CHECK(draw(hd_look()) == with);

    // A state is loaded: no sprites for a few frames, then they are back.
    game.fb.has_sprites = false;
    for (int i = 0; i < 5; ++i) {
        p.submit(game.fb);
        CHECK(draw(hd_look()) == with);
    }
    CHECK(!in_hd(draw(PresentSettings::original())));
    game.fb.has_sprites = true;
    p.submit(game.fb);
    CHECK(in_hd(draw(hd_look())));
    game.fb.has_sprites = false;
    game.ground(1);  // another place: nothing to hold
    p.submit(game.fb);
    CHECK(!in_hd(draw(hd_look())));
    game.ground(0);  // and it isn't found again without sprites
    p.submit(game.fb);
    CHECK(!in_hd(draw(hd_look())));
    game.fb.has_sprites = true;
    p.submit(game.fb);
    CHECK(in_hd(draw(hd_look())));
    game.fb.has_sprites = false;  // for good: not held for ever
    int held = 0;
    for (; held < 1000; ++held) {
        p.submit(game.fb);
        if (!in_hd(draw(hd_look()))) break;
    }
    CHECK(held > 5 && held < 120);

    // The renderer is lost and made again, for every look.
    game.fb.has_sprites = true;
    p.submit(game.fb);
    std::vector<PresentSettings> looks{hd_look(), PresentSettings::original(), PresentSettings::original()};
    looks[1].filter = FilterMode::Sharp;
    looks[1].blur_border = true;
    looks[2].crt = true;
    looks[2].frame_blend = true;
    std::vector<Pixels> before;
    for (const auto& l : looks) before.push_back(draw(l, 0.5));
    std::string why;
    p.remake(nullptr);
    scenes.remake(nullptr);
    CHECK(shader.remake(nullptr, why));
    p.draw(hd_look(), 0);  // nothing to draw with: nothing is drawn
    s.close();
    s.r = SDL_CreateSoftwareRenderer(s.surface);
    p.remake(s.r);
    scenes.remake(s.r);
    CHECK(shader.remake(s.r, why) && why.empty());
    for (std::size_t i = 0; i < looks.size(); ++i) CHECK(draw(looks[i], 0.5) == before[i]);
    p.remake(nullptr);
    scenes.clear();
    s.close();
}

// The picture fades with the game's palette.
void test_fade() {
    const fs::path pack = make_pack("fade", "00000000000000ab", "light = 200\n");
    HdScenes scenes;
    CHECK(scenes.load(pack) == 1 && scenes.wait(0xab));
    Screen s(320, 240);
    Game g(320, 240);
    auto green = [&](int level) {
        g.palette.fill(std::uint32_t(level) * 0x010101u);
        ++g.f.serial;
        s.clear();
        CHECK(scenes.draw(s.r, g.frame(), {0, 0, 320, 240}, nullptr, 0));
        return int(s.read()[0] >> 8 & 255);
    };
    CHECK(std::abs(green(200) - 160) <= 2 && std::abs(green(100) - 80) <= 2 && green(0) == 0);
}

// What a pack says is checked: names stay in its folder, numbers are numbers of a sane size.
void test_pack_checks() {
    const fs::path pack = test_temp() / "hd-names", dir = pack / "scenes" / "one";
    auto file = [&](const std::string& name) { return pack_file(pack, dir, name); };
    CHECK(file("a.png") == dir / "a.png" && file("sub/a.png") == dir / "sub" / "a.png");
    CHECK(file("../../trucks/truck.obj") == pack / "trucks" / "truck.obj");
    CHECK(file("..\\two\\a.png") == pack / "scenes" / "two" / "a.png");
    CHECK(file("\xc3\xa9.png") == dir / path_from_utf8("\xc3\xa9.png"));
    for (const char* bad : {"", "../../../a.png", "..\\..\\..\\a.png", "x/../../../../a.png", "/etc/passwd", "\\\\server\\share\\a.png", "C:/a.png", "C:a.png",
                            "a.png:stream", "con", "sub/NUL.png", "a\nb.png", "\xff\xfe.png", "\xc3"})
        CHECK(file(bad).empty());

    float v[3] = {7, 7, 7};
    CHECK(read_numbers("1 -2 3.5", v, 3, -10, 10) && v[1] == -2);
    v[0] = 7;
    for (const char* bad : {"", "1 2", "nan 1 1", "1 inf 1", "1 1 -inf", "1 1 11", "1e40 1 1", "x 1 1"}) CHECK(!read_numbers(bad, v, 3, -10, 10) && v[0] == 7);

    // A scene with bad numbers keeps the usual ones, and models with them are left out: the game's
    // truck stays, as in a pack without one.
    Screen s(640, 480);
    auto render = [&](const std::string& name, const std::string& more, const char* model) {
        const fs::path p = make_pack(name, "00000000000000ab", more);
        write(p / "scenes" / "one" / "box.obj", model);
        HdScenes scenes;
        CHECK(scenes.load(p) == 1 && scenes.wait(0xab));
        Game g(320, 240);
        g.sprites.push_back(truck_at(200, 100));
        s.clear();
        CHECK(scenes.draw(s.r, g.frame(), {0, 0, 640, 480}, nullptr, 0));
        return s.read();
    };
    const Pixels good = render("good", "", kBox), none = render("none", "", "");
    CHECK(good != none);
    CHECK(render("bad-numbers", "exposure = nan\nsun = inf 0 1\nx_scale = 0\ny_scale = -1e30\nteam_red = 1 2\nleft = 1e20\nsaturation = 1e30\nsettle = nan\n", kBox) == good);
    CHECK(render("bad-model", "", "v nan 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n") == none);
    CHECK(render("huge-model", "", "v 1e30 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n") == none);
    CHECK(render("bad-face", "", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 9\nf -7 1 2\nf 99999999999999999999 1 2\n") == none);
    CHECK(render("bad-names", "truck = ../../../../box.obj\n", kBox) == none);

    // A picture that says it is enormous is not read; nor is one that isn't a picture.
    const fs::path big = test_temp() / "hd-big.png";
    write_png(big, 16, 16, 0xffffffffu);
    CHECK(load_picture(big).w == 16);
    {
        std::fstream f(big, std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(16);
        f.write("\x7f\xff\xff\xff\x7f\xff\xff\xff", 8);
    }
    CHECK(load_picture(big).empty() && load_picture({}).empty() && load_picture(test_temp()).empty());

    // A folder whose name isn't text: found or not, nothing is thrown.
#ifdef _WIN32
    const fs::path odd = std::wstring(L"hd-odd-\xd800 \x4e2d");
#else
    const fs::path odd = std::string("hd-odd-\xff\xfe");
#endif
    std::error_code ec;
    const fs::path from = make_pack("odd-source", "00000000000000ab");
    fs::create_directories(test_temp() / odd / "scenes", ec);
    if (!ec) fs::copy(from / "scenes" / "one", test_temp() / odd / "scenes" / odd, fs::copy_options::recursive, ec);
    if (!ec) {
        bool threw = false;
        try {
            HdScenes scenes;
            CHECK(scenes.load(test_temp() / odd) == 1 && scenes.wait(0xab));
            HdPack tiles;
            std::string why;
            tiles.load(test_temp() / odd, why);
        } catch (const std::exception&) {
            threw = true;
        }
        CHECK(!threw);
    }
}

// A road trucks can't follow is refused, and where it is said; the bundled tracks stay as they are.
void test_road_limits() {
    static constexpr std::uint32_t kIds[] = {0x96d6f675, 0xd614545b, 0xae4193db, 0x649fa65f};
    std::size_t i = 0;
    for (const track::TrackDesc& t : track::samples()) {
        track::BuiltTrack b;
        std::string why;
        CHECK(track::build(t, b, &why) && why.empty());
        if (i < std::size(kIds)) CHECK(b.id == kIds[i]);
        ++i;
    }
    // A plain oblong, its left side round x: trucks get no nearer the world's edge than 1.
    auto oblong = [](double left) {
        track::TrackDesc plain;
        plain.name = "Oblong";
        plain.half_width = 3;
        plain.path = {{left, 28}, {28, 28}, {28, 40}, {left, 40}};
        plain.start = {16, 28};
        return plain;
    };
    track::BuiltTrack b;
    std::string why;
    track::Point where{-1, -1};
    CHECK(track::build(oblong(6), b, &why, &where));
    CHECK(track::build(oblong(3.5), b, &why, &where));  // half a cell past: kept inside
    if (!why.empty()) std::printf("  %s at %.1f, %.1f\n", why.c_str(), where.x, where.y);
    why.clear();
    CHECK(!track::build(oblong(2.5), b, &why, &where));
    std::printf("  a road past the edge: \"%s\" at %.1f, %.1f\n", why.c_str(), where.x, where.y);
    CHECK((why.find("corner 1") != std::string::npos || why.find("corner 4") != std::string::npos) && why.find("trucks can go") != std::string::npos);
    CHECK(where.x >= 0 && where.x < 1 && where.y > 25 && where.y < 43);
}

#if defined(__APPLE__) && defined(__aarch64__) && !defined(OFFROAD_SCALAR_SCANLINE)
// Compare against the pixel formula for every scroll value, including wrap at x = 2048.
static void test_neon_scanline() {
    std::array<std::uint8_t, 160> fg{};
    std::vector<std::uint8_t> prom(131072), tiles(262144);
    std::uint32_t seed = 171;
    auto random_byte = [&]() {
        seed = seed * 1664525u + 1013904223u;
        return std::uint8_t(seed >> 24);
    };
    for (auto& p : prom) p = random_byte();
    for (auto& p : tiles) p = random_byte() & 7;
    for (int scroll = 0; scroll < 65536; ++scroll) {
        for (auto& p : fg) p = random_byte();
        const int row = random_byte();
        const int bits = ((row & 31) << 8) | ((row & 224) << 9);
        const int cb = (random_byte() & 3) << 10;
        const int pb = (random_byte() & 1) << 13;
        const int ty = random_byte() & 7;
        std::array<std::uint16_t, 320> got{}, expected{};
        leland::scanline_neon(got.data(), fg.data(), prom.data(), tiles.data(), scroll, bits, cb, pb, ty);
        for (int x = 0; x < 320; ++x) {
            const int mx = (x + scroll) & 2047;
            const int idx = (mx >> 3) | bits;
            const unsigned p = prom[pb | idx];
            const unsigned tile = p | ((idx >> 7) & 768) | cb;
            const unsigned bg = ((p >> 5) << 3) | tiles[tile * 64 + ty * 8 + (mx & 7)];
            const unsigned f = fg[x / 2];
            expected[x] = std::uint16_t((bg & 63) | ((x & 1) ? ((f & 15) << 6) : ((f & 240) << 2)));
        }
        if (got != expected) {
            std::printf("Scanline mismatch at scroll %d\n", scroll);
            CHECK(got == expected);
            return;
        }
    }
}
#endif

} // namespace

int hd_unit_tests() {
#if defined(__APPLE__) && defined(__aarch64__) && !defined(OFFROAD_SCALAR_SCANLINE)
    test_neon_scanline();
#endif
    test_picture_scaling();
    test_stretch();
    test_scene_remake();
    test_loose_ink();
    test_make();
    test_presenter();
    test_fade();
    test_pack_checks();
    test_road_limits();
    std::printf("HD unit tests: %d failed\n", failures);
    return failures;
}
