#include "machine/test_machine.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace offroad {

std::uint32_t bgr233_to_xrgb(std::uint8_t v) {
    const std::uint32_t r3 = v & 7, g3 = (v >> 3) & 7, b2 = (v >> 6) & 3;
    const std::uint32_t r = (r3 << 5) | (r3 << 2) | (r3 >> 1);
    const std::uint32_t g = (g3 << 5) | (g3 << 2) | (g3 >> 1);
    const std::uint32_t b = b2 * 0x55;
    return (r << 16) | (g << 8) | b;
}

namespace {

constexpr int kTileCount = 0x18000 / 3 / 8;  // 3 planes of 0x8000 bytes, 8 bytes per tile per plane = 4096
constexpr int kTileCols = 40;
constexpr int kTileRows = 20;
constexpr int kTilesPerPage = kTileCols * kTileRows;

// UI pens (indices into our palette RAM)
enum : std::uint16_t {
    kPenBlack = 16, kPenWhite, kPenGrey, kPenDark, kPenRed, kPenGreen, kPenBlue, kPenYellow, kPenCyan,
};

constexpr std::uint8_t bgr233(int r3, int g3, int b2) { return std::uint8_t((b2 << 6) | (g3 << 3) | r3); }

} // namespace

TestMachine::TestMachine(const Romset& roms) : tiles_(size_t(kTileCount) * 64, 0) {
    // MAME leland_layout: 8x8, 3 bitplanes at RGN_FRAC(0/3, 1/3, 2/3), MSB = leftmost pixel.
    const auto& gfx = roms.region(Region::BgGfx);
    const size_t plane = gfx.size() / 3;
    for (int t = 0; t < kTileCount; ++t)
        for (int y = 0; y < 8; ++y) {
            const size_t off = size_t(t) * 8 + size_t(y);
            const std::uint8_t p0 = gfx[off], p1 = gfx[plane + off], p2 = gfx[2 * plane + off];
            for (int x = 0; x < 8; ++x) {
                const int bit = 7 - x;
                tiles_[size_t(t) * 64 + size_t(y) * 8 + size_t(x)] =
                    std::uint8_t((((p0 >> bit) & 1) << 2) | (((p1 >> bit) & 1) << 1) | ((p2 >> bit) & 1));
            }
        }

    // Palette RAM contents for the test pattern, run through the real BGR233 decode.
    std::array<std::uint8_t, 1024> pal_ram{};
    for (int i = 0; i < 8; ++i) pal_ram[size_t(i)] = bgr233(i, i, i >> 1);  // grey ramp for tiles
    pal_ram[kPenBlack] = bgr233(0, 0, 0);
    pal_ram[kPenWhite] = bgr233(7, 7, 3);
    pal_ram[kPenGrey] = bgr233(4, 4, 2);
    pal_ram[kPenDark] = bgr233(1, 1, 1);
    pal_ram[kPenRed] = bgr233(7, 1, 0);
    pal_ram[kPenGreen] = bgr233(1, 7, 0);
    pal_ram[kPenBlue] = bgr233(1, 2, 3);
    pal_ram[kPenYellow] = bgr233(7, 7, 0);
    pal_ram[kPenCyan] = bgr233(0, 7, 3);
    for (size_t i = 0; i < pal_ram.size(); ++i) fb_.palette[i] = bgr233_to_xrgb(pal_ram[i]);
    draw();
}

int TestMachine::tile_pages() const { return (kTileCount + kTilesPerPage - 1) / kTilesPerPage; }

void TestMachine::run_frame(const MachineInputs& in) {
    ++frame_;
    for (int p = 0; p < 3; ++p) dial_[p] += in.player[p].dial_counts;
    if (in.player[0].nitro && !last_.player[0].nitro) page_ = (page_ + 1) % tile_pages();
    last_ = in;
    draw();
}

void TestMachine::put(int x, int y, std::uint16_t pen) {
    if (x < 0 || y < 0 || x >= FrameBuffer::kWidth || y >= FrameBuffer::kHeight) return;
    fb_.pens[size_t(y) * FrameBuffer::kWidth + size_t(x)] = pen;
}

void TestMachine::fill(int x, int y, int w, int h, std::uint16_t pen) {
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) put(x + i, y + j, pen);
}

void TestMachine::line(int x0, int y0, int x1, int y1, std::uint16_t pen) {
    const int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    const int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        put(x0, y0, pen);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void TestMachine::circle(int cx, int cy, int r, std::uint16_t pen) {
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        put(cx + x, cy + y, pen); put(cx + y, cy + x, pen); put(cx - y, cy + x, pen); put(cx - x, cy + y, pen);
        put(cx - x, cy - y, pen); put(cx - y, cy - x, pen); put(cx + y, cy - x, pen); put(cx + x, cy - y, pen);
        ++y;
        if (err < 0) err += 2 * y + 1;
        else { --x; err += 2 * (y - x) + 1; }
    }
}

void TestMachine::draw() {
    fb_.pens.fill(kPenBlack);

    // Tile sheet (one page of the ROM's background graphics)
    for (int row = 0; row < kTileRows; ++row)
        for (int col = 0; col < kTileCols; ++col) {
            const int t = page_ * kTilesPerPage + row * kTileCols + col;
            if (t >= kTileCount) continue;
            const std::uint8_t* src = &tiles_[size_t(t) * 64];
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x) put(col * 8 + x, row * 8 + y, src[y * 8 + x]);
        }

    // Speed ruler: the marker advances exactly one pixel per emulated frame.
    const int ruler_y = 162;
    fill(0, ruler_y, FrameBuffer::kWidth, 6, kPenDark);
    for (int x = 0; x < FrameBuffer::kWidth; x += 33) fill(x, ruler_y, 1, 6, kPenGrey);  // ~0.5 s ticks
    fill(int(frame_ % FrameBuffer::kWidth), ruler_y - 1, 2, 8, kPenYellow);

    // Player panels: dial, pedal, nitro
    const std::uint16_t player_pen[3] = {kPenRed, kPenBlue, kPenYellow};
    for (int p = 0; p < 3; ++p) {
        const int x0 = 8 + p * 106, cy = 204;
        fill(x0 - 4, 174, 102, 64, kPenDark);
        fill(x0 - 4, 174, 102, 2, player_pen[p]);
        // dial: 256 counts per revolution (8-bit counter, like the hardware register)
        const double angle = double(dial_[p]) * (2.0 * 3.14159265358979 / 256.0);
        circle(x0 + 26, cy, 22, kPenGrey);
        line(x0 + 26, cy, x0 + 26 + int(std::lround(std::sin(angle) * 20)), cy - int(std::lround(std::cos(angle) * 20)), kPenWhite);
        // pedal
        const int h = int(last_.player[p].pedal) * 56 / 255;
        fill(x0 + 56, 180, 10, 56, kPenBlack);
        fill(x0 + 56, 236 - h, 10, h, kPenGreen);
        // nitro + coin lamps
        fill(x0 + 74, 186, 16, 16, last_.player[p].nitro ? kPenCyan : kPenBlack);
        fill(x0 + 74, 210, 16, 8, last_.coin[p] ? kPenWhite : kPenBlack);
    }
}

std::unique_ptr<Machine> make_test_machine(const Romset& roms) { return std::make_unique<TestMachine>(roms); }

} // namespace offroad
