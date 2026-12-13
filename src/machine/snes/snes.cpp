#include "machine/snes/snes.h"

#include <algorithm>
#include <utility>

namespace offroad::snes {

namespace {
// Bytes of each DMA transfer mode go to these B-bus offsets in turn.
constexpr std::uint8_t kDmaPattern[8][4] = {
    {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1},
    {0, 1, 2, 3}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1},
};
constexpr int kDmaPatternLen[8] = {1, 2, 2, 4, 4, 4, 2, 4};
constexpr int kIoClocks = 6;
constexpr int kHblankStart = 274 * 4;
} // namespace

// --- sound unit stand-in ----------------------------------------------------------------

void ApuStub::cpu_write(int port, std::uint8_t v) { to_apu[port & 3] = v; }

// Starting the program at the boot ROM's own entry ($FFC0) restarts the loader, which is
// how games send a second upload. The kick has been echoed by then; the loader's "ready"
// comes after the game has seen that echo.
void ApuStub::begin(std::uint16_t at) {
    if (at == 0xffc0) {
        state = Restarting;
        return;
    }
    start = at;
    state = Running;
}

// The boot ROM's protocol, acted on when the game next looks at the ports (the sound unit
// is slower than the CPU, so it always sees both bytes of a 16-bit write together).
void ApuStub::poll() {
    switch (state) {
        case Restarting:
            state = Ready;
            to_cpu[0] = 0xaa;
            to_cpu[1] = 0xbb;
            break;
        case Ready:
            if (to_apu[0] == 0xcc) {
                address = std::uint16_t(to_apu[2] | to_apu[3] << 8);
                to_cpu[0] = 0xcc;
                expected = 0;
                if (to_apu[1] != 0) state = Receiving;
                else begin(address);
            }
            break;
        case Receiving:
            if (to_apu[0] == to_cpu[0]) break;  // nothing new
            if (to_apu[0] == expected) {         // the next byte
                ram[address] = to_apu[1];
                address = std::uint16_t(address + 1);
                ++uploaded;
                ++expected;
                to_cpu[0] = to_apu[0];
            } else {                             // a new block, or the start address
                address = std::uint16_t(to_apu[2] | to_apu[3] << 8);
                to_cpu[0] = to_apu[0];
                expected = 0;
                if (to_apu[1] == 0) begin(address);
            }
            break;
        case Running:
            for (int i = 0; i < 4; ++i) to_cpu[i] = to_apu[i];
            break;
    }
}

// --- machine ----------------------------------------------------------------------------

Snes::Snes(Cartridge cart) : cart_(std::move(cart)) {
    bus_.ctx = this;
    bus_.read = &Snes::bus_read;
    bus_.write = &Snes::bus_write;
    bus_.io = &Snes::bus_io;
    cpu_.bus = &bus_;
    reset();
}

void Snes::reset() {
    master_ = 0;
    line_ = 0;
    dot_ = 0;
    nmitimen_ = 0;
    hdmaen_ = 0;
    memsel_ = 0;
    rdnmi_ = timeup_ = 0;
    apu_ = ApuStub{};
    cpu_.set_irq(false);
    cpu_.reset();
}

void Snes::run_frame() {
    frame_done_ = false;
    while (!frame_done_) cpu_.step();
}

std::uint8_t Snes::bus_read(void* ctx, std::uint32_t a) { return static_cast<Snes*>(ctx)->read(a); }
void Snes::bus_write(void* ctx, std::uint32_t a, std::uint8_t v) { static_cast<Snes*>(ctx)->write(a, v); }
void Snes::bus_io(void* ctx) { static_cast<Snes*>(ctx)->advance(kIoClocks); }

int Snes::access_cost(std::uint32_t a) const {
    const std::uint32_t bank = a >> 16, addr = a & 0xffff;
    if (!(bank & 0x40)) {  // $00-$3F, $80-$BF
        if (addr < 0x2000) return 8;
        if (addr < 0x4000) return 6;
        if (addr < 0x4200) return 12;
        if (addr < 0x6000) return 6;
        if (addr < 0x8000) return 8;
        return (bank & 0x80) && memsel_ ? 6 : 8;
    }
    if (bank >= 0xc0) return memsel_ ? 6 : 8;
    return 8;
}

std::uint8_t Snes::peek_a(std::uint32_t a) {
    const std::uint32_t bank = a >> 16, addr = a & 0xffff;
    if (bank == 0x7e || bank == 0x7f) return wram_[a - 0x7e0000];
    if (!(bank & 0x40) && addr < 0x8000) {
        if (addr < 0x2000) return wram_[addr];
        if (addr >= 0x2100 && addr < 0x2200) return read_b(std::uint8_t(addr));
        if (addr == 0x4016 || addr == 0x4017) {
            const int port = addr & 1;
            std::uint8_t bit = std::uint8_t((serial_[port] >> 15) & 1);
            if (!strobe_) serial_[port] = (serial_[port] << 1) | 1;
            return std::uint8_t((mdr_ & 0xfc) | bit | (port ? 0x1c : 0));
        }
        if (addr >= 0x4210 && addr < 0x4220) return read_cpu_reg(std::uint16_t(addr));
        if (addr >= 0x4300 && addr < 0x4380) return dma_[addr - 0x4300];
        return mdr_;
    }
    const std::int64_t off = lorom_offset(a, cart_.rom.size());
    return off >= 0 ? cart_.rom[std::size_t(off)] : mdr_;
}

void Snes::poke_a(std::uint32_t a, std::uint8_t v) {
    const std::uint32_t bank = a >> 16, addr = a & 0xffff;
    if (bank == 0x7e || bank == 0x7f) {
        wram_[a - 0x7e0000] = v;
        return;
    }
    if (!(bank & 0x40) && addr < 0x8000) {
        if (addr < 0x2000) wram_[addr] = v;
        else if (addr >= 0x2100 && addr < 0x2200) write_b(std::uint8_t(addr), v);
        else if (addr == 0x4016) {
            strobe_ = v & 1;
            if (strobe_) {
                serial_[0] = pads_[0];
                serial_[1] = pads_[1];
            }
        } else if (addr >= 0x4200 && addr < 0x4210) write_cpu_reg(std::uint16_t(addr), v);
        else if (addr >= 0x4300 && addr < 0x4380) dma_[addr - 0x4300] = v;
    }
    // ROM, and the empty lower halves of the other banks, ignore writes.
}

std::uint8_t Snes::read(std::uint32_t a) {
    advance(access_cost(a));
    mdr_ = peek_a(a);
    return mdr_;
}

void Snes::write(std::uint32_t a, std::uint8_t v) {
    advance(access_cost(a));
    mdr_ = v;
    poke_a(a, v);
}

void Snes::advance(int clocks) {
    const int mode = (nmitimen_ >> 4) & 3;
    while (clocks > 0) {
        const int step = std::min(clocks, kDotsPerLine - dot_);
        const int before = dot_;
        dot_ += step;
        master_ += std::uint64_t(step);
        clocks -= step;
        if (mode == 1 || (mode == 3 && line_ == vtime_)) {
            const int target = htime_ * 4;
            if (target >= before && target < dot_) {
                timeup_ = 0x80;
                cpu_.set_irq(true);
            }
        }
        if (dot_ >= kDotsPerLine) {
            dot_ = 0;
            if (++line_ == kLinesPerFrame) {
                line_ = 0;
                ++frame_;
                frame_done_ = true;
            }
            start_line();
        }
    }
}

void Snes::start_line() {
    if (line_ == 0) {
        rdnmi_ &= 0x7f;
        hdma_seen_ |= hdmaen_;
    }
    if (line_ == kVblankLine) {
        rdnmi_ |= 0x80;
        if (nmitimen_ & 0x80) {
            cpu_.nmi();
            ++nmi_count_;
        }
        if (nmitimen_ & 1) {
            auto_joypad();
            joy_busy_until_ = kVblankLine + 3;
        }
        if (!(ppu_w_[0] & 0x80)) oam_addr_ = oam_reload_;
    }
    if (((nmitimen_ >> 4) & 3) == 2 && line_ == vtime_) {
        timeup_ = 0x80;
        cpu_.set_irq(true);
    }
}

void Snes::auto_joypad() {
    joy_[0] = pads_[0];
    joy_[1] = pads_[1];
    joy_[2] = joy_[3] = 0;
}

// --- CPU registers ----------------------------------------------------------------------

std::uint8_t Snes::read_cpu_reg(std::uint16_t addr) {
    switch (addr) {
        case 0x4210: {
            const std::uint8_t v = std::uint8_t(rdnmi_ | 0x02 | (mdr_ & 0x70));
            rdnmi_ &= 0x7f;
            return v;
        }
        case 0x4211: {
            const std::uint8_t v = std::uint8_t(timeup_ | (mdr_ & 0x7f));
            timeup_ = 0;
            cpu_.set_irq(false);
            return v;
        }
        case 0x4212: {
            std::uint8_t v = mdr_ & 0x3e;
            if (line_ >= kVblankLine) v |= 0x80;
            if (dot_ >= kHblankStart || dot_ < 4) v |= 0x40;
            if ((nmitimen_ & 1) && line_ >= kVblankLine && line_ < joy_busy_until_) v |= 0x01;
            return v;
        }
        case 0x4213: return wrio_;
        case 0x4214: return std::uint8_t(quot_);
        case 0x4215: return std::uint8_t(quot_ >> 8);
        case 0x4216: return std::uint8_t(mult_);
        case 0x4217: return std::uint8_t(mult_ >> 8);
        default: break;
    }
    if (addr >= 0x4218) {
        const int i = addr - 0x4218;
        return std::uint8_t(joy_[i >> 1] >> ((i & 1) * 8));
    }
    return mdr_;
}

void Snes::write_cpu_reg(std::uint16_t addr, std::uint8_t v) {
    switch (addr) {
        case 0x4200:
            // Turning NMI on inside vblank, before the flag was read, takes one at once.
            if ((v & 0x80) && !(nmitimen_ & 0x80) && (rdnmi_ & 0x80)) {
                cpu_.nmi();
                ++nmi_count_;
            }
            nmitimen_ = v;
            if (!(v & 0x30)) {
                timeup_ = 0;
                cpu_.set_irq(false);
            }
            break;
        case 0x4201: wrio_ = v; break;
        case 0x4202: wrmpya_ = v; break;
        case 0x4203:
            mult_ = std::uint16_t(wrmpya_ * v);
            quot_ = v;
            break;
        case 0x4204: wrdiv_ = std::uint16_t((wrdiv_ & 0xff00) | v); break;
        case 0x4205: wrdiv_ = std::uint16_t((wrdiv_ & 0x00ff) | v << 8); break;
        case 0x4206:
            if (v == 0) {
                quot_ = 0xffff;
                mult_ = wrdiv_;
            } else {
                quot_ = std::uint16_t(wrdiv_ / v);
                mult_ = std::uint16_t(wrdiv_ % v);
            }
            break;
        case 0x4207: htime_ = std::uint16_t((htime_ & 0x100) | v); break;
        case 0x4208: htime_ = std::uint16_t((htime_ & 0x0ff) | (v & 1) << 8); break;
        case 0x4209: vtime_ = std::uint16_t((vtime_ & 0x100) | v); break;
        case 0x420a: vtime_ = std::uint16_t((vtime_ & 0x0ff) | (v & 1) << 8); break;
        case 0x420b: run_dma(v); break;
        case 0x420c:
            hdmaen_ = v;
            hdma_seen_ |= v;
            break;
        case 0x420d: memsel_ = v & 1; break;
        default: break;
    }
}

void Snes::run_dma(std::uint8_t channels) {
    if (!channels) return;
    advance(8);
    for (int c = 0; c < 8; ++c) {
        if (!(channels & (1 << c))) continue;
        std::uint8_t* r = &dma_[std::size_t(c) * 16];
        advance(8);
        const int mode = r[0] & 7;
        const bool to_a = (r[0] & 0x80) != 0, fixed = (r[0] & 0x08) != 0, down = (r[0] & 0x10) != 0;
        std::uint16_t addr = std::uint16_t(r[2] | r[3] << 8);
        std::uint32_t count = std::uint32_t(r[5] | r[6] << 8);
        if (count == 0) count = 0x10000;
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint8_t b = std::uint8_t(r[1] + kDmaPattern[mode][i % std::uint32_t(kDmaPatternLen[mode])]);
            const std::uint32_t a = std::uint32_t(r[4]) << 16 | addr;
            advance(8);
            // The A bus can't reach the B bus or the DMA registers.
            const std::uint16_t lo = std::uint16_t(a);
            const bool a_ok = (a >> 16 & 0x40) || !((lo >= 0x2100 && lo < 0x2200) || (lo >= 0x4300 && lo < 0x4380));
            if (to_a) {
                const std::uint8_t v = read_b(b);
                if (a_ok) poke_a(a, v);
            } else {
                write_b(b, a_ok ? peek_a(a) : mdr_);
            }
            if (!fixed) addr = std::uint16_t(down ? addr - 1 : addr + 1);
        }
        r[2] = std::uint8_t(addr);
        r[3] = std::uint8_t(addr >> 8);
        r[5] = r[6] = 0;
    }
}

// --- B bus: PPU, sound ports, WRAM port -------------------------------------------------

std::uint16_t Snes::vram_address() const {
    const std::uint16_t a = vram_addr_;
    switch ((vmain_ >> 2) & 3) {
        case 1: return std::uint16_t(((a & 0xff00) | (a & 0x001f) << 3 | (a >> 5 & 7)) & 0x7fff);
        case 2: return std::uint16_t(((a & 0xfe00) | (a & 0x003f) << 3 | (a >> 6 & 7)) & 0x7fff);
        case 3: return std::uint16_t(((a & 0xfc00) | (a & 0x007f) << 3 | (a >> 7 & 7)) & 0x7fff);
        default: return std::uint16_t(a & 0x7fff);
    }
}

void Snes::vram_step(bool high) {
    if (high != ((vmain_ & 0x80) != 0)) return;
    static constexpr std::uint16_t kStep[4] = {1, 32, 128, 128};
    vram_addr_ = std::uint16_t(vram_addr_ + kStep[vmain_ & 3]);
}

std::uint8_t Snes::read_b(std::uint8_t reg) {
    if (reg >= 0x40 && reg < 0x80) {
        apu_.poll();
        return apu_.to_cpu[reg & 3];
    }
    switch (reg) {
        case 0x34: case 0x35: case 0x36: {
            const std::int32_t prod = std::int32_t(std::int16_t(ppu_w16_[0x1b])) * std::int8_t(ppu_w_[0x1c]);
            return std::uint8_t(prod >> ((reg - 0x34) * 8));
        }
        case 0x37:
            hcount_latch_ = std::uint16_t(dot_ / 4);
            vcount_latch_ = std::uint16_t(line_);
            counters_latched_ = 1;
            return mdr_;
        case 0x38: {
            const std::uint8_t v = oam_addr_ < 0x200 ? oam_[oam_addr_] : oam_[0x200 + (oam_addr_ & 0x1f)];
            oam_addr_ = (oam_addr_ + 1) & 0x3ff;
            return v;
        }
        case 0x39: {
            const std::uint8_t v = std::uint8_t(vram_prefetch_);
            if (!(vmain_ & 0x80)) {
                vram_prefetch_ = vram_[vram_address()];
                vram_step(false);
            }
            return v;
        }
        case 0x3a: {
            const std::uint8_t v = std::uint8_t(vram_prefetch_ >> 8);
            if (vmain_ & 0x80) {
                vram_prefetch_ = vram_[vram_address()];
                vram_step(true);
            }
            return v;
        }
        case 0x3b: {
            std::uint8_t v = cgram_[cg_addr_];
            if (cg_addr_ & 1) v = std::uint8_t((v & 0x7f) | (mdr_ & 0x80));
            cg_addr_ = (cg_addr_ + 1) & 0x1ff;
            return v;
        }
        case 0x3c: {
            const std::uint8_t v = latch_flip_h_ ? std::uint8_t((hcount_latch_ >> 8 & 1) | (mdr_ & 0xfe))
                                                 : std::uint8_t(hcount_latch_);
            latch_flip_h_ ^= 1;
            return v;
        }
        case 0x3d: {
            const std::uint8_t v = latch_flip_v_ ? std::uint8_t((vcount_latch_ >> 8 & 1) | (mdr_ & 0xfe))
                                                 : std::uint8_t(vcount_latch_);
            latch_flip_v_ ^= 1;
            return v;
        }
        case 0x3e: return std::uint8_t(0x01 | (mdr_ & 0x10));
        case 0x3f: {
            const std::uint8_t v = std::uint8_t((counters_latched_ ? 0x40 : 0) | (mdr_ & 0x20) | 0x02);
            counters_latched_ = 0;
            latch_flip_h_ = latch_flip_v_ = 0;
            return v;
        }
        case 0x80: {
            const std::uint8_t v = wram_[wram_port_ & 0x1ffff];
            wram_port_ = (wram_port_ + 1) & 0x1ffff;
            return v;
        }
        default: return mdr_;
    }
}

void Snes::write_b(std::uint8_t reg, std::uint8_t v) {
    if (reg >= 0x40 && reg < 0x80) {
        apu_.cpu_write(reg & 3, v);
        return;
    }
    if (reg >= 0x80) {
        switch (reg) {
            case 0x80:
                wram_[wram_port_ & 0x1ffff] = v;
                wram_port_ = (wram_port_ + 1) & 0x1ffff;
                break;
            case 0x81: wram_port_ = (wram_port_ & 0x1ff00) | v; break;
            case 0x82: wram_port_ = (wram_port_ & 0x100ff) | std::uint32_t(v) << 8; break;
            case 0x83: wram_port_ = (wram_port_ & 0x0ffff) | std::uint32_t(v & 1) << 16; break;
            default: break;
        }
        return;
    }
    ppu_w_[reg] = v;
    switch (reg) {
        case 0x02:
            oam_reload_ = std::uint16_t((oam_reload_ & 0x200) | v << 1);
            oam_addr_ = oam_reload_;
            break;
        case 0x03:
            oam_reload_ = std::uint16_t((oam_reload_ & 0x1fe) | (v & 1) << 9);
            oam_addr_ = oam_reload_;
            break;
        case 0x04:
            if (oam_addr_ < 0x200) {
                if (!(oam_addr_ & 1)) oam_latch_ = v;
                else {
                    oam_[oam_addr_ - 1] = oam_latch_;
                    oam_[oam_addr_] = v;
                }
            } else {
                oam_[0x200 + (oam_addr_ & 0x1f)] = v;
            }
            oam_addr_ = (oam_addr_ + 1) & 0x3ff;
            break;
        case 0x0d: case 0x0f: case 0x11: case 0x13:  // BGn horizontal scroll
            ppu_w16_[reg] = std::uint16_t(v << 8 | (scroll_latch_ & ~7) | (ppu_w16_[reg] >> 8 & 7));
            scroll_latch_ = v;
            if (reg == 0x0d) {
                m7_hofs_ = std::uint16_t(v << 8 | mode7_latch_);
                mode7_latch_ = v;
            }
            break;
        case 0x0e: case 0x10: case 0x12: case 0x14:  // BGn vertical scroll
            ppu_w16_[reg] = std::uint16_t(v << 8 | scroll_latch_);
            scroll_latch_ = v;
            if (reg == 0x0e) {
                m7_vofs_ = std::uint16_t(v << 8 | mode7_latch_);
                mode7_latch_ = v;
            }
            break;
        case 0x15: vmain_ = v; break;
        case 0x16:
            vram_addr_ = std::uint16_t((vram_addr_ & 0xff00) | v);
            vram_prefetch_ = vram_[vram_address()];
            break;
        case 0x17:
            vram_addr_ = std::uint16_t((vram_addr_ & 0x00ff) | v << 8);
            vram_prefetch_ = vram_[vram_address()];
            break;
        case 0x18: {
            std::uint16_t& w = vram_[vram_address()];
            w = std::uint16_t((w & 0xff00) | v);
            vram_step(false);
            break;
        }
        case 0x19: {
            std::uint16_t& w = vram_[vram_address()];
            w = std::uint16_t((w & 0x00ff) | v << 8);
            vram_step(true);
            break;
        }
        case 0x1b: case 0x1c: case 0x1d: case 0x1e: case 0x1f: case 0x20:  // mode 7 matrix and centre
            ppu_w16_[reg] = std::uint16_t(v << 8 | mode7_latch_);
            mode7_latch_ = v;
            break;
        case 0x21: cg_addr_ = std::uint16_t(v << 1); break;
        case 0x22:
            if (!(cg_addr_ & 1)) cg_latch_ = v;
            else {
                cgram_[cg_addr_ - 1] = cg_latch_;
                cgram_[cg_addr_] = v & 0x7f;
            }
            cg_addr_ = (cg_addr_ + 1) & 0x1ff;
            break;
        default: break;
    }
}

} // namespace offroad::snes
