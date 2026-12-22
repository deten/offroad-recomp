#pragma once
#include <cstdint>

#include "core/state_io.h"

namespace offroad::leland {

// Intel 8254 programmable interval timer, three counters with a common clock.
//
// Counter behaviour is a port of MAME's pit8253/pit8254 device (BSD-3-Clause):
// all six modes, BCD, latch and read-back commands, null-count/status, and
// MAME's experimentally determined edge cases. MAME schedules with attotime
// timers; here time is an integer count of board "ticks" and each counter
// clock lasts `period` ticks, so the owner can advance it exactly in step with
// the CPU that talks to it.
class Pit8254 {
public:
    static constexpr std::uint64_t kNever = ~0ull;
    using OutFn = void (*)(void* ctx, int counter, int state);

    // period: ticks per counter clock (e.g. 2 for a 4 MHz PIT on an 8 MHz time base).
    void init(std::uint64_t period, void* ctx, OutFn out);
    void reset(std::uint64_t now);

    std::uint8_t read(int offset, std::uint64_t now);
    void write(int offset, std::uint8_t data, std::uint64_t now);

    // Bring all counters up to `now`, firing output changes on the way.
    void update(std::uint64_t now);
    // Earliest tick at which some output may change (kNever if none pending).
    std::uint64_t next_event() const;

    int output(int counter) const { return c_[counter].output_pin; }

    void serialize(StateIO& s) {
        for (auto& c : c_) {
            s.io(c.index, c.control, c.status, c.lowcount, c.latch, c.count, c.value, c.wmsb, c.rmsb, c.output,
                 c.output_pin, c.gate, c.latched_count, c.latched_status, c.null_count, c.phase, c.last_updated,
                 c.next_update);
        }
    }
    // Whether counters just loaded can be those of a chip at `now`. One left counting in the
    // distant past would go through every period since at once.
    bool state_ok(std::uint64_t now) const;

private:
    struct Counter {
        int index = 0;
        std::uint8_t control = 0x30, status = 0x30;
        std::uint8_t lowcount = 0;
        std::uint16_t latch = 0, count = 0, value = 0;
        bool wmsb = false, rmsb = false;
        int output = 0, output_pin = 0;
        int gate = 1;
        int latched_count = 0, latched_status = 0;
        int null_count = 1;
        int phase = 0;
        std::uint64_t last_updated = 0;
        std::uint64_t next_update = kNever;
    };

    void update(Counter& c, std::uint64_t now);
    void simulate(Counter& c, std::int64_t elapsed);
    void set_output(Counter& c, int output);
    void load_count(Counter& c, std::uint16_t newcount);
    void readback(Counter& c, int command, std::uint64_t now);
    void control_w(Counter& c, std::uint8_t data, std::uint64_t now);
    void count_w(Counter& c, std::uint8_t data, std::uint64_t now);
    std::uint8_t counter_read(Counter& c, std::uint64_t now);
    static std::uint32_t adjusted_count(const Counter& c);
    static void decrease(Counter& c, std::int64_t cycles);
    static std::uint16_t masked_value(const Counter& c);

    Counter c_[3];
    std::uint64_t period_ = 1;
    void* ctx_ = nullptr;
    OutFn out_ = nullptr;
};

} // namespace offroad::leland
