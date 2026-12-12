#include "app/achievements.h"

#include <SDL3/SDL.h>

#include <rl_achievements.h>

namespace offroad {

// The port fires named events from what it reads in the game's RAM, so the library runs with no
// console memory of its own. Started outside RecompLauncher every call does nothing; with
// RL_ACH_TEST=<list.json> set it checks the events against a list and logs what would unlock.
void Achievements::start(const char* version) {
    rl_ach_set_info("", version);  // the launcher knows which game it started
    started_ = true;
    const bool connected = rl_ach_init("", nullptr, nullptr) != 0;
    SDL_Log("Achievements: %s", connected ? "connected to RecompLauncher" : "not started by RecompLauncher");
}

void Achievements::stop() {
    if (!started_) return;
    rl_ach_shutdown();
    started_ = false;
}

void Achievements::frame() {
    if (started_) rl_ach_frame();
}

void Achievements::event(const std::string& name) {
    SDL_Log("Achievement event: %s", name.c_str());
    if (started_) rl_ach_event(name.c_str());
}

void Achievements::lboard(int board, int value) {
    SDL_Log("Leaderboard %d: %d", board, value);
    if (started_) rl_ach_lboard(std::uint32_t(board), std::int32_t(value));
}

void Achievements::presence(const std::string& text) {
    if (text == presence_) return;
    presence_ = text;
    if (started_) rl_ach_presence(text.c_str());  // the library limits how often it is sent
}

void Achievements::casual(const char* reason) {
    if (casual_) return;
    casual_ = true;
    SDL_Log("Achievements: Casual from now on (%s)", reason);
    if (started_) rl_ach_casual(reason);
}

void Achievements::save_loaded() {
    if (started_) rl_ach_save_loaded();
}

bool Achievements::connected() const { return started_ && rl_ach_connected() != 0; }

} // namespace offroad
