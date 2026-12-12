#pragma once
// Recomp Achievements: named events, leaderboards, rich presence and Casual marking, as
// RecompLauncher's achievements library (third_party/rl-achievements) takes them.
// docs/achievements.md has the event list.
#include <cstdint>
#include <string>

namespace offroad {

class Achievements {
public:
    void start(const char* version);
    void stop();
    void frame();
    void event(const std::string& name);
    void lboard(int board, int value);
    void presence(const std::string& text);
    // Unlocks from now on are Casual; reason is a short word ("rewind", "save_state", ...).
    void casual(const char* reason);
    void save_loaded();

    bool casual_marked() const { return casual_; }
    bool connected() const;
    const std::string& presence_text() const { return presence_; }

private:
    std::string presence_;
    bool casual_ = false;
    bool started_ = false;
};

} // namespace offroad
