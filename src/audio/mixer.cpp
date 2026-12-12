#include "audio/mixer.h"

#include <cmath>

namespace offroad::audio {

namespace {
// One-pole DC blocker, corner ~10 Hz at 48 kHz.
constexpr double kDcPole = 0.99869;
} // namespace

int Mixer::add_source(float gain) {
    if (count_ >= kMaxSources) return kMaxSources - 1;
    src_[std::size_t(count_)].gain = gain;
    return count_++;
}

void Mixer::set_gain(int source, float gain) {
    Source& s = src_[std::size_t(source)];
    sum_ += double(s.level) * (double(gain) - double(s.gain));
    s.gain = gain;
}

void Mixer::set_level(int source, std::uint64_t tick, float level) {
    Source& s = src_[std::size_t(source)];
    if (s.level == level) return;
    advance_to(tick);
    sum_ += double(s.gain) * (double(level) - double(s.level));
    activity_[std::size_t(source)] += std::abs(level - s.level);
    s.level = level;
}

void Mixer::advance_to(std::uint64_t tick) {
    if (tick <= now_) return;
    while (tick >= next_sample_) {
        acc_ += sum_ * double(next_sample_ - now_);
        const double x = acc_ / double(kTicksPerSample);
        acc_ = 0;
        now_ = next_sample_;
        next_sample_ += kTicksPerSample;
        dc_y_ = x - dc_x_ + kDcPole * dc_y_;
        dc_x_ = x;
        out_.push_back(float(dc_y_) * master_);
    }
    acc_ += sum_ * double(tick - now_);
    now_ = tick;
}

void Mixer::drain(std::vector<float>& out) {
    out.insert(out.end(), out_.begin(), out_.end());
    out_.clear();
}

} // namespace offroad::audio
