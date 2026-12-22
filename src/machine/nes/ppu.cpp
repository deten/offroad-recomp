#include "machine/nes/ppu.h"

#include <algorithm>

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
    if (a < 0x2000 || a >= 0x3f00) refs_old_ = true;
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
        mask_ = pal_ ? std::uint8_t((v & 0x9f) | (v & 0x20) << 1 | (v & 0x40) >> 1) : v;
        refs_old_ = true;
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
    tile_old_ = tile_new_;
    tile_new_ = tile_next_;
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
    case 4:
        next_lo_ = bus_read(row);
        tile_next_ = std::uint32_t(row >> 4) << 9 | std::uint32_t(next_attr_) << 6 | (row & 7u) << 3;
        break;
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
            if (c && !to) {  // the first in the table wins, even behind the background
                to = std::uint8_t(0x10 | (s[2] & 3) << 2 | c | (s[2] & 0x20 ? kBehind : 0) | (i == 0 ? kSprite0 : 0));
                const int column = (s[2] & 0x40) ? bit : 7 - bit;
                sprite_tile_[std::size_t(x)] = std::uint32_t(a >> 4) << 9 | (4u | (s[2] & 3u)) << 6 | (a & 7u) << 3 | unsigned(column) |
                                               (s[2] & 0x40u) << 12 | (s[2] & 0x80u) << 12;
            }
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
        if (record_) note_pixel(x, (mask_ & 0x08) && (x >= 8 || (mask_ & 0x02)), (entry & 0x10) != 0);
    }
    const int colour = pal(entry) & ((mask_ & 1) ? 0x30 : 0x3f);
    frame_[std::size_t(line_) * kScreenWidth + std::size_t(x)] = std::uint16_t(colour | (mask_ >> 5) << 6);
}

void Ppu::sprite_pixels(int i, std::uint16_t* out64) const {
    const std::uint8_t* s = &oam[std::size_t(i & 63) * 4];
    const unsigned tile = ((ctrl_ & 0x08) ? 0x1000u : 0u) | unsigned(s[1]) << 4;
    const std::uint8_t keep = (mask_ & 1) ? 0x30 : 0x3f;
    const std::uint16_t tint = std::uint16_t((mask_ >> 5) << 6);
    for (unsigned y = 0; y < 8; ++y) {
        const unsigned row = (s[2] & 0x80) ? 7 - y : y;
        const unsigned lo = chr[tile | row], hi = chr[tile | 8 | row];
        for (unsigned x = 0; x < 8; ++x) {
            const unsigned bit = (s[2] & 0x40) ? x : 7 - x;
            const unsigned c = (lo >> bit & 1) | (hi >> bit & 1) << 1;
            out64[y * 8 + x] = c ? std::uint16_t(0x8000 | (pal(std::uint16_t(0x10 | (s[2] & 3) << 2 | c)) & keep) | tint) : std::uint16_t(0);
        }
    }
}

void Ppu::record_tiles(const std::array<std::uint32_t, 512>* colours) {
    if (record_ == colours) return;
    record_ = colours;
    recording_ = nullptr;
    recorded_ = nullptr;
}

// The tile's number in the picture's record: its patterns and colours as they are now.
std::uint32_t Ppu::tile_ref(unsigned tile, unsigned pal) {
    if (refs_old_) {
        refs_.fill(0);
        refs_old_ = false;
    }
    std::uint32_t& n = refs_[tile * 8 + pal];
    if (n) return n;
    PixelTiles::Ref r;
    const std::uint8_t keep = (mask_ & 1) ? 0x30 : 0x3f;
    std::uint32_t colours[4];
    for (unsigned c = 0; c < 4; ++c)
        colours[c] = (*record_)[std::size_t((this->pal(std::uint16_t(c ? pal << 2 | c : 0)) & keep) | (mask_ >> 5) << 6)];
    const unsigned first = pal < 4 ? 0 : 1;
    std::uint64_t h = 1469598103934665603ull;  // FNV-1a over the 64 colour numbers
    for (unsigned y = 0; y < 8; ++y) {
        const unsigned lo = chr[tile << 4 | y], hi = chr[tile << 4 | 8 | y];
        for (unsigned x = 0; x < 8; ++x) {
            const unsigned c = (lo >> (7 - x) & 1) | (hi >> (7 - x) & 1) << 1;
            h = (h ^ c) * 1099511628211ull;
            r.argb[y * 8 + x] = c >= first ? 0xff000000u | colours[c] : 0;
        }
    }
    r.tile = h;
    std::uint32_t h2 = 2166136261u;  // and over the colours' red, green and blue bytes
    for (unsigned c = first; c < 4; ++c)
        for (int b = 16; b >= 0; b -= 8) h2 = (h2 ^ ((colours[c] >> b) & 0xff)) * 16777619u;
    r.colours = h2;
    n = std::uint32_t(recording_->refs.size());
    recording_->refs.push_back(r);
    return n;
}

// The tile pixel x shows: a sprite's, or the background's where that is on (its colour 0 too).
// The shift registers hold two tiles: the older one's pixels leave first, from fine x on.
void Ppu::note_pixel(int x, bool background, bool sprite) {
    if (!recording_) {
        recording_ = std::make_shared<PixelTiles>();
        recording_->refs.resize(1);
        recording_->pixel.assign(std::size_t(kScreenWidth) * kScreenHeight, 0);
        recording_->bright.assign(kScreenHeight, 15);
        refs_old_ = true;
    }
    std::uint32_t t;
    if (sprite) {
        t = sprite_tile_[std::size_t(x)];
    } else if (background) {
        const unsigned at = unsigned(x & 7) + fine_x_;
        t = (at < 8 ? tile_old_ : tile_new_) | (at & 7);
    } else {
        return;
    }
    recording_->pixel[std::size_t(line_) * kScreenWidth + std::size_t(x)] =
        tile_ref(t >> 9 & 511, t >> 6 & 7) << 8 | (t >> 18 & 1) << 7 | (t >> 19 & 1) << 6 | (t & 63);
}

void Ppu::tick() {
    const bool before = line_ == lines_ - 1;  // the line before the picture: fetches, draws nothing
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
    if (before && dot_ == 339 && odd_ && rendering() && !pal_) ++dot_;
    if (++dot_ < kDotsPerLine) return;
    dot_ = 0;
    ++line_;
    if (line_ == kScreenHeight) {
        ++frames_;
        picture_done = true;
        if (record_) {
            recorded_ = std::move(recording_);
            recording_ = nullptr;
        }
    }
    if (line_ == lines_) {
        line_ = 0;
        odd_ ^= 1;
    }
}

// Eight dots on a line of the picture, or the one before it: a whole tile's fetches and the
// eight pixels drawn meanwhile. Not for the first tile, whose left edge can be hidden.
void Ppu::run_tile() {
    shift();
    load_shifters();
    next_tile_ = bus_read(std::uint16_t(0x2000 | (v_ & 0x0fff)));
    const std::uint8_t a = bus_read(std::uint16_t(0x23c0 | (v_ & 0x0c00) | (v_ >> 4 & 0x38) | (v_ >> 2 & 7)));
    next_attr_ = a >> ((v_ >> 4 & 4) | (v_ & 2)) & 3;
    const std::uint16_t row = std::uint16_t(((ctrl_ & 0x10) << 8) | next_tile_ << 4 | (v_ >> 12 & 7));
    next_lo_ = bus_read(row);
    next_hi_ = bus_read(std::uint16_t(row | 8));
    tile_next_ = std::uint32_t(row >> 4) << 9 | std::uint32_t(next_attr_) << 6 | (row & 7u) << 3;
    increment_x();
    if (line_ < kScreenHeight) {
        const std::size_t x = std::size_t(dot_) - 1;
        std::uint16_t* to = &frame_[std::size_t(line_) * kScreenWidth + x];
        const std::uint16_t tint = std::uint16_t((mask_ >> 5) << 6);
        const std::uint8_t keep = (mask_ & 1) ? 0x30 : 0x3f;
        const bool sprites = any_sprites_ && (mask_ & 0x10);
        std::uint64_t b = (mask_ & 0x08) ? shifters_ >> (8 - fine_x_) : 0;  // the last pixel's bits lowest
        std::array<std::uint8_t, 8> back;
        for (std::size_t i = 8; i-- > 0; b >>= 1) {
            const unsigned c = unsigned(b & 1) | unsigned(b >> 15 & 2);
            back[i] = c ? std::uint8_t(c | unsigned(b >> 30 & 4) | unsigned(b >> 45 & 8)) : std::uint8_t(0);
        }
        for (std::size_t i = 0; i < 8; ++i) {
            std::uint8_t entry = back[i];
            if (sprites) {
                const std::uint8_t sprite = sprite_line_[x + i];
                if (sprite) {
                    if ((sprite & kSprite0) && back[i] && x + i != 255) status_ |= 0x40;
                    if (!back[i] || !(sprite & kBehind)) entry = sprite & 0x1f;
                }
            }
            to[i] = std::uint16_t((pal(entry) & keep) | tint);
            if (record_) note_pixel(int(x + i), (mask_ & 0x08) != 0, (entry & 0x10) != 0);
        }
    }
    shifters_ = shifters_ << 7 & 0xff80ff80ff80ff80ull;
    dot_ += 8;
    if (dot_ == 257) increment_y();
}

void Ppu::run(std::uint32_t n) {
    // Dots up to, not including, `dot` on this line at which nothing happens.
    auto skip_to = [&](int dot) {
        const int k = int(std::min(n, std::uint32_t(dot - dot_)));
        dot_ += k;
        n -= std::uint32_t(k);
    };
    while (n) {
        const bool before = line_ == lines_ - 1;
        if (line_ >= kScreenHeight && !before) {  // the vertical blank: only its flag, at dot 1
            if ((line_ != kVblankLine || dot_ > 1) && dot_ < kDotsPerLine - 1) {
                skip_to(kDotsPerLine - 1);
                continue;
            }
        } else if (rendering()) {
            if (n >= 8 && dot_ > 8 && dot_ <= 249 && (dot_ & 7) == 1) {
                run_tile();
                n -= 8;
                continue;
            }
            // The sprites' fetches, done already; but the line before the picture resets the
            // scroll in the middle of them.
            if (dot_ > 257 && dot_ < 280) {
                skip_to(280);
                continue;
            }
            if (dot_ >= 280 && dot_ < 321 && (!before || dot_ > 304)) {
                skip_to(321);
                continue;
            }
        } else if (!before) {
            if (dot_ >= 1 && dot_ <= 256) {  // the same colour all along
                const int from = dot_;
                draw_pixel();
                const std::uint16_t c = frame_[std::size_t(line_) * kScreenWidth + std::size_t(from) - 1];
                skip_to(257);
                std::fill_n(&frame_[std::size_t(line_) * kScreenWidth + std::size_t(from) - 1], dot_ - from, c);
                continue;
            }
            if (dot_ > 257 && dot_ < kDotsPerLine - 1) {
                skip_to(kDotsPerLine - 1);
                continue;
            }
        }
        tick();
        --n;
    }
}

std::uint32_t Ppu::until_event() const {
    constexpr int kDone = kScreenHeight * kDotsPerLine - 1, kFlagUp = kVblankLine * kDotsPerLine + 1;
    const int flag_down = (lines_ - 1) * kDotsPerLine + 1;
    const int at = line_ * kDotsPerLine + dot_;
    if (at <= kDone) return std::uint32_t(kDone - at + 1);
    if (at <= kFlagUp) return std::uint32_t(kFlagUp - at + 1);
    if (at <= flag_down) return std::uint32_t(flag_down - at + 1);
    return std::uint32_t(lines_ * kDotsPerLine + kDone - at);  // the frame may be a dot short
}

void Ppu::serialize(StateIO& st) {
    st.mark(state_tag("NPPU"));
    st.io(chr, vram, palette, oam, ctrl_, mask_, status_, oam_addr_, v_, t_, fine_x_, second_write_, buffer_, bus_,
          screen_, line_, dot_, frames_, odd_, hide_vblank_);
    st.io(shifters_, next_tile_, next_attr_, next_lo_, next_hi_, sprite_line_, any_sprites_, frame_);
    if (st.loading()) {
        unsigned colours = 0;
        for (const std::uint16_t c : frame_) colours |= c;
        st.check((screen_ & ~0x400) == 0 && line_ >= 0 && line_ < lines_ && dot_ >= 0 && dot_ < kDotsPerLine &&
                 v_ <= 0x7fff && t_ <= 0x7fff && fine_x_ <= 7 && next_attr_ <= 3 && colours < 512 &&
                 (second_write_ | odd_ | hide_vblank_ | any_sprites_) <= 1);
        for (const std::uint8_t c : palette) st.check(c <= 0x3f);
  // another picture than the one recorded
        recording_ = nullptr;
        recorded_ = nullptr;
    }
}

} // namespace offroad::nes
