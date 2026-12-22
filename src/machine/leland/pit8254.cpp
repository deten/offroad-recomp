#include "machine/leland/pit8254.h"

namespace offroad::leland {

namespace {
inline int ctrl_access(std::uint8_t c) { return (c >> 4) & 3; }
inline int ctrl_mode(std::uint8_t c) { return (c >> 1) & ((c & 0x04) ? 0x03 : 0x07); }
inline bool ctrl_bcd(std::uint8_t c) { return (c & 1) != 0; }
constexpr std::uint32_t kCyclesNever = 0xffffffffu;
} // namespace

void Pit8254::init(std::uint64_t period, void* ctx, OutFn out) {
    period_ = period ? period : 1;
    ctx_ = ctx;
    out_ = out;
    for (int i = 0; i < 3; ++i) c_[i].index = i;
}

void Pit8254::reset(std::uint64_t now) {
    for (auto& c : c_) {
        // The 8254's state is undefined until the first control word; this is MAME's choice.
        c.control = c.status = 0x30;
        c.rmsb = c.wmsb = false;
        c.count = c.value = c.latch = 0;
        c.lowcount = 0;
        c.output = 2;
        c.output_pin = 2;
        c.latched_count = 0;
        c.latched_status = 0;
        c.null_count = 1;
        c.gate = 1;
        c.phase = 0;
        c.last_updated = now;
        c.next_update = kNever;
        update(c, now);
    }
}

bool Pit8254::state_ok(std::uint64_t now) const {
    constexpr std::uint64_t kSlack = 1'000'000;  // several times the longest count
    for (int i = 0; i < 3; ++i) {
        const Counter& c = c_[i];
        if (c.index != i || c.phase < 0 || c.phase > 3 || c.output < 0 || c.output > 2 || c.output_pin < 0 ||
            c.output_pin > 2 || c.gate < 0 || c.gate > 1 || c.latched_count < 0 || c.latched_count > 2 ||
            c.latched_status < 0 || c.latched_status > 1 || c.last_updated > now + kSlack)
            return false;
        const int mode = ctrl_mode(c.control);
        const bool counting = c.next_update != kNever || ((mode == 2 || mode == 3) && c.gate && c.phase);
        if (counting && c.last_updated + kSlack < now) return false;
    }
    return true;
}

std::uint32_t Pit8254::adjusted_count(const Counter& c) {
    const std::uint16_t val = c.value;
    if (!ctrl_bcd(c.control)) return val == 0 ? 0x10000u : val;
    if (val == 0) return 10000;
    return ((val >> 12) & 0xf) * 1000u + ((val >> 8) & 0xf) * 100u + ((val >> 4) & 0xf) * 10u + (val & 0xf);
}

void Pit8254::decrease(Counter& c, std::int64_t cycles) {
    if (!ctrl_bcd(c.control)) {
        c.value = std::uint16_t(c.value - (cycles & 0xffff));
        return;
    }
    int units = c.value & 0xf, tens = (c.value >> 4) & 0xf, hundreds = (c.value >> 8) & 0xf,
        thousands = (c.value >> 12) & 0xf;
    if (cycles <= units) {
        units -= int(cycles);
    } else {
        cycles -= units;
        units = int((10 - cycles % 10) % 10);
        cycles = (cycles + 9) / 10;
        if (cycles <= tens) {
            tens -= int(cycles);
        } else {
            cycles -= tens;
            tens = int((10 - cycles % 10) % 10);
            cycles = (cycles + 9) / 10;
            if (cycles <= hundreds) {
                hundreds -= int(cycles);
            } else {
                cycles -= hundreds;
                hundreds = int((10 - cycles % 10) % 10);
                cycles = (cycles + 9) / 10;
                thousands = int((10 + thousands - cycles % 10) % 10);
            }
        }
    }
    c.value = std::uint16_t((thousands << 12) | (hundreds << 8) | (tens << 4) | units);
}

void Pit8254::set_output(Counter& c, int output) {
    if (output == c.output) return;
    c.output = output;
    if (output != c.output_pin) {
        c.output_pin = output;
        if (out_) out_(ctx_, c.index, output);
    }
}

void Pit8254::simulate(Counter& c, std::int64_t elapsed) {
    const int mode = ctrl_mode(c.control);
    std::uint32_t adjusted;
    std::uint32_t cycles_to_output = 0;
    auto load = [&] { c.value = c.count; c.null_count = 0; };

    switch (mode) {
    case 0:  // interrupt on terminal count; gate level sensitive
        if (c.phase == 0) {
            cycles_to_output = kCyclesNever;
        } else {
            if (elapsed >= 0 && c.phase == 1) {
                if (elapsed > 0) { --elapsed; c.phase = 2; }
                load();
            }
            if (c.gate == 0) {
                cycles_to_output = kCyclesNever;
            } else {
                if (c.phase == 2) {
                    adjusted = adjusted_count(c);
                    if (elapsed >= std::int64_t(adjusted)) {
                        elapsed -= adjusted;
                        c.phase = 3;
                        c.value = 0;
                        set_output(c, 1);
                    }
                }
                decrease(c, elapsed);
                switch (c.phase) {
                case 1: cycles_to_output = 1; break;
                case 2: cycles_to_output = adjusted_count(c); break;
                case 3: cycles_to_output = adjusted_count(c); break;
                default: break;
                }
            }
        }
        break;

    case 1:  // hardware retriggerable one-shot
        if (elapsed >= 0 && c.phase == 1) {
            if (elapsed > 0) c.phase = 2;
            load();
            set_output(c, 0);
        }
        if (c.phase == 2) {
            adjusted = adjusted_count(c);
            if (elapsed >= std::int64_t(adjusted)) {
                c.phase = 3;
                set_output(c, 1);
            }
        }
        decrease(c, elapsed);
        switch (c.phase) {
        case 1: cycles_to_output = 1; break;
        case 2: cycles_to_output = adjusted_count(c); break;
        default: cycles_to_output = kCyclesNever; break;
        }
        break;

    case 2:  // rate generator
        if (c.gate == 0 || c.phase == 0) {
            set_output(c, 1);
            cycles_to_output = kCyclesNever;
        } else {
            if (elapsed >= 0 && c.phase == 1) {
                if (elapsed > 0) c.phase = 2;
                load();
            }
            adjusted = adjusted_count(c);
            do {
                if (c.phase == 2 && elapsed + 1 >= std::int64_t(adjusted)) {
                    c.phase = 3;
                    set_output(c, 0);
                }
                if (elapsed >= std::int64_t(adjusted) && c.phase == 3) {
                    elapsed -= adjusted;
                    c.phase = 2;
                    load();
                    adjusted = adjusted_count(c);
                    set_output(c, 1);
                }
            } while (elapsed >= std::int64_t(adjusted));
            decrease(c, elapsed);
            cycles_to_output = c.phase == 1 ? 1 : (c.value == 1 ? 1 : adjusted_count(c) - 1);
        }
        break;

    case 3:  // square wave generator
        if (c.gate == 0 || c.phase == 0) {
            set_output(c, 1);
            cycles_to_output = kCyclesNever;
        } else {
            if (elapsed >= 0 && c.phase == 1) {
                if (elapsed > 0) c.phase = 2;
                load();
            }
            if (elapsed > 0) {
                adjusted = adjusted_count(c);
                do {
                    if (c.phase == 2 && elapsed >= std::int64_t((adjusted + 1) >> 1)) {
                        elapsed -= (adjusted + 1) >> 1;
                        c.phase = 3;
                        load();
                        adjusted = adjusted_count(c);
                        set_output(c, 0);
                    }
                    if (c.phase == 3 && elapsed >= std::int64_t(adjusted >> 1)) {
                        elapsed -= adjusted >> 1;
                        c.phase = 2;
                        load();
                        adjusted = adjusted_count(c);
                        set_output(c, 1);
                    }
                } while ((c.phase == 2 && elapsed >= std::int64_t((adjusted + 1) >> 1)) ||
                         (c.phase == 3 && elapsed >= std::int64_t(adjusted >> 1)));
                decrease(c, elapsed * 2);
                switch (c.phase) {
                case 1: cycles_to_output = 1; break;
                case 2: cycles_to_output = (adjusted_count(c) + 1) >> 1; break;
                case 3: cycles_to_output = adjusted_count(c) >> 1; break;
                default: break;
                }
            }
            // with elapsed == 0, cycles_to_output stays 0: re-evaluate on the next tick
            // (MAME schedules an immediate update, which then waits one clock).
        }
        break;

    default:  // 4: software triggered strobe, 5: hardware triggered strobe
        if (c.gate == 0 && mode == 4) {
            cycles_to_output = kCyclesNever;
        } else {
            if (elapsed >= 0 && c.phase == 1) {
                if (elapsed > 0) c.phase = 2;
                load();
            }
            adjusted = (c.value == 0 && c.phase == 2) ? 0 : adjusted_count(c);
            if (c.phase == 2 && elapsed >= std::int64_t(adjusted)) {
                elapsed -= adjusted;
                c.phase = 3;
                c.value = 0;
                set_output(c, 0);
            }
            if (elapsed > 0 && c.phase == 3) {
                c.phase = 0;
                decrease(c, 1);
                set_output(c, 1);
            }
            decrease(c, elapsed);
            switch (c.phase) {
            case 1: cycles_to_output = 1; break;
            case 2: cycles_to_output = adjusted_count(c); break;
            case 3: cycles_to_output = 1; break;
            default: cycles_to_output = kCyclesNever; break;
            }
        }
        break;
    }

    c.next_update = cycles_to_output == kCyclesNever ? kNever : c.last_updated + std::uint64_t(cycles_to_output) * period_;
}

void Pit8254::update(Counter& c, std::uint64_t now) {
    std::int64_t elapsed = 0;
    if (now > c.last_updated) {
        elapsed = std::int64_t((now - c.last_updated) / period_);
        c.last_updated += std::uint64_t(elapsed) * period_;
    }
    if (elapsed > 0) simulate(c, elapsed);
    else c.next_update = c.last_updated + period_;
}

void Pit8254::update(std::uint64_t now) {
    // Process output changes in time order so callbacks see the same sequence as hardware.
    for (;;) {
        std::uint64_t t = kNever;
        int which = -1;
        for (int i = 0; i < 3; ++i)
            if (c_[i].next_update <= now && c_[i].next_update < t) { t = c_[i].next_update; which = i; }
        if (which < 0) break;
        update(c_[which], t);
        if (c_[which].next_update <= t) c_[which].next_update = t + period_;  // guarantee progress
    }
}

std::uint64_t Pit8254::next_event() const {
    std::uint64_t t = kNever;
    for (const auto& c : c_)
        if (c.next_update < t) t = c.next_update;
    return t;
}

std::uint16_t Pit8254::masked_value(const Counter& c) {
    return ctrl_mode(c.control) == 3 ? std::uint16_t(c.value & 0xfffe) : c.value;
}

std::uint8_t Pit8254::counter_read(Counter& c, std::uint64_t now) {
    update(c, now);
    std::uint8_t data;
    if (c.latched_status) {
        data = c.status;
        c.latched_status = 0;
    } else if (c.latched_count != 0) {
        data = std::uint8_t(c.latch >> (c.rmsb ? 8 : 0));
        c.rmsb = !c.rmsb;
        --c.latched_count;
    } else {
        const std::uint16_t value = masked_value(c);
        switch (ctrl_access(c.control)) {
        case 1: data = std::uint8_t(value); break;
        case 2: data = std::uint8_t(value >> 8); break;
        case 3:
            data = c.wmsb ? std::uint8_t(~c.lowcount) : std::uint8_t(value >> (c.rmsb ? 8 : 0));
            c.rmsb = !c.rmsb;
            break;
        default: data = 0; break;
        }
    }
    return data;
}

std::uint8_t Pit8254::read(int offset, std::uint64_t now) {
    offset &= 3;
    if (offset == 3) return 0;  // reading the control register returns 0
    return counter_read(c_[offset], now);
}

void Pit8254::load_count(Counter& c, std::uint16_t newcount) {
    const int mode = ctrl_mode(c.control);
    if (newcount == 1) {  // illegal in modes 2/3; experimentally determined
        if (mode == 2) newcount = 2;
        if (mode == 3) newcount = 0;
    }
    c.count = newcount;
    if (mode == 2 || mode == 3) {
        if (c.phase == 0) c.phase = 1;
    } else if (mode == 0 || mode == 4) {
        c.phase = 1;
    }
}

void Pit8254::readback(Counter& c, int command, std::uint64_t now) {
    update(c, now);
    if ((command & 1) == 0 && !c.latched_status) {
        c.status = std::uint8_t((c.control & 0x3f) | (c.output != 0 ? 0x80 : 0) | (c.null_count ? 0x40 : 0));
        c.latched_status = 1;
    }
    // the latch command has no effect halfway through a 16-bit read
    if ((command & 2) == 0 && !c.rmsb && c.latched_count == 0) {
        const std::uint16_t value = masked_value(c);
        switch (ctrl_access(c.control)) {
        case 1: c.latch = std::uint16_t(((value << 8) & 0xff00) | (value & 0xff)); c.latched_count = 1; break;
        case 2: c.latch = std::uint16_t((value & 0xff00) | ((value >> 8) & 0xff)); c.latched_count = 1; break;
        case 3: c.latch = value; c.latched_count = 2; break;
        default: break;
        }
    }
}

void Pit8254::control_w(Counter& c, std::uint8_t data, std::uint64_t now) {
    update(c, now);
    if (ctrl_access(data) == 0) {
        readback(c, 1, now);  // counter latch command
    } else {
        c.control = data & 0x3f;
        c.null_count = 1;
        c.wmsb = c.rmsb = false;
        c.phase = 0;
        set_output(c, ctrl_mode(c.control) ? 1 : 0);
    }
}

void Pit8254::count_w(Counter& c, std::uint8_t data, std::uint64_t now) {
    update(c, now);
    const bool middle_of_a_cycle = now > c.last_updated;
    switch (ctrl_access(c.control)) {
    case 1:
        if (middle_of_a_cycle) c.last_updated += period_;
        load_count(c, data);
        simulate(c, 0);
        if (ctrl_mode(c.control) == 0) set_output(c, 0);
        break;
    case 2:
        if (middle_of_a_cycle) c.last_updated += period_;
        load_count(c, std::uint16_t(data << 8));
        simulate(c, 0);
        if (ctrl_mode(c.control) == 0) set_output(c, 0);
        break;
    case 3:
        if (c.wmsb) {
            if (middle_of_a_cycle) c.last_updated += period_;
            load_count(c, std::uint16_t(c.lowcount | (data << 8)));
            simulate(c, 0);
        } else {
            c.lowcount = data;
            if (ctrl_mode(c.control) == 0) {
                c.phase = 0;  // writing the LSB in mode 0 stops the count (experimentally determined)
                set_output(c, 0);
            }
        }
        c.wmsb = !c.wmsb;
        break;
    default:
        break;
    }
}

void Pit8254::write(int offset, std::uint8_t data, std::uint64_t now) {
    offset &= 3;
    if (offset == 3) {
        const int timer = (data >> 6) & 3;
        if (timer == 3) {  // read-back command
            const int cmd = (data >> 4) & 3;
            for (int i = 0; i < 3; ++i)
                if (data & (2 << i)) readback(c_[i], cmd, now);
        } else {
            control_w(c_[timer], data, now);
        }
    } else {
        count_w(c_[offset], data, now);
    }
}

} // namespace offroad::leland
