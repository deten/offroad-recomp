#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "core/state_io.h"

namespace offroad::audio {

// Mixes piecewise-constant sources (DAC outputs) into a 48 kHz mono stream.
//
// Every source holds a level until it is changed at an exact tick of a 24 MHz
// time base (a common multiple of the 6 MHz Z80 and 8 MHz 80186 clocks). Each
// output sample is the exact average of the mixed level over its 500 ticks, so
// DAC updates at any rate are anti-aliased consistently, then a DC blocker
// removes the offsets the DAC ranges carry (the cabinet amp is AC coupled).
class Mixer {
public:
    static constexpr std::uint64_t kTickHz = 24'000'000;
    static constexpr int kSampleRate = 48'000;
    static constexpr std::uint64_t kTicksPerSample = kTickHz / kSampleRate;  // 500
    static constexpr int kMaxSources = 16;

    // Register a source with its mix gain. Returns its id.
    int add_source(float gain);
    void set_gain(int source, float gain);

    // Change a source's level at `tick`. Ticks earlier than the mixer's current
    // position (small reordering between CPUs) are applied at the current position.
    void set_level(int source, std::uint64_t tick, float level);

    // Produce output up to `tick`.
    void advance_to(std::uint64_t tick);

    // Move produced samples out (appends).
    void drain(std::vector<float>& out);
    std::uint64_t now() const { return now_; }
    float level(int source) const { return src_[std::size_t(source)].level; }
    int source_count() const { return count_; }
    // How much each source has moved since the last call (sum of |level steps|, before gain):
    // 0 for a silent source. For telling the sound channels apart; not part of save states.
    void take_activity(std::array<float, kMaxSources>& out) {
        out = activity_;
        activity_.fill(0.0f);
    }
    void set_master_volume(float v) { master_ = v; }

    // Source levels, filter memory and position. Gains and the master volume are settings,
    // and samples already produced stay in the output buffer.
    void serialize(StateIO& s) {
        for (auto& src : src_) s.io(src.level);
        s.io(sum_, acc_, now_, next_sample_, dc_x_, dc_y_);
        s.check(now_ < next_sample_ && next_sample_ - now_ <= kTicksPerSample && std::abs(acc_) < 1e6 &&
                std::abs(dc_x_) < 1e6 && std::abs(dc_y_) < 1e6);
        for (const auto& src : src_) s.check(std::abs(src.level) < 100.0f);
        if (s.loading()) sum_ = mixed_level();  // the gains may have changed since the save
    }

private:
    struct Source { float gain = 0, level = 0; };
    double mixed_level() const {
        double sum = 0;
        for (int i = 0; i < count_; ++i) sum += double(src_[std::size_t(i)].gain) * double(src_[std::size_t(i)].level);
        return sum;
    }
    std::array<Source, kMaxSources> src_{};
    std::array<float, kMaxSources> activity_{};
    int count_ = 0;
    double sum_ = 0;           // current mixed level
    double acc_ = 0;           // integral within the current output sample
    std::uint64_t now_ = 0;
    std::uint64_t next_sample_ = kTicksPerSample;
    double dc_x_ = 0, dc_y_ = 0;
    float master_ = 1.0f;
    std::vector<float> out_;
};

} // namespace offroad::audio
