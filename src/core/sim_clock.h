#pragma once
#include <algorithm>
#include <cstdint>

#include "core/machine_timing.h"

namespace offroad {

// Fixed-timestep clock that decouples game speed from display FPS.
//
// Real elapsed time goes in; whole emulated frames come out. The emulated machine
// always advances in exact frames of (217088 / 14318181) seconds, so the game runs
// at the same speed at 60, 120, 144 Hz, VRR, or with vsync off.
//
// Integer arithmetic keeps it drift-free over arbitrarily long sessions: the
// accumulator is measured in (nanoseconds * video-crystal Hz) units, and one frame
// costs kFrameXtalTicks * 1e9 of those units (rounding error per call is < 1e-14 frame).
class SimClock {
public:
    static constexpr int kMaxCatchUpFrames = 4;           // after a stall, don't fast-forward
    static constexpr std::int64_t kMaxElapsedNs = 250'000'000;

    void reset() { acc_ = 0; }

    // speed in percent of original (100 = original arcade speed)
    void set_speed_percent(double percent) { speed_permille_ = std::clamp<std::int64_t>(std::int64_t(percent * 10.0 + 0.5), 100, 4000); }
    double speed_percent() const { return double(speed_permille_) / 10.0; }

    // Feed real elapsed time; returns how many emulated frames to run now.
    int advance(std::int64_t elapsed_ns) {
        elapsed_ns = std::clamp<std::int64_t>(elapsed_ns, 0, kMaxElapsedNs);
        acc_ += elapsed_ns * timing::kVideoXtalHz / 1000 * speed_permille_;
        std::int64_t frames = acc_ / kFrameCost;
        acc_ -= frames * kFrameCost;
        if (frames > kMaxCatchUpFrames) frames = kMaxCatchUpFrames;  // drop the excess
        return int(frames);
    }

    // Progress toward the next emulated frame, in [0, 1). Used for frame blending.
    double fraction() const { return double(acc_) / double(kFrameCost); }

    static constexpr std::int64_t kFrameCost = timing::kFrameXtalTicks * 1'000'000'000LL;

private:
    std::int64_t acc_ = 0;
    std::int64_t speed_permille_ = 1000;
};

} // namespace offroad
