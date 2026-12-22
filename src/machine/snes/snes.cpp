#include "machine/snes/snes.h"

#include "recomp/w65816_runtime.h"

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

// DMA's side of the A bus can't reach the B bus or the registers that start and set up DMA.
bool dma_reaches(std::uint32_t a) {
    const std::uint32_t lo = a & 0xffff;
    return (a >> 16 & 0x40) || !((lo >= 0x2100 && lo < 0x2200) || (lo >= 0x4300 && lo < 0x4380) || lo == 0x420b || lo == 0x420c);
}
constexpr int kHblankStart = 274 * 4;
constexpr int kHdmaDot = 1104;  // HDMA runs as each visible line's drawing ends
} // namespace

// --- machine ----------------------------------------------------------------------------

Snes::Snes(Cartridge cart) : cart_(std::move(cart)) {
    bus_.ctx = this;
    bus_.read = &Snes::bus_read;
    bus_.write = &Snes::bus_write;
    bus_.io = &Snes::bus_io;
    bus_.fetch = &Snes::bus_fetch;
    cpu_.bus = &bus_;
    if (cart_.header.pal()) {
        master_hz_ = kPalMasterHz;
        lines_ = kPalLinesPerFrame;
        ppu_.set_pal(true);
    }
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
    apu_.reset();
    cpu_.set_irq(false);
    cpu_.reset();
}

void Snes::run_frame() {
    frame_done_ = false;
    if (runtime_) runtime_->run(cpu_, &frame_done_);
    else if (step_hook)
        while (!frame_done_) {
            step_hook(hook_ctx, cpu_);
            cpu_.step();
        }
    else while (!frame_done_) cpu_.step();
    sync_apu();
}

// The sound unit runs on its own clock (1.024 MHz); it catches up whenever the CPU touches
// its ports, and at the end of each frame.
void Snes::sync_apu() { apu_.run_until(apu_time()); }

std::uint64_t Snes::apu_time() const {
    const std::uint64_t whole = master_ / master_hz_, part = master_ % master_hz_;
    return whole * Apu::kClockHz + part * Apu::kClockHz / master_hz_;
}

void Snes::serialize(StateIO& st) {
    st.mark(state_tag("SNS1"));
    cpu_.serialize(st);
    st.io(wram_, wram_port_, mult_, quot_, wrmpya_, wrdiv_, nmitimen_, wrio_, memsel_, hdmaen_, htime_, vtime_,
          rdnmi_, timeup_, dma_, hdma_active_, hdma_transfer_, pads_, joy_, serial_, strobe_, mdr_);
    st.io(master_, line_, dot_, frame_, frame_done_, nmi_count_, hdma_seen_, joy_busy_until_);
    ppu_.serialize(st);
    apu_.serialize(st);
    if (!st.loading() || !st.ok()) return;
    st.check(line_ >= 0 && line_ < lines_ && dot_ >= 0 && dot_ < kDotsPerLine && master_ < kStateMaxClock &&
             wram_port_ < wram_.size() && htime_ <= 0x1ff && vtime_ <= 0x1ff && strobe_ <= 1 && memsel_ <= 1);
    // The sound unit is caught up at the end of every frame; far behind, it would have it all to
    // run at once.
    if (st.ok()) st.check(clock_near(apu_.cycle(), apu_time(), Apu::kClockHz / 20));
}

std::uint8_t Snes::bus_read(void* ctx, std::uint32_t a) { return static_cast<Snes*>(ctx)->read(a); }
void Snes::bus_write(void* ctx, std::uint32_t a, std::uint8_t v) { static_cast<Snes*>(ctx)->write(a, v); }
void Snes::bus_io(void* ctx) { static_cast<Snes*>(ctx)->advance(kIoClocks); }
// Compiled code runs from ROM in a bank's upper half, where every byte costs the same, and
// reading code has no effect but its time and the open bus. One advance over all of them
// passes the same points in the line (HDMA, the H/V IRQ, the line's end) as one per byte.
void Snes::bus_fetch(void* ctx, std::uint32_t a, std::uint32_t count, std::uint8_t last) {
    auto* s = static_cast<Snes*>(ctx);
    s->advance(s->access_cost(a) * int(count));
    s->mdr_ = last;
}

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
    if (wram_write_hook) {
        const std::uint32_t bank = (a >> 16) & 0xff, off = a & 0xffff;
        if (bank == 0x7e || bank == 0x7f) wram_write_hook(hook_ctx, ((bank & 1) << 16) | off, v, cpu_);
        else if ((bank < 0x40 || (bank >= 0x80 && bank < 0xc0)) && off < 0x2000) wram_write_hook(hook_ctx, off, v, cpu_);
    }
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
        if (before < kHdmaDot && dot_ >= kHdmaDot && line_ <= kScreenHeight && (hdma_active_ & hdmaen_))
            clocks += hdma_line();
        if (mode == 1 || (mode == 3 && line_ == vtime_)) {
            const int target = htime_ * 4;
            if (target >= before && target < dot_) {
                timeup_ = 0x80;
                cpu_.set_irq(true);
            }
        }
        if (dot_ >= kDotsPerLine) {
            dot_ = 0;
            if (++line_ == lines_) {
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
        hdma_start_frame();
    }
    if (line_ >= 1 && line_ <= kScreenHeight) ppu_.render_line(line_);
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
        ppu_.vblank_start();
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

// --- HDMA -------------------------------------------------------------------------------
// Each channel walks a table of (line count, data) entries, writing a few bytes to a PPU
// register on each line: the usual way to change scrolling or colours down the screen.

void Snes::hdma_load(int c) {
    std::uint8_t* r = &dma_[std::size_t(c) * 16];
    std::uint16_t addr = std::uint16_t(r[8] | r[9] << 8);
    const std::uint32_t bank = std::uint32_t(r[4]) << 16;
    r[10] = peek_a(bank | addr);
    addr = std::uint16_t(addr + 1);
    if (r[0] & 0x40) {  // indirect: the table holds pointers to the data
        r[5] = peek_a(bank | addr);
        r[6] = peek_a(bank | std::uint16_t(addr + 1));
        addr = std::uint16_t(addr + 2);
    }
    r[8] = std::uint8_t(addr);
    r[9] = std::uint8_t(addr >> 8);
    if (r[10] == 0) hdma_active_ &= std::uint8_t(~(1 << c));
    hdma_transfer_ |= std::uint8_t(1 << c);
}

void Snes::hdma_start_frame() {
    hdma_active_ = 0;
    hdma_transfer_ = 0;
    for (int c = 0; c < 8; ++c) {
        if (!(hdmaen_ & (1 << c))) continue;
        std::uint8_t* r = &dma_[std::size_t(c) * 16];
        r[8] = r[2];
        r[9] = r[3];
        hdma_active_ |= std::uint8_t(1 << c);
        hdma_load(c);
    }
}

int Snes::hdma_line() {
    int clocks = 18;
    for (int c = 0; c < 8; ++c) {
        const std::uint8_t bit = std::uint8_t(1 << c);
        if (!(hdma_active_ & hdmaen_ & bit)) continue;
        std::uint8_t* r = &dma_[std::size_t(c) * 16];
        clocks += 8;
        if (hdma_transfer_ & bit) {
            const int mode = r[0] & 7;
            const bool indirect = (r[0] & 0x40) != 0;
            for (int i = 0; i < kDmaPatternLen[mode]; ++i) {
                std::uint32_t a;
                if (indirect) {
                    const std::uint16_t p = std::uint16_t(r[5] | r[6] << 8);
                    a = std::uint32_t(r[7]) << 16 | p;
                    r[5] = std::uint8_t(p + 1);
                    r[6] = std::uint8_t((p + 1) >> 8);
                } else {
                    const std::uint16_t p = std::uint16_t(r[8] | r[9] << 8);
                    a = std::uint32_t(r[4]) << 16 | p;
                    r[8] = std::uint8_t(p + 1);
                    r[9] = std::uint8_t((p + 1) >> 8);
                }
                const std::uint8_t b = std::uint8_t(r[1] + kDmaPattern[mode][i]);
                const bool a_ok = dma_reaches(a);
                if (r[0] & 0x80) {
                    const std::uint8_t v = read_b(b);
                    if (a_ok) poke_a(a, v);
                } else {
                    write_b(b, a_ok ? peek_a(a) : mdr_);
                }
                clocks += 8;
            }
        }
        r[10] = std::uint8_t(r[10] - 1);
        if (r[10] & 0x80) hdma_transfer_ |= bit;  // repeat: every line of the entry
        else hdma_transfer_ &= std::uint8_t(~bit);
        if ((r[10] & 0x7f) == 0) {
            hdma_load(c);
            clocks += (r[0] & 0x40) ? 24 : 8;
        }
    }
    return clocks;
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
            const bool a_ok = dma_reaches(a);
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

std::uint8_t Snes::read_b(std::uint8_t reg) {
    if (reg < 0x40) return ppu_.read(reg, mdr_, line_, dot_);
    if (reg < 0x80) {
        sync_apu();
        return apu_.cpu_read(reg & 3);
    }
    if (reg == 0x80) {
        const std::uint8_t v = wram_[wram_port_ & 0x1ffff];
        wram_port_ = (wram_port_ + 1) & 0x1ffff;
        return v;
    }
    return mdr_;
}

void Snes::write_b(std::uint8_t reg, std::uint8_t v) {
    if (reg < 0x40) {
        ppu_.write(reg, v);
        return;
    }
    if (reg < 0x80) {
        sync_apu();
        apu_.cpu_write(reg & 3, v);
        return;
    }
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
}

} // namespace offroad::snes
