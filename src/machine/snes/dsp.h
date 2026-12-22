#pragma once
// The SNES sound chip (S-DSP): eight voices playing BRR-compressed samples from the sound
// unit's RAM at 32 kHz, with pitch, pitch modulation, ADSR and GAIN envelopes, noise, and
// an echo with an 8-tap filter, mixed to stereo.
//
// The voice interpolation uses a Gaussian curve generated to match the chip's table (to
// within a few parts in a thousand) instead of a copy of the table from the chip, so its
// output is close to the console's but not bit-identical. Voices start on the sample after
// key-on, without the chip's few samples of delay.
#include <array>
#include <cstdint>
#include <cstring>

#include "core/state_io.h"

namespace offroad::snes {

class Dsp {
public:
    explicit Dsp(std::uint8_t* aram) : ram_(aram) {}

    void reset();
    std::uint8_t read(std::uint8_t addr) const { return reg_[addr & 0x7f]; }
    void write(std::uint8_t addr, std::uint8_t v);
    // One 32 kHz stereo sample.
    void sample(std::int16_t* left, std::int16_t* right);

    // Voices in `mask` play at gain `in`, the rest at `out` (256 = as they are). Only what
    // sample() returns changes: not the registers, nor the echo it keeps in RAM.
    void set_gains(std::uint8_t mask, int in, int out) {
        gain_mask_ = mask;
        gain_in_ = in;
        gain_out_ = out;
    }

    void serialize(StateIO& st) {
        st.io(reg_, counter_, noise_, kon_, echo_offset_, echo_length_, echo_hist_);
        for (Voice& v : voices_) st.one(v);
        st.check(counter_ >= 0 && counter_ < kCounterRange && noise_ >= 0 && noise_ < 0x8000 && echo_offset_ >= 0 &&
                 echo_offset_ <= 0x7800 && echo_length_ >= 0 && echo_length_ <= 0x7800);
        if (st.loading() && st.ok())
            for (const Voice& v : voices_) {
                std::uint8_t ends[2];  // read as bytes: a bool can only be 0 or 1
                std::memcpy(&ends[0], &v.block_end, 1);
                std::memcpy(&ends[1], &v.block_loop, 1);
                const auto sample = [](int s) { return s >= -32768 && s <= 32767; };
                st.check((ends[0] | ends[1]) <= 1 && v.next >= 0 && v.next <= 16 && sample(v.p1) && sample(v.p2) &&
                         sample(v.out) && v.counter >= 0 && v.counter < 0x1000 && v.env >= 0 && v.env <= 0x7ff &&
                         sample(v.hidden_env) && v.mode >= Voice::Release && v.mode <= Voice::Sustain);
            }
    }

private:
    static constexpr int kCounterRange = 2048 * 5 * 3;
    struct Voice {
        std::uint16_t addr = 0;       // the BRR block being played
        std::int16_t block[16] = {};  // its decoded samples
        int next = 16;                // the next sample of the block to use
        bool block_end = false, block_loop = false;
        std::int16_t hist[4] = {};    // the last four samples, oldest first
        int p1 = 0, p2 = 0;           // the decoder's previous two samples
        int counter = 0;              // pitch counter: 12 fraction bits
        int env = 0;
        int hidden_env = 0;           // the step worked out even when the rate doesn't tick
        enum Mode : int { Release, Attack, Decay, Sustain } mode = Release;
        int out = 0;                  // the voice's last output, for pitch modulation and OUTX
    };

    void key_on(int v);
    void decode_block(Voice& vc);
    std::int16_t next_sample(int v);
    void envelope(int v);
    bool tick(int rate) const;

    std::uint8_t* ram_;
    std::array<std::uint8_t, 128> reg_{};
    Voice voices_[8];
    int counter_ = 0;           // the global rate counter
    int noise_ = 0x4000;
    std::uint8_t kon_ = 0;      // key-on bits not yet acted on
    int echo_offset_ = 0, echo_length_ = 0;
    std::int16_t echo_hist_[2][8] = {};
    std::uint8_t gain_mask_ = 0;  // settings, not saved
    int gain_in_ = 256, gain_out_ = 256;
};

} // namespace offroad::snes
