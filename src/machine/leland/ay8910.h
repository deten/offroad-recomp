#pragma once
#include <cstdint>

#include "core/state_io.h"

namespace offroad::leland {

// AY-3-8910 register file and I/O port A, as used by the Leland master board.
// Port A is not sound: it drives the graphics bank / DAC control latch, so its
// write semantics must match the chip exactly (MAME ay8910_device, BSD-3-Clause):
//  - writing R14 outputs only when R7 bit 6 selects output;
//  - flipping R7 bit 6 outputs R14 (now output) or 0xFF (now input, high impedance);
//  - reads of R14 return the external port value; unused register bits read as 0.
// Tone/noise/envelope generation is added with the audio path.
class Ay8910 {
public:
    using PortWrite = void (*)(void* ctx, std::uint8_t v);
    using PortRead = std::uint8_t (*)(void* ctx);

    void connect(void* ctx, PortWrite wr, PortRead rd) { ctx_ = ctx; port_w_ = wr; port_r_ = rd; }
    void reset();
    void address_w(std::uint8_t v);
    void data_w(std::uint8_t v);
    std::uint8_t data_r();
    const std::uint8_t* regs() const { return regs_; }
    void serialize(StateIO& s) {
        s.io(regs_, latch_, active_, last_enable_);
        s.check(latch_ >= 0 && latch_ < 16);
    }

private:
    void write_reg(int r, std::uint8_t v);

    std::uint8_t regs_[16] = {};
    int latch_ = 0;
    bool active_ = false;
    std::uint8_t last_enable_ = 0xc0;
    void* ctx_ = nullptr;
    PortWrite port_w_ = nullptr;
    PortRead port_r_ = nullptr;
};

} // namespace offroad::leland
