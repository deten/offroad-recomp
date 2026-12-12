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
};

// Text overlays drawn on top of the game, at window resolution.
// Uses SDL's built-in 8x8 debug font for now; the real UI comes in phase 5.
class Overlay {
public:
    explicit Overlay(SDL_Renderer* r) : r_(r) {}

    // Short "ORIGINAL" / "ENHANCED" tag after the view is switched.
    void view_tag(bool original, double seconds_since_toggle);
    void hud(const HudStats& s);
    void controller_test(const std::vector<PadInfo>& pads, SteerMode mode);
    void message_screen(const std::string& title, const std::vector<std::string>& lines);

private:
    float text_scale() const;
    void text(float x, float y, const std::string& s, SDL_Color c = {255, 255, 255, 255});
    void panel(float x, float y, float w, float h, Uint8 alpha = 200);
    SDL_Renderer* r_;
};

} // namespace offroad
