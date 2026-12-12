#pragma once
#include <cstdint>

// Video timing of the Leland board, from MAME leland_v.cpp:
//   set_raw(14.318181_MHz_XTAL / 2, 424, 0, 320, 256, 0, 240)
// Everything that depends on "how fast the game runs" derives from these numbers.
namespace offroad::timing {

inline constexpr std::int64_t kVideoXtalHz = 14'318'181;
inline constexpr std::int64_t kPixelClockDivider = 2;
inline constexpr std::int64_t kHTotal = 424;
inline constexpr std::int64_t kVTotal = 256;

inline constexpr int kScreenWidth = 320;
inline constexpr int kScreenHeight = 240;

// One frame lasts (HTotal * VTotal * Divider) / Xtal seconds  (~15.1617 ms).
inline constexpr std::int64_t kFrameXtalTicks = kHTotal * kVTotal * kPixelClockDivider; // 217088

// ~65.956 Hz
inline constexpr double kFrameRateHz = double(kVideoXtalHz) / double(kFrameXtalTicks);

// CPU clocks (MAME leland.cpp / leland_a.cpp).
inline constexpr std::int64_t kZ80ClockHz = 6'000'000;     // 12 MHz XTAL / 2, master and slave
inline constexpr std::int64_t kI80186XtalHz = 16'000'000;  // 8 MHz effective (internal /2)

} // namespace offroad::timing
