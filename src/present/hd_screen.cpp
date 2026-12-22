#include "present/hd_screen.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <map>
#include <sstream>

#include "machine/machine.h"
#include "present/hd_picture.h"
#include "present/hd_scene.h"

namespace offroad {

namespace {

constexpr int kW = FrameBuffer::kWidth, kH = FrameBuffer::kHeight;
constexpr int kHold = 60;  // frames: longer than the game takes to draw any screen

struct Rule {  // how much of a colour a rectangle must hold
    SDL_Rect at{};
    int colour = 0, count = 0;

    bool holds(const std::uint16_t* pens) const {
        int n = 0;
        for (int y = at.y; y < at.y + at.h; ++y)
            for (int x = at.x; x < at.x + at.w; ++x) n += (pens[y * kW + x] >> 6 & 15) == colour;
        return count >= 0 ? n >= count : n < -count;
    }
};
using Rules = std::vector<Rule>;
bool all_hold(const Rules& rules, const std::uint16_t* pens) {
    return std::all_of(rules.begin(), rules.end(), [&](const Rule& r) { return r.holds(pens); });
}

bool on_screen(const SDL_Rect& r) { return r.x >= 0 && r.y >= 0 && r.w > 0 && r.h > 0 && r.w <= kW - r.x && r.h <= kH - r.y; }

// Six numbers a rule, to the end of the line. False when some are missing or out of range.
bool read_rules(std::istream& in, Rules& rules) {
    int v[6], n = 0;
    while (in >> v[n]) {
        if (++n < 6) continue;
        n = 0;
        const Rule r{{v[0], v[1], v[2], v[3]}, v[4], v[5]};
        if (!on_screen(r.at) || r.colour < 0 || r.colour > 15 || r.count < -kW * kH || r.count > kW * kH) return false;
        rules.push_back(r);
    }
    return n == 0 && in.eof();
}

struct Part {
    int picture = 0;
    SDL_FRect at{};
    Rules rules;
};
struct Text {
    SDL_Rect at{};
    unsigned colours = 0;  // a bit each
    Rules rules;
};

// A picture's texture, from the smallest of its sizes that is no smaller than shown.
struct Shown {
    std::vector<Picture> sizes;
    SDL_Texture* tex = nullptr;
    int level = -1;

    void release() {
        if (tex) SDL_DestroyTexture(tex);
        tex = nullptr;
        level = -1;
    }
    SDL_Texture* texture(SDL_Renderer* r, float width, const std::uint32_t* adjust) {
        if (sizes.empty()) return nullptr;
        int want = 0;
        while (want + 1 < int(sizes.size()) && float(sizes[std::size_t(want + 1)].w) >= width - 1) ++want;
        if (tex && level == want) return tex;
        release();
        const Picture& p = sizes[std::size_t(want)];
        tex = make_texture(r, p.w, p.h, SDL_TEXTUREACCESS_STATIC);
        if (!tex) return nullptr;
        level = want;
        if (adjust) {
            std::vector<std::uint32_t> px(p.px.size());
            std::transform(p.px.begin(), p.px.end(), px.begin(), [&](std::uint32_t c) {
                return (c & 0xff000000u) | (adjust[(c >> 6 & 0x3f000) | (c >> 4 & 0xfc0) | (c >> 2 & 0x3f)] & 0xffffffu);
            });
            SDL_UpdateTexture(tex, nullptr, px.data(), p.w * 4);
        } else {
            SDL_UpdateTexture(tex, nullptr, p.px.data(), p.w * 4);
        }
        return tex;
    }
};

} // namespace

struct HdScreens::Screen {
    std::filesystem::path pack, dir;
    std::vector<std::uint64_t> views;
    Rules rules;
    float light = 0;
    std::vector<std::string> files;  // the background, then the parts'
    std::vector<Part> parts;
    std::vector<Text> text;

    std::vector<Shown> pictures;  // one a file, once loaded
    std::future<std::vector<Shown>> loading;
    bool failed = false;

    bool behind(std::uint64_t view) const { return std::find(views.begin(), views.end(), view) != views.end(); }
    bool ready(bool wait) {
        if (!pictures.empty()) return true;
        if (failed || !loading.valid()) return false;
        if (!wait && loading.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
        pictures = loading.get();
        failed = pictures.empty() || pictures[0].sizes.empty();
        if (failed) {
            SDL_Log("HD screen %s: no background picture", path_text(dir).c_str());
            pictures.clear();
        }
        return !failed;
    }
    void release() {
        for (Shown& p : pictures) p.release();
    }
};

HdScreens::HdScreens() = default;
HdScreens::~HdScreens() { clear(); }

void HdScreens::release_textures() {
    if (text_) SDL_DestroyTexture(text_);
    text_ = nullptr;
    for (auto& s : screens_) s->release();
    drawn_serial_ = 0;
    ink_.clear();
}

void HdScreens::clear() {
    release_textures();
    screens_.clear();  // waits for any still loading
    shown_ = nullptr;
    held_ = 0;
}

bool HdScreens::add(const std::filesystem::path& pack, const std::filesystem::path& dir) {
    auto s = std::make_unique<Screen>();
    s->pack = pack;
    s->dir = dir;
    s->files.emplace_back();
    std::map<std::string, int> files;
    for (const auto& [name, value] : read_settings(dir / "scene.txt")) {
        // "... if" and the rules
        std::string head = value;
        Rules rules;
        bool good = true;
        if (const std::size_t at = value.find(" if "); at != std::string::npos) {
            head = value.substr(0, at);
            std::istringstream in(value.substr(at + 4));
            good = read_rules(in, rules);
        }
        std::istringstream in(head);
        if (name == "view") {
            s->views.push_back(std::strtoull(value.c_str(), nullptr, 16));
        } else if (name == "background") {
            s->files[0] = value;
        } else if (name == "light") {
            good = read_numbers(value, &s->light, 1, 0, 250);
        } else if (name == "screen") {
            good = read_rules(in, s->rules);
        } else if (name == "part") {
            Part p;
            std::string file;
            float at[4] = {};
            in >> file;
            std::string place;
            std::getline(in, place);
            good = good && read_numbers(place, at, 4, -10000, 10000) && at[2] > 0 && at[3] > 0;
            p.at = {at[0], at[1], at[2], at[3]};
            if (good) {
                const auto [it, added] = files.try_emplace(file, int(s->files.size()));
                if (added) s->files.push_back(file);
                p.picture = it->second;
                p.rules = std::move(rules);
                s->parts.push_back(std::move(p));
            }
        } else if (name == "text") {
            Text t;
            in >> t.at.x >> t.at.y >> t.at.w >> t.at.h;
            good = good && bool(in) && on_screen(t.at);
            int c = 0;
            bool first = true;
            while (good && in >> c) {
                if (c < -15 || c > 15 || c == 0) good = false;
                if (first && c < 0) t.colours = 0xfffe;
                first = false;
                if (c > 0) t.colours |= 1u << c;
                else t.colours &= ~(1u << -c);
            }
            if (good) {
                t.rules = std::move(rules);
                s->text.push_back(std::move(t));
            }
        }
        if (!good) SDL_Log("HD screen %s: can't read \"%s = %s\"", path_text(dir).c_str(), name.c_str(), value.c_str());
    }
    if (s->rules.empty()) return false;
    screens_.push_back(std::move(s));
    return true;
}

void HdScreens::preload() {
    for (auto& s : screens_)
        s->loading = std::async(std::launch::async, [pack = s->pack, dir = s->dir, files = s->files]() -> std::vector<Shown> {
            try {
                std::vector<Shown> all(files.size());
                for (std::size_t i = 0; i < files.size(); ++i) {
                    Picture p = files[i].empty() ? Picture{} : load_picture(pack_file(pack, dir, files[i]));
                    if (!p.empty()) all[i].sizes = with_halves(std::move(p), i ? 4 : kW * 2);
                    else if (i) SDL_Log("HD screen %s: no picture %s", path_text(dir).c_str(), files[i].c_str());
                }
                return all;
            } catch (const std::exception& why) {  // out of memory: the screen stays the game's
                SDL_Log("HD screen: %s", why.what());
                return std::vector<Shown>(files.size());
            }
        });
}

void HdScreens::wait() {
    for (auto& s : screens_) s->ready(true);
}

HdScreens::Screen* HdScreens::find(const Frame& f) {
    for (auto& s : screens_)
        if (!s->failed && s->behind(f.view) && all_hold(s->rules, f.pens)) return s.get();
    return nullptr;
}

bool HdScreens::draw(SDL_Renderer* r, const Frame& f, const SDL_FRect& dst) {
    if (screens_.empty()) return false;
    if (std::none_of(screens_.begin(), screens_.end(), [&](const auto& s) { return s->behind(f.view); })) {
        shown_ = nullptr;
        held_ = 0;
        return false;
    }
    if (r != renderer_ || key_ != f.adjust_key) {
        release_textures();
        renderer_ = r;
        key_ = f.adjust_key;
    }
    if (drawn_serial_ != f.serial) {
        drawn_serial_ = f.serial;
        Screen* s = find(f);
        if (s && s->ready(false)) {
            held_ = 0;
            if (shown_ && shown_ != s) shown_->release();
            shown_ = s;
            parts_.clear();
            for (std::size_t i = 0; i < s->parts.size(); ++i)
                if (all_hold(s->parts[i].rules, f.pens)) parts_.push_back(int(i));
            std::vector<std::uint32_t> ink(std::size_t(kW) * kH, 0);
            for (const Text& t : s->text) {
                if (!all_hold(t.rules, f.pens)) continue;
                for (int y = t.at.y; y < t.at.y + t.at.h; ++y)
                    for (int x = t.at.x; x < t.at.x + t.at.w; ++x) {
                        const std::size_t i = std::size_t(y) * kW + std::size_t(x);
                        const std::uint16_t pen = f.pens[i];
                        if (!(t.colours >> (pen >> 6 & 15) & 1)) continue;
                        const std::uint32_t c = f.palette[pen & 0x3ff];
                        ink[i] = 0xff000000u | (f.adjust ? f.adjust[(c >> 6 & 0x3f000) | (c >> 4 & 0xfc0) | (c >> 2 & 0x3f)] & 0xffffffu : c & 0xffffffu);
                    }
            }
            if (ink != ink_ || !text_) {
                std::vector<std::uint32_t> big;
                text_at_ = enlarge_text(ink, big);
                if (!text_) text_ = make_texture(r, kW * 4, kH * 4, SDL_TEXTUREACCESS_STREAMING);
                const SDL_Rect at{0, 0, text_at_.w * 4, text_at_.h * 4};
                if (text_ && at.w) SDL_UpdateTexture(text_, &at, big.data(), at.w * 4);
                ink_ = std::move(ink);
            }
            const float light = s->light > 0 ? palette_light(f.pens, f.palette) : 0;
            flash_ = light > s->light * 1.25f + 4 ? std::clamp((light - s->light) / (255 - s->light), 0.0f, 1.0f) : 0;
        } else {
            flash_ = 0;
            if (++held_ > kHold && !s) return false;  // a screen the pack doesn't have
        }
    } else if (held_ > kHold) {
        return false;
    }

    if (!shown_) {
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_RenderFillRect(r, &dst);
        return true;
    }
    const float k = dst.w / float(kW), ky = dst.h / float(kH);
    if (SDL_Texture* t = shown_->pictures[0].texture(r, dst.w, f.adjust)) SDL_RenderTexture(r, t, nullptr, &dst);
    for (const int i : parts_) {
        const Part& p = shown_->parts[std::size_t(i)];
        const SDL_FRect at{dst.x + p.at.x * k, dst.y + p.at.y * ky, p.at.w * k, p.at.h * ky};
        if (SDL_Texture* t = shown_->pictures[std::size_t(p.picture)].texture(r, at.w, f.adjust)) SDL_RenderTexture(r, t, nullptr, &at);
    }
    if (flash_ > 0) {
        SDL_BlendMode old = SDL_BLENDMODE_NONE;
        SDL_GetRenderDrawBlendMode(r, &old);
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(r, 255, 255, 255, Uint8(flash_ * 150));
        SDL_RenderFillRect(r, &dst);
        SDL_SetRenderDrawBlendMode(r, old);
    }
    if (text_ && text_at_.w > 0) {
        const SDL_FRect src{0, 0, float(text_at_.w * 4), float(text_at_.h * 4)};
        const SDL_FRect at{dst.x + float(text_at_.x) * k, dst.y + float(text_at_.y) * ky, float(text_at_.w) * k, float(text_at_.h) * ky};
        SDL_RenderTexture(r, text_, &src, &at);
    }
    return true;
}

} // namespace offroad
