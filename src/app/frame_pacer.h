#pragma once
#include <cstdint>

namespace offroad {

// Host deadlines only. Simulation time remains the responsibility of SimClock.
class FramePacer {
public:
    void reset() { period_ = 0; }

    std::uint64_t delay(std::uint64_t start, std::uint64_t now, std::uint64_t period) {
        // Count rendering time toward the first frame after a rate change.
        // Keep small overruns on the original timeline to avoid drift.
        if (period != period_ || now > next_ + period) {
            period_ = period;
            next_ = start + period;
            if (next_ < now) next_ = now;
        }
        const auto wait = next_ > now ? next_ - now : 0;
        next_ += period;
        return wait;
    }

private:
    std::uint64_t next_ = 0, period_ = 0;
};

} // namespace offroad
