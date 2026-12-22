#pragma once
#include <array>
#include <cstdint>

#include "core/state_io.h"

namespace offroad::leland {

// 93C46 serial EEPROM, 64 x 16-bit, as wired on the Leland board
// (CS/CLK/DI from MCONT bits 6/5/4, DO on IN3 bit 0).
//
// Behaviour follows MAME's eeprom_serial_93cxx_device (BSD-3-Clause): command
// decoding, lock/unlock, READY/BUSY on DO after CS rises, and the internal
// write-cycle times. Time is the master CPU's cycle counter (6 MHz).
class Eeprom93C46 {
public:
    static constexpr int kCells = 64;
    static constexpr std::uint64_t kAllTime = 48000;  // the longest write, of every cell: 8 ms

    // Image layout matches the romset's eeprom-offroad.bin: big-endian 16-bit words.
    void load_image(const std::uint8_t* bytes128);
    void save_image(std::uint8_t* bytes128) const;
    bool take_dirty() { const bool d = dirty_; dirty_ = false; return d; }

    // No command under way: nothing it has read or is about to write.
    bool idle() const { return state_ == State::InReset; }
    std::uint16_t cell(int i) const { return cells_[std::size_t(i)]; }
    void set_dirty(bool d) { dirty_ = d; }

    void reset();
    // The cells and the serial state. dirty_ isn't state: after a load the cells count as changed.
    void serialize(StateIO& s) {
        s.io(cells_, state_, cmd_, cs_, clk_, di_, locked_, bits_, accum_, address_, shift_, cs_rise_time_, completion_);
        s.check(state_ >= State::InReset && state_ <= State::WaitCompletion && cmd_ >= Cmd::Invalid && cmd_ <= Cmd::EraseAll &&
                bits_ >= 0 && bits_ < (1 << 30) && address_ >= 0 && address_ < kCells);
        if (s.loading()) dirty_ = true;
    }
    // Whether the times just loaded can be those of a board at `now`.
    bool times_ok(std::uint64_t now) const { return cs_rise_time_ <= now && completion_ <= now + kAllTime; }
    void write_lines(bool di, bool clk, bool cs, std::uint64_t now);
    int read_do(std::uint64_t now) const;

private:
    enum class State { InReset, WaitStart, WaitCommand, Reading, WaitData, WaitCompletion };
    enum class Cmd { Invalid, Read, Write, Erase, Lock, Unlock, WriteAll, EraseAll };

    void cs_edge(bool rising, std::uint64_t now);
    void clk_rising(std::uint64_t now);
    void execute_command(std::uint64_t now);
    void execute_write(std::uint64_t now);
    bool ready(std::uint64_t now) const { return now >= completion_; }
    void store(int addr, std::uint16_t v) { if (cells_[addr] != v) { cells_[addr] = v; dirty_ = true; } }

    std::array<std::uint16_t, kCells> cells_{};
    State state_ = State::InReset;
    Cmd cmd_ = Cmd::Invalid;
    bool cs_ = false, clk_ = false, di_ = false;
    bool locked_ = true;
    int bits_ = 0;
    std::uint32_t accum_ = 0;
    int address_ = 0;
    std::uint32_t shift_ = 0;
    std::uint64_t cs_rise_time_ = 0;
    std::uint64_t completion_ = 0;
    bool dirty_ = false;
};

} // namespace offroad::leland
