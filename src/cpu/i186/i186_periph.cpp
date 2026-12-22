// 80186 integrated peripherals: interrupt controller, timers, DMA, chip selects and the
// peripheral control block. Ported from MAME's i186.cpp (peripheral code by Phill Harvey-Smith,
// based on the Leland sound driver by Aaron Giles and Paul Leaman).
//
// MAME runs the timers on emu_timers in attotime. Here each timer keeps an absolute CPU-cycle
// deadline (TimerState::expire); Cpu::step() services due deadlines before every instruction,
// and re-arming a timer from its own expiry is relative to the deadline, not to the (slightly
// later) instruction boundary, so periods never drift. Timers count at CPU clock / 4.
//
// The iRMX (slave) mode paths are kept; its external hooks (master INT output, external vector
// acknowledge, cascade slave acknowledge) are not connected, exactly like MAME with nothing bound
// to them (writes ignored, reads return 0).
#include "cpu/i186/i186.h"

#include "cpu/i186/i186_internal.h"

namespace offroad::i186 {

namespace {

// external int priority masks
constexpr std::uint16_t EXTINT_CTRL_LTM = 0x10;
constexpr std::uint16_t EXTINT_CTRL_CASCADE = 0x20;
constexpr std::uint16_t EXTINT_CTRL_SFNM = 0x40;

// DMA control register
constexpr std::uint16_t DEST_MIO = 0x8000;
constexpr std::uint16_t DEST_DECREMENT = 0x4000;
constexpr std::uint16_t DEST_INCREMENT = 0x2000;
constexpr std::uint16_t DEST_INCDEC_MASK = DEST_DECREMENT | DEST_INCREMENT;
constexpr std::uint16_t SRC_MIO = 0x1000;
constexpr std::uint16_t SRC_DECREMENT = 0x0800;
constexpr std::uint16_t SRC_INCREMENT = 0x0400;
constexpr std::uint16_t SRC_INCDEC_MASK = SRC_DECREMENT | SRC_INCREMENT;
constexpr std::uint16_t TERMINATE_ON_ZERO = 0x0200;
constexpr std::uint16_t INTERRUPT_ON_ZERO = 0x0100;
constexpr std::uint16_t SYNC_MASK = 0x00c0;
constexpr std::uint16_t TIMER_DRQ = 0x0010;
constexpr std::uint16_t CHG_NOCHG = 0x0004;
constexpr std::uint16_t ST_STOP = 0x0002;
constexpr std::uint16_t BYTE_WORD = 0x0001;

constexpr std::uint64_t kNever = ~std::uint64_t(0);

inline bool bit(unsigned v, int n) { return ((v >> n) & 1) != 0; }

} // namespace

// --- time base -----------------------------------------------------------------------------

// Current time in CPU cycles: the deadline being serviced inside a timer expiry, otherwise the
// start of the current instruction plus the clocks it has charged so far.
std::uint64_t Cpu::now() const {
    return in_timer_cb_ ? timer_cb_time_ : cycles + std::uint64_t(budget_ - icount_);
}

void Cpu::update_next_event() {
    std::uint64_t next = kNever;
    for (const TimerState& t : timer_)
        if (t.active && t.expire < next) next = t.expire;
    next_event_ = next;
}

void Cpu::timer_adjust(int which, std::uint64_t delay) {
    TimerState& t = timer_[which];
    t.active = true;
    t.expire = now() + delay;
    update_next_event();
    // A deadline inside the running step ends REP iterations early (MAME aborts the timeslice).
    if (t.expire < step_limit_) break_step_ = true;
}

void Cpu::timer_stop(int which) {
    timer_[which].active = false;
    update_next_event();
}

void Cpu::process_timers() {
    while (next_event_ <= cycles) {
        int which = 0;
        std::uint64_t best = kNever;
        for (int i = 0; i < 3; ++i) {
            if (timer_[i].active && timer_[i].expire < best) {
                best = timer_[i].expire;
                which = i;
            }
        }
        timer_[which].active = false;  // one-shot until re-armed, like an expired emu_timer
        update_next_event();
        in_timer_cb_ = true;
        timer_cb_time_ = best;
        timer_elapsed(which);
        in_timer_cb_ = false;
    }
}

void Cpu::tmrout_out(int which, int state) {
    if (bus && bus->tmrout) bus->tmrout(bus->ctx, which, state);
}

void Cpu::chip_select_out(int offset, std::uint16_t data) {
    if (bus && bus->chip_select) bus->chip_select(bus->ctx, offset, data);
}

// i80186_cpu_device::device_reset (peripheral part). DMA addresses/counts, the interrupt vector
// base and the other chip-select registers keep their values. MAME: running timer events are not
// cancelled, so a timer armed before reset still expires once afterwards (with control = 0).
void Cpu::periph_reset() {
    intr_.priority_mask = 0x0007;
    intr_.timer[0] = intr_.timer[1] = intr_.timer[2] = 0x000f;
    intr_.dma[0] = intr_.dma[1] = 0x000f;
    intr_.ext[0] = intr_.ext[1] = intr_.ext[2] = intr_.ext[3] = 0x000f;
    intr_.in_service = 0x0000;
    intr_.pending = 0x0000;
    intr_.ack_mask = 0x0000;
    intr_.request = 0x0000;
    intr_.status = 0x0000;
    intr_.poll_status = 0x0000;
    intr_.ext_state = 0x00;

    reloc_ = 0x20ff;
    mem_.upper = 0xfffb;

    for (DmaState& d : dma_) {
        d.drq_state = false;
        d.control = 0;
    }
    for (TimerState& t : timer_) {
        t.control = 0;
        t.maxA = 0;
        t.maxB = 0;
        t.count = 0;
    }
}

// --- interrupt controller ------------------------------------------------------------------

std::uint8_t Cpu::inta_callback() {
    if (bit(reloc_, 14)) return 0;  // iRMX: vector comes from the (unconnected) external master
    return int_callback();
}

std::uint8_t Cpu::int_callback() {
    // clear the interrupt
    if (!bit(reloc_, 14)) set_int_line(false);
    intr_.pending = 0;

    // clear the request and set the in-service bit
    if (intr_.ack_mask & 0xf0) {
        int i;
        for (i = 0; i < 4; i++)
            if (bit(intr_.ack_mask, i + 4)) break;
        if (!(intr_.ext[i] & EXTINT_CTRL_LTM)) intr_.request &= std::uint16_t(~intr_.ack_mask);
    } else {
        intr_.request &= std::uint16_t(~intr_.ack_mask);
    }

    intr_.in_service |= intr_.ack_mask;

    std::uint8_t vector;
    if (!bit(reloc_, 14)) {
        if (intr_.ack_mask == 0x0001) {
            switch (intr_.poll_status & 0x1f) {
                case 0x08: intr_.status &= std::uint16_t(~0x01); break;
                case 0x12: intr_.status &= std::uint16_t(~0x02); break;
                case 0x13: intr_.status &= std::uint16_t(~0x04); break;
                default: break;
            }
        }
        // return the vector (a cascaded slave would supply it; none is connected)
        switch (intr_.poll_status & 0x1f) {
            case 0x0c: vector = (intr_.ext[0] & EXTINT_CTRL_CASCADE) ? 0 : std::uint8_t(intr_.poll_status & 0x1f); break;
            case 0x0d: vector = (intr_.ext[1] & EXTINT_CTRL_CASCADE) ? 0 : std::uint8_t(intr_.poll_status & 0x1f); break;
            default: vector = std::uint8_t(intr_.poll_status & 0x1f); break;
        }
    } else {
        if (intr_.ack_mask & 0x31) {
            if (intr_.ack_mask & 1) intr_.status &= std::uint16_t(~0x01);
            else if (intr_.ack_mask & 0x10) intr_.status &= std::uint16_t(~0x02);
            else if (intr_.ack_mask & 0x20) intr_.status &= std::uint16_t(~0x04);
        }
        vector = std::uint8_t(intr_.poll_status & 0xff);
    }
    intr_.ack_mask = 0;

    // a request no longer pending
    intr_.poll_status &= std::uint16_t(~0x8000);
    return vector;
}

void Cpu::update_interrupt_state() {
    const bool irmx = bit(reloc_, 14);
    int new_vector = 0;
    bool generate = false;

    // loop over priorities; checking 4 bits also verifies that the mask bit is off
    for (int priority = 0; priority <= intr_.priority_mask && !generate; priority++) {
        if (irmx) {
            static constexpr std::uint16_t irq_map[3] = {0x01, 0x10, 0x20};
            for (int int_num = 0; int_num < 3; int_num++) {
                if ((intr_.timer[int_num] & 0x0f) == priority) {
                    const std::uint16_t irq = irq_map[int_num];
                    // already servicing something at this level: don't generate anything new
                    if (intr_.in_service & irq) return;
                    if (bit(intr_.status, int_num)) {
                        new_vector = intr_.vector | priority;
                        intr_.ack_mask = irq;
                        generate = true;
                        break;
                    }
                }
            }
            if (generate) break;
        } else if ((intr_.timer[0] & 0x0f) == priority) {
            if (intr_.in_service & 0x01) return;
            if (intr_.status & 0x07) {
                if (intr_.status & 1) new_vector = 0x08;
                else if (intr_.status & 2) new_vector = 0x12;
                else new_vector = 0x13;
                intr_.ack_mask = 0x01;
                generate = true;
                break;
            }
        }

        // check DMA interrupts
        for (int int_num = 0; int_num < 2; int_num++) {
            if ((intr_.dma[int_num] & 0x0f) == priority) {
                const std::uint16_t irq = irmx ? (int_num ? 0x04 : 0x08) : (int_num ? 0x08 : 0x04);
                if (intr_.in_service & irq) return;
                if (intr_.request & irq) {
                    new_vector = irmx ? (intr_.vector | priority) : 0x0a + int_num;
                    intr_.ack_mask = irq;
                    generate = true;
                    break;
                }
            }
        }
        if (generate) break;
        if (irmx) continue;

        // check external interrupts
        for (int int_num = 0; int_num < 4; int_num++) {
            if ((intr_.ext[int_num] & 0x0f) == priority) {
                const std::uint16_t irq = std::uint16_t(0x10 << int_num);
                if ((intr_.in_service & irq) && !(intr_.ext[int_num] & EXTINT_CTRL_SFNM)) return;
                if (intr_.request & irq) {
                    if (int_num >= 2 && (intr_.ext[int_num - 2] & EXTINT_CTRL_CASCADE)) {
                        // INT2/INT3 are acknowledge outputs in cascade mode
                        intr_.request &= std::uint16_t(~irq);
                        continue;
                    }
                    new_vector = 0x0c + int_num;
                    intr_.ack_mask = irq;
                    generate = true;
                    break;
                } else if ((intr_.in_service & irq) && (intr_.ext[int_num] & EXTINT_CTRL_SFNM)) {
                    return;  // an irq is in service and SFNM is enabled: stop here
                }
            }
        }
    }

    if (!generate) {
        intr_.pending = 0;
        if (!irmx) set_int_line(false);
        return;
    }

    intr_.poll_status = std::uint16_t(0x8000 | new_vector);
    if (!intr_.pending && !irmx) set_int_line(true);
    intr_.pending = 1;
}

void Cpu::handle_eoi(int data) {
    bool handled = false;

    if (bit(reloc_, 14)) {  // iRMX
        const int level = data & 0x07;
        static constexpr std::uint16_t timer_map[3] = {0x01, 0x10, 0x20};
        for (int int_num = 0; int_num < 3 && !handled; int_num++) {
            const std::uint16_t mask = timer_map[int_num];
            if ((intr_.timer[int_num] & 0x07) == level && (intr_.in_service & mask)) {
                intr_.in_service &= std::uint16_t(~mask);
                handled = true;
            }
        }
        static constexpr std::uint16_t dma_map[2] = {0x08, 0x04};
        for (int int_num = 0; int_num < 2 && !handled; int_num++) {
            const std::uint16_t mask = dma_map[int_num];
            if ((intr_.dma[int_num] & 0x07) == level && (intr_.in_service & mask)) {
                intr_.in_service &= std::uint16_t(~mask);
                handled = true;
            }
        }
    } else if (!(data & 0x8000)) {  // specific EOI
        switch (data & 0x1f) {
            case 0x08: intr_.in_service &= std::uint16_t(~0x01); break;
            case 0x12: intr_.in_service &= std::uint16_t(~0x01); break;
            case 0x13: intr_.in_service &= std::uint16_t(~0x01); break;
            case 0x0a: intr_.in_service &= std::uint16_t(~0x04); break;
            case 0x0b: intr_.in_service &= std::uint16_t(~0x08); break;
            case 0x0c: intr_.in_service &= std::uint16_t(~0x10); break;
            case 0x0d: intr_.in_service &= std::uint16_t(~0x20); break;
            case 0x0e: intr_.in_service &= std::uint16_t(~0x40); break;
            case 0x0f: intr_.in_service &= std::uint16_t(~0x80); break;
            default: break;  // unknown vector: ignored
        }
    } else {  // non-specific EOI: clear the highest-priority in-service source
        for (int priority = 0; priority <= 7 && !handled; priority++) {
            if ((intr_.timer[0] & 0x07) == priority && (intr_.in_service & 0x01)) {
                intr_.in_service &= std::uint16_t(~0x01);
                handled = true;
            }
            for (int int_num = 0; int_num < 2 && !handled; int_num++) {
                if ((intr_.dma[int_num] & 0x07) == priority && (intr_.in_service & (0x04 << int_num))) {
                    intr_.in_service &= std::uint16_t(~(0x04 << int_num));
                    handled = true;
                }
            }
            for (int int_num = 0; int_num < 4 && !handled; int_num++) {
                if ((intr_.ext[int_num] & 0x07) == priority && (intr_.in_service & (0x10 << int_num))) {
                    intr_.in_service &= std::uint16_t(~(0x10 << int_num));
                    handled = true;
                }
            }
        }
    }
    update_interrupt_state();
}

// External INT0-3 pins. A request is latched on a change of the line state only.
void Cpu::external_int(int int_num, bool state) {
    if (bit(reloc_, 14)) {
        if (!int_num) set_int_line(state);  // iRMX: INT0 is the master's INT output
        return;
    }

    if (!(intr_.ext_state & (1 << int_num)) == !state) return;

    if (!state) {
        intr_.request &= std::uint16_t(~(0x10 << int_num));
        intr_.ack_mask &= std::uint16_t(~(0x10 << int_num));
        intr_.ext_state &= std::uint8_t(~(1 << int_num));
    } else {
        intr_.request |= std::uint16_t(0x10 << int_num);
        intr_.ext_state |= std::uint8_t(1 << int_num);
    }
    update_interrupt_state();
}

// --- timers ----------------------------------------------------------------------------------

void Cpu::timer_elapsed(int which) {
    TimerState& t = timer_[which];

    // set the max count bit
    t.control |= 0x0020;

    // request an interrupt
    if (t.control & 0x2000) {
        intr_.status |= std::uint16_t(0x01 << which);
        update_interrupt_state();
    }

    if (which == 2) {
        if (!dma_latency_) {
            if ((dma_[0].control & (TIMER_DRQ | ST_STOP)) == (TIMER_DRQ | ST_STOP)) drq_callback(0);
            if ((dma_[1].control & (TIMER_DRQ | ST_STOP)) == (TIMER_DRQ | ST_STOP)) drq_callback(1);
        }
        if ((timer_[0].control & 0x800c) == 0x8008) inc_timer(0);
        if ((timer_[1].control & 0x800c) == 0x8008) inc_timer(1);
    } else {
        // MAME: in single max-count mode TMROUT is driven high at every expiry (the chip pulses
        // it low for one clock); in alternate mode it follows the RIU bit.
        if (!(t.control & 2)) tmrout_out(which, 1);
        else tmrout_out(which, (t.control & 0x1000) ? 1 : 0);
    }

    // if we're continuous or altcounting, reset
    if ((t.control & 1) || ((t.control & 2) && !(t.control & 0x1000))) {
        if ((t.control & 2) && !(t.control & 0x1000)) t.control |= 0x1000;
        else t.control &= std::uint16_t(~0x1000);
        restart_timer(which);
    } else {
        timer_stop(which);
        t.control &= std::uint16_t(~0x9000);
    }
    t.count = 0;
}

void Cpu::restart_timer(int which) {
    TimerState& t = timer_[which];
    // Only run timer 0,1 when not incremented via the timer 2 prescaler.
    if (which != 2 && (t.control & 0x800c) == 0x8008) return;

    const int count = (t.control & 0x1000) ? t.maxB : t.maxA;
    if (!(t.control & 4)) timer_adjust(which, 4ull * std::uint64_t(count ? count : 0x10000));
}

void Cpu::internal_timer_sync(int which) {
    TimerState& t = timer_[which];
    // if we have a timing timer running, adjust the count
    if ((t.control & 0x8000) && !(t.control & 0x0c) && t.active) {
        const std::uint64_t n = now();
        const std::uint64_t remaining = t.expire > n ? t.expire - n : 0;
        const int max = (t.control & 0x1000) ? t.maxB : t.maxA;
        t.count = std::uint16_t(std::uint64_t(max) - remaining / 4);
    }
}

void Cpu::inc_timer(int which) {
    TimerState& t = timer_[which];
    t.count++;
    if (t.control & 2) {
        if (t.count == ((t.control & 0x1000) ? t.maxB : t.maxA)) timer_elapsed(which);
    } else if (t.count == t.maxA) {
        timer_elapsed(which);
    }
}

void Cpu::internal_timer_update(int which, int new_count, int new_maxA, int new_maxB, int new_control) {
    TimerState& t = timer_[which];
    bool update_int_timer = false;

    // if we have a new count and we're on, update things
    if (new_count != -1) {
        if (t.control & 0x8000) {
            internal_timer_sync(which);
            update_int_timer = true;
        }
        t.count = std::uint16_t(new_count);
    }

    // if we have a new max and we're on, update things
    if (new_maxA != -1 && new_maxA != t.maxA) {
        if (t.control & 0x8000) {
            internal_timer_sync(which);
            update_int_timer = true;
        }
        t.maxA = std::uint16_t(new_maxA);
    }

    if (new_maxB != -1 && new_maxB != t.maxB) {
        if (t.control & 0x8000) {
            internal_timer_sync(which);
            update_int_timer = true;
        }
        t.maxB = std::uint16_t(new_maxB);
    }

    // handle control changes
    if (new_control != -1) {
        const int resbits = (which == 2) ? 0x1fde : 0x1fc0;

        // merge back in the bits we don't modify
        new_control = (new_control & ~resbits) | (t.control & resbits);

        // handle the /INH bit
        if (!(new_control & 0x4000)) new_control = (new_control & ~0x8000) | (t.control & 0x8000);
        new_control &= ~0x4000;

        // if we have real changes, update things
        const int diff = new_control ^ t.control;
        if (diff != 0) {
            if ((diff & 0x8000) && !(new_control & 0x8000)) {
                // going off: compute the final count
                internal_timer_sync(which);
                update_int_timer = true;
            } else if ((diff & 0x8000) && (new_control & 0x8000) && !(new_control & 0xc)) {
                // going on: start running except with external clock or prescale
                update_int_timer = true;
            }

            // if something about the interrupt timer changed, force an update
            if (!(diff & 0x8000) && (diff & 0x2000)) {
                internal_timer_sync(which);
                update_int_timer = true;
            }
        }

        // RIU is cleared whenever ALT = 0
        if (!(new_control & 0x0002)) new_control &= ~0x1000;

        t.control = std::uint16_t(new_control);
    }

    // update the interrupt timer
    if (update_int_timer) {
        if ((t.control & 0x8004) == 0x8000 && (!(t.control & 0x10) || t.active)) {
            int diff = ((t.control & 0x1000) ? t.maxB : t.maxA) - t.count;
            if (diff <= 0) diff += 0x10000;
            timer_adjust(which, 4ull * std::uint64_t(diff));
        } else {
            timer_stop(which);
        }
    }
}

// TMRIN pins. MAME: level, not edge: every call with state = 1 counts (external clock) or
// retriggers, so the board should only report rising edges.
void Cpu::external_tmrin(int which, bool state) {
    if (!state) return;
    if ((timer_[which].control & 0x8004) == 0x8004) {
        inc_timer(which);
    } else if ((timer_[which].control & 0x8014) == 0x8010) {
        timer_[which].count = 0;
        restart_timer(which);
    }
}

// --- DMA -------------------------------------------------------------------------------------

void Cpu::update_dma_control(int which, int new_control) {
    DmaState& d = dma_[which];
    // handle the CHG bit
    if (!(new_control & CHG_NOCHG)) new_control = (new_control & ~ST_STOP) | (d.control & ST_STOP);
    new_control &= ~CHG_NOCHG;
    d.control = std::uint16_t(new_control);
}

// One DMA transfer. Memory accesses go straight to the program space and I/O accesses straight
// to the external I/O space (neither sees the PCB), as in MAME.
void Cpu::drq_callback(int which) {
    DmaState& d = dma_[which];
    if (!(d.control & ST_STOP)) return;  // drq with the channel stopped

    int incdec_size;
    if (d.control & BYTE_WORD) {
        const std::uint16_t v = (d.control & SRC_MIO) ? bus_rd16(d.source) : ext_io_rd16(d.source);
        if (d.control & DEST_MIO) bus_wr16(d.dest, v);
        else ext_io_wr16(d.dest, v);
        incdec_size = 2;
    } else {
        const std::uint8_t v = (d.control & SRC_MIO) ? bus_rd8(d.source) : ext_io_rd8(d.source);
        if (d.control & DEST_MIO) bus_wr8(d.dest, v);
        else ext_io_wr8(d.dest, v);
        incdec_size = 1;
    }

    switch (d.control & DEST_INCDEC_MASK) {
        case DEST_DECREMENT: d.dest -= std::uint32_t(incdec_size); break;
        case DEST_INCREMENT: d.dest += std::uint32_t(incdec_size); break;
        default: break;
    }
    switch (d.control & SRC_INCDEC_MASK) {
        case SRC_DECREMENT: d.source -= std::uint32_t(incdec_size); break;
        case SRC_INCREMENT: d.source += std::uint32_t(incdec_size); break;
        default: break;
    }

    d.count = std::uint16_t(d.count - 1);

    // Terminate if count is zero and the terminate flag is set (unsynchronised transfers always
    // terminate at zero).
    if (((d.control & TERMINATE_ON_ZERO) || !(d.control & SYNC_MASK)) && d.count == 0) d.control &= std::uint16_t(~ST_STOP);

    // Interrupt if count is zero and the interrupt flag is set.
    if ((d.control & INTERRUPT_ON_ZERO) && d.count == 0) {
        const std::uint16_t irq = bit(reloc_, 14) ? (which ? 0x04 : 0x08) : (which ? 0x08 : 0x04);
        intr_.request |= irq;
        update_interrupt_state();
    }
}

// --- peripheral control block ------------------------------------------------------------------

std::uint16_t Cpu::internal_port_r(int offset, std::uint16_t mem_mask) {
    int temp, which;
    switch (offset) {
        case 0x10: return intr_.vector;
        case 0x11: break;  // EOI is write-only
        case 0x12:  // poll: acknowledges the pending interrupt
            if (intr_.poll_status & 0x8000) inta_callback();
            return intr_.poll_status;
        case 0x13: return intr_.poll_status;
        case 0x14:  // interrupt mask
            temp = (intr_.timer[0] >> 3) & 0x01;
            temp |= (intr_.dma[0] >> 1) & 0x04;
            temp |= (intr_.dma[1] >> 0) & 0x08;
            if (bit(reloc_, 14)) {
                temp |= (intr_.timer[1] << 1) & 0x10;
                temp |= (intr_.timer[2] << 2) & 0x20;
            } else {
                temp |= (intr_.ext[0] << 1) & 0x10;
                temp |= (intr_.ext[1] << 2) & 0x20;
                temp |= (intr_.ext[2] << 3) & 0x40;
                temp |= (intr_.ext[3] << 4) & 0x80;
            }
            return std::uint16_t(temp);
        case 0x15: return intr_.priority_mask;
        case 0x16: return intr_.in_service;
        case 0x17:
            temp = intr_.request & ~0x0001;
            if (intr_.status & 0x0007) temp |= 1;
            return std::uint16_t(temp);
        case 0x18: return intr_.status;
        case 0x19: return intr_.timer[0];
        case 0x1a: return intr_.dma[0];
        case 0x1b: return intr_.dma[1];
        case 0x1c: return bit(reloc_, 14) ? intr_.timer[1] : intr_.ext[0];
        case 0x1d: return bit(reloc_, 14) ? intr_.timer[2] : intr_.ext[1];
        case 0x1e: return bit(reloc_, 14) ? std::uint16_t(0) : intr_.ext[2];
        case 0x1f: return bit(reloc_, 14) ? std::uint16_t(0) : intr_.ext[3];

        case 0x28: case 0x2c: case 0x30:
            which = (offset - 0x28) / 4;
            if (mem_mask & 0x00ff) internal_timer_sync(which);
            return timer_[which].count;
        case 0x29: case 0x2d: case 0x31:
            return timer_[(offset - 0x29) / 4].maxA;
        case 0x2a: case 0x2e:
            return timer_[(offset - 0x2a) / 4].maxB;
        case 0x2b: case 0x2f: case 0x33:
            return timer_[(offset - 0x2b) / 4].control;

        case 0x50: return mem_.upper;
        case 0x51: return mem_.lower;
        case 0x52: return mem_.peripheral;
        case 0x53: return mem_.middle;
        case 0x54: return mem_.middle_size;

        case 0x60: case 0x68: return std::uint16_t(dma_[(offset - 0x60) / 8].source);
        case 0x61: case 0x69: return std::uint16_t(dma_[(offset - 0x61) / 8].source >> 16);
        case 0x62: case 0x6a: return std::uint16_t(dma_[(offset - 0x62) / 8].dest);
        case 0x63: case 0x6b: return std::uint16_t(dma_[(offset - 0x63) / 8].dest >> 16);
        case 0x64: case 0x6c: return dma_[(offset - 0x64) / 8].count;
        case 0x65: case 0x6d: return dma_[(offset - 0x65) / 8].control;

        case 0x7f: return reloc_;
        default: break;
    }
    return 0x0000;
}

void Cpu::internal_port_w(int offset, std::uint16_t data) {
    int which;
    switch (offset) {
        case 0x10: intr_.vector = std::uint8_t(data & 0xf8); break;
        case 0x11: handle_eoi(data); update_interrupt_state(); break;
        case 0x12: break;  // poll is read-only
        case 0x13: break;  // poll status is read-only
        case 0x14:  // interrupt mask
            intr_.timer[0] = std::uint16_t((intr_.timer[0] & ~0x08) | ((data << 3) & 0x08));
            intr_.dma[0] = std::uint16_t((intr_.dma[0] & ~0x08) | ((data << 1) & 0x08));
            intr_.dma[1] = std::uint16_t((intr_.dma[1] & ~0x08) | ((data << 0) & 0x08));
            if (bit(reloc_, 14)) {
                intr_.timer[1] = std::uint16_t((intr_.timer[1] & ~0x08) | ((data >> 1) & 0x08));
                intr_.timer[2] = std::uint16_t((intr_.timer[2] & ~0x08) | ((data >> 2) & 0x08));
            } else {
                intr_.ext[0] = std::uint16_t((intr_.ext[0] & ~0x08) | ((data >> 1) & 0x08));
                intr_.ext[1] = std::uint16_t((intr_.ext[1] & ~0x08) | ((data >> 2) & 0x08));
                intr_.ext[2] = std::uint16_t((intr_.ext[2] & ~0x08) | ((data >> 3) & 0x08));
                intr_.ext[3] = std::uint16_t((intr_.ext[3] & ~0x08) | ((data >> 4) & 0x08));
            }
            update_interrupt_state();
            break;
        case 0x15: intr_.priority_mask = data & 0x0007; update_interrupt_state(); break;
        case 0x16: intr_.in_service = data & 0x00ff; update_interrupt_state(); break;
        case 0x17: intr_.request = std::uint16_t((intr_.request & ~0x000c) | (data & 0x000c)); update_interrupt_state(); break;
        case 0x18: intr_.status = std::uint16_t((intr_.status & ~0x8007) | (data & 0x8007)); update_interrupt_state(); break;
        case 0x19: intr_.timer[0] = data & 0x000f; update_interrupt_state(); break;
        case 0x1a: intr_.dma[0] = data & 0x000f; update_interrupt_state(); break;
        case 0x1b: intr_.dma[1] = data & 0x000f; update_interrupt_state(); break;
        case 0x1c:
            if (bit(reloc_, 14)) intr_.timer[1] = data & 0x000f;
            else intr_.ext[0] = data & 0x007f;
            update_interrupt_state();
            break;
        case 0x1d:
            if (bit(reloc_, 14)) intr_.timer[2] = data & 0x000f;
            else intr_.ext[1] = data & 0x007f;
            update_interrupt_state();
            break;
        case 0x1e:
            if (!bit(reloc_, 14)) intr_.ext[2] = data & 0x001f;
            update_interrupt_state();
            break;
        case 0x1f:
            if (!bit(reloc_, 14)) intr_.ext[3] = data & 0x001f;
            update_interrupt_state();
            break;

        case 0x28: case 0x2c: case 0x30:
            which = (offset - 0x28) / 4;
            internal_timer_update(which, data, -1, -1, -1);
            break;
        case 0x29: case 0x2d: case 0x31:
            which = (offset - 0x29) / 4;
            internal_timer_update(which, -1, data, -1, -1);
            break;
        case 0x2a: case 0x2e:
            which = (offset - 0x2a) / 4;
            internal_timer_update(which, -1, -1, data, -1);
            break;
        case 0x2b: case 0x2f: case 0x33:
            which = (offset - 0x2b) / 4;
            internal_timer_update(which, -1, -1, -1, data);
            break;

        case 0x50:
            mem_.upper = std::uint16_t(data | 0xc038);
            chip_select_out(0, mem_.upper);
            break;
        case 0x51:
            mem_.lower = std::uint16_t((data & 0x3fff) | 0x0038);
            chip_select_out(1, mem_.lower);
            break;
        case 0x52:
            mem_.peripheral = std::uint16_t(data | 0x0038);
            chip_select_out(2, mem_.peripheral);
            break;
        case 0x53:
            mem_.middle = std::uint16_t(data | 0x01f8);
            chip_select_out(3, mem_.middle);
            break;
        case 0x54:
            mem_.middle_size = std::uint16_t(data | 0x8038);
            chip_select_out(4, mem_.middle_size);
            break;

        case 0x60: case 0x68:
            which = (offset - 0x60) / 8;
            dma_[which].source = (dma_[which].source & ~0x0ffffu) | (data & 0x0ffffu);
            dma_latency_ = 8;
            break;
        case 0x61: case 0x69:
            which = (offset - 0x61) / 8;
            dma_[which].source = (dma_[which].source & ~0xf0000u) | ((std::uint32_t(data) << 16) & 0xf0000u);
            dma_latency_ = 8;
            break;
        case 0x62: case 0x6a:
            which = (offset - 0x62) / 8;
            dma_[which].dest = (dma_[which].dest & ~0x0ffffu) | (data & 0x0ffffu);
            dma_latency_ = 8;
            break;
        case 0x63: case 0x6b:
            which = (offset - 0x63) / 8;
            dma_[which].dest = (dma_[which].dest & ~0xf0000u) | ((std::uint32_t(data) << 16) & 0xf0000u);
            dma_latency_ = 8;
            break;
        case 0x64: case 0x6c:
            which = (offset - 0x64) / 8;
            dma_[which].count = data;
            dma_latency_ = 8;
            break;
        case 0x65: case 0x6d:
            which = (offset - 0x65) / 8;
            update_dma_control(which, data);
            // MAME: an armed channel with no synchronisation and no timer request runs to
            // completion immediately, inside the register write. Each transfer takes a clock,
            // as a requested one does, so that a program can't do them for no time at all.
            if ((dma_[which].control & (SYNC_MASK | ST_STOP | TIMER_DRQ)) == ST_STOP) {
                while (dma_[which].control & ST_STOP) {
                    --icount_;
                    drq_callback(which);
                }
            }
            break;

        case 0x7f:
            reloc_ = data;  // byte writes are not masked (80188 behaviour in MAME)
            break;

        default: break;
    }
}

} // namespace offroad::i186
