#include "audio/post.h"

#include <cmath>

namespace offroad::audio {

void Post::configure(bool cabinet, bool wide, int rate) {
    const double fs = rate > 0 ? double(rate) : 48000.0;
    const double pi = 3.14159265358979323846;
    if (cabinet != cabinet_) x1_ = x2_ = y1_ = y2_ = hp_x_ = hp_y_ = 0;
    cabinet_ = cabinet;
    // Butterworth low-pass (RBJ cookbook, Q = 1/sqrt 2).
    const double w = 2.0 * pi * 7000.0 / fs, cw = std::cos(w), alpha = std::sin(w) / (2.0 * 0.70710678);
    const double a0 = 1.0 + alpha;
    b0_ = (1.0 - cw) / 2.0 / a0;
    b1_ = (1.0 - cw) / a0;
    b2_ = b0_;
    a1_ = -2.0 * cw / a0;
    a2_ = (1.0 - alpha) / a0;
    hp_a_ = std::exp(-2.0 * pi * 70.0 / fs);
    const std::size_t d = std::size_t(std::lround(fs * 0.0007));
    if (wide && (!wide_ || delay_.size() != d)) {
        delay_.assign(d, 0.0f);
        pos_ = 0;
    }
    wide_ = wide;
}

void Post::process(const float* in, std::size_t n, std::vector<float>& out) {
    out.reserve(out.size() + n * 2);
    for (std::size_t i = 0; i < n; ++i) {
        double x = in[i];
        if (cabinet_) {
            const double y = b0_ * x + b1_ * x1_ + b2_ * x2_ - a1_ * y1_ - a2_ * y2_;
            x2_ = x1_;
            x1_ = x;
            y2_ = y1_;
            y1_ = y;
            // One-pole high-pass: y[n] = a * (y[n-1] + x[n] - x[n-1]).
            hp_y_ = hp_a_ * (hp_y_ + y - hp_x_);
            hp_x_ = y;
            x = hp_y_;
        }
        const float s = float(x);
        if (wide_ && !delay_.empty()) {
            const float late = delay_[pos_];
            delay_[pos_] = s;
            pos_ = (pos_ + 1) % delay_.size();
            constexpr float g = 0.35f;
            out.push_back(s + g * late);
            out.push_back(s - g * late);
        } else {
            out.push_back(s);
            out.push_back(s);
        }
    }
}

} // namespace offroad::audio
