#pragma once
// Recomp Achievements: named events, leaderboards, rich presence and Casual marking, as
// RecompLauncher's achievements library (third_party/rl-achievements) takes them.
// docs/achievements.md has the event list.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace offroad {

class Achievements {
public:
    // Reads RetroAchievements' memory (for the SNES: work RAM from 0); returns bytes read.
    using RaReader = std::function<std::uint32_t(std::uint32_t address, std::uint8_t* out, std::uint32_t n)>;
    // retroachievements: start the RetroAchievements part too, signing in again if a sign-in is
    // remembered in data_dir. Decided at start: it gives the library a console and its memory.
    void start(const char* version, bool retroachievements = false, const std::string& data_dir = {},
               RaReader reader = {});
    void stop();
    void frame();
    void event(const std::string& name);
    void lboard(int board, int value);
    void presence(const std::string& text);
    // Unlocks from now on are Casual; reason is a short word ("rewind", "save_state", ...).
    void casual(const char* reason);
    void save_loaded();

    bool casual_marked() const { return casual_; }

    // ---- RetroAchievements (casual, inside the game; never goes through RecompLauncher) ----
    struct RaNotice {
        int kind = 0;  // RL_RA_NOTICE_*
        std::string title, text;
        std::uint32_t points = 0;
    };
    bool ra_running() const { return ra_; }
    int ra_status() const;            // RL_RA_*
    std::string ra_user() const;
    std::string ra_game() const;      // the game's title there, once loaded
    const std::string& ra_progress() const { return ra_progress_; }  // "3 of 40 achievements unlocked"
    void ra_login(const std::string& user, const std::string& password);
    void ra_logout();
    void ra_load_game(const std::vector<std::uint8_t>& rom);  // the original ROM, before mods
    void ra_hold(bool hold);           // rules paused (the arcade version is running, mods are on)
    void idle();                       // call every loop; keeps it connected while the game is paused
    std::vector<RaNotice> take_ra_notices();
    // For the library's notice callback: queues a notice for take_ra_notices().
    void add_ra_notice(int kind, const char* title, const char* text, std::uint32_t points);
    bool connected() const;
    const std::string& presence_text() const { return presence_; }

private:
    static std::uint32_t ra_read(std::uint32_t address, std::uint8_t* out, std::uint32_t n, void* ud);
    RaReader reader_;
    bool ra_ = false;
    bool ra_held_ = false;
    std::uint64_t last_frame_ns_ = 0, last_idle_ns_ = 0;
    std::vector<RaNotice> ra_notices_;
    std::string ra_progress_;
    std::string presence_;
    bool casual_ = false;
    bool started_ = false;
};

} // namespace offroad
