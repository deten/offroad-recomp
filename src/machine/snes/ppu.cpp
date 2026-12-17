#include "machine/snes/ppu.h"

#include <algorithm>

namespace offroad::snes {

namespace {

// Which layers each background mode has, and their bits per pixel.
constexpr int kBpp[8][4] = {
    {2, 2, 2, 2}, {4, 4, 2, 0}, {4, 4, 0, 0}, {8, 4, 0, 0},
    {8, 2, 0, 0}, {4, 2, 0, 0}, {4, 0, 0, 0}, {0, 0, 0, 0},
};

// Layers front to back, per mode: BG n priority p is n*4+p (n 0-3), sprites of priority p
// are 16+p. The first gets the highest rank.
constexpr int kOrderMode0[] = {19, 1, 5, 18, 0, 4, 17, 9, 13, 16, 8, 12, -1};
constexpr int kOrderMode1[] = {19, 1, 5, 18, 0, 4, 17, 9, 16, 8, -1};
constexpr int kOrderMode1Bg3[] = {9, 19, 1, 5, 18, 0, 4, 17, 16, 8, -1};
constexpr int kOrderMode2to5[] = {19, 1, 18, 5, 17, 0, 16, 4, -1};
constexpr int kOrderMode6[] = {19, 1, 18, 17, 0, 16, -1};
constexpr int kOrderMode7[] = {19, 18, 5, 17, 0, 1, 16, 4, -1};

constexpr std::uint8_t kSpriteSizes[8][2][2] = {
    {{8, 8}, {16, 16}},   {{8, 8}, {32, 32}},   {{8, 8}, {64, 64}},   {{16, 16}, {32, 32}},
    {{16, 16}, {64, 64}}, {{32, 32}, {64, 64}}, {{16, 32}, {32, 64}}, {{16, 32}, {32, 32}},
};

int sign13(std::uint16_t v) { return (v & 0x1000) ? int(v | ~0x1fff) : int(v & 0x1fff); }

// A plane byte spread out to one bit per pixel: byte i of the result is bit 7-i of b.
struct Spread {
    std::uint64_t v[256];
    constexpr Spread() : v() {
        for (int b = 0; b < 256; ++b)
            for (int i = 0; i < 8; ++i)
                if (b & (0x80 >> i)) v[b] |= std::uint64_t(1) << (i * 8);
    }
};
constexpr Spread kSpread;

// A 15-bit colour at full brightness, as the frame stores it (8 bits a channel).
struct Rgb {
    std::uint32_t v[0x8000];
    constexpr Rgb() : v() {
        for (int c = 0; c < 0x8000; ++c) {
            const int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
            v[c] = std::uint32_t((r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2));
        }
    }
};
const Rgb kRgb;

// One row of a tile, as colour numbers (0 is transparent), pixel i in out[i].
void decode_row(const std::array<std::uint16_t, 0x8000>& vram, std::uint32_t word, int bpp, std::uint8_t out[8]) {
    std::uint64_t c = 0;
    for (int p = 0; p < bpp / 2; ++p) {
        const std::uint16_t plane = vram[(word + std::uint32_t(p) * 8) & 0x7fff];
        c |= kSpread.v[plane & 0xff] << (p * 2);
        c |= kSpread.v[plane >> 8] << (p * 2 + 1);
    }
    for (int i = 0; i < 8; ++i) out[i] = std::uint8_t(c >> (i * 8));
}

} // namespace

// --- ports ------------------------------------------------------------------------------

std::uint16_t Ppu::vram_address() const {
    const std::uint16_t a = vram_addr_;
    switch ((reg[0x15] >> 2) & 3) {
        case 1: return std::uint16_t(((a & 0xff00) | (a & 0x001f) << 3 | (a >> 5 & 7)) & 0x7fff);
        case 2: return std::uint16_t(((a & 0xfe00) | (a & 0x003f) << 3 | (a >> 6 & 7)) & 0x7fff);
        case 3: return std::uint16_t(((a & 0xfc00) | (a & 0x007f) << 3 | (a >> 7 & 7)) & 0x7fff);
        default: return std::uint16_t(a & 0x7fff);
    }
}

void Ppu::vram_step(bool high) {
    if (high != ((reg[0x15] & 0x80) != 0)) return;
    static constexpr std::uint16_t kStep[4] = {1, 32, 128, 128};
    vram_addr_ = std::uint16_t(vram_addr_ + kStep[reg[0x15] & 3]);
}

void Ppu::vblank_start() {
    if (!(reg[0] & 0x80)) oam_addr_ = oam_reload_;
}

std::uint8_t Ppu::read(std::uint8_t r, std::uint8_t mdr, int line, int dot) {
    switch (r) {
        case 0x34: case 0x35: case 0x36: {
            const std::int32_t prod = std::int32_t(std::int16_t(reg16[0x1b])) * std::int8_t(reg[0x1c]);
            return std::uint8_t(prod >> ((r - 0x34) * 8));
        }
        case 0x37:
            hcount_latch_ = std::uint16_t(dot / 4);
            vcount_latch_ = std::uint16_t(line);
            counters_latched_ = 1;
            return mdr;
        case 0x38: {
            const std::uint8_t v = oam_addr_ < 0x200 ? oam[oam_addr_] : oam[0x200 + (oam_addr_ & 0x1f)];
            oam_addr_ = (oam_addr_ + 1) & 0x3ff;
            return v;
        }
        case 0x39: {
            const std::uint8_t v = std::uint8_t(vram_prefetch_);
            if (!(reg[0x15] & 0x80)) {
                vram_prefetch_ = vram[vram_address()];
                vram_step(false);
            }
            return v;
        }
        case 0x3a: {
            const std::uint8_t v = std::uint8_t(vram_prefetch_ >> 8);
            if (reg[0x15] & 0x80) {
                vram_prefetch_ = vram[vram_address()];
                vram_step(true);
            }
            return v;
        }
        case 0x3b: {
            std::uint8_t v = cgram[cg_addr_];
            if (cg_addr_ & 1) v = std::uint8_t((v & 0x7f) | (mdr & 0x80));
            cg_addr_ = (cg_addr_ + 1) & 0x1ff;
            return v;
        }
        case 0x3c: {
            const std::uint8_t v = latch_flip_h_ ? std::uint8_t((hcount_latch_ >> 8 & 1) | (mdr & 0xfe))
                                                 : std::uint8_t(hcount_latch_);
            latch_flip_h_ ^= 1;
            return v;
        }
        case 0x3d: {
            const std::uint8_t v = latch_flip_v_ ? std::uint8_t((vcount_latch_ >> 8 & 1) | (mdr & 0xfe))
                                                 : std::uint8_t(vcount_latch_);
            latch_flip_v_ ^= 1;
            return v;
        }
        case 0x3e: return std::uint8_t(0x01 | (mdr & 0x10));
        case 0x3f: {
            const std::uint8_t v = std::uint8_t((counters_latched_ ? 0x40 : 0) | (mdr & 0x20) | (pal_ ? 0x10 : 0) | 0x02);
            counters_latched_ = 0;
            latch_flip_h_ = latch_flip_v_ = 0;
            return v;
        }
        default: return mdr;
    }
}

void Ppu::write(std::uint8_t r, std::uint8_t v) {
    r &= 0x3f;
    reg[r] = v;
    switch (r) {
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
                    oam[oam_addr_ - 1] = oam_latch_;
                    oam[oam_addr_] = v;
                }
            } else {
                oam[0x200 + (oam_addr_ & 0x1f)] = v;
            }
            oam_addr_ = (oam_addr_ + 1) & 0x3ff;
            break;
        case 0x0d: case 0x0f: case 0x11: case 0x13:  // BGn horizontal scroll
            reg16[r] = std::uint16_t(v << 8 | (scroll_latch_ & ~7) | (reg16[r] >> 8 & 7));
            scroll_latch_ = v;
            if (r == 0x0d) {
                m7_hofs_ = std::uint16_t(v << 8 | mode7_latch_);
                mode7_latch_ = v;
            }
            break;
        case 0x0e: case 0x10: case 0x12: case 0x14:  // BGn vertical scroll
            reg16[r] = std::uint16_t(v << 8 | scroll_latch_);
            scroll_latch_ = v;
            if (r == 0x0e) {
                m7_vofs_ = std::uint16_t(v << 8 | mode7_latch_);
                mode7_latch_ = v;
            }
            break;
        case 0x16:
            vram_addr_ = std::uint16_t((vram_addr_ & 0xff00) | v);
            vram_prefetch_ = vram[vram_address()];
            break;
        case 0x17:
            vram_addr_ = std::uint16_t((vram_addr_ & 0x00ff) | v << 8);
            vram_prefetch_ = vram[vram_address()];
            break;
        case 0x18: {
            std::uint16_t& w = vram[vram_address()];
            w = std::uint16_t((w & 0xff00) | v);
            vram_step(false);
            break;
        }
        case 0x19: {
            std::uint16_t& w = vram[vram_address()];
            w = std::uint16_t((w & 0x00ff) | v << 8);
            vram_step(true);
            break;
        }
        case 0x1b: case 0x1c: case 0x1d: case 0x1e: case 0x1f: case 0x20:  // mode 7 matrix and centre
            reg16[r] = std::uint16_t(v << 8 | mode7_latch_);
            mode7_latch_ = v;
            break;
        case 0x21: cg_addr_ = std::uint16_t(v << 1); break;
        case 0x22:
            if (!(cg_addr_ & 1)) cg_latch_ = v;
            else {
                cgram[cg_addr_ - 1] = cg_latch_;
                cgram[cg_addr_] = v & 0x7f;
            }
            cg_addr_ = (cg_addr_ + 1) & 0x1ff;
            break;
        case 0x32:  // fixed colour: bits 5-7 pick which of red, green and blue take the value
            for (int i = 0; i < 3; ++i)
                if (v & (0x20 << i)) fixed_[i] = v & 0x1f;
            break;
        default: break;
    }
}

// --- drawing ----------------------------------------------------------------------------

// Whether each pixel is inside the layer's window region (0-3 BG1-4, 4 sprites, 5 colour).
void Ppu::window(int layer, bool* out) const {
    const int sel = (layer < 4 ? reg[0x23 + layer / 2] >> ((layer & 1) * 4) : reg[0x25] >> ((layer - 4) * 4)) & 0xf;
    const int logic = (layer < 4 ? reg[0x2a] >> (layer * 2) : reg[0x2b] >> ((layer - 4) * 2)) & 3;
    const bool e1 = sel & 2, i1 = sel & 1, e2 = sel & 8, i2 = sel & 4;
    if (!e1 && !e2) {
        std::fill(out, out + kScreenWidth, false);
        return;
    }
    for (int x = 0; x < kScreenWidth; ++x) {
        const bool w1 = (x >= reg[0x26] && x <= reg[0x27]) != i1;
        const bool w2 = (x >= reg[0x28] && x <= reg[0x29]) != i2;
        bool in = false;
        if (e1 && e2) {
            switch (logic) {
                case 0: in = w1 || w2; break;
                case 1: in = w1 && w2; break;
                case 2: in = w1 != w2; break;
                default: in = w1 == w2; break;
            }
        } else if (e1) {
            in = w1;
        } else if (e2) {
            in = w2;
        }
        out[x] = in;
    }
}

void Ppu::draw_bg(int bg, int bpp, int line, Pixel* main, Pixel* sub, const bool* win, const std::uint8_t ranks[2]) {
    const bool on_main = reg[0x2c] & (1 << bg), on_sub = reg[0x2d] & (1 << bg);
    if (!on_main && !on_sub) return;
    const bool mask_main = reg[0x2e] & (1 << bg), mask_sub = reg[0x2f] & (1 << bg);
    const std::uint8_t sc = reg[0x07 + bg];
    const std::uint32_t map_base = std::uint32_t(sc & 0xfc) << 8;
    const bool wide = sc & 1, tall = sc & 2;
    const std::uint32_t chr_base = std::uint32_t((reg[0x0b + bg / 2] >> ((bg & 1) * 4)) & 0xf) << 12;
    const int tile_px = (reg[0x05] & (0x10 << bg)) ? 16 : 8;
    const int hofs = reg16[0x0d + bg * 2] & 0x3ff, vofs = reg16[0x0e + bg * 2] & 0x3ff;
    const int mosaic = (reg[0x06] & (1 << bg)) ? (reg[0x06] >> 4) + 1 : 1;
    const int src_line = mosaic > 1 ? line - (line - 1) % mosaic : line;
    const int y = (src_line + vofs) & 0x3ff;
    const int ty = (y / tile_px) & (tall ? 63 : 31);
    const int mode = reg[0x05] & 7;
    const int pal_offset = mode == 0 ? bg * 32 : 0;
    const int words_per_tile = bpp * 4;

    int cached = -1;
    std::uint8_t row[8];
    auto pal_base = [&](std::uint16_t entry) {
        const int pal = (entry >> 10) & 7;
        return bpp == 8 ? 0 : bpp == 4 ? pal * 16 : pal_offset + pal * 4;
    };
    const bool record = rec_ != nullptr;
    auto put = [&](int x, int ci, std::uint16_t entry, std::uint32_t src) {
        const Pixel p{colour(pal_base(entry) + ci), ranks[(entry >> 13) & 1], std::uint8_t(bg), src};
        if (on_main && !(mask_main && win[x]) && p.rank > main[x].rank) main[x] = p;
        if (on_sub && !(mask_sub && win[x]) && p.rank > sub[x].rank) sub[x] = p;
    };
    if (mosaic == 1) {
        // A span at a time: the pixels up to the next 8-pixel column of the map share one
        // map entry and one tile row.
        for (int x = 0; x < kScreenWidth;) {
            const int px = (x + hofs) & 0x3ff;
            const int n = std::min(8 - (px & 7), kScreenWidth - x);
            const int tx = (px / tile_px) & (wide ? 63 : 31);
            std::uint32_t addr = map_base + std::uint32_t((ty & 31) * 32 + (tx & 31));
            if (tx & 32) addr += 0x400;
            if (ty & 32) addr += wide ? 0x800 : 0x400;
            const std::uint16_t entry = vram[addr & 0x7fff];
            int fx = px % tile_px, fy = y % tile_px;
            const bool flip = entry & 0x4000;
            if (flip) fx = tile_px - 1 - fx;
            if (entry & 0x8000) fy = tile_px - 1 - fy;
            int tile = entry & 0x3ff;
            if (fx >= 8) tile += 1;
            if (fy >= 8) tile += 16;
            tile &= 0x3ff;
            decode_row(vram, chr_base + std::uint32_t(tile * words_per_tile + (fy & 7)), bpp, row);
            // Recording: the tile, its row, and which way it is mirrored; the column per pixel.
            const std::uint32_t src =
                record ? tile_ref(chr_base + std::uint32_t(tile * words_per_tile), bpp, pal_base(entry)) << 8 |
                             (flip ? 0x80u : 0u) | ((entry & 0x8000) ? 0x40u : 0u) | std::uint32_t(fy & 7) << 3
                       : 0;
            for (int i = 0; i < n; ++i) {
                const int col = (flip ? fx - i : fx + i) & 7;
                const int ci = row[col];
                if (ci) put(x + i, ci, entry, record ? src | std::uint32_t(col) : 0);
            }
            x += n;
        }
        return;
    }
    for (int x = 0; x < kScreenWidth; ++x) {
        const int sx = mosaic > 1 ? x - x % mosaic : x;
        const int px = (sx + hofs) & 0x3ff;
        const int tx = (px / tile_px) & (wide ? 63 : 31);
        std::uint32_t addr = map_base + std::uint32_t((ty & 31) * 32 + (tx & 31));
        if (tx & 32) addr += 0x400;
        if (ty & 32) addr += wide ? 0x800 : 0x400;
        const std::uint16_t entry = vram[addr & 0x7fff];
        int fx = px % tile_px, fy = y % tile_px;
        if (entry & 0x4000) fx = tile_px - 1 - fx;
        if (entry & 0x8000) fy = tile_px - 1 - fy;
        int tile = entry & 0x3ff;
        if (fx >= 8) tile += 1;
        if (fy >= 8) tile += 16;
        tile &= 0x3ff;
        const int key = tile * 8 + (fy & 7);
        if (key != cached) {
            decode_row(vram, chr_base + std::uint32_t(tile * words_per_tile + (fy & 7)), bpp, row);
            cached = key;
        }
        const int ci = row[fx & 7];
        if (ci) put(x, ci, entry, 0);  // mosaic: not recorded
    }
}

void Ppu::draw_mode7(int line, Pixel* main, Pixel* sub, const bool win[2][kScreenWidth], const std::uint8_t ranks[2][2]) {
    const std::uint8_t sel = reg[0x1a];
    const int a = std::int16_t(reg16[0x1b]), b = std::int16_t(reg16[0x1c]);
    const int c = std::int16_t(reg16[0x1d]), d = std::int16_t(reg16[0x1e]);
    const int cx = sign13(reg16[0x1f]), cy = sign13(reg16[0x20]);
    const int hofs = sign13(m7_hofs_), vofs = sign13(m7_vofs_);
    auto clip = [](int n) { return (n & 0x2000) ? (n | ~0x3ff) : (n & 0x3ff); };
    const int y = (sel & 2) ? 255 - line : line;
    const int bx = ((a * clip(hofs - cx)) & ~63) + ((b * clip(vofs - cy)) & ~63) + ((b * y) & ~63) + (cx << 8);
    const int by = ((c * clip(hofs - cx)) & ~63) + ((d * clip(vofs - cy)) & ~63) + ((d * y) & ~63) + (cy << 8);
    const int wrap = sel >> 6;
    const bool extbg = reg[0x33] & 0x40;
    for (int x = 0; x < kScreenWidth; ++x) {
        const int sx = (sel & 1) ? 255 - x : x;
        const int X = (bx + a * sx) >> 8, Y = (by + c * sx) >> 8;
        const bool outside = ((X | Y) & ~0x3ff) != 0;
        if (outside && wrap == 2) continue;
        const int tile = (outside && wrap == 3) ? 0 : vram[std::size_t(((Y & 0x3ff) >> 3) * 128 + ((X & 0x3ff) >> 3))] & 0xff;
        const int ci = vram[std::size_t((tile * 64 + (Y & 7) * 8 + (X & 7)) & 0x7fff)] >> 8;
        for (int bg = 0; bg < 2; ++bg) {
            int index = ci, prio = 0;
            if (bg == 1) {
                if (!extbg) break;
                prio = ci >> 7;
                index = ci & 0x7f;
            }
            if (!index) continue;
            const Pixel p{colour(index), ranks[bg][prio], std::uint8_t(bg)};
            if ((reg[0x2c] & (1 << bg)) && !((reg[0x2e] & (1 << bg)) && win[bg][x]) && p.rank > main[x].rank) main[x] = p;
            if ((reg[0x2d] & (1 << bg)) && !((reg[0x2f] & (1 << bg)) && win[bg][x]) && p.rank > sub[x].rank) sub[x] = p;
        }
    }
}

void Ppu::draw_sprites(int line, Pixel* main, Pixel* sub, const bool* win, const std::uint8_t ranks[4]) {
    const bool on_main = reg[0x2c] & 0x10, on_sub = reg[0x2d] & 0x10;
    if (!on_main && !on_sub) return;
    const std::uint8_t obsel = reg[0x01];
    const std::uint32_t base = std::uint32_t(obsel & 7) << 13;
    const std::uint32_t gap = std::uint32_t(((obsel >> 3) & 3) + 1) << 12;
    const int size_set = obsel >> 5;
    const int row = line - 1;
    const int first = (reg[0x03] & 0x80) ? (oam_reload_ >> 2) & 0x7f : 0;

    std::uint16_t col[kScreenWidth];
    std::uint8_t prio[kScreenWidth];
    bool math[kScreenWidth];
    bool filled[kScreenWidth] = {};
    std::uint32_t srcs[kScreenWidth];
    std::uint8_t which[kScreenWidth];
    const bool record = rec_ != nullptr;
    std::uint64_t ref_key = ~0ull;
    std::uint32_t ref = 0;
    int in_range = 0;
    std::uint32_t decoded = ~0u;  // the VRAM word of the row in pixels
    std::uint8_t pixels[8];
    for (int n = 0; n < 128; ++n) {
        const int i = (first + n) & 127;
        const std::uint8_t* s = &oam[std::size_t(i) * 4];
        const int hi = (oam[0x200 + std::size_t(i) / 4] >> ((i & 3) * 2)) & 3;
        int x = s[0] | (hi & 1) << 8;
        if (x >= 256) x -= 512;
        const int w = kSpriteSizes[size_set][hi >> 1][0], h = kSpriteSizes[size_set][hi >> 1][1];
        int dy = (row - s[1]) & 0xff;
        if (dy >= h || x + w <= 0) continue;
        if (++in_range > 32) break;  // the range limit: 32 sprites on a line
        const std::uint8_t attr = s[3];
        const int tile = s[2] | (attr & 1) << 8;
        if (attr & 0x80) dy = h - 1 - dy;
        const int pal = (attr >> 1) & 7;
        for (int cx = 0; cx < w; ++cx) {
            const int sx = x + cx;
            if (sx < 0 || sx >= kScreenWidth || filled[sx]) continue;
            const int fx = (attr & 0x40) ? w - 1 - cx : cx;
            const int low = tile & 0xff;
            const int chr = (((low & 0x0f) + (fx >> 3)) & 0x0f) | (((low & 0xf0) + ((dy >> 3) << 4)) & 0xf0);
            const std::uint32_t word = base + ((tile & 0x100) ? gap : 0) + std::uint32_t(chr * 16 + (dy & 7));
            if (word != decoded) {
                decode_row(vram, word, 4, pixels);
                decoded = word;
            }
            const int ci = pixels[fx & 7];
            if (!ci) continue;
            filled[sx] = true;
            which[sx] = std::uint8_t(i);
            col[sx] = colour(128 + pal * 16 + ci);
            prio[sx] = std::uint8_t((attr >> 4) & 3);
            math[sx] = pal >= 4;
            if (record) {
                const std::uint32_t first_row = word - std::uint32_t(dy & 7);
                const std::uint64_t key = std::uint64_t(first_row) | std::uint64_t(pal) << 16;
                if (key != ref_key) {
                    ref = tile_ref(first_row, 4, 128 + pal * 16);
                    ref_key = key;
                }
                srcs[sx] = ref << 8 | ((attr & 0x40) ? 0x80u : 0u) | ((attr & 0x80) ? 0x40u : 0u) |
                           std::uint32_t(dy & 7) << 3 | std::uint32_t(fx & 7);
            }
        }
    }
    const bool mask_main = reg[0x2e] & 0x10, mask_sub = reg[0x2f] & 0x10;
    for (int x = 0; x < kScreenWidth; ++x) {
        if (!filled[x]) continue;
        const Pixel p{col[x], ranks[prio[x]], std::uint8_t(math[x] ? 4 : 6), record ? srcs[x] : 0u, which[x]};
        if (on_main && !(mask_main && win[x]) && p.rank > main[x].rank) main[x] = p;
        if (on_sub && !(mask_sub && win[x]) && p.rank > sub[x].rank) sub[x] = p;
    }
}

void Ppu::sprite_picture(int i, std::vector<std::uint32_t>& argb, int& x, int& y, int& w, int& h) const {
    i &= 127;
    const std::uint8_t obsel = reg[0x01];
    const std::uint32_t base = std::uint32_t(obsel & 7) << 13;
    const std::uint32_t gap = std::uint32_t(((obsel >> 3) & 3) + 1) << 12;
    const std::uint8_t* s = &oam[std::size_t(i) * 4];
    const int hi = (oam[0x200 + std::size_t(i) / 4] >> ((i & 3) * 2)) & 3;
    x = s[0] | (hi & 1) << 8;
    if (x >= 256) x -= 512;
    y = s[1] >= kScreenHeight ? s[1] - 256 : s[1];
    w = kSpriteSizes[obsel >> 5][hi >> 1][0];
    h = kSpriteSizes[obsel >> 5][hi >> 1][1];
    argb.assign(std::size_t(w) * std::size_t(h), 0);
    const std::uint8_t attr = s[3];
    const int tile = s[2] | (attr & 1) << 8;
    const int pal = (attr >> 1) & 7;
    std::uint8_t pixels[8];
    for (int dy = 0; dy < h; ++dy) {
        const int fy = (attr & 0x80) ? h - 1 - dy : dy;
        for (int cx = 0; cx < w; cx += 8) {
            const int low = tile & 0xff;
            const int chr = (((low & 0x0f) + (cx >> 3)) & 0x0f) | (((low & 0xf0) + ((fy >> 3) << 4)) & 0xf0);
            decode_row(vram, base + ((tile & 0x100) ? gap : 0) + std::uint32_t(chr * 16 + (fy & 7)), 4, pixels);
            for (int k = 0; k < 8; ++k) {
                if (!pixels[k]) continue;
                const int px = (attr & 0x40) ? w - 1 - (cx + k) : cx + k;
                argb[std::size_t(dy * w + px)] = 0xff000000u | kRgb.v[colour(128 + pal * 16 + pixels[k]) & 0x7fff];
            }
        }
    }
}

std::uint32_t Ppu::tile_ref(std::uint32_t word, int bpp, int pal_base) {
    const std::uint64_t key = std::uint64_t(word & 0x7fff) | std::uint64_t(bpp) << 16 | std::uint64_t(pal_base) << 24;
    const auto it = ref_index_.find(key);
    if (it != ref_index_.end()) return it->second;
    PixelTiles::Ref r;
    std::uint64_t h = 1469598103934665603ull;  // FNV-1a over the 64 colour numbers
    for (int y = 0; y < 8; ++y) {
        std::uint8_t row[8];
        decode_row(vram, word + std::uint32_t(y), bpp, row);
        for (int x = 0; x < 8; ++x) {
            h = (h ^ row[x]) * 1099511628211ull;
            r.argb[std::size_t(y * 8 + x)] = row[x] ? 0xff000000u | kRgb.v[colour(pal_base + row[x]) & 0x7fff] : 0u;
        }
    }
    r.tile = h;
    std::uint32_t c = 2166136261u;  // FNV-1a over the colours' red, green and blue bytes
    for (int i = 1; i < (1 << bpp); ++i) {
        const std::uint32_t rgb = kRgb.v[colour(pal_base + i) & 0x7fff];
        for (int b = 16; b >= 0; b -= 8) c = (c ^ ((rgb >> b) & 0xff)) * 16777619u;
    }
    r.colours = c;
    const std::uint32_t n = std::uint32_t(rec_->refs.size());
    if (n >= (1u << 24)) return 0;  // the record is full: not recorded
    rec_->refs.push_back(r);
    ref_index_.emplace(key, n);
    return n;
}

void Ppu::render_line(int line) {
    if (line < 1 || line > kScreenHeight) return;
    if (line == 1) {
        // A new frame's record, a new object: the last one may still be on its way to the screen.
        rec_.reset();
        ref_index_.clear();
        if (record_tiles) {
            rec_ = std::make_shared<PixelTiles>();
            rec_->refs.resize(1);
            rec_->pixel.assign(std::size_t(kScreenWidth) * kScreenHeight, 0);
            rec_->bright.assign(kScreenHeight, 15);
        }
    }
    draw_line(line);
    if (line == kScreenHeight) done_ = rec_;
}

void Ppu::draw_line(int line) {
    std::uint32_t* out = &frame_[std::size_t(line - 1) * kScreenWidth];
    if (reg[0x00] & 0x80) {  // forced blank
        std::fill(out, out + kScreenWidth, 0u);
        if (record_layers) std::fill_n(&layers_[std::size_t(line - 1) * kScreenWidth], kScreenWidth, std::uint8_t(5));
        return;
    }
    const int mode = reg[0x05] & 7;
    const std::uint16_t fixed = std::uint16_t(fixed_[0] | fixed_[1] << 5 | fixed_[2] << 10);
    Pixel main[kScreenWidth], sub[kScreenWidth];
    for (int x = 0; x < kScreenWidth; ++x) {
        main[x] = {colour(0), 0, 5};
        sub[x] = {fixed, 0, 5};
    }
    bool win[6][kScreenWidth];
    for (int l = 0; l < 6; ++l) window(l, win[l]);

    std::uint8_t bg_rank[4][2] = {}, obj_rank[4] = {};
    const int* order = mode == 0 ? kOrderMode0
                     : mode == 1 ? ((reg[0x05] & 0x08) ? kOrderMode1Bg3 : kOrderMode1)
                     : mode == 6 ? kOrderMode6
                     : mode == 7 ? kOrderMode7
                                 : kOrderMode2to5;
    int count = 0;
    while (order[count] >= 0) ++count;
    for (int i = 0; i < count; ++i) {
        const int code = order[i];
        const std::uint8_t rank = std::uint8_t(count - i);
        if (code >= 16) obj_rank[code - 16] = rank;
        else bg_rank[code / 4][code & 3] = rank;
    }

    if (mode == 7) {
        draw_mode7(line, main, sub, win, bg_rank);
    } else {
        for (int bg = 0; bg < 4; ++bg)
            if (kBpp[mode][bg]) draw_bg(bg, kBpp[mode][bg], line, main, sub, win[bg], bg_rank[bg]);
    }
    draw_sprites(line, main, sub, win[4], obj_rank);
    if (record_layers) {
        std::uint8_t* who = &layers_[std::size_t(line - 1) * kScreenWidth];
        for (int x = 0; x < kScreenWidth; ++x)
            who[x] = main[x].layer == 4 || main[x].layer == 6 ? std::uint8_t(0x80 | main[x].sprite) : main[x].layer;
    }

    // Colour math, then brightness.
    const std::uint8_t cgwsel = reg[0x30], adsub = reg[0x31];
    const int clip_mode = cgwsel >> 6, prevent_mode = (cgwsel >> 4) & 3;
    const int bright = reg[0x00] & 0x0f;
    if (bright == 15 && clip_mode == 0 && (prevent_mode == 3 || (adsub & 0x3f) == 0)) {
        // No clipping, no colour math, full brightness: the main screen as it is.
        for (int x = 0; x < kScreenWidth; ++x) out[x] = kRgb.v[main[x].colour & 0x7fff];
        if (rec_)
            for (int x = 0; x < kScreenWidth; ++x) rec_->pixel[std::size_t(line - 1) * kScreenWidth + std::size_t(x)] = main[x].src;
        return;
    }
    std::uint32_t* rec = rec_ ? &rec_->pixel[std::size_t(line - 1) * kScreenWidth] : nullptr;
    if (rec_) rec_->bright[std::size_t(line - 1)] = std::uint8_t(bright);
    for (int x = 0; x < kScreenWidth; ++x) {
        const Pixel& m = main[x];
        const bool inside = win[5][x];
        const bool black = clip_mode == 3 || (clip_mode == 1 && !inside) || (clip_mode == 2 && inside);
        const bool allowed = prevent_mode == 0 || (prevent_mode == 1 && inside) || (prevent_mode == 2 && !inside);
        int r = m.colour & 31, g = (m.colour >> 5) & 31, b = (m.colour >> 10) & 31;
        if (black) {
            r = g = b = 0;
            if (record_layers) layers_[std::size_t(line - 1) * kScreenWidth + std::size_t(x)] = 7;
        }
        const bool mixed = allowed && m.layer != 6 && (adsub & (1 << m.layer));
        if (rec) rec[x] = black || mixed ? 0 : m.src;  // shown as the tile has it, only dimmed
        if (mixed) {
            bool half = (adsub & 0x40) && !black;
            std::uint16_t other = fixed;
            if (cgwsel & 0x02) {
                if (sub[x].layer == 5) half = false;  // nothing on the sub screen: the fixed colour, unhalved
                else other = sub[x].colour;
            }
            const int orr = other & 31, og = (other >> 5) & 31, ob = (other >> 10) & 31;
            if (adsub & 0x80) {
                r -= orr; g -= og; b -= ob;
            } else {
                r += orr; g += og; b += ob;
            }
            if (half) {
                r >>= 1; g >>= 1; b >>= 1;
            }
            r = std::clamp(r, 0, 31);
            g = std::clamp(g, 0, 31);
            b = std::clamp(b, 0, 31);
        }
        if (bright == 0) r = g = b = 0;
        else if (bright < 15) {
            r = r * (bright + 1) / 16;
            g = g * (bright + 1) / 16;
            b = b * (bright + 1) / 16;
        }
        out[x] = std::uint32_t((r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2));
    }
}

} // namespace offroad::snes
