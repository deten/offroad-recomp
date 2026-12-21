#include "input/pad_keys.h"
#include "ui/overlay.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>

namespace offroad {

namespace {
constexpr float kGlyph = float(SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE);  // 8 px

std::string fmt(const char* f, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    return buf;
}
// A string's width in letters, rounded up.
std::size_t cells(const std::string& s) { return std::size_t(std::ceil(text_cells(s))); }
} // namespace

float Overlay::text_scale() const {
    int w = 0, h = 0;
    SDL_GetCurrentRenderOutputSize(r_, &w, &h);
    // Steam Deck/Machine guidance: text at least 24 px at 1080p -> 3x the 8 px font.
    return std::max(2.0f, float(h) / 360.0f) * ui_scale_;
}

void Overlay::text(float x, float y, const std::string& s, SDL_Color c) {
    const float k = fit_scale_ > 0 ? fit_scale_ : text_scale();
    for (const TextPiece& p : text_pieces(s)) {
        if (p.symbol) {
            x += draw_symbol_at(x, y, kGlyph * k, p.text, c.a);
            continue;
        }
        SDL_SetRenderScale(r_, k, k);
        SDL_SetRenderDrawColor(r_, c.r, c.g, c.b, c.a);
        SDL_RenderDebugText(r_, x / k, y / k, p.text.c_str());
        SDL_SetRenderScale(r_, 1.0f, 1.0f);
        x += float(p.text.size()) * kGlyph * k;
    }
}

float Overlay::draw_symbol_at(float x, float y, float h, const std::string& name, Uint8 alpha) {
    const int ph = std::max(1, int(std::lround(h * kSymbolHeight)));
    const std::string key = name + '\n' + std::to_string(ph);
    SDL_Texture* t = cached(key);
    if (!t) {
        const SymbolPicture pic = draw_symbol(name, ph);
        t = SDL_CreateTexture(r_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, pic.w, pic.h);
        if (t) {
            SDL_UpdateTexture(t, nullptr, pic.rgba.data(), pic.w * 4);
            SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
            keep(key, t);
        }
    }
    const float cells = text_cells(symbol(name));
    if (t) {
        float tw = 0, th = 0;
        SDL_GetTextureSize(t, &tw, &th);
        SDL_SetTextureAlphaMod(t, alpha);
        // On whole pixels, so its edges stay as drawn.
        const SDL_FRect dst{std::round(x + (cells * h - tw) / 2), std::round(y + h / 2 - th / 2), tw, th};
        SDL_RenderTexture(r_, t, nullptr, &dst);
    }
    return cells * h;
}

void Overlay::disc(float x, float y, float r, float inner, SDL_Color c) {
    constexpr int kSides = 48;
    // Rings of points from the inside out: the last fades to nothing over a pixel and a half.
    const float soft = 1.5f;
    const float radii[4] = {std::max(0.0f, inner - soft), inner, r, r + soft};
    const float alphas[4] = {inner > 0 ? 0.0f : 1.0f, 1.0f, 1.0f, 0.0f};
    std::vector<SDL_Vertex> v;
    std::vector<int> idx;
    v.reserve(4 * (kSides + 1));
    idx.reserve(3 * 6 * kSides);
    for (int k = 0; k < 4; ++k)
        for (int i = 0; i <= kSides; ++i) {
            const float a = float(i) * 6.2831853f / float(kSides);
            v.push_back({{x + std::cos(a) * radii[k], y + std::sin(a) * radii[k]},
                         {float(c.r) / 255.0f, float(c.g) / 255.0f, float(c.b) / 255.0f, float(c.a) / 255.0f * alphas[k]},
                         {0, 0}});
        }
    for (int k = 0; k < 3; ++k)
        for (int i = 0; i < kSides; ++i) {
            const int p = k * (kSides + 1) + i, q = p + kSides + 1;
            idx.insert(idx.end(), {p, p + 1, q, p + 1, q + 1, q});
        }
    SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(r_, nullptr, v.data(), int(v.size()), idx.data(), int(idx.size()));
}

void Overlay::touch_controls(const TouchLayout& t, const char* coin) {
    using B = TouchLayout::Button;
    struct Look { B button; const char* label; SDL_Color colour; };
    const Look looks[] = {{B::Gas, "GAS", {70, 200, 90, 255}},     {B::Nitro, "NITRO", {255, 170, 40, 255}},
                          {B::Rewind, "<<", {120, 200, 255, 255}}, {B::View, "VIEW", {200, 200, 210, 255}},
                          {B::Menu, "MENU", {200, 200, 210, 255}}, {B::Coin, coin, {255, 220, 90, 255}}};
    const float was = fit_scale_;
    for (const Look& l : looks) {
        const auto& s = t.spot(l.button);
        const bool held = t.held(l.button);
        SDL_Color c = l.colour;
        c.a = held ? 190 : 60;
        disc(s.x, s.y, s.r, 0, held ? c : SDL_Color{20, 20, 28, 110});
        c.a = held ? 255 : 150;
        disc(s.x, s.y, s.r, s.r * 0.93f, c);
        const float n = float(std::char_traits<char>::length(l.label));
        // Letters no wider than the button, and none too small to read.
        fit_scale_ = std::min(s.r * 1.45f / (n * kGlyph), s.r * 0.55f / kGlyph);
        const float w = n * kGlyph * fit_scale_, h = kGlyph * fit_scale_;
        text(s.x - w / 2, s.y - h / 2, l.label, {255, 255, 255, Uint8(held ? 255 : 200)});
    }
    const auto s = t.stick();
    const SDL_FPoint k = t.knob();
    disc(s.x, s.y, s.r, 0, {20, 20, 28, 90});
    disc(s.x, s.y, s.r, s.r * 0.95f, {200, 200, 210, 130});
    disc(k.x, k.y, s.r * 0.42f, 0, {230, 230, 240, 140});
    fit_scale_ = was;
}

void Overlay::panel(float x, float y, float w, float h, Uint8 alpha) {
    SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r_, 0, 0, 0, alpha);
    const SDL_FRect rc{x, y, w, h};
    SDL_RenderFillRect(r_, &rc);
}

void Overlay::view_tag(bool original, double since) {
    constexpr double kShow = 1.5, kFade = 0.5;
    if (since > kShow + kFade) return;
    const double a = since < kShow ? 1.0 : 1.0 - (since - kShow) / kFade;
    const float k = text_scale();
    const std::string label = original ? "ORIGINAL VIEW" : "ENHANCED";
    const float w = (float(label.size()) + 2) * kGlyph * k, h = 2 * kGlyph * k;
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    const float x = float(ow) - w - kGlyph * k, y = kGlyph * k;
    panel(x, y, w, h, Uint8(170 * a));
    const SDL_Color c = original ? SDL_Color{255, 220, 90, Uint8(255 * a)} : SDL_Color{120, 220, 255, Uint8(255 * a)};
    text(x + kGlyph * k, y + kGlyph * k * 0.5f, label, c);
}

void Overlay::hud(const HudStats& s) {
    const float k = text_scale(), lh = kGlyph * k * 1.4f;
    std::vector<std::string> lines = {
        fmt("Display %6.1f fps   vsync %s", s.display_fps, s.vsync ? "on" : "off"),
        fmt("Game    %6.2f fps   speed %.1f%%%s", s.sim_fps, s.speed_percent, s.speed_percent != 100.0 ? " (Casual)" : ""),
        fmt("Frame   %llu", s.frame),
        fmt("View    %s", s.original_view ? "Original" : "Enhanced"),
    };
    if (s.active)
        lines.push_back(fmt("        scale %s  filter %s  scanlines %d  blend %s", scale_mode_name(s.active->scale),
                            filter_mode_name(s.active->filter), s.active->scanlines,
                            s.active->frame_blend ? "on" : "off"));
    lines.push_back(fmt("Steer   %s", steer_mode_name(s.steer)));
    lines.push_back(fmt("Machine %s", s.machine));
    lines.push_back(fmt("Code    %s", s.cpu));
    if (*s.game) lines.push_back(fmt("Game    %s", s.game));
    lines.push_back("F1/L1 view  F2 hud  F3 pads  F4 steer  F5 scale  F6 scan  F7 blend  F8 vsync  F9 speed");

    float w = 0;
    for (auto& l : lines) w = std::max(w, float(l.size()) * kGlyph * k);
    panel(kGlyph * k * 0.5f, kGlyph * k * 0.5f, w + kGlyph * k * 2, lh * float(lines.size()) + kGlyph * k);
    for (size_t i = 0; i < lines.size(); ++i) text(kGlyph * k * 1.5f, kGlyph * k + lh * float(i), lines[i]);
}

void Overlay::controller_test(const std::vector<PadInfo>& pads, SteerMode mode, const std::vector<std::string>& wheels) {
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    panel(0, 0, float(ow), float(oh), 215);
    const float k = text_scale(), lh = kGlyph * k * 1.4f;
    float y = kGlyph * k;
    const float x = kGlyph * k * 1.5f;
    auto line = [&](const std::string& s, SDL_Color c = {255, 255, 255, 255}) { text(x, y, s, c); y += lh; };

    line("CONTROLLER TEST", {255, 220, 90, 255});
    line(fmt("Steering mode: %s   (F4 or the right shoulder)", steer_mode_name(mode)));
    line("F3, Start or the right face button closes this");
    y += lh * 0.5f;
    if (std::none_of(pads.begin(), pads.end(), [](const PadInfo& p) { return p.pad != nullptr; }) && wheels.empty()) line("No controllers detected.", {255, 140, 140, 255});

    for (size_t i = 0; i < pads.size(); ++i) {
        const auto& p = pads[i];
        if (!p.pad) continue;
        line(fmt("%s %s  [%s]", i < 4 ? fmt("P%zu", i + 1).c_str() : "--", p.name.c_str(), p.type.c_str()),
             {120, 220, 255, 255});
        if (p.via_steam_input)
            line("   via Steam Input: gyro/trackpads are handled by Steam, not visible here", {255, 200, 120, 255});
        // What is pressed, by SDL's names, then how far the sticks and triggers are.
        std::string down;
        for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b)
            if (SDL_GetGamepadButton(p.pad, SDL_GamepadButton(b))) {
                const char* n = SDL_GetGamepadStringForButton(SDL_GamepadButton(b));
                down += std::string(down.empty() ? "" : "  ") + (n ? n : "?");
            }
        auto axis = [&](SDL_GamepadAxis a) { return int(SDL_GetGamepadAxis(p.pad, a)) * 100 / 32767; };
        line("   pressed  " + (down.empty() ? std::string("-") : down));
        line(fmt("   left stick %+4d %+4d   right stick %+4d %+4d", axis(SDL_GAMEPAD_AXIS_LEFTX), axis(SDL_GAMEPAD_AXIS_LEFTY),
                 axis(SDL_GAMEPAD_AXIS_RIGHTX), axis(SDL_GAMEPAD_AXIS_RIGHTY)));
        line(fmt("   triggers %3d %3d", axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER), axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)));
        line(fmt("   gyro %-3s accel %-3s touchpads %d", p.has_gyro ? "yes" : "no", p.has_accel ? "yes" : "no", p.touchpads));
        if (p.has_gyro) line(fmt("   gyro  pitch %+6.2f  yaw %+6.2f  roll %+6.2f rad/s", p.gyro[0], p.gyro[1], p.gyro[2]));
        if (p.has_accel) line(fmt("   accel x %+6.2f  y %+6.2f  z %+6.2f m/s2", p.accel[0], p.accel[1], p.accel[2]));
        for (int t = 0; t < std::min(p.touchpads, 2); ++t) {
            const auto& f = p.fingers[t][0];
            line(fmt("   pad %d  %s  x %.3f  y %.3f  pressure %.2f", t, f.down ? "DOWN" : "up  ", f.x, f.y, f.pressure));
        }
        y += lh * 0.3f;
    }
    for (const auto& w : wheels) line(w, w[0] == ' ' ? SDL_Color{255, 255, 255, 255} : SDL_Color{120, 220, 255, 255});
}

std::vector<SDL_FRect> Overlay::menu(const std::string& title, const std::vector<MenuLine>& lines, int selected,
                                     const std::string& footer) {
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    panel(0, 0, float(ow), float(oh), 120);  // dim the paused game

    std::size_t label_w = title.size(), value_w = 0;
    for (const auto& l : lines) {
        label_w = std::max(label_w, cells(l.label));
        value_w = std::max(value_w, cells(l.value) + (l.adjustable ? 4 : 0));
    }
    const std::size_t cols = std::max<std::size_t>(label_w + value_w + 6, 40);
    // The footer's hints (separated by three spaces) wrap to the menu's width.
    std::vector<std::string> foot;
    for (std::size_t pos = 0; pos < footer.size();) {
        std::size_t end = footer.find("   ", pos);
        const std::string part = footer.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        if (!foot.empty() && cells(foot.back()) + 3 + cells(part) + 4 <= cols) foot.back() += "   " + part;
        else foot.push_back(part);
        pos = end == std::string::npos ? footer.size() : end + 3;
    }
    std::size_t foot_w = 0;
    for (const auto& f : foot) foot_w = std::max(foot_w, cells(f) + 4);
    const float rows = 1.8f * float(lines.size() + foot.size()) + 6.0f;
    float k = text_scale();
    // Keep the whole menu on screen: shrink the text if it would not fit.
    const float need_w = float(std::max(cols, foot_w)) * kGlyph * k, need_h = rows * kGlyph * k;
    k *= std::min({1.0f, float(ow) * 0.96f / need_w, float(oh) * 0.96f / need_h});
    fit_scale_ = k;
    const float g = kGlyph * k, lh = g * 1.8f;
    const float w = float(std::max(cols, foot_w)) * g;
    const float h = lh * float(lines.size() + foot.size()) + g * 6;
    const float x = (float(ow) - w) / 2, y = (float(oh) - h) / 2;
    panel(x, y, w, h, 230);
    SDL_SetRenderDrawColor(r_, 255, 210, 31, 255);
    const SDL_FRect bar{x, y, w, g * 0.4f};
    SDL_RenderFillRect(r_, &bar);
    text(x + g * 2, y + g * 1.5f, title, {255, 210, 31, 255});

    std::vector<SDL_FRect> rects;
    float ly = y + g * 4;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto& l = lines[i];
        const SDL_FRect row{x + g, ly - g * 0.4f, w - g * 2, lh};
        rects.push_back(row);
        const bool sel = int(i) == selected;
        if (sel) {
            SDL_SetRenderDrawColor(r_, 77, 93, 255, 200);
            SDL_RenderFillRect(r_, &row);
        }
        const SDL_Color c = l.info ? SDL_Color{230, 232, 245, 255} : !l.enabled ? SDL_Color{120, 120, 140, 255}
                          : sel ? SDL_Color{255, 255, 255, 255} : SDL_Color{200, 205, 230, 255};
        text(x + g * 2, ly, l.label, c);
        if (!l.value.empty()) {
            const std::string v = l.adjustable ? "< " + l.value + " >" : l.value;
            text(x + w - g * 2 - text_cells(v) * g, ly, v, c);
        }
        ly += lh;
    }
    for (const auto& f : foot) {
        text(x + g * 2, ly + g * 0.6f, f, {150, 155, 190, 255});
        ly += lh;
    }
    fit_scale_ = 0;
    return rects;
}

float Overlay::hint_bar(const std::string& hints, float alpha, bool top) {
    if (hints.empty() || alpha <= 0) return 0;
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    float k = text_scale() * 0.85f;
    const float need = (text_cells(hints) + 4) * kGlyph * k;
    if (need > float(ow)) k *= float(ow) / need;  // one line, shrunk to fit a narrow window
    fit_scale_ = k;
    const float g = kGlyph * k, h = g * 2.6f;
    const float y = top ? 0.0f : float(oh) - h;
    panel(0, y, float(ow), h, Uint8(200 * alpha));
    const float w = text_cells(hints) * g;
    text((float(ow) - w) / 2, y + g * 0.8f, hints, {255, 236, 160, Uint8(255 * alpha)});
    fit_scale_ = 0;
    return h;
}

void Overlay::toast(const std::string& msg, double since) {
    constexpr double kFade = 0.5;
    const double kShow = std::clamp(0.8 + double(cells(msg)) / 16.0, 2.0, 7.0);  // time to read it
    if (msg.empty() || since > kShow + kFade) return;
    const double a = since < kShow ? 1.0 : 1.0 - (since - kShow) / kFade;
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    // A long message is drawn smaller rather than cut off at the window's edges.
    const float full = text_scale(), widest = float(ow) * 0.96f;
    const float k = std::min(full, widest / ((text_cells(msg) + 4) * kGlyph)), g = kGlyph * k;
    const float w = (text_cells(msg) + 4) * g, h = g * 3;
    const float x = (float(ow) - w) / 2, y = kGlyph * full * 2;  // top centre, clear of menus and buttons
    panel(x, y, w, h, Uint8(200 * a));
    fit_scale_ = k;
    text(x + g * 2, y + g, msg, {255, 255, 255, Uint8(255 * a)});
    fit_scale_ = 0;
}

// --- the main menu: the Pit Board -------------------------------------------------------------

namespace {
constexpr SDL_Color kChalk{244, 241, 234, 255}, kGold{255, 210, 31, 255}, kKerb{224, 36, 42, 255},
                    kBlack{0, 0, 0, 255}, kDim{167, 172, 211, 255}, kText{232, 233, 244, 255};
SDL_FColor fc(SDL_Color c) { return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f}; }
// Words of `s` in lines of at most `cols` characters.
std::vector<std::string> wrap(const std::string& s, std::size_t cols) {
    std::vector<std::string> out;
    std::string line;
    for (std::size_t pos = 0; pos <= s.size();) {
        std::size_t end = s.find(' ', pos);
        if (end == std::string::npos) end = s.size();
        std::string word = s.substr(pos, end - pos);
        while (word.size() > cols) {  // a path with no spaces: cut it
            if (!line.empty()) { out.push_back(line); line.clear(); }
            out.push_back(word.substr(0, cols));
            word = word.substr(cols);
        }
        if (!line.empty() && line.size() + 1 + word.size() > cols) { out.push_back(line); line.clear(); }
        line += (line.empty() ? "" : " ") + word;
        pos = end + 1;
    }
    if (!line.empty()) out.push_back(line);
    return out;
}
} // namespace

Overlay::~Overlay() { forget_textures(); }

void Overlay::forget_textures() {
    for (auto& [k, t] : glyph_cache_) SDL_DestroyTexture(t);
    glyph_cache_.clear();
}

Overlay::BoardSize Overlay::board_size() const {
    BoardSize b;
    b.size = ui_scale_ <= 1.0f ? std::max(0.8f, 0.2f + 0.8f * ui_scale_) : std::min(1.3f, 1.0f + (ui_scale_ - 1.0f) * 0.4f);
    if (b.size > 1.0f) {
        b.split = 700 + (b.size - 1.0f) * 500;
        b.tv = (1226 - (b.split + 16)) / 510;
    }
    return b;
}

void Overlay::begin_canvas() {
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    if (float(ow) * 720.0f < float(oh) * 1280.0f) {  // taller than 16:9
        cv_.s = float(ow) / 1280.0f;
        cv_.x = cv_.y = 0;
        cv_.ex = float(oh) / cv_.s - 720.0f;
    } else {
        cv_.s = float(oh) / 720.0f;
        cv_.x = (float(ow) - 1280.0f * cv_.s) / 2;
        cv_.y = 0;
        cv_.ex = 0;
    }
    cv_.dy = cv_.ex * 0.3f;
}

void Overlay::quad(const SDL_FPoint (&p)[4], SDL_Color c, SDL_Color c2) {
    const SDL_Color bottom = c2.a ? c2 : c;
    SDL_Vertex v[4];
    for (int i = 0; i < 4; ++i) {
        v[i].position = at(p[i].x, p[i].y);
        v[i].color = fc(i < 2 ? c : bottom);
        v[i].tex_coord = {0, 0};
    }
    static const int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(r_, nullptr, v, 4, idx, 6);
}

void Overlay::box(float x, float y, float w, float h, SDL_Color c) {
    quad({{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}}, c);
}

void Overlay::slant(float x, float y, float w, float h, float cut, SDL_Color c) {
    quad({{x, y}, {x + w, y}, {x + w - cut, y + h}, {x, y + h}}, c);
}

SDL_Texture* Overlay::cached(const std::string& key) {
    auto it = glyph_cache_.find(key);
    return it == glyph_cache_.end() ? nullptr : it->second;
}

void Overlay::keep(const std::string& key, SDL_Texture* t) {
    if (glyph_cache_.size() > 400) {  // labels change rarely: start again when it gets large
        for (auto& [k, old] : glyph_cache_) SDL_DestroyTexture(old);
        glyph_cache_.clear();
    }
    glyph_cache_[key] = t;
}

SDL_Texture* Overlay::glyphs(const std::string& s) {
    if (SDL_Texture* t = cached(s)) return t;
    const int w = std::max<int>(1, int(s.size()) * int(kGlyph)), h = int(kGlyph);
    SDL_Texture* t = SDL_CreateTexture(r_, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, w, h);
    if (!t) return nullptr;
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
    SDL_Texture* old = SDL_GetRenderTarget(r_);
    SDL_SetRenderTarget(r_, t);
    SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(r_, 0, 0, 0, 0);
    SDL_RenderClear(r_);
    SDL_SetRenderDrawColor(r_, 255, 255, 255, 255);
    SDL_RenderDebugText(r_, 0, 0, s.c_str());
    SDL_SetRenderTarget(r_, old);
    keep(s, t);
    return t;
}

void Overlay::big(float x, float y, float h, const std::string& s, SDL_Color c, float skew, bool bold) {
    if (s.empty()) return;
    const auto pieces = text_pieces(s);
    if (pieces.size() > 1 || pieces[0].symbol) {
        for (const TextPiece& p : pieces) {
            if (p.symbol) {
                const SDL_FPoint o = at(x, y);
                x += draw_symbol_at(o.x, o.y, h * cv_.s, p.text, c.a) / cv_.s;
            } else {
                big(x, y, h, p.text, c, skew, bold);
                x += float(p.text.size()) * h;
            }
        }
        return;
    }
    SDL_Texture* t = glyphs(s);
    if (!t) return;
    const float w = float(s.size()) * h, lean = skew * h;
    static const int idx[6] = {0, 1, 2, 0, 2, 3};
    for (int pass = 0; pass < (bold ? 2 : 1); ++pass) {
        const float dx = pass * h / 14.0f;
        SDL_Vertex v[4];
        const SDL_FPoint p[4] = {{x + lean + dx, y}, {x + w + lean + dx, y}, {x + w + dx, y + h}, {x + dx, y + h}};
        const SDL_FPoint uv[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        for (int i = 0; i < 4; ++i) {
            v[i].position = at(p[i].x, p[i].y);
            v[i].color = fc(c);
            v[i].tex_coord = uv[i];
        }
        SDL_RenderGeometry(r_, t, v, 4, idx, 6);
    }
}

void Overlay::sticker(float x, float y, const std::string& s, SDL_Color bg, SDL_Color fg) {
    const float h = 13, w = float(s.size()) * h + 16;
    quad({{x + 6 + 2, y + 2}, {x + w + 6 + 2, y + 2}, {x + w + 2, y + h + 10 + 2}, {x + 2, y + h + 10 + 2}}, kBlack);
    quad({{x + 6, y}, {x + w + 6, y}, {x + w, y + h + 10}, {x, y + h + 10}}, bg);
    big(x + 8, y + 5, h, s, fg, 0.15f, true);
}

void Overlay::meter(float x, float y, float w, float level) {
    const int lit = std::clamp(int(std::lround(level * 10)), 0, 10);
    const float seg = w / 10, h = 16;
    for (int i = 0; i < 10; ++i) {
        const float sx = x + seg * float(i);
        quad({{sx + 4, y}, {sx + seg - 4 + 4, y}, {sx + seg - 4, y + h}, {sx, y + h}},
             i < lit ? kGold : SDL_Color{255, 255, 255, 28});
    }
}

SDL_FRect Overlay::board_back(int look) {
    begin_canvas();
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    // The background, over the whole window: night blue (the SNES's purple, the NES's red) to
    // dusty brown.
    static constexpr SDL_Color kTop[] = {{19, 24, 63, 255}, {36, 20, 74, 255}, {74, 16, 24, 255}};
    static constexpr SDL_Color kMid[] = {{10, 13, 38, 255}, {18, 10, 38, 255}, {34, 9, 16, 255}};
    const SDL_Color top = kTop[std::clamp(look, 0, 2)], mid = kMid[std::clamp(look, 0, 2)];
    const SDL_Color low{42, 22, 12, 255};
    const float l = -cv_.x / cv_.s, r = (float(ow) - cv_.x) / cv_.s, t = -cv_.y / cv_.s, b = (float(oh) - cv_.y) / cv_.s;
    quad({{l, t}, {r, t}, {r, 360}, {l, 360}}, top, mid);
    quad({{l, 360}, {r, 360}, {r, b}, {l, b}}, mid, low);
    // The TV: a dark bezel with a hard shadow, the picture inside it.
    const float d = cv_.dy;
    const float k = board_size().tv, w = 510 * k, h = 390 * k, x = 1226 - w, rim = 12 * k;
    box(x + 8, 54 + d, w, h, kBlack);
    box(x, 46 + d, w, h, {34, 34, 40, 255});
    box(x + rim, 46 + rim + d, w - rim * 2, h - rim * 2, kBlack);
    return area(x + rim, 46 + rim + d, w - rim * 2, h - rim * 2);
}

// The kerb: red and white stripes across the window, with a line of words on it.
void Overlay::kerb(float ex, const std::string& line, SDL_Color c) {
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    const float l = -cv_.x / cv_.s, r = (float(ow) - cv_.x) / cv_.s;
    box(l, 611 + ex, r - l, 36, kBlack);
    for (float x = l - std::fmod(l, 68.0f) - 68; x < r; x += 68) {
        box(x, 614 + ex, 34, 30, kKerb);
        box(x + 34, 614 + ex, 34, 30, kChalk);
    }
    if (line.empty()) return;
    const std::string help = upper_text(line);
    const float hh = std::clamp(1100.0f / text_cells(help), 9.0f, 15.0f);
    const float hw = text_cells(help) * hh + 36;
    const float hx = 640 - hw / 2;
    quad({{hx + 8, 618 + ex}, {hx + hw + 8, 618 + ex}, {hx + hw, 640 + ex}, {hx, 640 + ex}}, kBlack);
    big(hx + 18, 629 + ex - hh / 2, hh, help, c, 0.22f, true);
}

// The keys along the bottom, as large as lets them all fit.
void Overlay::legend_strip(float ex, const std::vector<std::pair<std::string, std::string>>& legend, const std::string& corner) {
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    const float l = -cv_.x / cv_.s, r = (float(ow) - cv_.x) / cv_.s, b = (float(oh) - cv_.y) / cv_.s;
    const float ly = 674 + ex;
    box(l, ly, r - l, b - ly, kBlack);
    box(l, ly, r - l, 2, {44, 53, 119, 255});
    float need = 0;
    // A key's picture, or a word for something done with the mouse, no larger than the rest.
    auto key_width = [](const std::string& key) {
        float w = 0;
        for (const TextPiece& p : text_pieces(key)) w += p.symbol ? text_cells(symbol(p.text)) * 19 : float(p.text.size()) * 13;
        return w;
    };
    for (const auto& [key, what] : legend) need += key_width(key) + 8 + float(what.size()) * 13 + 28;
    const float k = std::min(1.0f, (corner.empty() ? 1200.0f : 1180.0f - float(corner.size()) * 10) / std::max(1.0f, need));
    float kx = 40;
    for (const auto& [key, what] : legend) {
        const float kh = 19 * k, th = 13 * k;
        constexpr float mid = 23.5f;  // the symbol beside letters this tall, centred in the strip
        for (const TextPiece& p : text_pieces(key)) {
            if (p.symbol) big(kx, ly + mid - kh / 2, kh, symbol(p.text), kChalk, 0, true);
            else big(kx, ly + mid - th / 2, th, p.text, kGold, 0, true);
            kx += p.symbol ? text_cells(symbol(p.text)) * kh : float(p.text.size()) * th;
        }
        big(kx + 8 * k, ly + mid - th / 2, th, what, kText, 0, false);
        kx += 8 * k + float(what.size()) * th + 28 * k;
    }
    if (!corner.empty()) big(1240 - float(corner.size()) * 10, ly + 18.5f, 10, corner, kDim, 0, false);
}

// --- the track builder's frame ----------------------------------------------------------------

SDL_FRect Overlay::editor_back(float aspect) {
    begin_canvas();
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    const float l = -cv_.x / cv_.s, r = (float(ow) - cv_.x) / cv_.s, t = -cv_.y / cv_.s, b = (float(oh) - cv_.y) / cv_.s;
    quad({{l, t}, {r, t}, {r, 360}, {l, 360}}, {19, 24, 63, 255}, {10, 13, 38, 255});
    quad({{l, 360}, {r, 360}, {r, b}, {l, b}}, {10, 13, 38, 255}, {42, 22, 12, 255});
    constexpr float kX = 16, kY = 50, kW = 940;
    const float room = 548 + cv_.ex;
    const float w = std::min(kW, room * aspect), h = w / aspect;
    const float x = kX + (kW - w) / 2, y = kY + (room - h) / 2;
    box(x - 2, y - 2, w + 10, h + 10, kBlack);
    box(x - 4, y - 4, w + 8, h + 8, {34, 34, 40, 255});
    return area(x, y, w, h);
}

std::vector<EditorHit> Overlay::editor(const EditorView& v) {
    begin_canvas();
    const float ex = cv_.ex;
    std::vector<EditorHit> hits;
    const SDL_FPoint mouse{(v.pointer.x - cv_.x) / cv_.s, (v.pointer.y - cv_.y) / cv_.s};
    auto over = [&](float x, float y, float w, float h) { return mouse.x >= x && mouse.y >= y && mouse.x < x + w && mouse.y < y + h; };
    auto hit = [&](EditorHit::Kind k, int i, float x, float y, float w, float h) { hits.push_back({k, i, area(x, y, w, h)}); };

    // The name over the picture, and whether the track can be raced.
    const std::string name = upper_text(v.name);
    big(16 + 3, 14 + 3, 24, name, kKerb);
    big(16, 14, 24, name, kChalk);
    const std::string state = (v.ready ? "READY TO RACE  " : "CAN'T RACE YET  ") + upper_text(v.state);
    sticker(940 - float(state.size()) * 13, 14, state, v.ready ? SDL_Color{60, 160, 70, 255} : kKerb, kChalk);
    if (v.changed) sticker(40 + float(name.size()) * 24, 14, "NOT SAVED", kGold, kBlack);

    constexpr float kX = 974, kW = 290;
    auto button = [&](EditorHit::Kind k, const std::string& text, float x, float y, float w, float h, bool enabled, bool strong) {
        const bool lit = enabled && over(x, y, w, h);
        if (lit || strong) slant(x + 3, y + 3, w, h, 10, kKerb);
        slant(x, y, w, h, 10, !enabled ? SDL_Color{244, 241, 234, 60} : lit || strong ? kGold : SDL_Color{244, 241, 234, 215});
        const float th = std::min(strong ? 17.0f : 13.0f, (w - 24) / text_cells(text));
        big(x + (w - 8 - text_cells(text) * th) / 2, y + (h - th) / 2, th, text, enabled ? kBlack : SDL_Color{20, 20, 30, 160});
        if (enabled) hit(k, 0, x, y, w, h);
    };

    // What can be put on the track.
    big(kX, 16, 12, "PIECES", kDim, 0, true);
    for (std::size_t i = 0; i < v.pieces.size(); ++i) {
        const float x = kX + float(i % 2) * 147, y = 36 + float(i / 2) * 34, w = 141, h = 29;
        const bool on = int(i) == v.piece, lit = over(x, y, w, h);
        if (on) box(x + 3, y + 3, w, h, kKerb);
        box(x, y, w, h, on ? kGold : lit ? SDL_Color{92, 100, 168, 255} : SDL_Color{44, 53, 119, 255});
        big(x + 10, y + 8.5f, 12, upper_text(v.pieces[i]), on ? kBlack : kText, 0, on);
        hit(EditorHit::Piece, int(i), x, y, w, h);
    }

    // The settings of what is selected, or of the track.
    float y = 252;
    big(kX, y, 15, upper_text(v.heading), kGold, 0.15f, true);
    y += 24;
    for (std::size_t i = 0; i < v.rows.size(); ++i, y += 37) {
        const EditorView::Row& q = v.rows[i];
        const bool on = int(i) == v.row || q.typing;
        box(kX, y, kW, 32, q.typing ? kChalk : on ? SDL_Color{70, 79, 150, 255} : SDL_Color{28, 34, 84, 255});
        if (on) box(kX, y, 4, 32, kGold);
        const SDL_Color ink = q.typing ? kBlack : kText;
        big(kX + 10, y + 10.5f, 11, q.label, q.typing ? SDL_Color{90, 90, 100, 255} : kDim, 0, false);
        if (q.words) {
            const std::string value = q.value + (q.typing && (SDL_GetTicks() / 400) % 2 == 0 ? "_" : q.typing ? " " : "");
            big(kX + kW - 10 - float(value.size()) * 14, y + 9, 14, value, ink, 0, true);
            hit(EditorHit::Row, int(i), kX, y, kW, 32);
            continue;
        }
        const float bx = kX + kW - 34, ax = bx - 130;  // the two ends
        for (const float at : {ax, bx}) {
            const bool lit = over(at, y + 2, 32, 28);
            box(at, y + 2, 32, 28, lit ? kGold : SDL_Color{44, 53, 119, 255});
            big(at + 9, y + 9, 14, at == ax ? "<" : ">", lit ? kBlack : kText, 0, true);
        }
        big((ax + 32 + bx - float(q.value.size()) * 13) / 2, y + 9.5f, 13, q.value, ink, 0, true);
        hit(EditorHit::Less, int(i), ax, y + 2, 32, 28);
        hit(EditorHit::More, int(i), bx, y + 2, 32, 28);
        hit(EditorHit::Row, int(i), kX, y, kW, 32);
    }

    y = 468 + ex;
    button(EditorHit::Undo, "UNDO", kX, y, 141, 34, v.can_undo, false);
    button(EditorHit::Redo, "REDO", kX + 147, y, 141, 34, v.can_redo, false);
    button(EditorHit::Save, "SAVE", kX, y + 41, 141, 34, true, false);
    button(EditorHit::Menu, "MENU", kX + 147, y + 41, 141, 34, true, false);
    button(EditorHit::Drive, "TEST DRIVE", kX, y + 84, 288, 44, v.ready, v.ready);

    if (v.key >= 0) {  // the keyboard, over the lower half of the picture
        const auto areas = keyboard(pad_keys(), v.key, v.typing, v.typing_what, std::to_string(v.typing.size()) + "/" + std::to_string(v.typing_most), v.pointer);
        for (std::size_t i = 0; i < areas.size(); ++i) hits.push_back({EditorHit::Key, int(i), areas[i]});
    }

    kerb(ex, v.line, v.line_bad ? SDL_Color{255, 150, 140, 255} : kGold);
    legend_strip(ex, v.legend, v.corner);
    return hits;
}

std::vector<SDL_FRect> Overlay::keyboard(const std::vector<PadKey>& keys, int key, const std::string& typing, const std::string& what,
                                         const std::string& count, SDL_FPoint pointer) {
    begin_canvas();
    constexpr float kKey = 54, kPitch = 60, kLeft = 186;
    const SDL_FPoint mouse{(pointer.x - cv_.x) / cv_.s, (pointer.y - cv_.y) / cv_.s};
    const float top = 268 + cv_.ex, wide = kPitch * 10 - (kPitch - kKey);
    box(kLeft - 14, top - 8, wide + 34, 322, kKerb);
    box(kLeft - 20, top - 14, wide + 40, 322, {10, 13, 38, 245});
    big(kLeft, top + 6, 12, upper_text(what), kDim, 0, true);
    big(kLeft + wide - float(count.size()) * 12, top + 6, 12, count, kDim, 0, true);
    const std::string words = typing + ((SDL_GetTicks() / 400) % 2 == 0 ? "_" : " ");
    // Long ones smaller, between what they are and the count.
    const float side = 12 * float(std::max(what.size(), count.size())) + 14;
    const float wh = std::clamp((wide - side * 2) / float(words.size()), 6.0f, 20.0f);
    big(kLeft + (wide - float(words.size()) * wh) / 2, top + 12 - wh / 2, wh, words, kGold, 0, true);
    std::vector<SDL_FRect> areas;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const PadKey& q = keys[i];
        const float x = kLeft + q.x * kPitch, ky = top + 36 + float(q.row) * 52, w = q.w * kPitch - (kPitch - kKey), h = 46;
        const bool on = int(i) == key || (mouse.x >= x && mouse.y >= ky && mouse.x < x + w && mouse.y < ky + h);
        if (on) box(x + 3, ky + 3, w, h, kKerb);
        box(x, ky, w, h, on ? kGold : q.kind == PadKey::Letter ? SDL_Color{44, 53, 119, 255} : SDL_Color{70, 79, 150, 255});
        const float th = q.kind == PadKey::Letter ? 20.0f : 14.0f;
        big(x + (w - float(q.text.size()) * th) / 2, ky + (h - th) / 2, th, q.text, on ? kBlack : kText, 0, true);
        areas.push_back(area(x, ky, w, h));
    }
    return areas;
}

void Overlay::tag(float x, float y, const std::string& s, SDL_Color c, const SDL_FRect& in) {
    if (s.empty()) return;
    begin_canvas();
    const float h = 12 * cv_.s, w = text_cells(s) * h + 14 * cv_.s, ph = h + 10 * cv_.s;
    x = std::clamp(x - w / 2, in.x, std::max(in.x, in.x + in.w - w));
    y = std::clamp(y - ph, in.y, std::max(in.y, in.y + in.h - ph));
    panel(x, y, w, ph, 215);
    big((x + 7 * cv_.s - cv_.x) / cv_.s, (y + 5 * cv_.s - cv_.y) / cv_.s, 12, s, c, 0, true);
}

std::vector<SDL_FRect> Overlay::board(const BoardView& v) {
    begin_canvas();
    const float l = -cv_.x / cv_.s;
    const float d = cv_.dy, ex = cv_.ex;
    const BoardSize bs = board_size();
    const float u = bs.size;
    sticker(1104, 34 + d, "NOW SHOWING", kGold, kBlack);

    // The name, with the site's hard red and black shadows.
    const std::string name = "SUPER OFF ROAD";
    big(46 + 7, 26 + 7 + d, 44, name, kBlack);
    big(46 + 4, 26 + 4 + d, 44, name, kKerb);
    big(46, 26 + d, 44, name, kChalk);
    float cx = 50;
    if (!v.crumb.empty()) {
        sticker(cx, 80 + d, upper_text(v.crumb), kGold, kBlack);
        cx += float(v.crumb.size()) * 13 + 34;
    }
    sticker(cx, 80 + d, v.version, kChalk, kBlack);

    // Lines to read: a table on a card when they pair a name with a value (How to Play),
    // else notes under the TV.
    std::vector<int> rows;
    std::vector<const MenuLine*> notes, table;
    bool wide = false;
    for (std::size_t i = 0; i < v.lines.size(); ++i) {
        const MenuLine& m = v.lines[i];
        if (m.info) (m.value.empty() ? notes : table).push_back(&m);
        else {
            rows.push_back(int(i));
            wide = wide || !m.value.empty();
        }
    }
    float y0 = 122 + d;
    if (!table.empty()) {
        // Two columns, the text as large as lets both fit the card.
        std::size_t lw = 0, vw = 0;
        for (const MenuLine* m : table) {
            lw = std::max(lw, cells(m->label));
            vw = std::max(vw, cells(m->value));
        }
        const float card = bs.split - 60;
        const float th = std::clamp((card - 40) / float(lw + vw + 2), 9.0f, 14.0f * u), pitch = th * 2;
        const float ch = 22 + pitch * float(table.size());
        box(52, y0 + 6, card, ch, kKerb);
        box(46, y0, card, ch, kChalk);
        float ty = y0 + 14;
        const float vx = 62 + float(lw + 2) * th;
        for (const MenuLine* m : table) {
            big(62, ty, th, m->label, {20, 20, 30, 255}, 0, false);
            big(vx, ty, th, m->value, kBlack, 0, true);
            ty += pitch;
        }
        y0 += ch + 18;
    }

    // The bars, scrolled to keep the selected one in sight.
    if (v.crumb != board_crumb_) {
        board_crumb_ = v.crumb;
        board_scroll_ = 0;
    }
    const float kBottom = 604 + ex, room_y = kBottom - y0;
    // A list only a little too long is drawn closer together, so that its last line shows too.
    float kPitch = 59 * u;
    if (const float all = room_y / float(std::max<std::size_t>(1, rows.size())); all < kPitch && all >= 43) kPitch = all;
    const float kRow = kPitch * 0.85f, tk = kRow / 50;  // tk: times the letters
    const int fit = std::max(1, int((room_y + (kPitch - kRow)) / kPitch + 0.01f));
    int sel_row = 0;
    for (std::size_t k = 0; k < rows.size(); ++k)
        if (rows[k] == v.selected) sel_row = int(k);
    if (sel_row < board_scroll_) board_scroll_ = sel_row;
    if (sel_row >= board_scroll_ + fit) board_scroll_ = sel_row - fit + 1;
    board_scroll_ = std::clamp(board_scroll_, 0, std::max(0, int(rows.size()) - fit));

    std::vector<SDL_FRect> rects(v.lines.size(), SDL_FRect{0, 0, 0, 0});
    const float base_w = (wide ? 560.0f : 450.0f) * bs.split / 700;
    for (int k = board_scroll_; k < int(rows.size()) && k < board_scroll_ + fit; ++k) {
        const MenuLine& m = v.lines[std::size_t(rows[std::size_t(k)])];
        const bool on = rows[std::size_t(k)] == v.selected;
        const float y = y0 + kPitch * float(k - board_scroll_), w = base_w + (on ? 100 : 0);
        if (on) slant(l + 6, y + 6, w - l, kRow, 26, kKerb);
        const SDL_Color bar = on ? kGold : !m.enabled ? SDL_Color{244, 241, 234, 90} : SDL_Color{244, 241, 234, 215};
        slant(l, y, w - l, kRow, 26, bar);
        rects[std::size_t(rows[std::size_t(k)])] = area(0, y, w, kRow);
        const std::string icon = !m.icon.empty() ? m.icon : m.label == "Back" ? "<" : m.adjustable ? "+" : ">";
        big(56, y + (kRow - 22 * tk) / 2, 22 * tk, icon, kKerb, 0.15f);
        std::string value = m.value;
        if (on && m.adjustable && !value.empty()) value = "< " + value + " >";
        // The label as large as fits beside its value; when both are long, both get smaller.
        const std::string label = upper_text(m.label);
        const float left = 60 + 36 * tk, right = w - 44, room = right - left - (value.empty() ? 0.0f : 18.0f);
        const float lc = std::max(1.0f, text_cells(label)), vc = text_cells(value);
        const float squeeze = std::min(1.0f, room / (lc * 13 * tk + vc * 16 * tk));
        const float vh = 16 * tk * squeeze, vw = vc * vh;
        big(right - vw, y + (kRow - vh) / 2, vh, value, kBlack, 0.1f, false);
        const float lh = std::min((room - vw) / lc, (wide ? 20.0f : 23.0f) * tk);
        big(left, y + (kRow - lh) / 2, lh, label, m.enabled ? kBlack : SDL_Color{60, 60, 70, 255});
    }
    if (board_scroll_ > 0) big(base_w - 90, y0 - 15, 11, "^ MORE", kDim, 0, false);
    if (board_scroll_ + fit < int(rows.size())) big(base_w - 90, y0 + kPitch * float(fit) - 7, 11, "v MORE", kDim, 0, false);

    // Under the TV: the selected setting's meter, the page's notes, or the main menu's meters.
    const MenuLine* sel = v.selected >= 0 && v.selected < int(v.lines.size()) ? &v.lines[std::size_t(v.selected)] : nullptr;
    const float x0 = 1226 - 510 * bs.tv + 6, nk = std::min(u, 1.15f);
    float sy = 76 + 390 * bs.tv + d;
    auto heading = [&](const std::string& s) {
        big(x0, sy, 12 * nk, upper_text(s), kDim, 0, true);
        sy += 26 * nk;
    };
    auto meter_row = [&](const std::string& n, float level, const std::string& val) {
        big(x0, sy, 14, n, kText, 0, true);
        const float mx = x0 + 150;
        meter(mx, sy - 1, std::max(40.0f, 1134 - mx), level);
        big(1222 - text_cells(val) * 14, sy, 14, val, kGold, 0, true);
        sy += 30;
    };
    if (sel && sel->level >= 0) {
        heading(sel->label);
        meter_row("Setting", sel->level, sel->value);
    }
    if (!notes.empty()) {
        if (!(sel && sel->level >= 0)) heading(v.crumb);
        for (const MenuLine* n : notes)
            for (const std::string& line : wrap(n->label, std::size_t((1222 - x0) / (13 * nk)))) {
                if (sy > 590 + ex) break;
                big(x0, sy, 13 * nk, line, kText, 0, false);
                sy += 19 * nk;
            }
    } else if (!(sel && sel->level >= 0) && !v.glance.empty()) {
        heading("At a glance");
        for (const auto& g : v.glance) meter_row(g.name, g.level, g.value);
    }

    kerb(ex, sel && !sel->help.empty() ? sel->help : v.help, kGold);
    legend_strip(ex, v.legend, v.corner);
    return rects;
}

void Overlay::message_screen(const std::string& title, const std::vector<std::string>& lines) {
    const float k = text_scale(), lh = kGlyph * k * 1.4f;
    float y = kGlyph * k * 2;
    text(kGlyph * k * 2, y, title, {255, 220, 90, 255});
    y += lh * 1.5f;
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    const std::size_t cols = std::size_t(std::max(20.0f, float(ow) / (kGlyph * k) - 4));
    for (const auto& l : lines)
        for (const auto& part : cells(l) > cols ? wrap(l, cols) : std::vector<std::string>{l}) {  // a path can be long
            text(kGlyph * k * 2, y, part);
            y += lh;
        }
}

} // namespace offroad
