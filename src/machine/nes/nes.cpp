#include "machine/nes/nes.h"

#include <algorithm>
#include <utility>

#include "recomp/m6502_runtime.h"

namespace offroad::nes {

Nes::Nes(Cartridge cart) : cart_(std::move(cart)), pal_(cart_.pal) {
    ppu_.set_pal(pal_);
    apu_.set_pal(pal_);
    bus_.ctx = this;
    bus_.read = [](void* c, std::uint16_t a) { return static_cast<Nes*>(c)->read(a); };
    bus_.write = [](void* c, std::uint16_t a, std::uint8_t v) { static_cast<Nes*>(c)->write(a, v); };
    bus_.fetch = [](void* c, m6502_regs*, std::uint16_t a, std::uint32_t n) { static_cast<Nes*>(c)->fetch(a, n); };
    quick_.ram = ram_.data();
    quick_.rom = cart_.prg.data();
    quick_.due = 1;
    bus_.quick = &quick_;
    cpu_.bus = &bus_;
    reset();
}

void Nes::reset() {
    // The reset button: RAM keeps what it held, and so does the board's bank.
    sprite_page_ = -1;
    strobe_ = 0;
    nmi_was_ = 0;
    cpu_.irq_line = 0;
    ppu_.reset();
    apu_.reset();
    plan();
    cpu_.reset();
    catch_up();
}

void Nes::run_frame() {
    ppu_.picture_done = false;
    if (write_hook) quick_.busy = 1;
    if (runtime_) {
        runtime_->run(cpu_, &ppu_.picture_done, &bank_);
        catch_up();
        return;
    }
    while (!ppu_.picture_done) {
        if (step_hook) {
            catch_up();
            step_hook(hook_ctx, *this);
        }
        cpu_.step();
    }
    catch_up();
}

void Nes::tick() {
    if (++quick_.owed >= quick_.due) catch_up();
}

void Nes::catch_up() {
    if (quick_.owed) {
        ppu_.run(std::uint32_t(dots_at(cycles_ + quick_.owed) - dots_at(cycles_)));
        apu_.run(quick_.owed);
        cycles_ += quick_.owed;
        quick_.owed = 0;
    }
    plan();
}

// For whatever the CPU has just done to the picture or the sound, too.
void Nes::plan() {
    const std::uint32_t dots = ppu_.until_event();
    // The first cycle by whose end that many more dots are drawn.
    const std::uint32_t cycles = pal_ ? std::uint32_t(((dots_at(cycles_) + dots) * 5 + 15) / 16 - cycles_) : (dots + 2) / 3;
    quick_.due = std::min(cycles, apu_.until_event());
    quick_.busy = 1;
}

void Nes::lines() {
    if (!quick_.busy) return;
    quick_.busy = sprite_page_ >= 0 || apu_.wants_sample() || write_hook;
    const std::uint8_t nmi = ppu_.nmi_line();
    if (nmi && !nmi_was_) cpu_.nmi_pending = 1;
    nmi_was_ = nmi;
    cpu_.irq_line = apu_.irq();
}

// Eight buttons of each port's pad, eight of the adapter's other pad there, then a mark by
// which a game knows the adapter is plugged in; ones after that.
void Nes::load_pads() {
    for (std::size_t i = 0; i < 2; ++i)
        serial_[i] = 0xff000000u | (i ? 0x04u : 0x08u) << 16 | std::uint32_t(pads_[i + 2]) << 8 | pads_[i];
}

std::uint8_t Nes::read_pad(int port) {
    if (strobe_) load_pads();
    std::uint32_t& s = serial_[std::size_t(port)];
    const std::uint8_t bit = s & 1;
    s = s >> 1 | 0x80000000u;
    return bit;
}

std::uint8_t Nes::peek(std::uint16_t a) {
    if (a >= 0x8000) return cart_.prg[bank_ | (a & 0x7fffu)];
    if (a < 0x2000) return ram_[a & 0x7ff];
    if (a < 0x4000 || a == 0x4015) {
        catch_up();
        const std::uint8_t v = a < 0x4000 ? ppu_.read(a & 7) : std::uint8_t(apu_.read_status() | (quick_.data & 0x20));
        plan();
        return v;
    }
    if (a == 0x4016 || a == 0x4017) return std::uint8_t((quick_.data & 0xe0) | read_pad(a & 1));
    return quick_.data;  // nothing there
}

std::uint8_t Nes::read(std::uint16_t a) {
    if (quick_.busy && (sprite_page_ >= 0 || apu_.wants_sample())) run_dma();
    tick();
    quick_.data = peek(a);
    lines();
    return quick_.data;
}

// Recompiled code runs from the bank in place, so these are all reads of ROM.
void Nes::fetch(std::uint16_t a, std::uint32_t n) {
    for (; n; --n, ++a) {
        if (sprite_page_ >= 0 || apu_.wants_sample()) run_dma();
        tick();
        quick_.data = cart_.prg[bank_ | (a & 0x7fffu)];
        lines();
        m65_poll(&cpu_);
    }
}

void Nes::write(std::uint16_t a, std::uint8_t v) {
    tick();
    quick_.data = v;
    if (write_hook && a < 0x8000) write_hook(hook_ctx, a, v, *this);
    if (a < 0x2000) {
        ram_[a & 0x7ff] = v;
    } else if (a < 0x4000) {
        catch_up();
        ppu_.write(a & 7, v);
        plan();
    } else if (a == 0x4014) {
        sprite_page_ = v;
        quick_.busy = 1;
    } else if (a == 0x4016) {
        // While the strobe is up the pads keep loading, so what counts is how they are as it falls.
        if (strobe_ || (v & 1)) load_pads();
        strobe_ = v & 1;
    } else if (a < 0x4018) {
        catch_up();
        if (a < 0x4010 && effects_at_ >= 0) mark_effect((a & 0x0f) >> 2);
        apu_.write(a, v);
        plan();
    } else if (a >= 0x8000) {
        // The board's one register, anywhere in ROM. On boards like this one the ROM drives
        // the bus too, and a zero from either wins.
        if (cart_.header.submapper == 2) v &= peek(a);
        bank_ = std::uint32_t((v & 7u) * 0x8000u % cart_.prg.size());
        catch_up();
        quick_.rom = cart_.prg.data() + bank_;
        ppu_.set_screen(v >> 4 & 1);
    }
    lines();
}

// The CPU stands still while bytes are fetched for the sprite table or the sample channel.
// It stops on a read; fetches happen on every other cycle, and the two kinds of DMA share.
void Nes::run_dma() {
    auto idle = [&] {
        tick();
        lines();
    };
    idle();  // the CPU stops
    int sample_wait = apu_.wants_sample() ? 1 : 2;
    int done = 0;
    bool have = false;
    std::uint8_t v = 0;
    while (sprite_page_ >= 0 || apu_.wants_sample()) {
        const bool fetch = (cycles() & 1) == 0;
        if (fetch && apu_.wants_sample() && sample_wait == 0) {
            tick();
            catch_up();
            lines();
            apu_.give_sample(peek(apu_.sample_address()));
            plan();
            sample_wait = 2;
            continue;
        }
        if (fetch && sprite_page_ >= 0) {
            tick();
            v = peek(std::uint16_t(sprite_page_ << 8 | done));
            lines();
            have = true;
        } else if (!fetch && have) {
            tick();
            catch_up();
            ppu_.write_oam(v);
            lines();
            have = false;
            if (++done == 256) sprite_page_ = -1;
        } else {
            idle();
        }
        if (apu_.wants_sample() && sample_wait > 0) --sample_wait;
    }
    quick_.busy = 1;
}

void Nes::serialize(StateIO& st) {
    st.mark(state_tag("NCPU"));
    cpu_.serialize(st);
    ppu_.serialize(st);
    apu_.serialize(st);
    st.mark(state_tag("NBUS"));
    st.io(ram_, bank_, quick_.data, pads_, serial_, strobe_, sprite_page_, nmi_was_, cycles_);
    st.check(bank_ % 0x8000u == 0 && bank_ < cart_.prg.size() && cart_.prg.size() - bank_ >= 0x8000u && sprite_page_ >= -1 &&
             sprite_page_ <= 0xff && nmi_was_ <= 1 && strobe_ <= 1 && cycles_ < kStateMaxClock);
    if (st.loading() && st.ok()) {
        quick_.rom = cart_.prg.data() + bank_;
        quick_.owed = 0;
        plan();
        if (effects_at_ >= 0)
            for (int c = 0; c < 4; ++c) mark_effect(c);
    }
}

} // namespace offroad::nes
