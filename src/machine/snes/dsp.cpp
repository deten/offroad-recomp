#include "machine/snes/dsp.h"

#include <algorithm>
#include <cmath>

namespace offroad::snes {

namespace {

enum : std::uint8_t {
    kMvolL = 0x0c, kMvolR = 0x1c, kEvolL = 0x2c, kEvolR = 0x3c, kKon = 0x4c, kKoff = 0x5c, kFlg = 0x6c,
    kEndx = 0x7c, kEfb = 0x0d, kPmon = 0x2d, kNon = 0x3d, kEon = 0x4d, kDir = 0x5d, kEsa = 0x6d, kEdl = 0x7d,
};

// How often each envelope and noise rate steps, in samples, and where in the shared
// counter's cycle it does.
constexpr int kRatePeriod[32] = {0, 2048, 1536, 1280, 1024, 768, 640, 512, 384, 320, 256, 192, 160, 128, 96, 80,
                                 64, 48, 40, 32, 24, 20, 16, 12, 10, 8, 6, 5, 4, 3, 2, 1};
constexpr int kRateOffset[32] = {0, 0, 1040, 536, 0, 1040, 536, 0, 1040, 536, 0, 1040, 536, 0, 1040, 536,
                                 0, 1040, 536, 0, 1040, 536, 0, 1040, 536, 0, 1040, 536, 0, 1040, 0, 0};
constexpr int kCounterRange = 2048 * 5 * 3;

int clamp16(int v) { return std::clamp(v, -32768, 32767); }

// The interpolation curve: entry i weighs a sample 2 - i/256 samples from the point being
// played. A Gaussian (sigma 0.6358 samples) lowered to reach zero at 2 samples, scaled so the
// centre weight is 1305/2048, which is the shape of the chip's own table.
const std::array<std::int16_t, 512>& gauss() {
    static const std::array<std::int16_t, 512> table = [] {
        std::array<std::int16_t, 512> t{};
        const double two_sigma2 = 2.0 * 0.6358 * 0.6358;
        const double floor = std::exp(-4.0 / two_sigma2);
        for (int i = 0; i < 512; ++i) {
            const double d = 2.0 - (i + 0.5) / 256.0;
            const double k = (std::exp(-d * d / two_sigma2) - floor) / (1.0 - floor);
            t[std::size_t(i)] = std::int16_t(std::lround(1305.0 * std::max(0.0, k)));
        }
        return t;
    }();
    return table;
}

} // namespace

void Dsp::reset() {
    reg_.fill(0);
    reg_[kFlg] = 0xe0;  // soft reset, muted, echo writes off
    for (Voice& v : voices_) v = Voice{};
    counter_ = 0;
    noise_ = 0x4000;
    kon_ = 0;
    echo_offset_ = 0;
    echo_length_ = 0;
    std::fill(&echo_hist_[0][0], &echo_hist_[0][0] + 16, std::int16_t(0));
}

void Dsp::write(std::uint8_t addr, std::uint8_t v) {
    if (addr >= 0x80) return;  // the upper half is a read-only mirror
    if (addr == kEndx) {       // any write clears it
        reg_[kEndx] = 0;
        return;
    }
    reg_[addr] = v;
    if (addr == kKon) kon_ |= v;
}

bool Dsp::tick(int rate) const {
    if (rate == 0) return false;
    return (counter_ + kRateOffset[rate]) % kRatePeriod[rate] == 0;
}

void Dsp::key_on(int v) {
    Voice& vc = voices_[v];
    const int entry = (reg_[kDir] << 8) + reg_[std::size_t(v << 4 | 4)] * 4;
    vc.addr = std::uint16_t(ram_[entry & 0xffff] | ram_[(entry + 1) & 0xffff] << 8);
    vc.next = 16;
    vc.block_end = false;
    vc.p1 = vc.p2 = 0;
    std::fill(std::begin(vc.hist), std::end(vc.hist), std::int16_t(0));
    vc.counter = 0;
    vc.env = vc.hidden_env = 0;
    vc.mode = Voice::Attack;
    reg_[kEndx] &= std::uint8_t(~(1 << v));
}

void Dsp::decode_block(Voice& vc) {
    const std::uint8_t header = ram_[vc.addr];
    const int shift = header >> 4, filter = (header >> 2) & 3;
    vc.block_end = header & 1;
    vc.block_loop = (header & 2) != 0;
    for (int i = 0; i < 16; ++i) {
        const std::uint8_t byte = ram_[(vc.addr + 1 + i / 2) & 0xffff];
        const int nib = ((((i & 1) ? byte : byte >> 4) & 15) ^ 8) - 8;
        int s = shift <= 12 ? (nib << shift) >> 1 : (nib < 0 ? -2048 : 0);
        const int p1 = vc.p1, p2 = vc.p2 >> 1;  // the previous two outputs (p1 kept doubled)
        switch (filter) {
            case 1: s += p1 >> 1; s += (-p1) >> 5; break;
            case 2: s += p1; s -= p2; s += p2 >> 4; s += (p1 * -3) >> 6; break;
            case 3: s += p1; s -= p2; s += (p1 * -13) >> 7; s += (p2 * 3) >> 4; break;
            default: break;
        }
        s = std::int16_t(clamp16(s) * 2);
        vc.block[i] = std::int16_t(s);
        vc.p2 = vc.p1;
        vc.p1 = s;
    }
    vc.addr = std::uint16_t(vc.addr + 9);
    vc.next = 0;
}

std::int16_t Dsp::next_sample(int v) {
    Voice& vc = voices_[v];
    if (vc.next >= 16) {
        if (vc.block_end) {  // the block that just finished ended the sample: loop, or stop
            reg_[kEndx] |= std::uint8_t(1 << v);
            const int entry = (reg_[kDir] << 8) + reg_[std::size_t(v << 4 | 4)] * 4 + 2;
            vc.addr = std::uint16_t(ram_[entry & 0xffff] | ram_[(entry + 1) & 0xffff] << 8);
            if (!vc.block_loop) {
                vc.mode = Voice::Release;
                vc.env = 0;
            }
        }
        decode_block(vc);
    }
    return vc.block[vc.next++];
}

void Dsp::envelope(int v) {
    Voice& vc = voices_[v];
    const std::uint8_t* r = &reg_[std::size_t(v << 4)];
    int env = vc.env;
    if (vc.mode == Voice::Release) {
        vc.env = std::max(env - 8, 0);
        return;
    }
    int rate;
    int data = r[6];  // ADSR2: sustain level and rate
    if (r[5] & 0x80) {  // ADSR
        if (vc.mode >= Voice::Decay) {
            env -= ((env - 1) >> 8) + 1;
            rate = vc.mode == Voice::Decay ? ((r[5] >> 3) & 0x0e) + 0x10 : data & 0x1f;
        } else {
            rate = (r[5] & 0x0f) * 2 + 1;
            env += rate < 31 ? 0x20 : 0x400;
        }
    } else {  // GAIN
        data = r[7];
        const int mode = data >> 5;
        if (mode < 4) {  // direct
            env = data * 0x10;
            rate = 31;
        } else {
            rate = data & 0x1f;
            if (mode == 4) env -= 0x20;                       // linear down
            else if (mode == 5) env -= ((env - 1) >> 8) + 1;  // exponential down
            else {                                            // linear up, or bent line up
                env += 0x20;
                if (mode == 7 && unsigned(vc.hidden_env) >= 0x600) env += 0x8 - 0x20;
            }
        }
    }
    if ((env >> 8) == (data >> 5) && vc.mode == Voice::Decay) vc.mode = Voice::Sustain;
    vc.hidden_env = env;
    if (unsigned(env) > 0x7ff) {
        env = env < 0 ? 0 : 0x7ff;
        if (vc.mode == Voice::Attack) vc.mode = Voice::Decay;
    }
    if (tick(rate)) vc.env = env;
}

void Dsp::sample(std::int16_t* left, std::int16_t* right) {
    if (--counter_ < 0) counter_ = kCounterRange - 1;
    const std::uint8_t flg = reg_[kFlg];
    for (int v = 0; v < 8; ++v)
        if (kon_ & (1 << v)) key_on(v);
    kon_ = 0;
    for (int v = 0; v < 8; ++v)
        if ((reg_[kKoff] & (1 << v)) || (flg & 0x80)) {
            voices_[v].mode = Voice::Release;
            if (flg & 0x80) voices_[v].env = 0;
        }
    if (tick(flg & 0x1f)) noise_ = (noise_ >> 1) | (((noise_ << 14) ^ (noise_ << 13)) & 0x4000);

    const auto& g = gauss();
    int main[2] = {}, echo_in[2] = {};
    int prev_out = 0;
    for (int v = 0; v < 8; ++v) {
        Voice& vc = voices_[v];
        std::uint8_t* r = &reg_[std::size_t(v << 4)];
        const std::uint8_t bit = std::uint8_t(1 << v);
        int pitch = (r[2] | r[3] << 8) & 0x3fff;
        if (v > 0 && (reg_[kPmon] & bit)) pitch += ((prev_out >> 5) * pitch) >> 10;

        int s;
        if (reg_[kNon] & bit) {
            s = std::int16_t(noise_ * 2);
        } else {
            const int f = (vc.counter >> 4) & 0xff;
            s = (g[std::size_t(255 - f)] * vc.hist[0]) >> 11;
            s += (g[std::size_t(511 - f)] * vc.hist[1]) >> 11;
            s += (g[std::size_t(256 + f)] * vc.hist[2]) >> 11;
            s = std::int16_t(s);
            s += (g[std::size_t(f)] * vc.hist[3]) >> 11;
            s = clamp16(s) & ~1;
        }
        envelope(v);
        const int out = ((s * vc.env) >> 11) & ~1;
        vc.out = out;
        r[8] = std::uint8_t(vc.env >> 4);
        r[9] = std::uint8_t(out >> 8);

        vc.counter += std::clamp(pitch, 0, 0x7fff);
        while (vc.counter >= 0x1000) {
            vc.counter -= 0x1000;
            vc.hist[0] = vc.hist[1];
            vc.hist[1] = vc.hist[2];
            vc.hist[2] = vc.hist[3];
            vc.hist[3] = next_sample(v);
        }

        for (int ch = 0; ch < 2; ++ch) {
            const int amp = (out * std::int8_t(r[ch])) >> 7;
            const int gain = (gain_mask_ & bit) ? gain_in_ : gain_out_;
            main[ch] = clamp16(main[ch] + (gain == 256 ? amp : amp * gain / 256));
            if (reg_[kEon] & bit) echo_in[ch] = clamp16(echo_in[ch] + amp);
        }
        prev_out = out;
    }

    // Echo: read the buffer, filter it, add it to the output, and feed it back.
    const int length = std::max(echo_length_, 4);
    const int addr = ((reg_[kEsa] << 8) + echo_offset_) & 0xffff;
    int result[2];
    for (int ch = 0; ch < 2; ++ch) {
        const int at = (addr + ch * 2) & 0xffff;
        const std::int16_t stored = std::int16_t(ram_[at] | ram_[(at + 1) & 0xffff] << 8);
        std::int16_t* h = echo_hist_[ch];
        for (int i = 0; i < 7; ++i) h[i] = h[i + 1];
        h[7] = std::int16_t(stored >> 1);
        int fir = 0;
        for (int i = 0; i < 7; ++i) fir += (h[i] * std::int8_t(reg_[std::size_t(0x0f + i * 0x10)])) >> 6;
        fir = std::int16_t(fir);
        fir += (h[7] * std::int8_t(reg_[0x7f])) >> 6;
        fir = clamp16(fir) & ~1;

        const int mvol = std::int8_t(reg_[ch ? kMvolR : kMvolL]), evol = std::int8_t(reg_[ch ? kEvolR : kEvolL]);
        result[ch] = (flg & 0x40) ? 0 : clamp16(((main[ch] * mvol) >> 7) + ((fir * evol) >> 7));

        if (!(flg & 0x20)) {
            const int fb = clamp16(echo_in[ch] + ((fir * std::int8_t(reg_[kEfb])) >> 7)) & ~1;
            ram_[at] = std::uint8_t(fb);
            ram_[(at + 1) & 0xffff] = std::uint8_t(fb >> 8);
        }
    }
    echo_offset_ += 4;
    if (echo_offset_ >= length) {
        echo_offset_ = 0;
        echo_length_ = (reg_[kEdl] & 0x0f) * 0x800;
    }
    *left = std::int16_t(result[0]);
    *right = std::int16_t(result[1]);
}

} // namespace offroad::snes
