#include "app/achievements.h"

#include <SDL3/SDL.h>

namespace offroad {

void Achievements::start(const char* version) { SDL_Log("Achievements: offroad-recomp %s (events list)", version); }

void Achievements::frame() {}

void Achievements::event(const std::string& name) { SDL_Log("Achievement event: %s", name.c_str()); }

void Achievements::lboard(int board, int value) { SDL_Log("Leaderboard %d: %d", board, value); }

void Achievements::presence(const std::string& text) {
    if (text == presence_) return;
    presence_ = text;
}

void Achievements::casual(const char* reason) {
    if (casual_) return;
    casual_ = true;
    SDL_Log("Achievements: Casual from now on (%s)", reason);
}

void Achievements::save_loaded() { SDL_Log("Achievements: save loaded"); }

} // namespace offroad
