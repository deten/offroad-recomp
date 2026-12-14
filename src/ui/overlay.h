#pragma once
#include <SDL3/SDL.h>

#include <string>
#include <vector>

#include "core/config.h"
#include "input/input.h"

namespace offroad {

struct HudStats {
    double display_fps = 0;
    double sim_fps = 0;
    double speed_percent = 100;
    unsigned long long frame = 0;
    bool vsync = true;
    bool original_view = false;
    const PresentSettings* active = nullptr;
    SteerMode steer = SteerMode::Stick;
    const char* machine = "";
    const char* cpu = "";
    const char* game = "";
};

struct MenuLine {
    std::string label;
    std::string value;     // shown as "< value >" when the line can be changed with left/right
    bool adjustable = false;
    bool enabled = true;
    bool info = false;     // a line to read, not to select: drawn normally, skipped by the cursor
};

// Text overlays drawn on top of the game, at window resolution.
// Uses SDL's built-in 8x8 debug font, scaled to at least 24 px at 1080p (the Steam Deck and
// Steam Machine guidance) times the Menu Size setting.
class Overlay {
public:
    explicit Overlay(SDL_Renderer* r) : r_(r) {}

    // Short "ORIGINAL" / "ENHANCED" tag after the view is switched.
    void view_tag(bool original, double seconds_since_toggle);
    void hud(const HudStats& s);
    void controller_test(const std::vector<PadInfo>& pads, SteerMode mode);
    void message_screen(const std::string& title, const std::vector<std::string>& lines);
    // A centred menu. Returns each line's rectangle in render coordinates, for the mouse.
    std::vector<SDL_FRect> menu(const std::string& title, const std::vector<MenuLine>& lines, int selected,
                                const std::string& footer);
    // The launch screen's menu: a column in the lower left, larger than the other menus, kept
    // clear of the hint bar's height at the bottom. Returns each line's area.
    std::vector<SDL_FRect> launch_menu(const std::vector<std::string>& labels, int selected, float raise = 0);
    // A one-line bar of control hints along the bottom (or top) edge; returns its height.
    float hint_bar(const std::string& hints, float alpha, bool top = false);
    // A short message near the bottom that fades out.
    void toast(const std::string& msg, double seconds_since);
    void set_ui_scale(float k) { ui_scale_ = k; }

private:
    float text_scale() const;
    void text(float x, float y, const std::string& s, SDL_Color c = {255, 255, 255, 255});
    void panel(float x, float y, float w, float h, Uint8 alpha = 200);
    SDL_Renderer* r_;
    float ui_scale_ = 1.0f;
    float fit_scale_ = 0;  // while drawing a menu that had to shrink to fit: its text scale
};

} // namespace offroad
