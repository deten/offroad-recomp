#include "machine/leland/eeprom_93c46.h"

namespace offroad::leland {

namespace {
constexpr int kAddressBits = 6;
constexpr int kDataBits = 16;
// Internal cycle times (MAME eeprom_base_device defaults) in 6 MHz master cycles.
constexpr std::uint64_t kWriteTime = 10500;     // 1.75 ms
constexpr std::uint64_t kEraseTime = 6000;      // 1 ms
constexpr std::uint64_t kAllTime = 48000;       // 8 ms
} // namespace

void Eeprom93C46::load_image(const std::uint8_t* b) {
    for (int i = 0; i < kCells; ++i) cells_[i] = std::uint16_t(b[2 * i] << 8 | b[2 * i + 1]);
    dirty_ = false;
}

void Eeprom93C46::save_image(std::uint8_t* b) const {
    for (int i = 0; i < kCells; ++i) {
        b[2 * i] = std::uint8_t(cells_[i] >> 8);
        b[2 * i + 1] = std::uint8_t(cells_[i]);
    }
}

void Eeprom93C46::reset() {
    state_ = State::InReset;
    locked_ = true;
    bits_ = 0;
    accum_ = 0;
    cmd_ = Cmd::Invalid;
    address_ = 0;
    shift_ = 0;
    completion_ = 0;
}

void Eeprom93C46::write_lines(bool di, bool clk, bool cs, std::uint64_t now) {
    // Same order as the board's MCONT handler: DI, then CLK, then CS.
    di_ = di;
    if (clk != clk_) {
        clk_ = clk;
        if (clk) clk_rising(now);
    }
    if (cs != cs_) {
        cs_ = cs;
        if (cs) cs_rise_time_ = now;
        cs_edge(cs, now);
    }
}

int Eeprom93C46::read_do(std::uint64_t now) const {
    if (state_ == State::WaitStart) return ready(now) ? 1 : 0;   // READY/BUSY
    if (state_ == State::Reading) return (shift_ & 0x80000000u) ? 1 : 0;
    return 1;  // tri-state, pulled up
}

void Eeprom93C46::cs_edge(bool rising, std::uint64_t) {
    if (rising) {
        if (state_ == State::InReset) state_ = State::WaitStart;
    } else {
        state_ = State::InReset;
    }
}

void Eeprom93C46::clk_rising(std::uint64_t now) {
    switch (state_) {
    case State::WaitStart:
        if (di_ && ready(now) && now > cs_rise_time_) {
            accum_ = 0;
            bits_ = 0;
            state_ = State::WaitCommand;
        }
        break;
    case State::WaitCommand:
        accum_ = (accum_ << 1) | (di_ ? 1u : 0u);
        if (++bits_ == 2 + kAddressBits) execute_command(now);
        break;
    case State::Reading: {
        const int bit_index = bits_++;
        if (bit_index % kDataBits == 0)  // streaming reads wrap to the next cell
            shift_ = std::uint32_t(cells_[(address_ + bits_ / kDataBits) & (kCells - 1)]) << (32 - kDataBits);
        else
            shift_ = (shift_ << 1) | 1;
        break;
    }
    case State::WaitData:
        shift_ = (shift_ << 1) | (di_ ? 1u : 0u);
        if (++bits_ == kDataBits) execute_write(now);
        break;
    default:
        break;
    }
}

void Eeprom93C46::execute_command(std::uint64_t now) {
    address_ = int(accum_ & ((1u << kAddressBits) - 1));
    switch (accum_ >> kAddressBits) {
    case 0:
        switch (address_ >> (kAddressBits - 2)) {
        case 0: cmd_ = Cmd::Lock; break;
        case 1: cmd_ = Cmd::WriteAll; break;
        case 2: cmd_ = Cmd::EraseAll; break;
        default: cmd_ = Cmd::Unlock; break;
        }
        address_ = 0;
        break;
    case 1: cmd_ = Cmd::Write; break;
    case 2: cmd_ = Cmd::Read; break;
    default: cmd_ = Cmd::Erase; break;
    }
    bits_ = 0;

    switch (cmd_) {
    case Cmd::Read:
        shift_ = 0;  // dummy 0 bit before the data
        state_ = State::Reading;
        break;
    case Cmd::Write:
    case Cmd::WriteAll:
        shift_ = 0;
        state_ = State::WaitData;
        break;
    case Cmd::Erase:
        if (locked_) { state_ = State::InReset; break; }
        store(address_, 0xffff);
        completion_ = now + kEraseTime;
        state_ = State::WaitCompletion;
        break;
    case Cmd::EraseAll:
        if (locked_) { state_ = State::InReset; break; }
        for (int i = 0; i < kCells; ++i) store(i, 0xffff);
        completion_ = now + kAllTime;
        state_ = State::WaitCompletion;
        break;
    case Cmd::Lock:
        locked_ = true;
        state_ = State::InReset;
        break;
    case Cmd::Unlock:
        locked_ = false;
        state_ = State::InReset;
        break;
    default:
        state_ = State::InReset;
        break;
    }
}

void Eeprom93C46::execute_write(std::uint64_t now) {
    if (locked_) { state_ = State::InReset; return; }
    if (cmd_ == Cmd::Write) {
        store(address_, std::uint16_t(shift_));
        completion_ = now + kWriteTime;
    } else {  // WRITEALL ANDs into the existing data (ERASEALL comes first)
        for (int i = 0; i < kCells; ++i) store(i, std::uint16_t(cells_[i] & shift_));
        completion_ = now + kAllTime;
    }
    state_ = State::WaitCompletion;
}

} // namespace offroad::leland
