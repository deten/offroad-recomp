#pragma once
#include <algorithm>
#include <cstdint>

#include "core/machine_timing.h"

namespace offroad {

// Fixed-timestep clock that decouples game speed from display FPS.
//
// Real elapsed time goes in; whole emulated frames come out. The emulated machine
// always advances in exact frames of (frame ticks / clock Hz) seconds: (217088 / 14318181)
// for the arcade board, (357368 / 21477272) for the SNES. So the game runs at the same
// speed at 60, 120, 144 Hz, VRR, or with vsync off.
//
// Integer arithmetic keeps it drift-free over arbitrarily long sessions: the
// accumulator is measured in (nanoseconds * clock Hz * 100) units, and one frame costs
// frame ticks * 1e11 of those units (rounding error per call is < 1e-14 frame). Speed
// goes in steps of 0.001%, fine enough that "60 Hz" is 60 to within 1e-5 frames a second.
class SimClock {
public:
    static constexpr int kMaxCatchUpFrames = 4;           // after a stall, don't fast-forward
    static constexpr std::int64_t kMaxElapsedNs = 250'000'000;
    static constexpr std::int64_t kUnitsPerTickSecond = 100'000'000'000LL;  // 1e9 ns * 100

    void reset() { acc_ = 0; }

    // The machine's clock and its ticks per frame (the arcade board's by default).
    void set_rate(std::int64_t clock_hz, std::int64_t frame_ticks) {
        clock_hz_ = clock_hz;
        frame_cost_ = frame_ticks * kUnitsPerTickSecond;
        acc_ = 0;
    }

    // speed in percent of original (100 = original arcade speed)
    void set_speed_percent(double percent) {
        speed_ = std::clamp<std::int64_t>(std::int64_t(percent * 1000.0 + 0.5), 10'000, 400'000);
    }
    double speed_percent() const { return double(speed_) / 1000.0; }

    // Feed real elapsed time; returns how many emulated frames to run now.
    int advance(std::int64_t elapsed_ns) {
        elapsed_ns = std::clamp<std::int64_t>(elapsed_ns, 0, kMaxElapsedNs);
        // At most 2.5e8 ns * 2.15e7 Hz / 1000 * 4e5 = 2.2e18: inside 64 bits.
        acc_ += elapsed_ns * clock_hz_ / 1000 * speed_;
        std::int64_t frames = acc_ / frame_cost_;
        acc_ -= frames * frame_cost_;
        if (frames > kMaxCatchUpFrames) frames = kMaxCatchUpFrames;  // drop the excess
        return int(frames);
    }

    // Progress toward the next emulated frame, in [0, 1). Used for frame blending.
    double fraction() const { return double(acc_) / double(frame_cost_); }

private:
    std::int64_t clock_hz_ = timing::kVideoXtalHz;
    std::int64_t frame_cost_ = timing::kFrameXtalTicks * kUnitsPerTickSecond;
    std::int64_t acc_ = 0;
    std::int64_t speed_ = 100'000;  // percent * 1000
};

} // namespace offroad
