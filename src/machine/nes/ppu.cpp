#include "machine/nes/ppu.h"

namespace offroad::nes {

void Ppu::reset() {
    ctrl_ = mask_ = 0;
    second_write_ = 0;
    buffer_ = 0;
    t_ = 0;
    fine_x_ = 0;
    odd_ = 0;
}

std::uint8_t Ppu::bus_read(std::uint16_t a) const {
    a &= 0x3fff;
    if (a < 0x2000) return chr[a & 0x1fff];
    return vram[screen_ | (a & 0x3ff)];
}

void Ppu::bus_write(std::uint16_t a, std::uint8_t v) {
    a &= 0x3fff;
    if (a < 0x2000) chr[a & 0x1fff] = v;
    else if (a < 0x3f00) vram[screen_ | (a & 0x3ff)] = v;
    else palette[(a & 0x13) == 0x10 ? a & 0x0f : a & 0x1f] = v & 0x3f;
}

std::uint8_t Ppu::read(int reg) {
    switch (reg & 7) {
    case 2:
        bus_ = std::uint8_t((status_ & 0xe0) | (bus_ & 0x1f));
        status_ &= 0x7f;
        second_write_ = 0;
        // A read on the very dot the flag would come up sees it down, and it stays down.
        if (line_ == kVblankLine && dot_ == 1) hide_vblank_ = 1;
        break;
    case 4:
        bus_ = oam[oam_addr_];
        break;
    case 7: {
        const std::uint16_t a = v_ & 0x3fff;
        if (a >= 0x3f00) {
            bus_ = std::uint8_t((pal(a) & ((mask_ & 1) ? 0x30 : 0x3f)) | (bus_ & 0xc0));
            buffer_ = bus_read(a);  // the nametable under the palette
        } else {
            bus_ = buffer_;
            buffer_ = bus_read(a);
        }
        if (rendering() && (line_ < 240 || line_ == 261)) {
            increment_x();
            increment_y();
        } else {
            v_ = std::uint16_t((v_ + ((ctrl_ & 4) ? 32 : 1)) & 0x7fff);
        }
        break;
    }
    default:
        break;  // write-only: what is left on the bus
    }
    return bus_;
}

void Ppu::write(int reg, std::uint8_t v) {
    bus_ = v;
    switch (reg & 7) {
    case 0:
        ctrl_ = v;
        t_ = std::uint16_t((t_ & ~0x0c00) | (v & 3) << 10);
        break;
    case 1:
        mask_ = v;
        break;
    case 3:
        oam_addr_ = v;
        break;
    case 4:
        write_oam(v);
        break;
    case 5:
        if (!second_write_) {
            t_ = std::uint16_t((t_ & ~0x001f) | v >> 3);
            fine_x_ = v & 7;
        } else {
            t_ = std::uint16_t((t_ & ~0x73e0) | (v & 7) << 12 | (v & 0xf8) << 2);
        }
        second_write_ ^= 1;
        break;
    case 6:
        if (!second_write_) {
            t_ = std::uint16_t((t_ & 0x00ff) | (v & 0x3f) << 8);
        } else {
            t_ = std::uint16_t((t_ & 0x7f00) | v);
            v_ = t_;
        }
        second_write_ ^= 1;
        break;
    case 7:
        bus_write(v_, v);
        if (rendering() && (line_ < 240 || line_ == 261)) {
            increment_x();
            increment_y();
        } else {
            v_ = std::uint16_t((v_ + ((ctrl_ & 4) ? 32 : 1)) & 0x7fff);
        }
        break;
    default:
        break;
    }
}

void Ppu::increment_x() {
    if ((v_ & 0x1f) == 31) v_ = std::uint16_t((v_ & ~0x1f) ^ 0x0400);
    else ++v_;
}

void Ppu::increment_y() {
    if ((v_ & 0x7000) != 0x7000) {
        v_ += 0x1000;
        return;
    }
    v_ &= 0x0fff;
    int row = (v_ >> 5) & 31;
    if (row == 29) {
        row = 0;
        v_ ^= 0x0800;
    } else {
        row = (row + 1) & 31;  // from 31 it wraps without changing nametable
    }
    v_ = std::uint16_t((v_ & ~0x03e0) | row << 5);
}

void Ppu::load_shifters() {
    shifters_ = (shifters_ & 0xff00ff00ff00ff00ull) | next_lo_ | std::uint64_t(next_hi_) << 16 |
                ((next_attr_ & 1) ? 0xffull << 32 : 0) | ((next_attr_ & 2) ? 0xffull << 48 : 0);
}

void Ppu::clear_sprites() {
    if (any_sprites_) sprite_line_.fill(0);
    any_sprites_ = 0;
}

// The background's part of a dot: a tile takes eight, in four fetches of two.
void Ppu::fetch_background() {
    if (dot_ != 1 && dot_ != 321) shift();
    const std::uint16_t row = std::uint16_t(((ctrl_ & 0x10) << 8) | next_tile_ << 4 | (v_ >> 12 & 7));
    switch ((dot_ - 1) & 7) {
    case 0:
        if (dot_ != 1 && dot_ != 321) load_shifters();
        next_tile_ = bus_read(std::uint16_t(0x2000 | (v_ & 0x0fff)));
        break;
    case 2: {
        const std::uint8_t a = bus_read(std::uint16_t(0x23c0 | (v_ & 0x0c00) | (v_ >> 4 & 0x38) | (v_ >> 2 & 7)));
        next_attr_ = a >> ((v_ >> 4 & 4) | (v_ & 2)) & 3;
        break;
    }
    case 4: next_lo_ = bus_read(row); break;
    case 6: next_hi_ = bus_read(std::uint16_t(row | 8)); break;
    case 7: increment_x(); break;
    default: break;
    }
}

namespace {
constexpr std::array<std::uint8_t, 256> flipped_bytes() {
    std::array<std::uint8_t, 256> t{};
    for (int i = 0; i < 256; ++i)
        for (int b = 0; b < 8; ++b)
            if (i >> b & 1) t[std::size_t(i)] |= std::uint8_t(0x80 >> b);
    return t;
}
constexpr auto kFlipped = flipped_bytes();
} // namespace

// The first eight sprites in the table that touch the line, with their row of pixels. The
// chip does this over dots 65-320 of the line before; here it is all done at dot 257.
void Ppu::find_sprites(int next_line) {
    clear_sprites();
    int count = 0;
    const int height = (ctrl_ & 0x20) ? 16 : 8;
    for (int i = 0; i < 64; ++i) {
        const std::uint8_t* s = &oam[std::size_t(i) * 4];
        int row = next_line - 1 - s[0];  // the table holds the line before the sprite's first
        if (row < 0 || row >= height) continue;
        if (count == 8) {
            status_ |= 0x20;
            break;
        }
        if (s[2] & 0x80) row = height - 1 - row;
        std::uint16_t a;
        if (height == 16) a = std::uint16_t((s[1] & 1) << 12 | (s[1] & 0xfe) << 4 | (row & 8) << 1 | (row & 7));
        else a = std::uint16_t((ctrl_ & 8) << 9 | s[1] << 4 | row);
        std::uint8_t lo = chr[a], hi = chr[a | 8];
        if (s[2] & 0x40) {
            lo = kFlipped[lo];
            hi = kFlipped[hi];
        }
        ++count;
        any_sprites_ = 1;
        for (int x = s[3], bit = 7; bit >= 0 && x < kScreenWidth; ++x, --bit) {
            const int c = (lo >> bit & 1) | (hi >> bit & 1) << 1;
            std::uint8_t& to = sprite_line_[std::size_t(x)];
            if (c && !to)  // the first in the table wins, even behind the background
                to = std::uint8_t(0x10 | (s[2] & 3) << 2 | c | (s[2] & 0x20 ? kBehind : 0) | (i == 0 ? kSprite0 : 0));
        }
    }
}

void Ppu::draw_pixel() {
    const int x = dot_ - 1;
    std::uint8_t entry = 0;
    if (!rendering()) {
        // Nothing drawn: the backdrop, or the palette entry the address points at.
        if ((v_ & 0x3f00) == 0x3f00) entry = std::uint8_t(v_ & 0x1f);
    } else {
        std::uint8_t back = 0;
        if ((mask_ & 0x08) && (x >= 8 || (mask_ & 0x02))) {
            const std::uint64_t b = shifters_ >> (15 - fine_x_);
            const unsigned c = unsigned(b & 1) | unsigned(b >> 15 & 2);
            if (c) back = std::uint8_t(c | unsigned(b >> 30 & 4) | unsigned(b >> 45 & 8));
        }
        entry = back;
        const std::uint8_t sprite = sprite_line_[std::size_t(x)];
        if (sprite && (mask_ & 0x10) && (x >= 8 || (mask_ & 0x04))) {
            if ((sprite & kSprite0) && back && x != 255) status_ |= 0x40;
            if (!back || !(sprite & kBehind)) entry = sprite & 0x1f;
        }
    }
    const int colour = pal(entry) & ((mask_ & 1) ? 0x30 : 0x3f);
    frame_[std::size_t(line_) * kScreenWidth + std::size_t(x)] = std::uint16_t(colour | (mask_ >> 5) << 6);
}

void Ppu::tick() {
    const bool before = line_ == kLinesPerFrame - 1;  // the line before the picture: fetches, draws nothing
    if (line_ < kScreenHeight || before) {
        if (rendering()) {
            if ((dot_ >= 1 && dot_ <= 256) || (dot_ >= 321 && dot_ <= 336)) {
                fetch_background();
            } else if (dot_ == 337 || dot_ == 257) {
                shift();
                load_shifters();
            }
            if (dot_ == 256) {
                increment_y();
            } else if (dot_ == 257) {
                v_ = std::uint16_t((v_ & ~0x041f) | (t_ & 0x041f));
                oam_addr_ = 0;
                if (before) clear_sprites();  // no sprite can be on the first line
                else find_sprites(line_ + 1);
            } else if (before && dot_ >= 280 && dot_ <= 304) {
                v_ = std::uint16_t((v_ & ~0x7be0) | (t_ & 0x7be0));
            }
        } else if (dot_ == 257) {
            clear_sprites();
        }
        if (!before && dot_ >= 1 && dot_ <= 256) draw_pixel();
    }
    if (dot_ == 1) {
        if (line_ == kVblankLine) {
            if (!hide_vblank_) status_ |= 0x80;
            hide_vblank_ = 0;
        } else if (before) {
            status_ &= 0x1f;
        }
    }
    // With the picture on, every other frame is a dot shorter.
    if (before && dot_ == 339 && odd_ && rendering()) ++dot_;
    if (++dot_ < kDotsPerLine) return;
    dot_ = 0;
    ++line_;
    if (line_ == kScreenHeight) ++frames_;
    if (line_ == kLinesPerFrame) {
        line_ = 0;
        odd_ ^= 1;
    }
}

void Ppu::serialize(StateIO& st) {
    st.mark(state_tag("NPPU"));
    st.io(chr, vram, palette, oam, ctrl_, mask_, status_, oam_addr_, v_, t_, fine_x_, second_write_, buffer_, bus_,
          screen_, line_, dot_, frames_, odd_, hide_vblank_);
    st.io(shifters_, next_tile_, next_attr_, next_lo_, next_hi_, sprite_line_, any_sprites_, frame_);
}

} // namespace offroad::nes
