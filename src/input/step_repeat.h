#pragma once
#include <cstdint>

namespace offroad {

// Turns a held direction into single steps, like a keyboard's auto-repeat: one step when
// the direction is first pressed, then after a delay one step at a steady rate until it is
// let go. Used for the arrow keys, D-pad and stick on the game's own menu screens (initials,
// birthdate, country, Speed Shop), where the game moves its cursor one place for each burst
// of spinner counts and a held key would otherwise race through the choices.
class StepRepeat {
public:
    // Spinner counts that move the game's cursor exactly one place: it moves on 11 to the
    // right or 10 to the left within one read and drops any excess (docs/ram-map.md).
    static constexpr float kCountsPerStep = 12.0f;
    static constexpr std::uint64_t kDelayNs = 400'000'000;   // before the first repeat
    static constexpr std::uint64_t kRepeatNs = 150'000'000;  // between repeats

    // dir: -1, 0 or +1. Returns the spinner counts to send this frame (0 or +-kCountsPerStep).
    float update(int dir, std::uint64_t now_ns) {
        if (dir == 0) {
            dir_ = 0;
            return 0.0f;
        }
        if (dir != dir_) {
            dir_ = dir;
            next_ns_ = now_ns + kDelayNs;
            return float(dir) * kCountsPerStep;
        }
        if (now_ns < next_ns_) return 0.0f;
        next_ns_ += kRepeatNs;
        if (next_ns_ <= now_ns) next_ns_ = now_ns + kRepeatNs;  // after a stall: no burst of steps
        return float(dir) * kCountsPerStep;
    }

private:
    int dir_ = 0;
    std::uint64_t next_ns_ = 0;
};

} // namespace offroad
