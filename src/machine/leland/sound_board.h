#pragma once
#include <cstdint>

#include "core/state_io.h"

namespace offroad::leland {

// The 80186 sound board as the master Z80 sees it: a control byte (reset/INT/TEST
// lines, written through port F0), a 16-bit command latch (F2 low, F4 high) and an
// 8-bit response latch (F2 read).
class SoundBoard {
public:
    virtual ~SoundBoard() = default;
    virtual void reset() = 0;
    virtual void control_w(std::uint8_t v) = 0;
    virtual void command_lo_w(std::uint8_t v) = 0;
    virtual void command_hi_w(std::uint8_t v) = 0;
    virtual std::uint8_t response_r() = 0;
    // Bring the board up to `master_cycles` (6 MHz master Z80 time).
    virtual void run_until(std::uint64_t master_cycles) = 0;
    virtual void serialize(StateIO& s) = 0;
    // Whether what was just loaded can be the board's state at that time.
    virtual bool state_ok(std::uint64_t /*master_cycles*/) const { return true; }
    // Music and effects volumes (linear, 1 = as the board plays them), for a sound program
    // the port can tell them apart in; splits_sound() says whether this is one.
    virtual bool splits_sound() const { return false; }
    virtual void set_sound_mix(float /*music*/, float /*effects*/) {}
};

// Latches only; no CPU. Lets the main board run while the 80186 is brought up.
class NullSoundBoard final : public SoundBoard {
public:
    void reset() override { last_control_ = 0xf8; }
    void control_w(std::uint8_t v) override { last_control_ = v; }
    void command_lo_w(std::uint8_t v) override { command_ = std::uint16_t((command_ & 0xff00) | v); }
    void command_hi_w(std::uint8_t v) override { command_ = std::uint16_t((command_ & 0x00ff) | (v << 8)); }
    std::uint8_t response_r() override { return response_; }
    void run_until(std::uint64_t) override {}
    void serialize(StateIO& s) override { s.io(last_control_, command_, response_); }

    std::uint16_t command() const { return command_; }

private:
    std::uint8_t last_control_ = 0xf8;
    std::uint16_t command_ = 0;
    std::uint8_t response_ = 0;
};

} // namespace offroad::leland
