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
    return std::max(2.0f, float(h) / 360.0f);
}

void Overlay::text(float x, float y, const std::string& s, SDL_Color c) {
    const float k = text_scale();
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
                            s.active->linear_filter ? "linear" : "nearest", s.active->scanlines,
                            s.active->frame_blend ? "on" : "off"));
    lines.push_back(fmt("Steer   %s", steer_mode_name(s.steer)));
    lines.push_back(fmt("Machine %s", s.machine));
    lines.push_back(fmt("Code    %s", s.cpu));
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
