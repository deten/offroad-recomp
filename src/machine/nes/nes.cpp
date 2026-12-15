#include "machine/nes/nes.h"

#include <utility>

namespace offroad::nes {

Nes::Nes(Cartridge cart) : cart_(std::move(cart)) {
    bus_.ctx = this;
    bus_.read = [](void* c, std::uint16_t a) { return static_cast<Nes*>(c)->read(a); };
    bus_.write = [](void* c, std::uint16_t a, std::uint8_t v) { static_cast<Nes*>(c)->write(a, v); };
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
    cpu_.reset();
}

void Nes::run_frame() {
    const std::uint64_t now = ppu_.frames();
    while (ppu_.frames() == now) {
        if (step_hook) step_hook(hook_ctx, *this);
        cpu_.step();
    }
}

void Nes::tick() {
    ++cycles_;
    ppu_.tick();
    ppu_.tick();
    ppu_.tick();
    apu_.tick();
}

void Nes::lines() {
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
    if (a < 0x4000) return ppu_.read(a & 7);
    if (a == 0x4015) return std::uint8_t(apu_.read_status() | (data_ & 0x20));
    if (a == 0x4016 || a == 0x4017) return std::uint8_t((data_ & 0xe0) | read_pad(a & 1));
    return data_;  // nothing there
}

std::uint8_t Nes::read(std::uint16_t a) {
    if (sprite_page_ >= 0 || apu_.wants_sample()) run_dma();
    tick();
    data_ = peek(a);
    lines();
    return data_;
}

void Nes::write(std::uint16_t a, std::uint8_t v) {
    tick();
    data_ = v;
    if (write_hook && a < 0x8000) write_hook(hook_ctx, a, v, *this);
    if (a < 0x2000) {
        ram_[a & 0x7ff] = v;
    } else if (a < 0x4000) {
        ppu_.write(a & 7, v);
    } else if (a == 0x4014) {
        sprite_page_ = v;
    } else if (a == 0x4016) {
        // While the strobe is up the pads keep loading, so what counts is how they are as it falls.
        if (strobe_ || (v & 1)) load_pads();
        strobe_ = v & 1;
    } else if (a < 0x4018) {
        apu_.write(a, v);
    } else if (a >= 0x8000) {
        // The board's one register, anywhere in ROM. On boards like this one the ROM drives
        // the bus too, and a zero from either wins.
        if (cart_.header.submapper == 2) v &= peek(a);
        bank_ = std::uint32_t((v & 7u) * 0x8000u % cart_.prg.size());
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
        const bool fetch = (cycles_ & 1) == 0;
        if (fetch && apu_.wants_sample() && sample_wait == 0) {
            idle();
            apu_.give_sample(peek(apu_.sample_address()));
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
            ppu_.write_oam(v);
            lines();
            have = false;
            if (++done == 256) sprite_page_ = -1;
        } else {
            idle();
        }
        if (apu_.wants_sample() && sample_wait > 0) --sample_wait;
    }
}

void Nes::serialize(StateIO& st) {
    st.mark(state_tag("NCPU"));
    cpu_.serialize(st);
    ppu_.serialize(st);
    apu_.serialize(st);
    st.mark(state_tag("NBUS"));
    st.io(ram_, bank_, data_, pads_, serial_, strobe_, sprite_page_, nmi_was_, cycles_);
    if (st.loading() && bank_ + 0x8000u > cart_.prg.size()) bank_ = 0;
}

} // namespace offroad::nes
