#pragma once
// The SNES picture processor (S-PPU1 and S-PPU2): its memories, the registers the CPU writes
// through $2100-$213F, and a renderer that draws one scanline at a time from them.
//
// Drawn: background modes 0-7 (2, 4 and 8 bits per pixel, 8x8 and 16x16 tiles, all four
// tilemap sizes), mode 7 with its wrap modes and EXTBG, sprites (all eight size pairs, flips,
// the 32-per-line limit), both windows with their logic, colour math (add or subtract,
// halving, fixed colour or sub screen, the colour window's clip and prevent regions),
// mosaic and master brightness. Not yet: high resolution (modes 5 and 6 and pseudo-hires
// are drawn at 256 pixels from the main screen), interlace, offset-per-tile (modes 2, 4 and
// 6), direct colour, and the 34-sprite-tile limit.
#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>

#include "core/state_io.h"
#include "machine/machine.h"

namespace offroad::snes {

constexpr int kScreenWidth = 256;
constexpr int kScreenHeight = 224;

class Ppu {
public:
    // CPU access to $2100-$213F. Reads need the open-bus value and the beam position.
    void write(std::uint8_t reg, std::uint8_t v);
    std::uint8_t read(std::uint8_t reg, std::uint8_t mdr, int line, int dot);
    void vblank_start();          // the OAM address reloads
    void set_pal(bool on) { pal_ = on; }  // what $213F says the console is
    void render_line(int line);   // lines 1..224 become rows 0..223 of the frame

    // HD tile packs: record which tile each pixel shows (backgrounds in modes 0-6 without
    // mosaic, and sprites). tiles_frame() is the last whole frame's record, or null.
    bool record_tiles = false;
    std::shared_ptr<const PixelTiles> tiles_frame() const { return done_; }

    // HD scenes: record what drew each pixel of the main screen. layers() is the last frame's
    // record: 0-3 for BG1-4, 5 for the backdrop, 7 where the colour window cut the picture to
    // black (before colour math), or 0x80 | the sprite's number (0-127).
    bool record_layers = false;
    const std::array<std::uint8_t, kScreenWidth * kScreenHeight>& layers() const { return layers_; }

    // Sprite i (0-127) as the next frame draws it: w x h pixels, 0xAARRGGBB with 0 where
    // clear, its top left at x (-256..255), y (-32..223). Brightness and colour math aside.
    void sprite_picture(int i, std::vector<std::uint32_t>& argb, int& x, int& y, int& w, int& h) const;

    // 0x00RRGGBB, kScreenWidth x kScreenHeight.
    const std::array<std::uint32_t, kScreenWidth * kScreenHeight>& frame() const { return frame_; }

    std::array<std::uint16_t, 0x8000> vram{};
    std::array<std::uint8_t, 512> cgram{};
    std::array<std::uint8_t, 544> oam{};
    // The last value written to each register; write-twice registers (scrolls, mode 7)
    // keep their 16-bit value in reg16.
    std::array<std::uint8_t, 0x40> reg{};
    std::array<std::uint16_t, 0x40> reg16{};

    // Everything, including the last picture drawn (so a loaded state shows at once).
    void serialize(StateIO& st) {
        st.mark(state_tag("PPU1"));
        st.io(vram, cgram, oam, reg, reg16, scroll_latch_, mode7_latch_, m7_hofs_, m7_vofs_, vram_addr_,
              vram_prefetch_, cg_addr_, cg_latch_, oam_addr_, oam_reload_, oam_latch_, fixed_, hcount_latch_,
              vcount_latch_, latch_flip_h_, latch_flip_v_, counters_latched_, frame_);
        st.check(oam_addr_ <= 0x3ff && oam_reload_ <= 0x3ff && cg_addr_ <= 0x1ff &&
                 (latch_flip_h_ | latch_flip_v_ | counters_latched_) <= 1);
    }

private:
    std::uint16_t vram_address() const;
    void vram_step(bool high);
    std::uint16_t colour(int index) const { return std::uint16_t(cgram[std::size_t(index) * 2] | cgram[std::size_t(index) * 2 + 1] << 8); }

    struct Pixel {
        std::uint16_t colour;
        std::uint8_t rank;   // in front of a lower rank; 0 is the backdrop
        std::uint8_t layer;  // 0-3 BG1-4, 4 sprite with colour math, 5 backdrop, 6 sprite without
        std::uint32_t src = 0;  // while recording: the tile shown (PixelTiles::pixel), else 0
        std::uint8_t sprite = 0;  // a sprite's number
    };
    void draw_line(int line);
    // The record's number for the tile whose first row is VRAM word `word`, in colours
    // pal_base onward; made on first use in a frame.
    std::uint32_t tile_ref(std::uint32_t word, int bpp, int pal_base);
    std::shared_ptr<PixelTiles> rec_, done_;
    std::unordered_map<std::uint64_t, std::uint32_t> ref_index_;
    void draw_bg(int bg, int bpp, int line, Pixel* main, Pixel* sub, const bool* win, const std::uint8_t ranks[2]);
    void draw_mode7(int line, Pixel* main, Pixel* sub, const bool win[2][kScreenWidth], const std::uint8_t ranks[2][2]);
    void draw_sprites(int line, Pixel* main, Pixel* sub, const bool* win, const std::uint8_t ranks[4]);
    void window(int layer, bool* out) const;

    std::uint8_t scroll_latch_ = 0, mode7_latch_ = 0;
    std::uint16_t m7_hofs_ = 0, m7_vofs_ = 0;
    std::uint16_t vram_addr_ = 0, vram_prefetch_ = 0;
    std::uint16_t cg_addr_ = 0;
    std::uint8_t cg_latch_ = 0;
    std::uint16_t oam_addr_ = 0, oam_reload_ = 0;
    std::uint8_t oam_latch_ = 0;
    std::uint8_t fixed_[3] = {};  // fixed colour: red, green, blue (5 bits each)
    std::uint16_t hcount_latch_ = 0, vcount_latch_ = 0;
    std::uint8_t latch_flip_h_ = 0, latch_flip_v_ = 0, counters_latched_ = 0;
    bool pal_ = false;

    std::array<std::uint32_t, kScreenWidth * kScreenHeight> frame_{};
    std::array<std::uint8_t, kScreenWidth * kScreenHeight> layers_{};
};

} // namespace offroad::snes
