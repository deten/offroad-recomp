#include "ui/overlay.h"

#include <algorithm>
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
} // namespace

float Overlay::text_scale() const {
    int w = 0, h = 0;
    SDL_GetCurrentRenderOutputSize(r_, &w, &h);
    // Steam Deck/Machine guidance: text at least 24 px at 1080p -> 3x the 8 px font.
    return std::max(2.0f, float(h) / 360.0f) * ui_scale_;
}

void Overlay::text(float x, float y, const std::string& s, SDL_Color c) {
    const float k = fit_scale_ > 0 ? fit_scale_ : text_scale();
    SDL_SetRenderScale(r_, k, k);
    SDL_SetRenderDrawColor(r_, c.r, c.g, c.b, c.a);
    SDL_RenderDebugText(r_, x / k, y / k, s.c_str());
    SDL_SetRenderScale(r_, 1.0f, 1.0f);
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

void Overlay::controller_test(const std::vector<PadInfo>& pads, SteerMode mode) {
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    panel(0, 0, float(ow), float(oh), 215);
    const float k = text_scale(), lh = kGlyph * k * 1.4f;
    float y = kGlyph * k;
    const float x = kGlyph * k * 1.5f;
    auto line = [&](const std::string& s, SDL_Color c = {255, 255, 255, 255}) { text(x, y, s, c); y += lh; };

    line("CONTROLLER TEST", {255, 220, 90, 255});
    line(fmt("Steering mode: %s   (F4 / R1 to change)    Start / F3 to close", steer_mode_name(mode)));
    y += lh * 0.5f;
    if (pads.empty()) line("No controllers detected.", {255, 140, 140, 255});

    for (size_t i = 0; i < pads.size(); ++i) {
        const auto& p = pads[i];
        line(fmt("%s %s  [%s]", i < 3 ? fmt("P%zu", i + 1).c_str() : "--", p.name.c_str(), p.type.c_str()),
             {120, 220, 255, 255});
        if (p.via_steam_input)
            line("   via Steam Input: gyro/trackpads are handled by Steam, not visible here", {255, 200, 120, 255});
        line(fmt("   gyro %-3s accel %-3s touchpads %d", p.has_gyro ? "yes" : "no", p.has_accel ? "yes" : "no", p.touchpads));
        if (p.has_gyro) line(fmt("   gyro  pitch %+6.2f  yaw %+6.2f  roll %+6.2f rad/s", p.gyro[0], p.gyro[1], p.gyro[2]));
        if (p.has_accel) line(fmt("   accel x %+6.2f  y %+6.2f  z %+6.2f m/s2", p.accel[0], p.accel[1], p.accel[2]));
        for (int t = 0; t < std::min(p.touchpads, 2); ++t) {
            const auto& f = p.fingers[t][0];
            line(fmt("   pad %d  %s  x %.3f  y %.3f  pressure %.2f", t, f.down ? "DOWN" : "up  ", f.x, f.y, f.pressure));
        }
        y += lh * 0.3f;
    }
}

std::vector<SDL_FRect> Overlay::menu(const std::string& title, const std::vector<MenuLine>& lines, int selected,
                                     const std::string& footer) {
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    panel(0, 0, float(ow), float(oh), 120);  // dim the paused game

    std::size_t label_w = title.size(), value_w = 0;
    for (const auto& l : lines) {
        label_w = std::max(label_w, l.label.size());
        value_w = std::max(value_w, l.value.size() + (l.adjustable ? 4 : 0));
    }
    const std::size_t cols = std::max<std::size_t>(label_w + value_w + 6, 40);
    // The footer's hints (separated by three spaces) wrap to the menu's width.
    std::vector<std::string> foot;
    for (std::size_t pos = 0; pos < footer.size();) {
        std::size_t end = footer.find("   ", pos);
        const std::string part = footer.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        if (!foot.empty() && foot.back().size() + 3 + part.size() + 4 <= cols) foot.back() += "   " + part;
        else foot.push_back(part);
        pos = end == std::string::npos ? footer.size() : end + 3;
    }
    std::size_t foot_w = 0;
    for (const auto& f : foot) foot_w = std::max(foot_w, f.size() + 4);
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
            text(x + w - g * 2 - float(v.size()) * g, ly, v, c);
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
    const float need = float(hints.size() + 4) * kGlyph * k;
    if (need > float(ow)) k *= float(ow) / need;  // one line, shrunk to fit a narrow window
    fit_scale_ = k;
    const float g = kGlyph * k, h = g * 2.6f;
    const float y = top ? 0.0f : float(oh) - h;
    panel(0, y, float(ow), h, Uint8(200 * alpha));
    const float w = float(hints.size()) * g;
    text((float(ow) - w) / 2, y + g * 0.8f, hints, {255, 236, 160, Uint8(255 * alpha)});
    fit_scale_ = 0;
    return h;
}

std::vector<SDL_FRect> Overlay::launch_menu(const std::vector<std::string>& labels, int selected, float raise) {
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    std::size_t longest = 0;
    for (const auto& l : labels) longest = std::max(longest, l.size());
    const float lines = 2.2f * float(labels.size()) + 1.5f;  // in glyph heights
    // A quarter larger than the other menus, to read from across a room; smaller if the
    // window is too short or narrow for it.
    float k = text_scale() * 1.25f;
    k = std::min(k, (float(oh) - raise) * 0.85f / (lines * kGlyph));
    k = std::min(k, float(ow) * 0.6f / ((float(longest) + 5) * kGlyph));
    const float g = kGlyph * k, row = g * 2.2f;
    const float w = (float(longest) + 5) * g, h = lines * g;
    const float x = g * 2, y = std::max(g, float(oh) - raise - h - g * 2);
    panel(x, y, w, h, 170);
    std::vector<SDL_FRect> rects;
    fit_scale_ = k;
    for (std::size_t i = 0; i < labels.size(); ++i) {
        const SDL_FRect rc{x + g * 0.5f, y + g * 0.75f + row * float(i), w - g, row};
        const bool on = int(i) == selected;
        if (on) {
            SDL_SetRenderDrawColor(r_, 255, 210, 31, 45);
            SDL_RenderFillRect(r_, &rc);
            SDL_SetRenderDrawColor(r_, 255, 210, 31, 255);
            SDL_RenderRect(r_, &rc);
            text(rc.x + g * 0.5f, rc.y + (row - g) / 2, ">", {255, 210, 31, 255});
        }
        text(rc.x + g * 2, rc.y + (row - g) / 2, labels[i], on ? SDL_Color{255, 210, 31, 255} : SDL_Color{230, 232, 245, 255});
        rects.push_back(rc);
    }
    fit_scale_ = 0;
    return rects;
}

void Overlay::toast(const std::string& msg, double since) {
    constexpr double kShow = 2.0, kFade = 0.5;
    if (msg.empty() || since > kShow + kFade) return;
    const double a = since < kShow ? 1.0 : 1.0 - (since - kShow) / kFade;
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(r_, &ow, &oh);
    // A long message is drawn smaller rather than cut off at the window's edges.
    const float full = text_scale(), widest = float(ow) * 0.96f;
    const float k = std::min(full, widest / (float(msg.size() + 4) * kGlyph)), g = kGlyph * k;
    const float w = float(msg.size() + 4) * g, h = g * 3;
    const float x = (float(ow) - w) / 2, y = kGlyph * full * 2;  // top centre, clear of menus and buttons
    panel(x, y, w, h, Uint8(200 * a));
    fit_scale_ = k;
    text(x + g * 2, y + g, msg, {255, 255, 255, Uint8(255 * a)});
    fit_scale_ = 0;
}

void Overlay::message_screen(const std::string& title, const std::vector<std::string>& lines) {
    const float k = text_scale(), lh = kGlyph * k * 1.4f;
    float y = kGlyph * k * 2;
    text(kGlyph * k * 2, y, title, {255, 220, 90, 255});
    y += lh * 1.5f;
    for (const auto& l : lines) {
        text(kGlyph * k * 2, y, l);
        y += lh;
    }
}

} // namespace offroad
