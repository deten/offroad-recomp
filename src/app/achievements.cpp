#include "app/achievements.h"

#include <SDL3/SDL.h>

#include <cstdlib>

#include <rl_achievements.h>
#include <rl_retroachievements.h>

#include "platform/android.h"

namespace offroad {

// The port fires named events from what it reads in the game's RAM, so the library runs with no
// console memory of its own. Started outside RecompLauncher every call does nothing; with
// RL_ACH_TEST=<list.json> set it checks the events against a list and logs what would unlock.
// With RetroAchievements on, the library is given the SNES console and a reader of its memory,
// which RetroAchievements' rules need; Recomp Achievements still runs on events alone.
void Achievements::start(const char* version, bool retroachievements, const std::string& data_dir,
                         RaReader reader) {
    rl_ach_set_info("", version);  // the launcher knows which game it started
    started_ = true;
    reader_ = std::move(reader);
    const bool with_memory = retroachievements && reader_;
    const bool connected =
        rl_ach_init(with_memory ? "snes" : "", with_memory ? &Achievements::ra_read : nullptr, this) != 0;
    SDL_Log("Achievements: %s", connected ? "connected to RecompLauncher" : "not started by RecompLauncher");
    if (!with_memory) return;
    if (!rl_ra_available()) {
        SDL_Log("RetroAchievements: not in this build");
        return;
    }
    rl_ra_set_data_dir(data_dir.c_str());
    rl_ra_on_notice(
        [](const rl_ra_notice_t* n, void* ud) {
            static_cast<Achievements*>(ud)->add_ra_notice(n->kind, n->title, n->text, n->points);
        },
        this);
    rl_ra_on_log([](const char* line, void*) { SDL_Log("RetroAchievements: %s", line); }, nullptr);
    if (const char* host = std::getenv("OFFROAD_RA_HOST")) rl_ra_set_host(host);  // tests: another server
#ifdef __ANDROID__
    android::provide_achievements_http();
#endif
    ra_ = rl_ra_enable("OffroadRecomp", version) != 0;
    SDL_Log("RetroAchievements: %s (%s)", ra_ ? "on" : "couldn't start", rl_ra_user_agent());
}

std::uint32_t Achievements::ra_read(std::uint32_t address, std::uint8_t* out, std::uint32_t n, void* ud) {
    const auto* self = static_cast<const Achievements*>(ud);
    return self->reader_ ? self->reader_(address, out, n) : 0;
}

void Achievements::add_ra_notice(int kind, const char* title, const char* text, std::uint32_t points) {
    if (kind == RL_RA_NOTICE_GAME_READY) ra_progress_ = text;
    if (kind == RL_RA_NOTICE_SIGNED_IN || kind == RL_RA_NOTICE_SIGN_IN_AGAIN) ra_progress_.clear();
    if (kind == RL_RA_NOTICE_PROGRESS || kind == RL_RA_NOTICE_PROGRESS_HIDE || kind == RL_RA_NOTICE_CHALLENGE_SHOW ||
        kind == RL_RA_NOTICE_CHALLENGE_HIDE)
        return;  // running progress: not shown
    SDL_Log("RetroAchievements: %s%s%s", title, title[0] && text[0] ? ": " : "", text);
    ra_notices_.push_back({kind, title, text, points});
}

int Achievements::ra_status() const { return ra_ ? rl_ra_status() : RL_RA_OFF; }
std::string Achievements::ra_user() const { return ra_ ? rl_ra_user() : ""; }
std::string Achievements::ra_game() const { return ra_ ? rl_ra_game_title() : ""; }

void Achievements::ra_login(const std::string& user, const std::string& password) {
    if (ra_) rl_ra_login(user.c_str(), password.c_str());
}

void Achievements::ra_logout() {
    if (!ra_) return;
    rl_ra_logout();
    ra_progress_.clear();
}

void Achievements::ra_load_game(const std::vector<std::uint8_t>& rom) {
    if (ra_ && !rom.empty()) rl_ra_load_game_data(rom.data(), rom.size());
}

void Achievements::ra_hold(bool hold) {
    if (!ra_ || hold == ra_held_) return;
    ra_held_ = hold;
    rl_ra_hold(hold ? 1 : 0);
    SDL_Log("RetroAchievements: %s", hold ? "paused" : "checking again");
}

void Achievements::idle() {
    if (!ra_) return;
    const std::uint64_t now = SDL_GetTicksNS();
    if (now - last_frame_ns_ < 1000000000ull || now - last_idle_ns_ < 1000000000ull) return;
    last_idle_ns_ = now;
    rl_ra_idle();
}

std::vector<Achievements::RaNotice> Achievements::take_ra_notices() {
    std::vector<RaNotice> out;
    out.swap(ra_notices_);
    return out;
}

void Achievements::stop() {
    if (!started_) return;
    rl_ach_shutdown();
    started_ = false;
}

void Achievements::frame() {
    if (!started_) return;
    last_frame_ns_ = SDL_GetTicksNS();
    rl_ach_frame();  // RetroAchievements' rules too, when it's on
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
