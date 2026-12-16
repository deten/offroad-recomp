#pragma once
// The NES's picture processor (Ricoh 2C02), one dot at a time, three dots to a CPU cycle: the
// background's fetches and shift registers, eight sprites a line, sprite 0 hit, scrolling
// registers that can be written mid-frame, and the NMI at vertical blank.
#include <array>
#include <cstdint>
#include <memory>

#include "core/state_io.h"
#include "machine/machine.h"

namespace offroad::nes {

constexpr int kScreenWidth = 256;
constexpr int kScreenHeight = 240;
constexpr int kDotsPerLine = 341;
constexpr int kLinesPerFrame = 262, kPalLinesPerFrame = 312;
constexpr int kVblankLine = 241;

class Ppu {
public:
    // The European chip: 50 more lines of blank, no dropped dots, and its red and green
    // emphasis bits the other way round. Set once, before anything runs.
    void set_pal(bool on) { pal_ = on; lines_ = on ? kPalLinesPerFrame : kLinesPerFrame; }
    void reset();
    void tick();  // one dot
    // `n` dots, as that many ticks would leave it but mostly eight at a time: nothing reads
    // or writes the chip in between.
    void run(std::uint32_t n);
    // Dots to the next one that may move nmi_line() or finish the picture, counting it.
    std::uint32_t until_event() const;

    std::uint8_t read(int reg);                 // $2000-$2007
    void write(int reg, std::uint8_t v);
    void write_oam(std::uint8_t v) {  // $2004, and DMA: three of an attribute byte's bits aren't there
        oam[oam_addr_] = (oam_addr_ & 3) == 2 ? v & 0xe3 : v;
        ++oam_addr_;
    }
    bool nmi_line() const { return (status_ & 0x80) && (ctrl_ & 0x80); }

    // Cartridge side: pattern tables in RAM, and one 1 KB screen for all four nametables.
    std::array<std::uint8_t, 0x2000> chr{};
    void set_screen(int page) { screen_ = std::uint16_t((page & 1) * 0x400); }

    // The picture: each pixel's palette entry (0-63), with the colour emphasis bits over it
    // at bits 6-8. Lines are complete up to the one being drawn.
    const std::array<std::uint16_t, kScreenWidth * kScreenHeight>& frame() const { return frame_; }
    int line() const { return line_; }
    int dot() const { return dot_; }
    std::uint64_t frames() const { return frames_; }  // pictures finished
    bool picture_done = false;  // set as a picture is finished; whoever runs the console clears it
    bool rendering() const { return (mask_ & 0x18) != 0; }

    std::array<std::uint8_t, 0x800> vram{};
    std::array<std::uint8_t, 32> palette{};
    std::array<std::uint8_t, 256> oam{};

    // Sprite i as the chip has it: its eight by eight pixels, 0 where clear, else 0x8000 |
    // the colour as in frame(). For 8x8 sprites, which is all this game uses.
    void sprite_pixels(int i, std::uint16_t* out64) const;

    // For HD tile packs: while given the console's 512 colours (by frame()'s values), keep
    // which tile each pixel shows. A background tile is named with all four of its colours:
    // where its colour 0 lets the backdrop through, the pixel is still the tile's. A sprite
    // has three, and shows only its own pixels. Not part of the state.
    void record_tiles(const std::array<std::uint32_t, 512>* colours);
    std::shared_ptr<const PixelTiles> tiles_frame() const { return recorded_; }  // the last picture's

    void serialize(StateIO& st);

private:
    std::uint8_t bus_read(std::uint16_t a) const;
    void bus_write(std::uint16_t a, std::uint8_t v);
    std::uint8_t pal(std::uint16_t a) const { return palette[(a & 0x13) == 0x10 ? a & 0x0f : a & 0x1f]; }
    void increment_x();
    void increment_y();
    void fetch_background();
    void load_shifters();
    void shift() { shifters_ = shifters_ << 1 & 0xfffefffefffefffeull; }
    void clear_sprites();
    void find_sprites(int next_line);
    void draw_pixel();
    void run_tile();
    void note_pixel(int x, bool background, bool sprite);
    std::uint32_t tile_ref(unsigned tile, unsigned pal);

    bool pal_ = false;
    int lines_ = kLinesPerFrame;
    std::uint8_t ctrl_ = 0, mask_ = 0, status_ = 0, oam_addr_ = 0;
    std::uint16_t v_ = 0, t_ = 0;  // the scroll: current and to come
    std::uint8_t fine_x_ = 0, second_write_ = 0;
    std::uint8_t buffer_ = 0, bus_ = 0;
    std::uint16_t screen_ = 0;
    int line_ = 0, dot_ = 0;
    std::uint64_t frames_ = 0;
    std::uint8_t odd_ = 0, hide_vblank_ = 0;

    // Background: the four 16-bit shift registers in one word (from the top: the attribute's
    // high and low bit, the pattern's high and low bit), two tiles' worth of each, and the
    // next tile as it is fetched.
    std::uint64_t shifters_ = 0;
    std::uint8_t next_tile_ = 0, next_attr_ = 0, next_lo_ = 0, next_hi_ = 0;
    // The line's sprites, as the pixels they put there: the palette entry, with the marks
    // below, or 0 where there is none.
    static constexpr std::uint8_t kBehind = 0x20, kSprite0 = 0x40;
    std::array<std::uint8_t, kScreenWidth> sprite_line_{};
    std::uint8_t any_sprites_ = 0;

    std::array<std::uint16_t, kScreenWidth * kScreenHeight> frame_{};

    // Recording: where each tile in the shift registers and each sprite pixel came from, as
    // tile << 9 | palette << 6 | row << 3 | column, and for a sprite mirrored across << 18 |
    // up-down << 19; and the picture's tiles so far, with each tile and palette's number in it.
    const std::array<std::uint32_t, 512>* record_ = nullptr;
    std::uint32_t tile_next_ = 0, tile_old_ = 0, tile_new_ = 0;
    std::array<std::uint32_t, kScreenWidth> sprite_tile_{};
    std::shared_ptr<PixelTiles> recording_;
    std::shared_ptr<const PixelTiles> recorded_;
    std::array<std::uint32_t, 512 * 8> refs_{};
    bool refs_old_ = false;  // a pattern, a colour or the mask has changed since
};

} // namespace offroad::nes
