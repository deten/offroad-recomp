#include "machine/leland/ay8910.h"

namespace offroad::leland {

namespace {
constexpr int kEnable = 7;
constexpr int kPortA = 14;
constexpr std::uint8_t kReadMask[16] = {0xff, 0x0f, 0xff, 0x0f, 0xff, 0x0f, 0x1f, 0xff,
                                        0x1f, 0x1f, 0x1f, 0xff, 0xff, 0x0f, 0xff, 0xff};
} // namespace

void Ay8910::reset() {
    active_ = false;
    latch_ = 0;
    last_enable_ = 0xc0;  // forces the port direction to be re-output below
    for (int r = 0; r < kPortA; ++r) write_reg(r, 0);
}

void Ay8910::write_reg(int r, std::uint8_t v) {
    regs_[r] = v;
    if (r == kEnable) {
        const std::uint8_t en = regs_[kEnable] & 0x40;
        if (en != (last_enable_ & 0x40) && port_w_) port_w_(ctx_, en ? regs_[kPortA] : 0xff);
        last_enable_ = regs_[kEnable];
    } else if (r == kPortA) {
        if ((regs_[kEnable] & 0x40) && port_w_) port_w_(ctx_, regs_[kPortA]);
    }
}

void Ay8910::address_w(std::uint8_t v) {
    active_ = (v >> 4) == 0;
    if (active_) latch_ = v & 0x0f;
}

void Ay8910::data_w(std::uint8_t v) {
    if (active_) write_reg(latch_, v);
}

std::uint8_t Ay8910::data_r() {
    if (!active_) return 0xff;
    if (latch_ == kPortA && port_r_) regs_[kPortA] = port_r_(ctx_);
    return std::uint8_t(regs_[latch_] & kReadMask[latch_]);
}

} // namespace offroad::leland
