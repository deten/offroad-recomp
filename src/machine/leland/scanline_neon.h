#pragma once
#include <arm_neon.h>
#include <cstdint>

namespace offroad::leland {
// The Leland display is 320 pixels. One extra tile covers all eight
// horizontal scroll phases. The foreground always starts on a byte boundary.
inline void scanline_neon(std::uint16_t* dst, const std::uint8_t* fg, const std::uint8_t* prom,
                          const std::uint8_t* tiles, int scroll, int row_bits, int char_bank, int prom_bank, int ty) {
    alignas(16) std::uint8_t bg[328];
    const auto* map = prom + (row_bits | prom_bank);
    const auto* base = tiles + ((char_bank | ((row_bits >> 7) & 0x300)) * 64 + ty * 8);
    const int first = scroll >> 3;
    for (int i = 0; i != 41; ++i) {
        const unsigned p = map[(first + i) & 255];
        auto tile = vld1_u8(base + p * 64);
        vst1_u8(bg + 8 * i, vorr_u8(tile, vdup_n_u8((p >> 5) << 3)));
    }
    const auto* pixels = bg + (scroll & 7);
    for (int x = 0; x < 320; x += 16) {
        auto f = vld1_u8(fg + x / 2);
        auto pair = vzip_u8(vshr_n_u8(f, 4), vand_u8(f, vdup_n_u8(15)));
        auto back = vandq_u8(vld1q_u8(pixels + x), vdupq_n_u8(63));
        vst1q_u16(dst + x, vorrq_u16(vmovl_u8(vget_low_u8(back)), vshll_n_u8(pair.val[0], 6)));
        vst1q_u16(dst + x + 8, vorrq_u16(vmovl_u8(vget_high_u8(back)), vshll_n_u8(pair.val[1], 6)));
    }
}
} // namespace offroad::leland
