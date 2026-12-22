#include "machine/nes/apu.h"

#include <algorithm>
#include <cmath>

namespace offroad::nes {

namespace {

constexpr std::uint8_t kLengths[32] = {10, 254, 20, 2,  40, 4,  80, 6,  160, 8,  60, 10, 14, 12, 26, 14,
                                       12, 16,  24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30};
constexpr std::uint8_t kDuty[4] = {0b01000000, 0b01100000, 0b01111000, 0b10011111};
constexpr int kPhases = 64;

// A step of height 1, limited to what 48 kHz can hold: the differences between its samples,
// for each place the step can fall between two of them.
struct StepTable {
    static constexpr int kTaps = 16;
    float t[kPhases][kTaps];
    StepTable() {
        constexpr double kPi = 3.14159265358979323846;
        for (int p = 0; p < kPhases; ++p) {
            double sum = 0, v[kTaps];
            for (int i = 0; i < kTaps; ++i) {
                const double x = i - (kTaps / 2 - 1) - double(p) / kPhases;
                const double w = 0.42 + 0.5 * std::cos(2 * kPi * x / kTaps) + 0.08 * std::cos(4 * kPi * x / kTaps);
                const double c = 0.9 * x;
                v[i] = (std::abs(x) < 1e-9 ? 1.0 : std::sin(kPi * c) / (kPi * c)) * (std::abs(x) < kTaps / 2.0 ? w : 0.0);
                sum += v[i];
            }
            for (int i = 0; i < kTaps; ++i) t[p][i] = float(v[i] / sum);
        }
    }
};
const StepTable kStep;

// The mixer isn't a plain sum: each group of channels pulls its output up less the louder it is.
struct MixTables {
    float pulse[31];
    float rest[203];  // by 3 x triangle + 2 x noise + samples
    MixTables() {
        pulse[0] = rest[0] = 0;
        for (int i = 1; i < 31; ++i) pulse[i] = float(95.88 / (8128.0 / i + 100.0));
        for (int i = 1; i < 203; ++i) rest[i] = float(163.67 / (24329.0 / i + 100.0));
    }
};
const MixTables kMix;

} // namespace

// What differs between the American chip and the European one.
struct Rates {
    std::uint16_t noise[16], sample[16];
    std::uint32_t per_cycle, per_sample;  // of the 48 kHz output: a cycle's and a sample's share
    // The frame counter's steps, in CPU cycles: the first three; the last of four, which takes
    // three cycles; and the last of five, which takes two.
    std::uint32_t step[8];
};

namespace {
constexpr Rates kNtsc = {
    {4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068},
    {428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54},
    352, 13125,  // 48000 / 1789772.73
    {7457, 14913, 22371, 29828, 29829, 29830, 37281, 37282},
};
constexpr Rates kPal = {
    {4, 8, 14, 30, 60, 88, 118, 148, 188, 236, 354, 472, 708, 944, 1890, 3778},
    {398, 354, 316, 298, 276, 236, 210, 198, 176, 148, 132, 118, 98, 78, 66, 50},
    1000, 34638,  // 48000 / 1662607
    {8313, 16627, 24939, 33252, 33253, 33254, 41565, 41566},
};
} // namespace

void Apu::set_pal(bool on) { rates_ = on ? &kPal : &kNtsc; }

void Apu::Envelope::clock() {
    if (start) {
        start = 0;
        decay = 15;
        divider = volume;
    } else if (divider) {
        --divider;
    } else {
        divider = volume;
        if (decay) --decay;
        else if (loop) decay = 15;
    }
}

int Apu::Pulse::target() const {
    const int change = period >> sweep_shift;
    if (!sweep_down) return period + change;
    return std::max(0, period - change - (second ? 0 : 1));
}

void Apu::Pulse::clock_sweep() {
    if (sweep_divider == 0 && sweep_on && sweep_shift && period >= 8 && target() <= 0x7ff) period = std::uint16_t(target());
    if (sweep_divider == 0 || sweep_reload) {
        sweep_divider = sweep_period;
        sweep_reload = 0;
    } else {
        --sweep_divider;
    }
}

int Apu::Pulse::out() const {
    if (!length || period < 8 || (!sweep_down && target() > 0x7ff)) return 0;
    return (kDuty[duty] >> (7 - step) & 1) ? env.out() : 0;
}

void Apu::reset() {
    pulse_ = {};
    pulse_[1].second = 1;
    tri_ = {};
    noise_ = {};
    noise_.shift = 1;
    noise_.period = rates_->noise[0];
    dmc_ = {};
    dmc_.period = rates_->sample[0];
    dmc_.bits = 8;
    dmc_.silent = 1;
    dmc_.start = dmc_.addr = 0xc000;
    dmc_.size = 1;
    enabled_ = 0;
    five_step_ = irq_off_ = frame_irq_ = 0;
    frame_pos_ = 0;
    frame_reset_ = 0;
}

void Apu::write(std::uint16_t addr, std::uint8_t v) {
    changed_ = 1;
    switch (addr) {
    case 0x4000: case 0x4004: {
        Pulse& p = pulse_[addr >> 2 & 1];
        p.duty = v >> 6;
        p.env.loop = v >> 5 & 1;
        p.env.constant = v >> 4 & 1;
        p.env.volume = v & 15;
        break;
    }
    case 0x4001: case 0x4005: {
        Pulse& p = pulse_[addr >> 2 & 1];
        p.sweep_on = v >> 7;
        p.sweep_period = v >> 4 & 7;
        p.sweep_down = v >> 3 & 1;
        p.sweep_shift = v & 7;
        p.sweep_reload = 1;
        break;
    }
    case 0x4002: case 0x4006: {
        Pulse& p = pulse_[addr >> 2 & 1];
        p.period = std::uint16_t((p.period & 0x700) | v);
        break;
    }
    case 0x4003: case 0x4007: {
        const int i = addr >> 2 & 1;
        Pulse& p = pulse_[std::size_t(i)];
        p.period = std::uint16_t((p.period & 0xff) | (v & 7) << 8);
        if (enabled_ >> i & 1) p.length = kLengths[v >> 3];
        p.step = 0;
        p.env.start = 1;
        break;
    }
    case 0x4008:
        tri_.control = v >> 7;
        tri_.linear_load = v & 0x7f;
        break;
    case 0x400a:
        tri_.period = std::uint16_t((tri_.period & 0x700) | v);
        break;
    case 0x400b:
        tri_.period = std::uint16_t((tri_.period & 0xff) | (v & 7) << 8);
        if (enabled_ & 4) tri_.length = kLengths[v >> 3];
        tri_.reload = 1;
        break;
    case 0x400c:
        noise_.env.loop = v >> 5 & 1;
        noise_.env.constant = v >> 4 & 1;
        noise_.env.volume = v & 15;
        break;
    case 0x400e:
        noise_.short_mode = v >> 7;
        noise_.period = rates_->noise[v & 15];
        break;
    case 0x400f:
        if (enabled_ & 8) noise_.length = kLengths[v >> 3];
        noise_.env.start = 1;
        break;
    case 0x4010:
        dmc_.irq_on = v >> 7;
        dmc_.loop = v >> 6 & 1;
        dmc_.period = rates_->sample[v & 15];
        if (!dmc_.irq_on) dmc_.irq = 0;
        break;
    case 0x4011:
        dmc_.level = v & 0x7f;
        break;
    case 0x4012:
        dmc_.start = std::uint16_t(0xc000 | v << 6);
        break;
    case 0x4013:
        dmc_.size = std::uint16_t(v << 4 | 1);
        break;
    case 0x4015:
        enabled_ = v & 0x1f;
        if (!(v & 1)) pulse_[0].length = 0;
        if (!(v & 2)) pulse_[1].length = 0;
        if (!(v & 4)) tri_.length = 0;
        if (!(v & 8)) noise_.length = 0;
        if (!(v & 16)) {
            dmc_.left = 0;
        } else if (dmc_.left == 0) {
            dmc_.addr = dmc_.start;
            dmc_.left = dmc_.size;
        }
        dmc_.irq = 0;
        break;
    case 0x4017:
        five_step_ = v >> 7;
        irq_off_ = v >> 6 & 1;
        if (irq_off_) frame_irq_ = 0;
        frame_reset_ = odd_ ? 4 : 3;
        break;
    default:
        break;
    }
}

std::uint8_t Apu::read_status() {
    const std::uint8_t v = std::uint8_t(lengths_running() | (dmc_.left > 0) << 4 | frame_irq_ << 6 | dmc_.irq << 7);
    frame_irq_ = 0;
    return v;
}

std::uint8_t Apu::lengths_running() const {
    return std::uint8_t((pulse_[0].length > 0) | (pulse_[1].length > 0) << 1 | (tri_.length > 0) << 2 |
                        (noise_.length > 0) << 3);
}

void Apu::give_sample(std::uint8_t v) {
    if (dmc_.left == 0) return;
    dmc_.buffer = v;
    dmc_.full = 1;
    dmc_.addr = dmc_.addr == 0xffff ? 0x8000 : std::uint16_t(dmc_.addr + 1);
    if (--dmc_.left == 0) {
        if (dmc_.loop) {
            dmc_.addr = dmc_.start;
            dmc_.left = dmc_.size;
        } else if (dmc_.irq_on) {
            dmc_.irq = 1;
        }
    }
}

void Apu::quarter() {
    changed_ = 1;
    for (auto& p : pulse_) p.env.clock();
    noise_.env.clock();
    if (tri_.reload) tri_.linear = tri_.linear_load;
    else if (tri_.linear) --tri_.linear;
    if (!tri_.control) tri_.reload = 0;
}

void Apu::half() {
    for (auto& p : pulse_) {
        if (p.length && !p.env.loop) --p.length;
        p.clock_sweep();
    }
    if (tri_.length && !tri_.control) --tri_.length;
    if (noise_.length && !noise_.env.loop) --noise_.length;
}

void Apu::tick() {
    // The frame counter: four steps of about 1/240 s (1/200 on the European chip), or five.
    if (frame_reset_ && --frame_reset_ == 0) {
        frame_pos_ = 0;
        if (five_step_) {
            quarter();
            half();
        }
    } else {
        ++frame_pos_;
        const std::uint32_t* at = rates_->step;
        if (frame_pos_ == at[0] || frame_pos_ == at[2]) {
            quarter();
        } else if (frame_pos_ == at[1]) {
            quarter();
            half();
        } else if (frame_pos_ >= at[3] && frame_pos_ <= at[5]) {
            if (!five_step_) {
                if (frame_pos_ == at[4]) {
                    quarter();
                    half();
                }
                if (!irq_off_) frame_irq_ = 1;
                if (frame_pos_ == at[5]) frame_pos_ = 0;
            }
        } else if (frame_pos_ == at[6]) {
            quarter();
            half();
        } else if (frame_pos_ == at[7]) {
            frame_pos_ = 0;
        }
    }

    // The triangle's timer runs at the CPU's rate, the others' at half of it (the noise and
    // sample tables already count CPU cycles).
    if (tri_.timer) {
        --tri_.timer;
    } else {
        tri_.timer = tri_.period;
        // A period under 2 is above hearing; on the console it settles in the middle.
        if (tri_.length && tri_.linear && tri_.period >= 2) {
            tri_.step = (tri_.step + 1) & 31;
            changed_ = 1;
        }
    }
    odd_ ^= 1;
    if (odd_) {
        for (auto& p : pulse_) {
            if (p.timer) {
                --p.timer;
            } else {
                p.timer = p.period;
                p.step = (p.step + 1) & 7;
                changed_ = 1;
            }
        }
    }
    if (noise_.timer) {
        --noise_.timer;
    } else {
        noise_.timer = std::uint16_t(noise_.period - 1);
        const int bit = (noise_.shift ^ noise_.shift >> (noise_.short_mode ? 6 : 1)) & 1;
        noise_.shift = std::uint16_t(noise_.shift >> 1 | bit << 14);
        changed_ = 1;
    }
    if (dmc_.timer) {
        --dmc_.timer;
    } else {
        dmc_.timer = std::uint16_t(dmc_.period - 1);
        if (!dmc_.silent) {
            if (dmc_.shift & 1) {
                if (dmc_.level <= 125) dmc_.level = std::uint8_t(dmc_.level + 2);
            } else if (dmc_.level >= 2) {
                dmc_.level = std::uint8_t(dmc_.level - 2);
            }
            changed_ = 1;
        }
        dmc_.shift >>= 1;
        if (--dmc_.bits == 0) {
            dmc_.bits = 8;
            dmc_.silent = !dmc_.full;
            if (dmc_.full) {
                dmc_.shift = dmc_.buffer;
                dmc_.full = 0;
            }
        }
    }
    mix();
}

// Cycles from here in which nothing happens but timers counting down.
std::uint32_t Apu::quiet() const {
    if (frame_reset_ || changed_) return 0;
    std::uint32_t n = (rates_->per_sample - 1 - moment_) / rates_->per_cycle;
    for (const std::uint32_t at : rates_->step)
        if (at > frame_pos_) {
            n = std::min(n, at - frame_pos_ - 1);
            break;
        }
    // The triangle's timer goes round on its own while its step doesn't move.
    if (tri_.length && tri_.linear && tri_.period >= 2) n = std::min(n, std::uint32_t(tri_.timer));
    for (const auto& p : pulse_) n = std::min(n, 2u * p.timer + odd_);
    return std::min({n, std::uint32_t(noise_.timer), std::uint32_t(dmc_.timer)});
}

void Apu::run(std::uint32_t n) {
    while (n) {
        const std::uint32_t k = std::min(n, quiet());
        if (k == 0) {
            tick();
            --n;
            continue;
        }
        n -= k;
        frame_pos_ += k;
        if (k <= tri_.timer) tri_.timer = std::uint16_t(tri_.timer - k);
        else tri_.timer = std::uint16_t(tri_.period - (k - tri_.timer - 1) % (tri_.period + 1u));
        const std::uint32_t steps = (k + (odd_ ? 0 : 1)) / 2;
        for (auto& p : pulse_) p.timer = std::uint16_t(p.timer - steps);
        odd_ ^= k & 1;
        noise_.timer = std::uint16_t(noise_.timer - k);
        dmc_.timer = std::uint16_t(dmc_.timer - k);
        moment_ += k * rates_->per_cycle;
    }
}

std::uint32_t Apu::until_event() const {
    if (frame_reset_) return 1;
    std::uint32_t n = 100000;
    if (!five_step_ && !irq_off_ && !frame_irq_) n = frame_pos_ < rates_->step[3] ? rates_->step[3] - frame_pos_ : 1;
    // The sample channel wants its next byte as it takes up the one it holds.
    if (dmc_.left) n = std::min(n, dmc_.full ? dmc_.timer + 1u + (dmc_.bits - 1u) * dmc_.period : 1u);
    return n;
}

std::array<int, 5> Apu::levels() const {
    const int t = tri_.step < 16 ? 15 - tri_.step : tri_.step - 16;
    const int n = noise_.length && !(noise_.shift & 1) ? noise_.env.out() : 0;
    return {pulse_[0].out(), pulse_[1].out(), t, n, dmc_.level};
}

// Adds the step from the level before to this one.
void Apu::step_to(const std::array<int, 5>& l) {
    auto mixed = [](const std::array<int, 5>& v) { return kMix.pulse[v[0] + v[1]] + kMix.rest[3 * v[2] + 2 * v[3] + v[4]]; };
    float now = mixed(l);
    if (music_ != 1 || effects_ != 1) {
        std::array<int, 5> song = l;
        for (std::size_t i = 0; i < 4; ++i)
            if (effect_ >> i & 1) song[i] = 0;
        const float music = mixed(song);
        now = music_ * music + effects_ * (now - music);
    }
    if (now != level_) {
        const float change = now - level_;
        const float* step = kStep.t[moment_ * kPhases / rates_->per_sample];
        for (std::size_t i = 0; i < ahead_.size(); ++i) ahead_[i] += change * step[i];
        level_ = now;
    }
}

void Apu::mix() {
    if (changed_) {
        changed_ = 0;
        step_to(levels());
    }
    moment_ += rates_->per_cycle;
    if (moment_ < rates_->per_sample) return;
    moment_ -= rates_->per_sample;
    sum_ += ahead_[0];
    std::copy(ahead_.begin() + 1, ahead_.end(), ahead_.begin());
    ahead_.back() = 0;
    // The console's own output: 90 Hz high-pass, 14 kHz low-pass.
    constexpr float kHigh = 0.98836f, kLow = 0.64703f;
    high_out_ = kHigh * (high_out_ + sum_ - high_in_);
    high_in_ = sum_;
    low_ += kLow * (high_out_ - low_);
    out_.push_back(low_);
}

void Apu::drain(std::vector<float>& out) {
    out.insert(out.end(), out_.begin(), out_.end());
    out_.clear();
}

void Apu::serialize(StateIO& st) {
    st.mark(state_tag("NAPU"));
    st.io(pulse_, tri_, noise_, dmc_, enabled_, five_step_, irq_off_, frame_irq_, odd_, frame_pos_, frame_reset_, changed_);
    st.io(level_, moment_, ahead_, sum_, high_in_, high_out_, low_);
    if (!st.loading()) return;
    const auto envelope = [](const Envelope& e) {
        return e.divider <= 15 && e.decay <= 15 && e.volume <= 15 && (e.start | e.loop | e.constant) <= 1;
    };
    for (std::size_t i = 0; i < 2; ++i) {
        const Pulse& p = pulse_[i];
        st.check(envelope(p.env) && p.period <= 0x7ff && p.timer <= 0x7ff && p.duty <= 3 && p.step <= 7 &&
                 p.sweep_period <= 7 && p.sweep_shift <= 7 && p.sweep_divider <= 7 && p.second == i &&
                 (p.sweep_on | p.sweep_down | p.sweep_reload) <= 1);
    }
    st.check(tri_.period <= 0x7ff && tri_.timer <= 0x7ff && tri_.step <= 31 && (tri_.control | tri_.reload) <= 1);
    st.check(envelope(noise_.env) && noise_.period >= 1 && noise_.period <= rates_->noise[15] &&
             noise_.timer <= rates_->noise[15] && noise_.short_mode <= 1);
    st.check(dmc_.period >= 1 && dmc_.period <= rates_->sample[0] && dmc_.timer <= rates_->sample[0] && dmc_.addr >= 0x8000 &&
             dmc_.start >= 0xc000 && dmc_.left <= 0xff1 && dmc_.size <= 0xff1 && dmc_.level <= 127 && dmc_.bits >= 1 &&
             dmc_.bits <= 8 && (dmc_.irq_on | dmc_.loop | dmc_.irq | dmc_.silent | dmc_.full) <= 1);
    st.check(enabled_ <= 0x1f && (five_step_ | irq_off_ | frame_irq_ | odd_ | changed_) <= 1 &&
             frame_pos_ <= rates_->step[7] && frame_reset_ <= 4 && moment_ < rates_->per_sample);
    // Not a number, or a huge one, would stay in the filters.
    for (const float f : {level_, sum_, high_in_, high_out_, low_}) st.check(std::abs(f) < 100.0f);
    for (const float f : ahead_) st.check(std::abs(f) < 100.0f);
}

} // namespace offroad::nes
