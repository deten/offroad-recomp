#pragma once
#include <cstddef>
#include <vector>

namespace offroad::audio {

// What happens to the game's mono mix on its way to the sound card: the optional
// cabinet character, then mono or widened stereo. Outside the machine, so it never
// touches save states or the emulated sound.
class Post {
public:
    // cabinet: a 2-pole low-pass at 7 kHz (the amp and speaker rolling off the 8-bit DACs'
    // hiss) and a 1-pole high-pass at 70 Hz (what a cabinet speaker can move).
    // wide: complementary comb, left = x + g*x[n-d], right = x - g*x[n-d], with d = 0.7 ms,
    // so left + right is exactly twice the mono signal: nothing cancels on a mono speaker.
    void configure(bool cabinet, bool wide, int rate);

    // Mono in, interleaved stereo out (appended).
    void process(const float* in, std::size_t n, std::vector<float>& out);

private:
    bool cabinet_ = false, wide_ = false;
    // Low-pass biquad (direct form I) and one-pole high-pass.
    double b0_ = 1, b1_ = 0, b2_ = 0, a1_ = 0, a2_ = 0;
    double x1_ = 0, x2_ = 0, y1_ = 0, y2_ = 0;
    double hp_a_ = 0, hp_x_ = 0, hp_y_ = 0;
    std::vector<float> delay_;
    std::size_t pos_ = 0;
};

} // namespace offroad::audio
