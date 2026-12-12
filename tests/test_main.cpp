// Unit tests. They never need game files; pass --romset <path> to also verify a real romset.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <set>
#include <string>

#include <miniz.h>

#include "core/config.h"
#include "core/romset.h"
#include "core/sha1.h"
#include "core/sim_clock.h"
#include "machine/test_machine.h"

using namespace offroad;

static int g_failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);             \
            ++g_failures;                                                           \
        }                                                                           \
    } while (0)

static void test_sha1() {
    CHECK(Sha1::hex("abc", 3) == "a9993e364706816aba3e25717850c26c9cd0d89d");
    CHECK(Sha1::hex("", 0) == "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    const char* two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK(Sha1::hex(two, std::strlen(two)) == "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
}

static void test_crc32() {
    CHECK(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>("123456789"), 9) == 0xcbf43926u);
}

static void test_timing() {
    static_assert(timing::kFrameXtalTicks == 217088);
    static_assert(timing::kFrameRateHz > 65.95 && timing::kFrameRateHz < 65.96);
}

static void test_sim_clock_long_run() {
    // 1000 s of real time in 1 ms steps -> floor(1000 * 14318181 / 217088) frames.
    SimClock c;
    long long frames = 0;
    for (int i = 0; i < 1'000'000; ++i) frames += c.advance(1'000'000);
    const long long expected = 1000LL * 14318181LL / 217088LL;  // 65955
    CHECK(frames == expected);
}

static void test_sim_clock_display_rates() {
    // Same game time regardless of display rate: 10 s at 60, 120, 144 Hz and uneven frames.
    const int rates[] = {60, 120, 144, 165, 240};
    for (int hz : rates) {
        SimClock c;
        long long frames = 0;
        const std::int64_t period = 1'000'000'000LL / hz;
        for (int i = 0; i < hz * 10; ++i) frames += c.advance(period);
        CHECK(frames >= 658 && frames <= 660);
    }
    SimClock c;
    long long frames = 0;
    std::int64_t t = 0;
    for (int i = 0; t < 10'000'000'000LL; ++i) {
        const std::int64_t d = 3'000'000 + (i * 7919 % 20'000'000);  // jittery 3..23 ms
        frames += c.advance(d);
        t += d;
    }
    CHECK(frames >= 658 && frames <= 661);
}

static void test_sim_clock_stall_and_speed() {
    SimClock c;
    CHECK(c.advance(5'000'000'000LL) == SimClock::kMaxCatchUpFrames);  // no fast-forward burst
    SimClock half;
    half.set_speed_percent(50);
    long long frames = 0;
    for (int i = 0; i < 1000; ++i) frames += half.advance(10'000'000);  // 10 s
    CHECK(frames >= 328 && frames <= 330);
}

static void test_romset_table() {
    const auto& t = offroad_rev4_entries();
    CHECK(t.size() == 24);
    std::set<std::string> names;
    for (const auto& e : t) {
        names.insert(e.name);
        const std::uint32_t span = e.kind == LoadKind::Plain ? e.size : e.size * 2 - 1;
        CHECK(e.offset + span <= region_size(e.region));
        CHECK(std::strlen(e.sha1) == 40);
    }
    CHECK(names.size() == t.size());
}

static void test_romset_missing_source() {
    Romset r;
    auto rep = load_romset("this-file-does-not-exist.zip", &r);
    CHECK(!rep.opened);
    CHECK(!rep.ok());
}

static void test_bgr233() {
    CHECK(bgr233_to_xrgb(0x00) == 0x000000u);
    CHECK(bgr233_to_xrgb(0xff) == 0xffffffu);
    CHECK(bgr233_to_xrgb(0x07) == 0xff0000u);  // red = bits 0-2
    CHECK(bgr233_to_xrgb(0x38) == 0x00ff00u);  // green = bits 3-5
    CHECK(bgr233_to_xrgb(0xc0) == 0x0000ffu);  // blue = bits 6-7
}

static void test_machine_runs() {
    auto m = make_test_machine(Romset::blank());
    MachineInputs in;
    in.player[0].dial_counts = 5;
    for (int i = 0; i < 100; ++i) m->run_frame(in);
    CHECK(m->frame_number() == 100);
}

static void test_settings_roundtrip() {
    const auto file = std::filesystem::temp_directory_path() / "offroad-recomp-test-config.ini";
    Settings a;
    a.romset = "C:/games/offroad.zip";
    a.original_view = true;
    a.speed_percent = 90.97;
    a.enhanced.scale = ScaleMode::Stretch;
    a.enhanced.scanlines = 70;
    a.steer_mode = SteerMode::Gyro;
    CHECK(save_settings(file, a));
    Settings b;
    CHECK(load_settings(file, &b));
    CHECK(b.romset == a.romset);
    CHECK(b.original_view);
    CHECK(b.speed_percent > 90.96 && b.speed_percent < 90.98);
    CHECK(b.enhanced.scale == ScaleMode::Stretch);
    CHECK(b.enhanced.scanlines == 70);
    CHECK(b.steer_mode == SteerMode::Gyro);
    std::filesystem::remove(file);
}

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--romset") {
        Romset r;
        auto rep = load_romset(std::filesystem::path(std::u8string(argv[2], argv[2] + std::strlen(argv[2]))), &r);
        std::printf("%s", rep.details().c_str());
        return rep.ok() ? 0 : 1;
    }
    test_sha1();
    test_crc32();
    test_timing();
    test_sim_clock_long_run();
    test_sim_clock_display_rates();
    test_sim_clock_stall_and_speed();
    test_romset_table();
    test_romset_missing_source();
    test_bgr233();
    test_machine_runs();
    test_settings_roundtrip();
    if (g_failures == 0) std::printf("All tests passed\n");
    return g_failures == 0 ? 0 : 1;
}
