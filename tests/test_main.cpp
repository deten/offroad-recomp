// Unit tests. They never need game files; pass --romset <path> to also verify a real romset.
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <miniz.h>

#include "cpu/z80/z80.h"
#include "cpu/z80/z80_ops.h"
#include "recomp/tcc.h"
#include "recomp/codemap.h"
#include "recomp/z80_decode.h"
#include "recomp/translate.h"
#include "recomp/runtime.h"
#include "recomp/m6502_runtime.h"
#include "recomp/w65816_runtime.h"
#include "recomp/w65816_translate.h"
#include <memory>
#include <random>
#include "core/config.h"
#include "core/rewind.h"
#include "core/romset.h"
#include "core/sha1.h"
#include "core/sim_clock.h"
#include "audio/mixer.h"
#include "audio/post.h"
#include "core/args.h"
#include "input/bindings.h"
#include "input/input.h"
#include "input/touch_controls.h"
#include "input/wheel.h"
#include "ui/symbols.h"
#include "machine/code_marks.h"
#include "machine/nes/nes_machine.h"
#include "machine/snes/cart.h"
#include "machine/snes/dsp.h"
#include "machine/snes/snes.h"
#include "machine/snes/snes_machine.h"
#include "machine/snes/snes_ram.h"
#include "cpu/w65816/w65816.h"
#include "cpu/spc700/spc700.h"
#include "machine/leland/eeprom_93c46.h"
#include "machine/leland/leland_sound.h"
#include "machine/leland/pit8254.h"
#include "machine/leland/offroad_machine.h"
#include "track/custom_track.h"
#include "track/track_edit.h"
#include "track/track_field.h"
#include "track/track_hd.h"
#include "machine/leland/offroad_ram.h"
#include "machine/test_machine.h"
#include "core/paths.h"
#include "core/best_times.h"
#include "core/ghost.h"
#include "core/hd_art.h"
#include "core/sha256.h"
#include "core/mods.h"
#include "net/netplay.h"
#include "present/hd_pack.h"
#include "present/hd_board.h"
#include "present/hd_scene.h"
#include "present/image_ops.h"
#include "input/pad_keys.h"
#include "input/pad_pointer.h"
#include "input/step_repeat.h"

const std::filesystem::path& test_temp();  // in test_main.cpp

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

static void test_sim_clock_snes_rate() {
    // The SNES: 357368 master clocks a frame at 21477272 Hz, 60.0988 frames a second.
    SimClock c;
    c.set_rate(21'477'272, 357'368);
    long long frames = 0;
    for (int i = 0; i < 100'000; ++i) frames += c.advance(1'000'000);  // 100 s
    CHECK(frames == 100LL * 21'477'272LL / 357'368LL);                // 6009
    // Locked to 60 Hz: the app's speed for that is 60 / 60.0988 of normal.
    SimClock lock;
    lock.set_rate(21'477'272, 357'368);
    lock.set_speed_percent(60.0 / (21'477'272.0 / 357'368.0) * 100.0);
    frames = 0;
    for (int i = 0; i < 100'000; ++i) frames += lock.advance(1'000'000);
    CHECK(frames >= 5999 && frames <= 6001);
    // And the arcade at its 60 Hz lock speed.
    SimClock arcade;
    arcade.set_speed_percent(60.0 / timing::kFrameRateHz * 100.0);
    frames = 0;
    for (int i = 0; i < 100'000; ++i) frames += arcade.advance(1'000'000);
    CHECK(frames >= 5999 && frames <= 6001);
}

static void test_romset_table() {
    CHECK(offroad_rev4_entries().size() == 24);
    for (int v = 0; v < int(GameVersion::Count); ++v) {
        const GameSet& g = game_set(GameVersion(v));
        CHECK(g.version == GameVersion(v));
        CHECK(find_game_set(g.id) == &g);
        const Romset blank = Romset::blank(g.version);
        std::set<std::string> names;
        for (const auto& e : *g.entries) {
            names.insert(e.name);
            const std::uint32_t span = e.kind == LoadKind::Plain ? e.size : e.size * 2 - 1;
            CHECK(e.offset + span <= blank.region(e.region).size());
            CHECK(std::strlen(e.sha1) == 40);
        }
        CHECK(names.size() == g.entries->size());
    }
    CHECK(game_set(GameVersion::TrackPak).entries->size() == 26);
    CHECK(find_game_set("offroadx") == nullptr);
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
    const auto file = test_temp() / "offroad-recomp-test-config.ini";
    Settings a;
    a.romset = "C:/games/offroad.zip";
    a.original_view = true;
    a.recompile = false;
    a.rewind = false;
    a.run_ahead = 2;
    a.rumble = 40;
    a.speed_percent = 90.97;
    a.enhanced.scale = ScaleMode::Stretch;
    a.enhanced.scanlines = 70;
    a.steer_mode = SteerMode::Gyro;
    a.enhanced.filter = FilterMode::Sharp;
    a.enhanced.crt = true;
    a.enhanced.brightness = -15;
    a.enhanced.contrast = 120;
    a.enhanced.saturation = 0;
    a.ui_scale = 150;
    a.pause_unfocused = false;
    a.control_hints = false;
    a.frame_limit = FrameLimit::Game;
    a.enhanced.blur_border = true;
    a.sound = SoundCharacter::Cabinet;
    a.stereo_wide = true;
    a.audio_latency = 2;
    a.music_volume = 30;
    a.effects_volume = 0;
    a.audio_device = "Speakers (USB Audio)";
    a.enhanced.gamma = 130;
    a.colour_filter = ColourFilter::Deutan;
    a.keys[std::size_t(Bind::Gas)] = "W,Left Shift";
    a.pad_buttons[std::size_t(Bind::Nitro)] = "rightshoulder";
    a.game_version = "offroad3";
    CHECK(save_settings(file, a));
    Settings b;
    CHECK(load_settings(file, &b));
    CHECK(b.romset == a.romset);
    CHECK(b.original_view);
    CHECK(b.speed_percent > 90.96 && b.speed_percent < 90.98);
    CHECK(b.enhanced.scale == ScaleMode::Stretch);
    CHECK(b.enhanced.scanlines == 70);
    CHECK(b.steer_mode == SteerMode::Gyro);
    CHECK(b.recompile == a.recompile);
    CHECK(b.rewind == a.rewind);
    CHECK(b.run_ahead == 2);
    CHECK(b.rumble == 40);
    CHECK(b.enhanced.filter == FilterMode::Sharp && b.enhanced.crt);
    CHECK(b.enhanced.brightness == -15 && b.enhanced.contrast == 120 && b.enhanced.saturation == 0);
    CHECK(b.ui_scale == 150 && !b.pause_unfocused && !b.control_hints && b.game_version == "offroad3");
    CHECK(b.frame_limit == FrameLimit::Game && b.enhanced.blur_border);
    CHECK(b.sound == SoundCharacter::Cabinet && b.stereo_wide && b.audio_latency == 2);
    CHECK(b.music_volume == 30 && b.effects_volume == 0);
    CHECK(b.audio_device == "Speakers (USB Audio)" && b.enhanced.gamma == 130 && b.colour_filter == ColourFilter::Deutan);
    CHECK(b.keys == a.keys && b.pad_buttons == a.pad_buttons);
    // An older file with the on/off smooth filter.
    {
        std::ofstream f(file, std::ios::trunc);
        f << "enhanced.linear_filter = 1\n";
    }
    Settings c;
    CHECK(load_settings(file, &c) && c.enhanced.filter == FilterMode::Smooth);
    std::filesystem::remove(file);
}

static void test_step_repeat() {
    StepRepeat r;
    const std::uint64_t ms = 1'000'000;
    constexpr float step = StepRepeat::kCountsPerStep;
    CHECK(r.update(0, 0) == 0);
    CHECK(r.update(1, 10 * ms) == step);   // a tap: one step
    CHECK(r.update(1, 26 * ms) == 0);      // still held, a frame later
    CHECK(r.update(1, 300 * ms) == 0);     // a slightly long tap: still one step
    CHECK(r.update(0, 316 * ms) == 0);
    CHECK(r.update(-1, 400 * ms) == -step);  // the other way
    CHECK(r.update(0, 416 * ms) == 0);
    // Held: one step, then after the delay one per repeat interval.
    int steps = 0;
    for (std::uint64_t t = 1000 * ms; t < 2000 * ms; t += 16 * ms) steps += r.update(1, t) != 0 ? 1 : 0;
    CHECK(steps == 1 + 1 + (1000 - 400 - 1) / 150);  // first press, first repeat at 400 ms, then every 150 ms
    // Changing direction while held steps at once.
    CHECK(r.update(-1, 2000 * ms) == -step);
    // A long stall (window dragged, breakpoint) gives one step, not a burst.
    CHECK(r.update(-1, 9000 * ms) == -step);
    CHECK(r.update(-1, 9016 * ms) == 0);
    // The step must move the game's cursor exactly once: 11 right, 10 left (docs/ram-map.md).
    static_assert(StepRepeat::kCountsPerStep >= 11 && StepRepeat::kCountsPerStep <= 31);
}

// Level of a sine at `hz` after the post stage (left channel), relative to its input.
static double post_gain(bool cabinet, double hz) {
    audio::Post p;
    p.configure(cabinet, false, 48000);
    std::vector<float> in(48000), out;
    for (std::size_t i = 0; i < in.size(); ++i) in[i] = float(0.5 * std::sin(2 * 3.14159265358979 * hz * double(i) / 48000.0));
    p.process(in.data(), in.size(), out);
    double a = 0, b = 0;
    for (std::size_t i = 24000; i < in.size(); ++i) {  // after the filters settle
        a += double(in[i]) * in[i];
        b += double(out[2 * i]) * out[2 * i];
    }
    return std::sqrt(b / a);
}

static void test_audio_post() {
    // Clean and mono: both channels are the input, unchanged.
    audio::Post p;
    p.configure(false, false, 48000);
    const float in[5] = {0.0f, 0.25f, -0.5f, 1.0f, -1.0f};
    std::vector<float> out;
    p.process(in, 5, out);
    CHECK(out.size() == 10);
    for (int i = 0; i < 5; ++i) CHECK(out[std::size_t(2 * i)] == in[i] && out[std::size_t(2 * i + 1)] == in[i]);
    // Cabinet: passes the middle, rolls off hiss and rumble.
    CHECK(post_gain(true, 1000) > 0.95 && post_gain(true, 1000) < 1.05);
    CHECK(post_gain(true, 15000) < 0.3);
    CHECK(post_gain(true, 20) < 0.5);
    CHECK(post_gain(false, 15000) > 0.99);
    // Wide: left + right is twice the input, sample for sample.
    audio::Post w;
    w.configure(false, true, 48000);
    std::vector<float> noise(2000), wout;
    std::mt19937 rng(7);
    for (auto& x : noise) x = std::uniform_real_distribution<float>(-1, 1)(rng);
    w.process(noise.data(), noise.size(), wout);
    bool sums = true, differs = false;
    for (std::size_t i = 0; i < noise.size(); ++i) {
        sums = sums && std::fabs(wout[2 * i] + wout[2 * i + 1] - 2 * noise[i]) < 1e-5f;
        differs = differs || wout[2 * i] != wout[2 * i + 1];
    }
    CHECK(sums && differs);
}

static void test_image_ops() {
    PresentSettings s;
    for (std::uint32_t c : {0x000000u, 0xffffffu, 0x123456u, 0xff8000u}) CHECK(adjust_colour(c, s) == c);  // neutral
    s.saturation = 0;
    const std::uint32_t grey = adjust_colour(0xff0000u, s);
    CHECK(((grey >> 16) & 0xff) == ((grey >> 8) & 0xff) && ((grey >> 8) & 0xff) == (grey & 0xff));
    s = PresentSettings{};
    s.brightness = 50;
    CHECK(adjust_colour(0x000000u, s) == 0x7f7f7fu || adjust_colour(0x000000u, s) == 0x808080u);
    CHECK(adjust_colour(0xffffffu, s) == 0xffffffu);  // clamps

    // Gamma: black and white stay put, mid-grey lightens above 100 and darkens below.
    s = PresentSettings{};
    s.gamma = 150;
    CHECK(adjust_colour(0x000000u, s) == 0 && adjust_colour(0xffffffu, s) == 0xffffffu);
    CHECK((adjust_colour(0x808080u, s) & 0xff) > 0xa0);
    s.gamma = 70;
    CHECK((adjust_colour(0x808080u, s) & 0xff) < 0x60);

    // Colour-blind filters: greys barely move, and the filtered red and green are further
    // apart, as that eye sees them, than the originals.
    auto dist = [](std::uint32_t a, std::uint32_t b) {
        int d = 0;
        for (int sh : {16, 8, 0}) d += std::abs(int((a >> sh) & 0xff) - int((b >> sh) & 0xff));
        return d;
    };
    for (ColourFilter f : {ColourFilter::Protan, ColourFilter::Deutan, ColourFilter::Tritan}) {
        s = PresentSettings{};
        s.colour_filter = f;
        CHECK(dist(adjust_colour(0x808080u, s), 0x808080u) <= 6);
        CHECK(dist(adjust_colour(0xffffffu, s), 0xffffffu) <= 6);
    }
    for (ColourFilter f : {ColourFilter::Protan, ColourFilter::Deutan}) {
        s.colour_filter = f;
        const std::uint32_t red = 0xc03020u, green = 0x30a030u;
        const int before = dist(simulate_colour_blindness(red, f), simulate_colour_blindness(green, f));
        const int after = dist(simulate_colour_blindness(adjust_colour(red, s), f),
                               simulate_colour_blindness(adjust_colour(green, s), f));
        CHECK(after > before);
    }
    {
        s.colour_filter = ColourFilter::Tritan;  // blue against green, which tritan eyes confuse
        const std::uint32_t blue = 0x3060e0u, green = 0x30c090u;
        const auto f = ColourFilter::Tritan;
        const int before = dist(simulate_colour_blindness(blue, f), simulate_colour_blindness(green, f));
        const int after = dist(simulate_colour_blindness(adjust_colour(blue, s), f),
                               simulate_colour_blindness(adjust_colour(green, s), f));
        CHECK(after > before);
    }

    // CRT: black stays black; white keeps every stripe bright; red lights only its own stripe fully.
    const std::uint32_t src[4] = {0x000000u, 0xffffffu, 0xff0000u, 0xffffffu};
    std::vector<std::uint32_t> dst(std::size_t(2 * 2) * kCrtScale * kCrtScale);
    crt_expand(src, 2, 2, 0, dst.data());
    const int dw = 2 * kCrtScale;
    for (int c = 0; c < kCrtScale; ++c) CHECK(dst[std::size_t(c)] == 0);
    for (int c = 0; c < kCrtScale; ++c) CHECK((dst[std::size_t(kCrtScale + c)] & 0xff) >= 0xe0 && ((dst[std::size_t(kCrtScale + c)] >> 16) & 0xff) >= 0xe0);
    const std::uint32_t red_row = std::size_t(kCrtScale) * std::size_t(dw);  // row 3: source row 1, red pixel
    CHECK(dst[red_row] == 0xff0000u);
    CHECK(((dst[red_row + 1] >> 16) & 0xff) < 0xff);
    // Box average: a 32x16 image of two flat halves gives their two colours.
    {
        std::vector<std::uint32_t> img(32 * 16);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 32; ++x) img[std::size_t(y * 32 + x)] = x < 16 ? 0x204060u : 0xff0000u;
        img[0] = 0x2040ffu;  // one odd pixel moves the blue average a little
        std::uint32_t avg[2] = {};
        box_average(img.data(), 32, 16, 16, avg);
        CHECK((avg[0] & 0xffff00u) == 0x204000u && (avg[0] & 0xff) == 0x60 + (0xff - 0x60) / 256);
        CHECK(avg[1] == 0xff0000u);
    }
    // Scanlines darken the gap row and nothing else.
    std::vector<std::uint32_t> lines(dst.size());
    crt_expand(src, 2, 2, 100, lines.data());
    CHECK(lines[std::size_t(dw) + kCrtScale] == dst[std::size_t(dw) + kCrtScale]);
    CHECK((lines[std::size_t(2 * dw) + kCrtScale] & 0xff) < (dst[std::size_t(2 * dw) + kCrtScale] & 0xff));
}

// --- Z80: timing and interrupts (ZEXDOC/ZEXALL cover results and flags) -------------
namespace {
struct TestZ80 {
    std::uint8_t mem[0x10000]{};
    z80::Bus bus;
    z80::Cpu cpu;
    TestZ80() {
        bus.map_read(0, 0x10000, mem);
        bus.map_write(0, 0x10000, mem);
        bus.in = [](void*, std::uint16_t) -> std::uint8_t { return 0xff; };
        bus.out = [](void*, std::uint16_t, std::uint8_t) {};
        cpu.bus = &bus;
        cpu.reset();
        cpu.sp = 0xf000;
    }
    void load(std::uint16_t at, std::initializer_list<std::uint8_t> bytes) {
        for (auto b : bytes) mem[at++] = b;
    }
};
} // namespace

// --- Recompiler: the decoder must agree with the interpreter on every opcode ------------
static void test_z80_decode() {
    std::vector<std::vector<std::uint8_t>> forms;
    for (int op = 0; op < 256; ++op) {
        if (op == 0xcb || op == 0xed || op == 0xdd || op == 0xfd) continue;
        forms.push_back({std::uint8_t(op)});
        forms.push_back({0xdd, std::uint8_t(op)});
        forms.push_back({0xfd, std::uint8_t(op)});
    }
    for (int op = 0; op < 256; ++op) {
        forms.push_back({0xcb, std::uint8_t(op)});
        forms.push_back({0xed, std::uint8_t(op)});
        forms.push_back({0xdd, 0xcb, 0x05, std::uint8_t(op)});
        forms.push_back({0xfd, 0xcb, 0xfb, std::uint8_t(op)});
    }
    int bad = 0;
    for (const auto& f : forms) {
        for (std::uint8_t flags : {std::uint8_t(0x00), std::uint8_t(0xff)}) {
            TestZ80 m;
            const std::uint16_t at = 0x4000;
            std::uint8_t bytes[8] = {0, 0, 0, 0, 0x12, 0x34, 0x56, 0x78};
            for (std::size_t i = 0; i < f.size(); ++i) bytes[i] = f[i];
            for (std::size_t i = f.size(); i < 4; ++i) bytes[i] = std::uint8_t(0x21 + i);  // operands
            for (int i = 0; i < 8; ++i) m.mem[at + i] = bytes[i];
            m.cpu.pc = at;
            m.cpu.f = flags;
            // Block instructions and DJNZ must not repeat: LDIR/CPIR count BC, the rest B.
            m.cpu.set_bc(f[0] == 0xed && (f[1] & 0xc6) == 0x80 ? 0x0001 : 0x0101);
            m.cpu.set_hl(0x8000);
            m.cpu.set_ix(0x8100);
            m.cpu.set_iy(0x8200);
            const recomp::Insn in = recomp::decode(bytes, at);
            if (in.odd) continue;
            const bool taken = z80::cond(m.cpu, (f.back() >> 3) & 7);
            const std::uint16_t sp0 = m.cpu.sp;
            m.cpu.step();
            const std::uint16_t next = std::uint16_t(at + in.len);
            std::uint16_t want = next;
            bool check = true;
            switch (in.flow) {
            case recomp::Flow::Jump:
            case recomp::Flow::Call: want = in.target; break;
            case recomp::Flow::CondJump:
                if (in.op == 0x10) want = next;  // DJNZ with B = 1
                else if (in.op == 0x18 || (in.op & 0xc7) == 0xc2) want = taken ? in.target : next;
                else want = z80::cond(m.cpu, ((in.op >> 3) & 7) - 4) ? in.target : next;
                break;
            case recomp::Flow::CondCall: want = taken ? in.target : next; break;
            case recomp::Flow::Indirect: want = in.pfx == 1 ? 0x8100 : in.pfx == 2 ? 0x8200 : 0x8000; break;
            case recomp::Flow::Ret:
            case recomp::Flow::CondRet: check = in.flow == recomp::Flow::CondRet && !taken; break;
            default: break;
            }
            if (in.flow == recomp::Flow::Call && m.cpu.sp != std::uint16_t(sp0 - 2)) check = false, ++bad;
            if (check && m.cpu.pc != want) {
                if (bad < 10)
                    std::printf("FAIL decode %02x %02x %02x %02x: len %d flow %d -> pc %04x, interpreter %04x\n", bytes[0],
                                bytes[1], bytes[2], bytes[3], in.len, int(in.flow), want, m.cpu.pc);
                ++bad;
            }
        }
    }
    CHECK(bad == 0);
}

// Code discovery on a tiny layout: a fixed ROM page and two banks behind one window.
static void test_codemap() {
    std::vector<std::uint8_t> rom(0x3000, 0x00);
    // fixed 0000: JP 0x1000 (bank window) ; 0003: unreachable
    const std::uint8_t fixed[] = {0xc3, 0x00, 0x10, 0x76};
    std::copy(std::begin(fixed), std::end(fixed), rom.begin());
    // bank A (rom 0x1000, preferred): 1000: CALL 0x0010 ; JR -5 (to 1000)
    const std::uint8_t a[] = {0xcd, 0x10, 0x00, 0x18, 0xfb};
    std::copy(std::begin(a), std::end(a), rom.begin() + 0x1000);
    rom[0x10] = 0xc9;  // 0010: RET
    recomp::CpuLayout l;
    l.regions.push_back({rom.data(), std::uint32_t(rom.size())});
    l.placements.push_back({0, 0x0000, 0x1000, 0x0000});
    l.placements.push_back({0, 0x1000, 0x2000, 0x1000, true});
    l.placements.push_back({0, 0x2000, 0x3000, 0x1000});
    l.vectors = {0x0000};
    recomp::CodeMap cm(l);
    cm.add_vectors();
    cm.discover();
    CHECK(cm.contains({0, 0x0000}) && !cm.contains({0, 0x0003}));
    CHECK(cm.contains({0, 0x1000}) && cm.contains({0, 0x1003}) && cm.contains({0, 0x0010}));
    CHECK(!cm.contains({0, 0x2000}));  // the other bank is only found at run time
    CHECK(cm.instruction_count() == 4);
    recomp::CodeMap again(l);
    again.load_entries(cm.save_entries() + "0:02000\nbad line\n9:00000\n");
    again.discover();
    CHECK(again.contains({0, 0x2000}) && again.contains({0, 0x1003}));
    // key_at: the page table decides which bank the window shows.
    const std::uint8_t* pages[256] = {};
    pages[0x10] = rom.data() + 0x2000;
    recomp::CodeKey k;
    CHECK(l.key_at(pages, 0x1005, &k) && k.offset == 0x2005);
    CHECK(!l.key_at(pages, 0x5000, &k));
}

// --- Translator: every instruction form, compiled, against the interpreter ---------------
namespace {
std::vector<std::vector<std::uint8_t>> all_forms() {
    std::vector<std::vector<std::uint8_t>> forms;
    for (int op = 0; op < 256; ++op) {
        if (op == 0xcb || op == 0xed || op == 0xdd || op == 0xfd) continue;
        forms.push_back({std::uint8_t(op)});
        forms.push_back({0xdd, std::uint8_t(op)});
        forms.push_back({0xfd, std::uint8_t(op)});
    }
    for (int op = 0; op < 256; ++op) {
        forms.push_back({0xcb, std::uint8_t(op)});
        forms.push_back({0xed, std::uint8_t(op)});
        forms.push_back({0xdd, 0xcb, 0x05, std::uint8_t(op)});
        forms.push_back({0xfd, 0xcb, 0xfb, std::uint8_t(op)});
    }
    return forms;
}
struct RandomZ80 {
    std::vector<std::uint8_t> mem = std::vector<std::uint8_t>(0x10000);
    z80::Bus bus;
    z80::Cpu cpu;
    explicit RandomZ80(std::uint32_t seed) {
        std::mt19937 rng(seed);
        for (auto& b : mem) b = std::uint8_t(rng());
        bus.map_read(0, 0x10000, mem.data());
        bus.map_write(0, 0x10000, mem.data());
        bus.in = [](void*, std::uint16_t) -> std::uint8_t { return 0x5a; };
        bus.out = [](void*, std::uint16_t, std::uint8_t) {};
        cpu.bus = &bus;
        std::uint8_t* regs[] = {&cpu.a, &cpu.f, &cpu.b, &cpu.c, &cpu.d, &cpu.e, &cpu.h, &cpu.l,
                                &cpu.ixh, &cpu.ixl, &cpu.iyh, &cpu.iyl, &cpu.i, &cpu.r};
        for (auto* r : regs) *r = std::uint8_t(rng());
        cpu.sp = std::uint16_t(rng());
        cpu.wz = std::uint16_t(rng());
        cpu.af_ = std::uint16_t(rng()); cpu.bc_ = std::uint16_t(rng());
        cpu.de_ = std::uint16_t(rng()); cpu.hl_ = std::uint16_t(rng());
        cpu.iff1 = cpu.iff2 = std::uint8_t(rng() & 1);
        cpu.im = std::uint8_t(rng() % 3);
        cpu.cycles = 1000;
    }
};
bool same_state(const RandomZ80& a, const RandomZ80& b) {
    const z80::Cpu &x = a.cpu, &y = b.cpu;
    return x.a == y.a && x.f == y.f && x.bc() == y.bc() && x.de() == y.de() && x.hl() == y.hl() && x.ix() == y.ix() &&
           x.iy() == y.iy() && x.sp == y.sp && x.pc == y.pc && x.wz == y.wz && x.af_ == y.af_ && x.bc_ == y.bc_ &&
           x.de_ == y.de_ && x.hl_ == y.hl_ && x.i == y.i && x.r == y.r && x.im == y.im && x.iff1 == y.iff1 &&
           x.iff2 == y.iff2 && x.halted == y.halted && x.ei_shadow == y.ei_shadow && x.cycles == y.cycles &&
           a.mem == b.mem;
}
} // namespace

static void test_translator() {
    recomp::Compiler cc;
    if (!cc.load()) { std::printf("FAIL embedded compiler: %s\n", cc.error().c_str()); ++g_failures; return; }
    const auto forms = all_forms();
    const std::uint16_t at = 0x4000;
    static recomp::Placement place{0, 0x4000, 0x4100, 0x4000};
    std::vector<recomp::Insn> insns;
    std::string src = recomp::z80_sem_source();
    src += recomp::translate_prelude();
    for (std::size_t i = 0; i < forms.size(); ++i) {
        std::uint8_t bytes[8] = {0, 0, 0, 0, 0x12, 0x34, 0x56, 0x78};
        for (std::size_t k = 0; k < forms[i].size(); ++k) bytes[k] = forms[i][k];
        for (std::size_t k = forms[i].size(); k < 4; ++k) bytes[k] = std::uint8_t(0x81 + 0x13 * k);  // operands
        recomp::CodeUnit u;
        u.place = &place;
        u.insns.push_back(recomp::decode(bytes, at));
        insns.push_back(u.insns.back());
        src += recomp::translate_unit(u, "form" + std::to_string(i));
    }
    auto mod = cc.compile(src, {{"z80_sz", z80_sz}, {"z80_szp", z80_szp}});
    if (!mod) { std::printf("FAIL compile: %.400s\n", cc.error().c_str()); ++g_failures; return; }

    using Fn = int (*)(z80_regs*, std::uint32_t, std::uint64_t, int);
    int bad = 0, ran = 0;
    for (std::size_t i = 0; i < forms.size(); ++i) {
        auto fn = reinterpret_cast<Fn>(mod->symbol(("form" + std::to_string(i)).c_str()));
        if (!fn) { ++bad; continue; }
        for (std::uint32_t seed = 1; seed <= 12; ++seed) {
            RandomZ80 a(seed * 7919u + std::uint32_t(i)), b(seed * 7919u + std::uint32_t(i));
            for (std::size_t k = 0; k < 4; ++k) a.mem[at + k] = b.mem[at + k] = 0;
            std::uint8_t bytes[4] = {0, 0, 0, 0};
            for (std::size_t k = 0; k < forms[i].size(); ++k) bytes[k] = forms[i][k];
            for (std::size_t k = forms[i].size(); k < 4; ++k) bytes[k] = std::uint8_t(0x81 + 0x13 * k);
            for (std::size_t k = 0; k < 4; ++k) a.mem[at + k] = b.mem[at + k] = bytes[k];
            a.cpu.pc = b.cpu.pc = at;
            a.cpu.step();
            // One instruction: the target is the next cycle, so a repeat stops after one round.
            const int r = fn(&b.cpu, 0, b.cpu.cycles + 1, 1);  // I/O allowed: the scheduler synced
            if (r == recomp::kExitStep && insns[i].odd) break;
            // A repeating block I/O instruction stops in front of its next round.
            const bool io_repeat = r == recomp::kExitIo && insns[i].io && b.cpu.pc == at;
            ++ran;
            if ((r != recomp::kExitDispatch && !io_repeat) || !same_state(a, b)) {
                if (bad < 8)
                    std::printf("FAIL translate %02x %02x %02x %02x (seed %u): ret %d pc %04x/%04x cyc %llu/%llu f %02x/%02x\n",
                                bytes[0], bytes[1], bytes[2], bytes[3], seed, r, a.cpu.pc, b.cpu.pc,
                                static_cast<unsigned long long>(a.cpu.cycles), static_cast<unsigned long long>(b.cpu.cycles),
                                a.cpu.f, b.cpu.f);
                ++bad;
                break;
            }
        }
    }
    CHECK(bad == 0);
    CHECK(ran > 20000);
}

// --- Embedded compiler: z80_sem.h compiled by TinyCC must match the interpreter ------
// The on-screen controls: which finger holds what, on a phone's wide screen with a notch.
static void test_touch_layout() {
    using B = TouchLayout::Button;
    auto near = [](float a, float b) { return std::fabs(a - b) < 0.001f; };
    for (const SDL_FRect safe : {SDL_FRect{90, 0, 2220, 1080}, SDL_FRect{0, 0, 2048, 1536}, SDL_FRect{0, 0, 1280, 720}}) {
        TouchLayout t;
        t.place(safe);
        for (int i = 0; i < TouchLayout::kButtons; ++i) {  // all on the screen, and apart as drawn
            const auto& s = t.spot(B(i));
            CHECK(s.x - s.r >= safe.x && s.x + s.r <= safe.x + safe.w && s.y - s.r >= safe.y && s.y + s.r <= safe.y + safe.h);
            CHECK(std::hypot(s.x - t.stick().x, s.y - t.stick().y) > s.r + t.stick().r);
            for (int j = 0; j < i; ++j) {
                const auto& o = t.spot(B(j));
                CHECK(std::hypot(s.x - o.x, s.y - o.y) > s.r + o.r);
            }
        }
        const auto gas = t.spot(B::Gas), nitro = t.spot(B::Nitro), menu = t.spot(B::Menu), rest = t.stick();
        t.down(1, gas.x, gas.y);
        CHECK(t.held(B::Gas) && !t.held(B::Nitro));
        t.down(2, rest.x + rest.r, rest.y);  // steering with the other thumb
        CHECK(t.held(B::Gas) && near(t.stick_x(), 1.0f) && near(t.stick_y(), 0.0f));
        // Between gas and nitro a thumb holds both, and then nitro alone.
        const float gap = std::hypot(gas.x - nitro.x, gas.y - nitro.y), k = (gas.r + (gap - gas.r - nitro.r) / 2) / gap;
        t.move(1, gas.x + (nitro.x - gas.x) * k, gas.y + (nitro.y - gas.y) * k);
        CHECK(t.held(B::Gas) && t.held(B::Nitro));
        t.move(1, nitro.x, nitro.y);
        CHECK(!t.held(B::Gas) && t.held(B::Nitro));
        t.move(1, menu.x, menu.y);  // sliding never opens the menu
        CHECK(!t.held(B::Menu) && !t.held(B::Nitro));
        t.up(1);
        t.down(1, menu.x, menu.y);
        CHECK(t.held(B::Menu));
        t.up(1);
        CHECK(!t.held(B::Menu) && near(t.stick_x(), 1.0f));
        // Dragged far past its edge the stick follows, so a small turn back is felt.
        t.move(2, rest.x + rest.r * 4, rest.y);
        CHECK(near(t.stick_x(), 1.0f));
        t.move(2, rest.x + rest.r * 2.5f, rest.y);
        CHECK(t.stick_x() < 0.0f);
        t.up(2);
        CHECK(near(t.stick_x(), 0.0f));
        // Mostly sideways is no Up or Down; straight up is.
        t.down(3, rest.x, rest.y);
        t.move(3, rest.x + rest.r * 0.8f, rest.y - rest.r * 0.7f);
        CHECK(near(t.stick_y(), 0.0f) && t.stick_x() > 0.5f);
        t.move(3, rest.x, rest.y - rest.r);
        CHECK(near(t.stick_y(), -1.0f) && near(t.stick_x(), 0.0f));
        t.release_all();
        CHECK(near(t.stick_y(), 0.0f));
        // Away from where it rests, the stick comes to the thumb.
        t.down(4, safe.x + safe.w * 0.4f, safe.y + safe.h * 0.4f);
        CHECK(near(t.stick_x(), 0.0f) && t.stick().x == safe.x + safe.w * 0.4f);
        t.up(4);
        t.up(99);  // one it never saw
    }
}

// The whole way: fingers to the pretend gamepad, as the game reads it.
static void test_touch_pad() {
    if (!SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_EVENTS)) return;
    SDL_Surface* picture = SDL_CreateSurface(1600, 720, SDL_PIXELFORMAT_XRGB8888);
    SDL_Renderer* r = SDL_CreateSoftwareRenderer(picture);
    {
        Settings s;
        Input in;
        TouchControls touch;
        in.configure(s);
        touch.configure(s);
        touch.plug_in();
        CHECK(touch.pad() != 0);
        in.set_touch_pad(touch.pad());
        auto pump = [&] {
            std::vector<Action> actions;
            SDL_Event e;
            while (SDL_PollEvent(&e)) in.handle_event(e, &actions);
            return actions;
        };
        pump();
        CHECK(in.pads().size() == 1);
        MachineInputs m = in.sample_frame();
        CHECK(m.player[0].pedal == 0 && !m.player[0].nitro && m.player[0].dial_counts == 0 && !in.rewind_held());

        const_cast<TouchLayout&>(touch.layout()).place({0, 0, 1600, 720});
        auto finger = [&](Uint32 type, SDL_FingerID id, float x, float y) {
            SDL_Event e{};
            e.type = type;
            e.tfinger.fingerID = id;
            e.tfinger.x = x / 1600.0f;
            e.tfinger.y = y / 720.0f;
            return touch.handle_event(e, r);
        };
        using B = TouchLayout::Button;
        const auto at = [&](B b) { return touch.layout().spot(b); };
        CHECK(!finger(SDL_EVENT_FINGER_DOWN, 1, at(B::Gas).x, at(B::Gas).y));  // hidden: left to the menus
        touch.show(true);
        CHECK(finger(SDL_EVENT_FINGER_DOWN, 1, at(B::Gas).x, at(B::Gas).y));
        const auto st = touch.layout().stick();
        finger(SDL_EVENT_FINGER_DOWN, 2, st.x - st.r, st.y);
        pump();
        m = in.sample_frame();
        CHECK(m.player[0].pedal == 255 && m.player[0].dial_counts < -1 && m.player[0].steer == -1 && m.player[0].vertical == 0);
        finger(SDL_EVENT_FINGER_DOWN, 3, at(B::Rewind).x, at(B::Rewind).y);
        pump();
        CHECK(in.rewind_held());
        finger(SDL_EVENT_FINGER_UP, 3, 0, 0);
        finger(SDL_EVENT_FINGER_DOWN, 3, at(B::Menu).x, at(B::Menu).y);
        const auto acts = pump();
        CHECK(std::find(acts.begin(), acts.end(), Action::Menu) != acts.end());
        // The menu opens: nothing stays held behind it.
        touch.show(false);
        pump();
        m = in.sample_frame();
        CHECK(m.player[0].pedal == 0 && m.player[0].dial_counts == 0 && !in.rewind_held());
        // Gas bound to another button: the screen's Gas presses that.
        bind_pad(s, Bind::Gas, "x");
        in.configure(s);
        touch.configure(s);
        touch.show(true);
        finger(SDL_EVENT_FINGER_DOWN, 1, at(B::Gas).x, at(B::Gas).y);
        pump();
        CHECK(in.sample_frame().player[0].pedal == 255);
        // A real controller takes over: the pretend one goes.
        touch.unplug();
        pump();
        CHECK(in.pads().empty() && touch.pad() == 0 && !in.take_lost());  // no seat kept, no "unplugged" pause
        // And comes back into player 1's seat, whoever has it.
        SDL_VirtualJoystickDesc d;
        SDL_INIT_INTERFACE(&d);
        d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        d.naxes = SDL_GAMEPAD_AXIS_COUNT;
        d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        const SDL_JoystickID other = SDL_AttachVirtualJoystick(&d);
        pump();
        touch.plug_in();
        in.set_touch_pad(touch.pad());
        pump();
        CHECK(in.pads().size() == 2 && in.pads()[0].id == touch.pad());
        touch.close();
        SDL_DetachVirtualJoystick(other);
        pump();
    }
    SDL_DestroyRenderer(r);
    SDL_DestroySurface(picture);
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD | SDL_INIT_EVENTS);
}

static void test_tcc_semantics() {
    recomp::Compiler cc;
    CHECK(!cc.load("no-such-folder/"));
    if (!cc.load()) {
        std::printf("FAIL embedded compiler: %s\n", cc.error().c_str());
        ++g_failures;
        return;
    }
    std::string src = recomp::z80_sem_source();
    src += R"(
void alu_sweep(z80_regs* c, uint8_t* out) {
    int op, a, v, carry;
    for (op = 0; op < 8; ++op)
        for (carry = 0; carry < 2; ++carry)
            for (a = 0; a < 256; ++a)
                for (v = 0; v < 256; ++v) {
                    c->a = (uint8_t)a; c->f = (uint8_t)(carry ? 0xd5 : 0x2a);
                    z80_alu(c, op, (uint8_t)v);
                    *out++ = c->a; *out++ = c->f;
                }
}
uint16_t through_bus(z80_regs* c) {
    z80_push16(c, 0xbeef);
    z80_wr8(c, 0x8000, 0x12);           /* unmapped: goes through the callback */
    return (uint16_t)(z80_pop16(c) + z80_rd8(c, 0x8001));
}
)";
    auto bad = cc.compile("int f( {", {});
    CHECK(!bad && !cc.error().empty());
    auto mod = cc.compile(src, {{"z80_sz", z80_sz}, {"z80_szp", z80_szp}});
    if (!mod) {
        std::printf("FAIL compile: %s\n", cc.error().c_str());
        ++g_failures;
        return;
    }
    auto sweep = reinterpret_cast<void (*)(z80_regs*, std::uint8_t*)>(mod->symbol("alu_sweep"));
    auto bus_fn = reinterpret_cast<std::uint16_t (*)(z80_regs*)>(mod->symbol("through_bus"));
    CHECK(sweep && bus_fn);
    if (!sweep || !bus_fn) return;

    std::vector<std::uint8_t> got(8 * 2 * 256 * 256 * 2);
    z80::Cpu c;
    sweep(&c, got.data());
    std::size_t n = 0, bad_count = 0;
    for (int op = 0; op < 8; ++op)
        for (int carry = 0; carry < 2; ++carry)
            for (int a = 0; a < 256; ++a)
                for (int v = 0; v < 256; ++v) {
                    c.a = std::uint8_t(a); c.f = std::uint8_t(carry ? 0xd5 : 0x2a);
                    z80::alu(c, op, std::uint8_t(v));
                    if (got[n] != c.a || got[n + 1] != c.f) ++bad_count;
                    n += 2;
                }
    CHECK(bad_count == 0);

    TestZ80 m;
    m.bus.map_write(0x8000, 0x100, nullptr);
    m.bus.map_read(0x8000, 0x100, nullptr);
    static std::uint8_t last_write[2];
    m.bus.write = [](void*, std::uint16_t a, std::uint8_t v) { last_write[0] = std::uint8_t(a); last_write[1] = v; };
    m.bus.read = [](void*, std::uint16_t a) -> std::uint8_t { return std::uint8_t(a); };
    CHECK(bus_fn(&m.cpu) == 0xbeef + 0x01);
    CHECK(m.cpu.sp == 0xf000);
    CHECK(last_write[0] == 0x00 && last_write[1] == 0x12);
}

static void test_z80_timing() {
    struct Case { std::initializer_list<std::uint8_t> code; int t; };
    const Case cases[] = {
        {{0x00}, 4},                        // NOP
        {{0x01, 0x34, 0x12}, 10},           // LD BC,nn
        {{0xdd, 0x7e, 0x05}, 19},           // LD A,(IX+5)
        {{0xdd, 0x36, 0x05, 0x99}, 19},     // LD (IX+5),n
        {{0xdd, 0x34, 0x05}, 23},           // INC (IX+5)
        {{0xdd, 0x21, 0x00, 0x80}, 14},     // LD IX,nn
        {{0xdd, 0x24}, 8},                  // INC IXH
        {{0xdd, 0xcb, 0x05, 0x06}, 23},     // RLC (IX+5)
        {{0xdd, 0xcb, 0x05, 0x46}, 20},     // BIT 0,(IX+5)
        {{0xcb, 0x46}, 12},                 // BIT 0,(HL)
        {{0xcb, 0x06}, 15},                 // RLC (HL)
        {{0xcd, 0x00, 0x20}, 17},           // CALL nn
        {{0xed, 0xb0}, 21},                 // LDIR with BC=2 (repeats)
        {{0xed, 0x4b, 0x00, 0x30}, 20},     // LD BC,(nn)
        {{0xe3}, 19},                       // EX (SP),HL
        {{0x10, 0xfe}, 13},                 // DJNZ taken (B=2)
    };
    for (const auto& k : cases) {
        TestZ80 m;
        m.load(0x100, k.code);
        m.cpu.pc = 0x100;
        m.cpu.set_bc(0x0202);
        const int t = m.cpu.step();
        if (t != k.t) std::printf("  opcode %02x: %d T-states, expected %d\n", *k.code.begin(), t, k.t);
        CHECK(t == k.t);
    }
}

// The symbols of keys and buttons shown in the menus and hints.
// The HD art's installer, against a made-up server that drops, damages and refuses things.
static void test_hd_art() {
    namespace fs = std::filesystem;
    Sha256 sha;
    CHECK(Sha256().hex() == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    sha.update("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56);
    CHECK(sha.hex() == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    Sha256 pieces;
    const std::string million(1'000'000, 'a');
    for (std::size_t at = 0, n = 1; at < million.size(); at += n, n = n * 3 % 1009 + 1) pieces.update(million.data() + at, std::min(n, million.size() - at));
    CHECK(pieces.hex() == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    CHECK(net::http_url_allowed("https://example.com/a") && net::http_url_allowed("http://127.0.0.1:80/a"));
    CHECK(!net::http_url_allowed("http://example.com/a") && !net::http_url_allowed("http://127.0.0.1.example.com/") && !net::http_url_allowed("file:///a"));

    const fs::path data = test_temp() / "offroad-hd-art";
    const fs::path pack = data / "hd-packs" / kHdArtFolder;
    std::error_code ec;
    fs::remove_all(data, ec);

    std::map<std::string, std::string> files;  // what the server has, by path
    auto zip = [&](const std::string& name, const std::string& path, const std::vector<std::pair<std::string, std::string>>& in) {
        mz_zip_archive z{};
        mz_zip_writer_init_heap(&z, 0, 0);
        for (const auto& [n, text] : in) mz_zip_writer_add_mem(&z, n.c_str(), text.data(), text.size(), MZ_NO_COMPRESSION);
        void* p = nullptr;
        std::size_t n = 0;
        mz_zip_writer_finalize_heap_archive(&z, &p, &n);
        files[path].assign(static_cast<const char*>(p), n);
        mz_free(p);
        mz_zip_writer_end(&z);
        Sha256 s;
        s.update(files[path].data(), files[path].size());
        return HdArtPart{name, path, files[path].size(), s.hex()};
    };
    const std::string big(300'000, 'x');
    HdArtSet one{"1", {zip("trucks", "1/trucks.zip", {{"trucks/truck.obj", "truck"}}),
                       zip("wipeout", "1/wipeout.zip", {{"scenes/wipeout/scene.txt", "view = 1"}, {"scenes/wipeout/background.png", big}}),
                       zip("shop", "1/shop.zip", {{"scenes/screen-shop/scene.txt", "old shop"}})}};

    struct { int cut = 0, damage = 0, status = 0, fails = 0; bool ranges = true; std::size_t sent = 0; int asked = 0; bool hold = false; } sv;
    auto fetch = [&](const std::string& url, std::uint64_t from, const net::HttpSink& sink, const std::atomic<bool>& stop) {
        net::HttpReply r;
        ++sv.asked;
        if (sv.fails > 0) { --sv.fails; r.error = "no connection to the server"; return r; }
        const auto it = files.find(url.substr(5));  // "test/"
        r.status = it == files.end() ? 404 : sv.status ? sv.status : from && sv.ranges ? 206 : 200;
        if (!sink.begin(r.status)) { r.error = "stopped"; return r; }
        std::string body = it->second.substr(r.status == 206 ? std::size_t(from) : 0);
        if (sv.damage > 0) { --sv.damage; body[body.size() / 2] ^= 1; }
        for (std::size_t at = 0; at < body.size(); at += 1000) {
            const std::size_t n = std::min<std::size_t>(1000, body.size() - at);
            if (sv.cut > 0 && at >= 50'000) { --sv.cut; r.error = "the connection was lost"; return r; }
            while (sv.hold && at >= 50'000 && !stop) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (stop || !sink.data(body.data() + at, n)) { r.error = "stopped"; return r; }
            sv.sent += n;
        }
        return r;
    };
    HdArtInstaller in(fetch, 1);
    auto finish = [&](const HdArtSet& set) {
        in.start(data, set, "test/");
        while (in.progress().stage == HdArtInstaller::Stage::Working) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return in.progress();
    };
    auto text = [&](const char* f) {
        std::ifstream i(pack / f, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(i), {});
    };
    using Stage = HdArtInstaller::Stage;
    std::string error;

    // Nothing there; a server that isn't, one without the file and one that is always busy.
    CHECK(!hd_art_state(data, one).installed && hd_art_state(data, one).to_fetch == one.size());
    sv.fails = 5;
    CHECK(finish(one).stage == Stage::Failed && sv.asked == 5 && in.progress().error == "no connection to the server");
    sv.status = 404;
    sv.asked = 0;
    CHECK(finish(one).stage == Stage::Failed && sv.asked == 1);
    sv.status = 503;
    sv.asked = 0;
    CHECK(finish(one).stage == Stage::Failed && sv.asked == 5);
    sv.status = 0;

    // Cut off three times and unreachable twice: it goes on from where it was, sending no byte twice.
    sv.cut = 3;
    sv.sent = 0;
    sv.fails = 2;
    auto p = finish(one);
    CHECK(p.stage == Stage::Ready && p.done == p.total && p.total == one.size() && sv.sent == one.size());
    CHECK(!fs::exists(pack / "parts.txt"));  // not in place before it's asked for
    CHECK(in.install(&error) && in.progress().stage == Stage::Idle);
    CHECK(text("scenes/wipeout/background.png") == big && text("trucks/truck.obj") == "truck");
    CHECK(hd_art_state(data, one).current && hd_art_state(data, one).installed_size == one.size() && !fs::exists(data / "hd-art-download"));
    sv.sent = 0;
    CHECK(finish(one).stage == Stage::Ready && sv.sent == 0 && in.install(&error));

    // A server that can't go on from the middle sends the file again.
    CHECK(remove_hd_art(data) && !hd_art_state(data, one).installed);
    sv.cut = 1;
    sv.ranges = false;
    CHECK(finish(one).stage == Stage::Ready && in.install(&error) && text("scenes/wipeout/background.png") == big);
    sv.ranges = true;

    // Stopped in the middle, by the player or the game closing: the rest comes next time.
    remove_hd_art(data);
    sv.hold = true;
    in.start(data, one, "test/");
    while (in.progress().done < one.parts[0].size + 50'000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    in.stop();
    sv.hold = false;
    const auto half = hd_art_state(data, one);
    CHECK(!half.installed && half.fetched == one.parts[0].size + 50'000 && half.fetched + half.to_fetch == one.size());
    sv.sent = 0;
    HdArtInstaller later(fetch, 1);
    later.start(data, one, "test/");
    while (later.progress().stage == Stage::Working) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(later.progress().stage == Stage::Ready && sv.sent == half.to_fetch && later.install(&error));

    // An update: one part changed, one new, one gone. Only the first two are fetched.
    HdArtSet two{"2", {one.parts[0], one.parts[1], zip("shop", "2/shop.zip", {{"scenes/screen-shop/scene.txt", "new shop"}})}};
    two.parts[1] = zip("blaster", "2/blaster.zip", {{"scenes/blaster/scene.txt", "view = 2"}});
    const std::uint64_t changed = two.parts[1].size + two.parts[2].size;
    CHECK(hd_art_state(data, two).installed && !hd_art_state(data, two).current && hd_art_state(data, two).to_fetch == changed);
    // Damaged every time: it says so, and the art in place stays as it was.
    sv.damage = 99;
    p = finish(two);
    CHECK(p.stage == Stage::Failed && p.error.find("damaged") != std::string::npos && !in.install(&error));
    CHECK(hd_art_state(data, one).current && text("scenes/screen-shop/scene.txt") == "old shop");
    sv.damage = 1;  // once: fetched again
    sv.sent = 0;
    CHECK(finish(two).stage == Stage::Ready && sv.sent == changed + two.parts[1].size && in.install(&error));
    CHECK(hd_art_state(data, two).current && text("scenes/screen-shop/scene.txt") == "new shop" && text("scenes/blaster/scene.txt") == "view = 2");
    CHECK(!fs::exists(pack / "scenes" / "wipeout") && text("trucks/truck.obj") == "truck");

    // A folder deleted by hand is missed, and put back.
    fs::remove_all(pack / "trucks", ec);
    CHECK(!hd_art_state(data, two).current && hd_art_state(data, two).to_fetch == two.parts[0].size);
    CHECK(finish(two).stage == Stage::Ready && in.install(&error) && text("trucks/truck.obj") == "truck");

    // A zip that reaches outside the pack isn't unpacked.
    HdArtSet bad{"3", {zip("trucks", "3/trucks.zip", {{"trucks/a", "a"}, {"../../evil.txt", "evil"}})}};
    CHECK(finish(bad).stage == Stage::Failed && !fs::exists(data / "evil.txt") && !fs::exists(data / "hd-packs" / "evil.txt"));
    CHECK(hd_art_state(data, two).current);

    // The parts this build names: plain, secure and each with its own address.
    std::set<std::string> paths;
    for (const auto& part : hd_art_set().parts) {
        CHECK(part.sha256.size() == 64 && part.size > 0 && paths.insert(part.path).second);
        CHECK(net::http_url_allowed(hd_art_address() + part.path));
    }
    CHECK(!paths.empty());
    CHECK(remove_hd_art(data) && !fs::exists(pack) && !hd_art_state(data, two).installed);
    fs::remove_all(data, ec);
}

static void test_symbols() {
    auto name = [](const std::string& s) {
        const auto p = text_pieces(s);
        return p.size() == 1 && p[0].symbol ? p[0].text : "(" + s + ")";
    };
    CHECK(name(key_symbol(SDL_SCANCODE_UP)) == "key/@up" && name(key_symbol(SDL_SCANCODE_RETURN)) == "key/@return");
    CHECK(name(key_symbol(SDL_SCANCODE_ESCAPE)) == "key/ESC" && name(key_symbol(SDL_SCANCODE_F11)) == "key/F11");
    CHECK(name(key_symbol(SDL_SCANCODE_KP_8)) == "key/NUM 8" && name(first_key_symbol("Z,Up")) == "key/Z");
    CHECK(keys_symbols("") == "None" && first_key_symbol("Nonsense") == "None" && pad_symbol("", SDL_GAMEPAD_TYPE_PS5) == "None");
    // Keys stand apart with "or" before the last, and the words around a symbol are kept.
    const auto keys = text_pieces("Nitro " + keys_symbols("Space,X,Left Ctrl") + " now");
    CHECK(keys.size() == 7 && keys[0].text == "Nitro " && keys[1].text == "key/@space" && keys[2].text == " " &&
          keys[3].text == "key/X" && keys[4].text == " or " && keys[5].text == "key/CTRL" && keys[6].text == " now");
    CHECK(text_cells("Nitro") == 5 && text_cells(key_symbol(SDL_SCANCODE_SPACE)) > text_cells(key_symbol(SDL_SCANCODE_A)));
    CHECK(upper_text("press " + key_symbol(SDL_SCANCODE_UP)) == "PRESS " + key_symbol(SDL_SCANCODE_UP));
    // Buttons look as they do on that controller.
    CHECK(name(pad_symbol("a", SDL_GAMEPAD_TYPE_XBOXONE)) == "xbox/a" && name(pad_symbol("a", SDL_GAMEPAD_TYPE_PS5)) == "ps5/a");
    CHECK(name(pad_symbol("righttrigger", SDL_GAMEPAD_TYPE_STEAM)) == "steam/righttrigger");
    CHECK(name(pad_symbol("back", SDL_GAMEPAD_TYPE_STANDARD)) == "xbox360/back");
    // Every key the game can bind, and every button of every controller, has a picture: some
    // of it solid, its corners clear, and no two buttons of a controller alike.
    auto drawn = [](const std::string& s) {
        for (const auto& p : text_pieces(s)) {
            if (!p.symbol) return std::vector<std::uint8_t>{};
            const SymbolPicture pic = draw_symbol(p.text, 40);
            std::size_t solid = 0;
            for (std::size_t i = 3; i < pic.rgba.size(); i += 4) solid += pic.rgba[i] == 255;
            if (pic.h != 40 || pic.w < 40 || pic.w > 200 || solid * 4 < pic.rgba.size() / 4 || pic.rgba[3] != 0) return std::vector<std::uint8_t>{};
            return pic.rgba;
        }
        return std::vector<std::uint8_t>{};
    };
    for (int k = 0; k < SDL_SCANCODE_COUNT; ++k) {
        const std::string n = SDL_GetScancodeName(SDL_Scancode(k));
        if (n.empty() || n.size() > 12) continue;
        if (drawn(key_symbol(SDL_Scancode(k))).empty()) std::printf("  no picture for the key %s\n", n.c_str());
        CHECK(!drawn(key_symbol(SDL_Scancode(k))).empty());
    }
    CHECK(text_pieces(arrow_keys_symbols()).size() == 4);
    for (int t = 0; t < SDL_GAMEPAD_TYPE_COUNT; ++t) {
        const auto type = SDL_GamepadType(t);
        std::set<std::vector<std::uint8_t>> seen;
        std::vector<std::string> all;
        for (int b = 0; b <= SDL_GAMEPAD_BUTTON_LEFT_PADDLE2; ++b) all.push_back(pad_symbol(SDL_GetGamepadStringForButton(SDL_GamepadButton(b)), type));
        for (const char* trigger : {"lefttrigger", "righttrigger"}) all.push_back(pad_symbol(trigger, type));
        for (int m = 0; m <= int(PadMove::StickSteer); ++m) all.push_back(pad_move_symbol(PadMove(m), type));
        for (const auto& s : all) {
            auto pic = drawn(s);
            if (pic.empty()) std::printf("  no picture for %s\n", name(s).c_str());
            CHECK(!pic.empty());
            if (!seen.insert(std::move(pic)).second) std::printf("  looks like another: %s\n", name(s).c_str());
        }
        CHECK(seen.size() == all.size());
    }
}

static void test_bindings() {
    // The defaults are the controls the game always had.
    const auto keys = default_keys();
    CHECK(parse_keys(keys[std::size_t(Bind::Gas)]) == (std::vector<SDL_Scancode>{SDL_SCANCODE_UP, SDL_SCANCODE_Z}));
    CHECK(parse_keys(keys[std::size_t(Bind::Nitro)]).size() == 3);
    CHECK(parse_keys("Up, Nonsense ,Z").size() == 2);
    const auto pads = default_pad_buttons();
    const PadBinding gas = parse_pad(pads[std::size_t(Bind::Gas)]);
    CHECK(gas.valid && gas.trigger && gas.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    const PadBinding nitro = parse_pad(pads[std::size_t(Bind::Nitro)]);
    CHECK(nitro.valid && !nitro.trigger && nitro.button == SDL_GAMEPAD_BUTTON_SOUTH);
    CHECK(!parse_pad("").valid && !parse_pad("nonsense").valid);
    // A key moves: binding Z to nitro takes it off gas, and the menus' keys can't be taken.
    Settings s;
    bind_key(s, Bind::Nitro, SDL_SCANCODE_Z);
    CHECK(s.keys[std::size_t(Bind::Nitro)] == "Z" && s.keys[std::size_t(Bind::Gas)] == "Up");
    bind_key(s, Bind::Gas, SDL_SCANCODE_ESCAPE);
    bind_key(s, Bind::Gas, SDL_SCANCODE_F1);
    CHECK(s.keys[std::size_t(Bind::Gas)] == "Up");
    bind_key(s, Bind::View, SDL_SCANCODE_V);  // not a keyboard binding
    CHECK(s.keys[std::size_t(Bind::View)].empty());
    // Same for buttons: nitro on the left shoulder leaves the view unbound; Start stays the menu.
    bind_pad(s, Bind::Nitro, "leftshoulder");
    CHECK(s.pad_buttons[std::size_t(Bind::Nitro)] == "leftshoulder" && s.pad_buttons[std::size_t(Bind::View)].empty());
    bind_pad(s, Bind::Gas, "start");
    CHECK(s.pad_buttons[std::size_t(Bind::Gas)] == "righttrigger");
    bind_pad(s, Bind::Left, "dpleft");
    CHECK(s.pad_buttons[std::size_t(Bind::Left)].empty());
}

static void test_wheel() {
    using Kind = WheelControl::Kind;
    // The settings' text, there and back; what isn't a control is none.
    for (const char* t : {"346e:0006/axis0+", "346e:0006/axis2-", "046d:c24f/button12", "346e:0006/hat0up", "346e:0006/hat0left"})
        CHECK(wheel_control_text(parse_wheel_control(t)) == t);
    for (const char* t : {"", "auto", "346e:0006", "346e:0006/axis0", "346e:0006/axis+", "346e:0006/button", "346e:0006/button3x",
                          "346e:0006/hat0north", "346e:0006/axis999+", "zz:1/axis0+"})
        CHECK(parse_wheel_control(t).kind == Kind::None);
    // A control does one thing.
    Settings s;
    CHECK(s.wheel[std::size_t(WheelBind::Steer)] == "auto" && s.wheel[std::size_t(WheelBind::Coin)].empty());
    bind_wheel(s, WheelBind::Coin, parse_wheel_control("346e:0006/button4"));
    bind_wheel(s, WheelBind::Rewind, parse_wheel_control("346e:0006/button4"));
    CHECK(s.wheel[std::size_t(WheelBind::Coin)].empty() && s.wheel[std::size_t(WheelBind::Rewind)] == "346e:0006/button4");
    // Saved and read back.
    {
        const auto file = std::filesystem::temp_directory_path() / "offroad-wheel-test.ini";
        s.wheel_lock = 35, s.wheel_force = 0, s.wheel_player = 2, s.wheel_free_spin = true;
        CHECK(save_settings(file, s));
        Settings t;
        CHECK(load_settings(file, &t) && t.wheel == s.wheel);
        CHECK(t.wheel_lock == 35 && t.wheel_force == 0 && t.wheel_player == 2 && t.wheel_free_spin);
        std::filesystem::remove(file);
    }
    // Steering: still in the middle, full at the lock and past it, the same both ways.
    CHECK(wheel_steering(0, 20) == 0 && wheel_steering(.003f, 20) == 0);
    CHECK(wheel_steering(.2f, 20) == 1 && wheel_steering(-.9f, 20) == -1);
    CHECK(wheel_steering(.1f, 20) > .3f && wheel_steering(.1f, 20) < .6f && wheel_steering(.1f, 20) == -wheel_steering(-.1f, 20));
    // Pedals rest at either end; one that has said nothing, or only half, is not pressed.
    {
        PedalAxis up, down, quiet;
        CHECK(up.update(-32768, true) == 0 && up.update(32767, true) == 1 && up.update(0, true) > .4f && up.update(-32000, true) == 0);
        CHECK(down.update(32767, true) == 0 && down.update(-32768, true) == 1);
        CHECK(quiet.update(0, false) == 0 && quiet.update(0, true) == 0 && quiet.update(12000, true) == 0);
    }
    // No setting asks a wheel for more than half its strength, whatever is asked of it.
    for (int force : {-5, 0, 1, 30, 100, 900})
        for (int lock : {0, 5, 20, 100}) {
            const SDL_HapticEffect spring = wheel_spring(force, lock), shake = wheel_shake(force, 5, 5, 99999);
            CHECK(spring.condition.right_sat[0] <= 32768 && spring.condition.left_sat[0] == spring.condition.right_sat[0]);
            CHECK(spring.condition.right_coeff[0] >= 0 && spring.condition.left_coeff[0] == spring.condition.right_coeff[0]);
            CHECK(shake.periodic.magnitude >= 0 && shake.periodic.magnitude <= 16384 && shake.periodic.length <= 1000);
            if (force <= 0) CHECK(spring.condition.right_sat[0] == 0 && shake.periodic.magnitude == 0);
        }

    // Pretend devices, as SDL would hand over the real ones.
    Wheel::add_known_wheels();
    if (!SDL_InitSubSystem(SDL_INIT_JOYSTICK)) {
        std::printf("  no joysticks here: %s\n", SDL_GetError());
        return;
    }
    auto plug = [](SDL_JoystickType type, Uint16 vendor, Uint16 product, int axes, int buttons, const char* name) {
        SDL_VirtualJoystickDesc d;
        SDL_INIT_INTERFACE(&d);
        d.type = Uint16(type);
        d.vendor_id = vendor;
        d.product_id = product;
        d.naxes = Uint16(axes);
        d.nbuttons = Uint16(buttons);
        d.nhats = 1;
        d.name = name;
        return SDL_AttachVirtualJoystick(&d);
    };
    {
        Settings set;
        Wheel w;
        w.configure(set);
        CHECK(!w.connected() && w.gas() == 0 && w.turn() == 0 && !w.held(WheelBind::Nitro));
        const SDL_JoystickID base = plug(SDL_JOYSTICK_TYPE_WHEEL, 0x346e, 0x0016, 8, 128, "MOZA");  // the later R12
        const SDL_JoystickID crp2 = plug(SDL_JOYSTICK_TYPE_UNKNOWN, 0x346e, 0x0abc, 3, 0, "Gudsen MOZA CRP2 Pedals");
        CHECK(Wheel::takes(base) && Wheel::takes(crp2));
        w.add(base);
        CHECK(w.take_news().rfind("MOZA R12 connected", 0) == 0 && w.take_news().empty());
        w.add(crp2);
        CHECK(w.connected() && w.devices().size() == 2 && w.devices()[0].wheel && w.devices()[1].pedals);
        SDL_Joystick *b = SDL_GetJoystickFromID(base), *p = SDL_GetJoystickFromID(crp2);
        auto axis = [](SDL_Joystick* j, int a, int v) { SDL_SetJoystickVirtualAxis(j, a, Sint16(v)); SDL_UpdateJoysticks(); };
        auto button = [](SDL_Joystick* j, int n, bool down) { SDL_SetJoystickVirtualButton(j, n, down); SDL_UpdateJoysticks(); };
        for (int a = 1; a < 8; ++a) axis(b, a, -32768);
        for (int a = 0; a < 3; ++a) axis(p, a, -32768);
        // Down already when a race first asks for it: seen at rest before, so it is the gas.
        w.update(true);
        axis(p, 0, 32767);
        CHECK(w.gas() == 1);
        axis(p, 0, -32768);
        CHECK(w.gas() == 0 && w.turn() == 0);
        axis(b, 0, 16384);
        CHECK(std::abs(w.turn() - .5f) < .01f && w.steering() == 1);
        axis(b, 0, -3277);
        CHECK(w.steering() < -.3f && w.steering() > -.7f);
        axis(b, 0, 0);
        // The gas on the pedals' own cable, and on the base's socket; brake and clutch are neither.
        axis(p, 0, 32767);
        CHECK(w.gas() == 1);
        axis(p, 0, -32768);
        axis(p, 1, 32767), axis(p, 2, 32767), axis(b, 5, 32767);
        CHECK(w.gas() == 0);
        axis(b, 2, 32767);
        CHECK(w.gas() == 1);
        for (int a : {2, 5}) axis(b, a, -32768);
        axis(p, 1, -32768), axis(p, 2, -32768);
        for (int n : {12, 13}) {
            button(b, n, true);
            CHECK(w.held(WheelBind::Nitro));
            button(b, n, false);
        }
        button(b, 11, true);
        CHECK(!w.held(WheelBind::Nitro));
        button(b, 11, false);

        // Set up by hand: each answer is the control moved, not what else stirs.
        w.begin_capture(WheelBind::Steer);
        CHECK(!w.poll_capture());
        axis(b, 0, 9000);
        auto got = w.poll_capture();
        CHECK(got && wheel_control_text(*got) == "346e:0016/axis0+" && !w.capturing());
        w.begin_capture(WheelBind::Gas);
        axis(b, 0, -20000), axis(p, 0, -20000);
        CHECK(!w.poll_capture());
        axis(p, 0, 20000);
        got = w.poll_capture();
        CHECK(got && wheel_control_text(*got) == "346e:0abc/axis0+");
        if (got) bind_wheel(set, WheelBind::Gas, *got);
        w.configure(set);
        w.begin_capture(WheelBind::Coin);  // the gas is let go meanwhile
        axis(p, 0, -32768);
        CHECK(!w.poll_capture());
        button(b, 12, true);
        got = w.poll_capture();
        CHECK(got && wheel_control_text(*got) == "346e:0016/button12");
        if (got) bind_wheel(set, WheelBind::Coin, *got);
        w.configure(set);
        // Turning the wheel passes over a question, but not while it comes back from the last answer.
        button(b, 12, false);
        axis(b, 0, 20000);
        w.begin_capture(WheelBind::Rewind);
        CHECK(!w.capture_passed() && !w.poll_capture());
        axis(b, 0, 0);
        CHECK(!w.capture_passed() && w.capturing());
        axis(b, 0, -20000);
        CHECK(!w.poll_capture() && w.capture_passed() && !w.capturing());
        axis(b, 0, 0);
        button(b, 12, true);
        CHECK(w.held(WheelBind::Coin) && !w.held(WheelBind::Nitro));  // taken off the paddles
        button(b, 12, false);
        // The brake can do something too: half way down is pressed.
        w.begin_capture(WheelBind::Rewind);
        axis(p, 1, 30000);
        got = w.poll_capture();
        CHECK(got && wheel_control_text(*got) == "346e:0abc/axis1+");
        if (got) bind_wheel(set, WheelBind::Rewind, *got);
        w.configure(set);
        CHECK(w.held(WheelBind::Rewind));
        axis(p, 1, -32768);
        CHECK(!w.held(WheelBind::Rewind));
        // Unplugged in the middle of it all.
        SDL_DetachVirtualJoystick(crp2);
        w.remove(crp2);
        CHECK(w.gas() == 0 && w.connected() && w.control_text(WheelBind::Gas)== "Not connected");
        SDL_DetachVirtualJoystick(base);
        w.remove(base);
        CHECK(!w.connected());
        // Another maker's wheel: it steers, and its gas pedal has to be shown to the game.
        const SDL_JoystickID other = plug(SDL_JOYSTICK_TYPE_WHEEL, 0x046d, 0xc24f, 4, 25, "Wheel");
        w.configure(Settings{});
        w.add(other);
        CHECK(w.connected() && w.controls(WheelBind::Steer).size() == 1 && w.control_text(WheelBind::Gas) == "Not set");
        SDL_DetachVirtualJoystick(other);
        // A controller stays a controller.
        const SDL_JoystickID pad = plug(SDL_JOYSTICK_TYPE_GAMEPAD, 0x045e, 0x0b12, 6, 15, "Pad");
        CHECK(!Wheel::takes(pad));
        SDL_DetachVirtualJoystick(pad);
    }
    SDL_QuitSubSystem(SDL_INIT_JOYSTICK);
}

// --- 65816 ------------------------------------------------------------------------------

// Flat 16 MB of memory; counts bus cycles.
struct W65TestBus : w65816::Bus {
    std::vector<std::uint8_t> mem = std::vector<std::uint8_t>(1u << 24, 0);
    int cycles = 0;
    std::vector<std::uint32_t> writes;
    W65TestBus() {
        w65816::Bus::ctx = this;
        read = [](void* c, std::uint32_t a) -> std::uint8_t {
            auto* b = static_cast<W65TestBus*>(c);
            ++b->cycles;
            return b->mem[a];
        };
        write = [](void* c, std::uint32_t a, std::uint8_t v) {
            auto* b = static_cast<W65TestBus*>(c);
            ++b->cycles;
            b->mem[a] = v;
            b->writes.push_back(a);
        };
        io = [](void* c) { ++static_cast<W65TestBus*>(c)->cycles; };
    }
    void put(std::uint32_t at, std::initializer_list<int> bytes) {
        for (int v : bytes) mem[at++ & 0xffffff] = std::uint8_t(v);
    }
};

// A CPU in native mode with 8- or 16-bit registers, running from $00:8000.
static w65816::Cpu w65_native(W65TestBus& bus, bool m16, bool x16) {
    w65816::Cpu c;
    c.bus = &bus;
    c.e = 0;
    c.p = std::uint8_t((m16 ? 0 : W65_M) | (x16 ? 0 : W65_X));
    c.s = 0x1fff;
    c.pc = 0x8000;
    return c;
}

// Runs one instruction and returns its bus cycles.
static int w65_cycles(W65TestBus& bus, w65816::Cpu& c) {
    bus.cycles = 0;
    c.step();
    return bus.cycles;
}

static void test_w65816_cycles() {
    struct Case { std::vector<int> code; bool m16, x16; std::uint16_t d; int cycles; const char* what; };
    const Case cases[] = {
        {{0xa9, 0x12}, false, false, 0, 2, "LDA #8"},
        {{0xa9, 0x12, 0x34}, true, false, 0, 3, "LDA #16"},
        {{0xad, 0x00, 0x10}, false, false, 0, 4, "LDA abs 8"},
        {{0xad, 0x00, 0x10}, true, false, 0, 5, "LDA abs 16"},
        {{0xa5, 0x10}, false, false, 0, 3, "LDA dp"},
        {{0xa5, 0x10}, false, false, 0x0001, 4, "LDA dp, DL not 0"},
        {{0xb5, 0x10}, false, false, 0, 4, "LDA dp,X"},
        {{0xbd, 0x00, 0x10}, false, false, 0, 4, "LDA abs,X, same page, 8-bit X"},
        {{0xbd, 0x00, 0x10}, false, true, 0, 5, "LDA abs,X, 16-bit X"},
        {{0x9d, 0x00, 0x10}, false, false, 0, 5, "STA abs,X"},
        {{0xaf, 0x00, 0x10, 0x7e}, false, false, 0, 5, "LDA long"},
        {{0xb1, 0x10}, false, false, 0, 5, "LDA (dp),Y"},
        {{0xa7, 0x10}, false, false, 0, 6, "LDA [dp]"},
        {{0xa3, 0x03}, false, false, 0, 4, "LDA sr,S"},
        {{0xb3, 0x03}, false, false, 0, 7, "LDA (sr,S),Y"},
        {{0xee, 0x00, 0x10}, false, false, 0, 6, "INC abs 8"},
        {{0xee, 0x00, 0x10}, true, false, 0, 8, "INC abs 16"},
        {{0x1a}, false, false, 0, 2, "INC A"},
        {{0x48}, false, false, 0, 3, "PHA 8"},
        {{0x48}, true, false, 0, 4, "PHA 16"},
        {{0x68}, false, false, 0, 4, "PLA 8"},
        {{0xaa}, false, false, 0, 2, "TAX"},
        {{0xeb}, false, false, 0, 3, "XBA"},
        {{0xc2, 0x00}, false, false, 0, 3, "REP"},
        {{0xfb}, false, false, 0, 2, "XCE"},
        {{0x20, 0x00, 0x90}, false, false, 0, 6, "JSR abs"},
        {{0x22, 0x00, 0x90, 0x01}, false, false, 0, 8, "JSL"},
        {{0x4c, 0x00, 0x90}, false, false, 0, 3, "JMP abs"},
        {{0x6c, 0x00, 0x10}, false, false, 0, 5, "JMP (abs)"},
        {{0x7c, 0x00, 0x10}, false, false, 0, 6, "JMP (abs,X)"},
        {{0xdc, 0x00, 0x10}, false, false, 0, 6, "JML [abs]"},
        {{0xfc, 0x00, 0x10}, false, false, 0, 8, "JSR (abs,X)"},
        {{0xf4, 0x34, 0x12}, false, false, 0, 5, "PEA"},
        {{0xd4, 0x10}, false, false, 0, 6, "PEI"},
        {{0x62, 0x00, 0x00}, false, false, 0, 6, "PER"},
        {{0x80, 0x10}, false, false, 0, 3, "BRA"},
        {{0xd0, 0x10}, false, false, 0, 2, "BNE not taken (Z set)"},
        {{0x82, 0x00, 0x10}, false, false, 0, 4, "BRL"},
        {{0x00, 0x00}, false, false, 0, 8, "BRK"},
        {{0x54, 0x01, 0x02}, false, false, 0, 7, "MVN, one byte"},
    };
    for (const Case& k : cases) {
        W65TestBus bus;
        auto c = w65_native(bus, k.m16, k.x16);
        c.d = k.d;
        c.p |= W65_Z;  // so BNE falls through
        for (std::size_t i = 0; i < k.code.size(); ++i) bus.mem[0x8000 + i] = std::uint8_t(k.code[i]);
        const int got = w65_cycles(bus, c);
        if (got != k.cycles) std::printf("  65816 %s: %d cycles, expected %d\n", k.what, got, k.cycles);
        CHECK(got == k.cycles);
    }
    // RTS and RTL after a call; RTI in native mode.
    W65TestBus bus;
    auto c = w65_native(bus, false, false);
    bus.put(0x8000, {0x22, 0x00, 0x90, 0x01});  // JSL $01:9000
    bus.put(0x019000, {0x20, 0x00, 0xa0});      // JSR $A000
    bus.put(0x01a000, {0x60});                  // RTS
    bus.put(0x019003, {0x6b});                  // RTL
    c.step();
    c.step();
    CHECK(c.pb == 1 && c.pc == 0xa000);
    CHECK(w65_cycles(bus, c) == 6 && c.pc == 0x9003);
    CHECK(w65_cycles(bus, c) == 6 && c.pb == 0 && c.pc == 0x8004 && c.s == 0x1fff);
    // Taken branch across a page in emulation mode costs one more.
    W65TestBus eb;
    w65816::Cpu e;
    e.bus = &eb;
    e.pc = 0x80f0;
    eb.put(0x80f0, {0x80, 0x20});
    CHECK(w65_cycles(eb, e) == 4 && e.pc == 0x8112);
}

static void test_w65816_arithmetic() {
    struct Case { bool m16, dec; std::uint16_t a, operand; bool carry_in, sub; std::uint16_t result; bool c, v; };
    const Case cases[] = {
        {false, false, 0x50, 0x50, false, false, 0xa0, false, true},
        {false, false, 0xff, 0x01, false, false, 0x00, true, false},
        {false, false, 0x50, 0xf0, true, true, 0x60, false, false},   // 0x50 - 0xF0: borrow
        {false, false, 0x80, 0x01, true, true, 0x7f, true, true},
        {true, false, 0x7fff, 0x0001, false, false, 0x8000, false, true},
        {true, false, 0x1234, 0x0234, true, true, 0x1000, true, false},
        {false, true, 0x15, 0x27, false, false, 0x42, false, false},
        {false, true, 0x99, 0x01, false, false, 0x00, true, false},
        {false, true, 0x58, 0x46, true, false, 0x05, true, true},
        {false, true, 0x42, 0x15, true, true, 0x27, true, false},
        {false, true, 0x00, 0x01, true, true, 0x99, false, false},
        {true, true, 0x1234, 0x8765, false, false, 0x9999, false, false},
        {true, true, 0x9999, 0x0001, false, false, 0x0000, true, false},
        {true, true, 0x1000, 0x0001, true, true, 0x0999, true, false},
    };
    for (const Case& k : cases) {
        W65TestBus bus;
        auto c = w65_native(bus, k.m16, false);
        c.a = k.a;
        c.p = std::uint8_t((c.p & ~(W65_C | W65_D)) | (k.carry_in ? W65_C : 0) | (k.dec ? W65_D : 0));
        const int op = k.sub ? 0xe9 : 0x69;
        if (k.m16) bus.put(0x8000, {op, k.operand & 0xff, k.operand >> 8});
        else bus.put(0x8000, {op, k.operand});
        c.step();
        const std::uint16_t got = k.m16 ? c.a : std::uint16_t(c.a & 0xff);
        const bool ok = got == k.result && ((c.p & W65_C) != 0) == k.c && ((c.p & W65_V) != 0) == k.v;
        if (!ok)
            std::printf("  65816 %s%s %04X %04X: %04X C%d V%d\n", k.dec ? "decimal " : "", k.sub ? "SBC" : "ADC", k.a,
                        k.operand, got, (c.p & W65_C) != 0, (c.p & W65_V) != 0);
        CHECK(ok);
    }
    // 8-bit operations leave B (A's high byte) alone; flags follow the width.
    W65TestBus bus;
    auto c = w65_native(bus, false, false);
    c.a = 0x12ff;
    bus.put(0x8000, {0x1a, 0xeb, 0xc2, 0x20, 0x3a});  // INC A; XBA; REP #$20; DEC A
    c.step();
    CHECK(c.a == 0x1200 && (c.p & W65_Z) && !(c.p & W65_N));
    c.step();
    CHECK(c.a == 0x0012 && !(c.p & W65_Z));
    c.step();
    c.step();
    CHECK(c.a == 0x0011);
    // CMP, BIT, TSB, TRB.
    W65TestBus b2;
    c = w65_native(b2, false, false);
    c.a = 0x40;
    b2.mem[0x10] = 0xc1;
    b2.put(0x8000, {0xc9, 0x41, 0x24, 0x10, 0x04, 0x10, 0x14, 0x10});
    c.step();
    CHECK(!(c.p & W65_C) && (c.p & W65_N) && !(c.p & W65_Z));
    c.step();
    CHECK((c.p & W65_N) && (c.p & W65_V) && !(c.p & W65_Z));
    c.step();
    CHECK(b2.mem[0x10] == 0xc1 && !(c.p & W65_Z));
    b2.mem[0x10] = 0x01;
    b2.put(0x8008, {0x04, 0x10});
    c.pc = 0x8008;
    c.step();
    CHECK(b2.mem[0x10] == 0x41 && (c.p & W65_Z));
    c.pc = 0x8006;
    b2.mem[0x10] = 0x41;
    c.step();
    CHECK(b2.mem[0x10] == 0x01 && !(c.p & W65_Z));
}

static void test_w65816_modes() {
    // The game's own start: CLC; XCE; REP #$20; LDA #$0000; PHA; PLD; LDA #$01FF; TCS; SEP #$20.
    W65TestBus bus;
    w65816::Cpu c;
    c.bus = &bus;
    bus.put(0x00fffc, {0x00, 0x80});
    bus.put(0x8000, {0x18, 0xfb, 0xc2, 0x20, 0xa9, 0x00, 0x00, 0x48, 0x2b, 0xa9, 0xff, 0x01, 0x1b, 0xe2, 0x20,
                     0xa9, 0x00, 0x48, 0xab});
    c.reset();
    CHECK(c.e == 1 && c.pc == 0x8000);
    for (int i = 0; i < 12; ++i) c.step();
    CHECK(c.e == 0 && (c.p & W65_C) && c.d == 0 && c.s == 0x01ff && (c.p & W65_M) && c.db == 0 && c.pc == 0x8013);

    // 8-bit index registers lose their high bytes.
    W65TestBus b2;
    c = w65_native(b2, true, true);
    c.x = 0x1234;
    c.y = 0xabcd;
    b2.put(0x8000, {0xe2, 0x10});
    c.step();
    CHECK(c.x == 0x34 && c.y == 0xcd);

    // Emulation mode: the stack stays in page 1; dp,X wraps in its page; native mode doesn't.
    W65TestBus b3;
    w65816::Cpu e;
    e.bus = &b3;
    e.s = 0x0100;
    e.a = 0x77;
    e.x = 0x01;
    b3.mem[0x0000] = 0xaa;
    b3.mem[0x0100] = 0xbb;
    b3.put(0x8000, {0x48, 0xb5, 0xff});
    e.pc = 0x8000;
    e.step();
    CHECK(b3.mem[0x0100] == 0x77 && e.s == 0x01ff);
    b3.mem[0x0100] = 0xbb;
    e.step();
    CHECK((e.a & 0xff) == 0xaa);
    auto n = w65_native(b3, false, false);
    n.x = 1;
    b3.put(0x8000, {0xb5, 0xff});
    n.step();
    CHECK((n.a & 0xff) == 0xbb);

    // A 16-bit absolute read carries into the next bank; a direct-page one wraps in bank 0.
    W65TestBus b4;
    c = w65_native(b4, true, false);
    c.db = 0x01;
    b4.mem[0x01ffff] = 0x34;
    b4.mem[0x020000] = 0x12;
    b4.mem[0x00ffff] = 0x78;
    b4.mem[0x000000] = 0x56;
    b4.put(0x8000, {0xad, 0xff, 0xff, 0xa5, 0xff});
    c.d = 0xff00;
    c.step();
    CHECK(c.a == 0x1234);
    c.step();
    CHECK(c.a == 0x5678);
}

static void test_w65816_control() {
    // MVN: three bytes from $01:1000 to $02:2000 (A = count - 1), repeating itself.
    W65TestBus bus;
    auto c = w65_native(bus, true, true);
    bus.put(0x011000, {1, 2, 3});
    bus.put(0x8000, {0x54, 0x02, 0x01, 0xea});
    c.a = 2;
    c.x = 0x1000;
    c.y = 0x2000;
    int steps = 0;
    while (c.pc != 0x8003 && steps < 10) { c.step(); ++steps; }
    CHECK(steps == 3 && c.a == 0xffff && c.x == 0x1003 && c.y == 0x2003 && c.db == 2);
    CHECK(bus.mem[0x022000] == 1 && bus.mem[0x022002] == 3);

    // NMI in native mode: pushes PB, PC, P and clears D; RTI comes back.
    W65TestBus b2;
    c = w65_native(b2, false, false);
    c.pb = 0x01;
    c.pc = 0x9000;
    c.p |= W65_D;
    b2.put(0x00ffea, {0x00, 0xc0});
    b2.put(0x00c000, {0x40});
    c.nmi();
    CHECK(w65_cycles(b2, c) == 8 && c.pb == 0 && c.pc == 0xc000 && !(c.p & W65_D) && (c.p & W65_I));
    CHECK(c.s == 0x1ffb && b2.mem[0x1fff] == 0x01 && b2.mem[0x1ffe] == 0x90 && b2.mem[0x1ffd] == 0x00);
    c.step();
    CHECK(c.pb == 0x01 && c.pc == 0x9000 && (c.p & W65_D) && c.s == 0x1fff);

    // IRQ waits for I to clear; WAI wakes on the line even with I set.
    W65TestBus b3;
    c = w65_native(b3, false, false);
    c.p |= W65_I;
    b3.put(0x8000, {0xcb, 0xea, 0x58, 0xea});
    b3.put(0x00ffee, {0x00, 0xd0});
    c.step();
    CHECK(c.waiting);
    c.step();
    CHECK(c.waiting && c.pc == 0x8001);
    c.set_irq(true);
    c.step();
    CHECK(!c.waiting && c.pc == 0x8002);  // NOP ran
    c.step();                             // CLI
    c.step();                             // IRQ taken
    CHECK(c.pc == 0xd000);

    // Emulation-mode BRK goes through the IRQ vector with B set in the pushed P.
    W65TestBus b4;
    w65816::Cpu e;
    e.bus = &b4;
    e.pc = 0x8000;
    b4.put(0x8000, {0x00, 0x00});
    b4.put(0x00fffe, {0x00, 0xe0});
    e.step();
    CHECK(e.pc == 0xe000 && (b4.mem[0x01fd] & 0x10) && b4.mem[0x01fe] == 0x02);

    // Every instruction that doesn't jump moves PC by its decoded length, at both widths.
    const std::uint8_t jumps[] = {0x00, 0x02, 0x20, 0x22, 0x40, 0x4c, 0x5c, 0x60, 0x6b, 0x6c, 0x7c, 0xdc, 0xfc};
    for (int wide = 0; wide < 2; ++wide)
        for (int op = 0; op < 256; ++op) {
            if (std::find(std::begin(jumps), std::end(jumps), op) != std::end(jumps)) continue;
            W65TestBus b;
            auto k = w65_native(b, wide != 0, wide != 0);
            b.mem[0x8000] = std::uint8_t(op);  // operands all zero: branches go to the next instruction
            k.step();
            const int len = w65816::instruction_length(std::uint8_t(op), !wide, !wide);
            if (k.pc - 0x8000 != len)
                std::printf("  65816 %02X %s: PC moved %d, length says %d\n", op, w65816::mnemonic(std::uint8_t(op)),
                            k.pc - 0x8000, len);
            CHECK(k.pc - 0x8000 == len);
        }
}

// Addresses found by the code around them: wherever the code has moved to, and whatever the
// address has become, unless the code itself has changed or its copies disagree.
static void test_code_marks() {
    auto hash = [](const std::vector<std::uint8_t>& run, unsigned skip) {
        std::uint64_t h = 0xcbf29ce484222325ull;
        for (std::size_t i = 0; i < run.size(); ++i)
            if (!(skip >> i & 1)) h = (h ^ run[i]) * 0x100000001b3ull;
        return h;
    };
    const std::vector<std::uint8_t> run = {0xad, 0x23, 0x07, 0x29, 0x08, 0xf0, 0x05}, small = {0xa5, 0x5a, 0x18, 0x69, 0x01};
    const CodeMark marks[] = {{0, 7, 0x06, 1, 2, 0xad, 0x0723, hash(run, 0x06)},
                              {1, 5, 0x02, 1, 1, 0xa5, 0x005a, hash(small, 0x02)},
                              {2, 5, 0x02, 1, 1, 0xa5, 0x0001, 12345}};
    auto look = [&](const std::vector<std::uint8_t>& rom) { return find_marks(rom, marks, 3, 3); };
    auto put = [](std::vector<std::uint8_t>& rom, std::size_t at, const std::vector<std::uint8_t>& v) {
        std::copy(v.begin(), v.end(), rom.begin() + std::ptrdiff_t(at));
    };
    std::vector<std::uint8_t> rom(0x1000, 0xad);
    CHECK(look(rom) == std::vector<int>({kMarkMissing, kMarkMissing, kMarkMissing}));
    put(rom, 0x345, run);
    put(rom, rom.size() - small.size(), small);  // at the very end
    CHECK(look(rom) == std::vector<int>({0x0723, 0x5a, kMarkMissing}));
    auto moved = run;
    moved[1] = 0x40;
    moved[2] = 0x06;
    put(rom, 0x345, moved);
    CHECK(look(rom)[0] == 0x0640);
    put(rom, 0x800, moved);  // used twice, alike
    CHECK(look(rom)[0] == 0x0640);
    put(rom, 0x900, run);    // and once otherwise
    CHECK(look(rom)[0] == kMarkDisagree);
    auto other = run;
    other[4] = 0x10;
    std::vector<std::uint8_t> changed(0x1000, 0);
    put(changed, 0x345, other);
    CHECK(look(changed)[0] == kMarkMissing);
    CHECK(look({0xad, 0x23}) == std::vector<int>({kMarkMissing, kMarkMissing, kMarkMissing}));
}

// A made-up 512 KB LoROM cartridge, with or without a copier header.
static std::vector<std::uint8_t> fake_snes_rom(const char* title, bool copier, int region = 1) {
    std::vector<std::uint8_t> rom(512 * 1024, 0);
    for (std::size_t i = 0; i < rom.size(); ++i) rom[i] = std::uint8_t(i * 7 + (i >> 9));
    const std::size_t h = 0x7fc0;
    std::memset(&rom[h], ' ', 21);
    std::memcpy(&rom[h], title, std::strlen(title));
    rom[h + 0x15] = 0x20;  // LoROM, SlowROM
    rom[h + 0x16] = 0x00;
    rom[h + 0x17] = 9;     // 512 KB
    rom[h + 0x18] = 0;
    rom[h + 0x19] = std::uint8_t(region);
    rom[h + 0x3c] = 0x00;
    rom[h + 0x3d] = 0x80;  // reset $8000
    // Checksum fields: set them to $FFFF/$0000 first (they add $1FE either way), then fill in.
    rom[h + 0x1c] = 0xff; rom[h + 0x1d] = 0xff; rom[h + 0x1e] = 0; rom[h + 0x1f] = 0;
    const std::uint16_t sum = snes::rom_checksum(rom);
    rom[h + 0x1e] = std::uint8_t(sum);
    rom[h + 0x1f] = std::uint8_t(sum >> 8);
    rom[h + 0x1c] = std::uint8_t(~sum);
    rom[h + 0x1d] = std::uint8_t(~sum >> 8);
    if (copier) rom.insert(rom.begin(), 512, 0);
    return rom;
}

static void test_snes_cart() {
    using namespace snes;
    for (bool copier : {false, true}) {
        Cartridge c;
        std::string err;
        CHECK(parse_cart(fake_snes_rom("SUPER OFFROAD", copier), &c, &err));
        CHECK(c.had_copier_header == copier && c.rom.size() == 512 * 1024);
        CHECK(!c.header.hirom && !c.header.fastrom && c.header.title == "SUPER OFFROAD");
        CHECK(c.header.checksum_matches && c.header.reset == 0x8000 && c.header.rom_kb == 512);
        CHECK(c.id == CartId::TitleOnly);  // right title and checksum, but not a listed dump
    }
    {
        Cartridge c;
        std::string err;
        CHECK(parse_cart(fake_snes_rom("SOME OTHER GAME", false), &c, &err) && c.id == CartId::Other);
        auto bad = fake_snes_rom("SUPER OFFROAD", false);
        bad[0x1234] ^= 0xff;  // damaged: the checksum no longer matches
        CHECK(parse_cart(bad, &c, &err) && !c.header.checksum_matches && c.id == CartId::Other);
        CHECK(!parse_cart(std::vector<std::uint8_t>(1000, 0), &c, &err));
        CHECK(!parse_cart(std::vector<std::uint8_t>(0x20000, 0), &c, &err));  // no header
    }
    // Japan (0) and the USA have 60 Hz consoles, Europe (2 and up) 50 Hz ones. An unlisted dump
    // keeps its saves apart, and has nothing of the known map.
    for (const int region : {0, 1, 2, 6, 17}) {
        Cartridge c;
        std::string err;
        CHECK(parse_cart(fake_snes_rom("SUPER OFFROAD", false, region), &c, &err) && c.header.pal() == (region > 1));
        CHECK(!c.checked && c.folder == "snes-" + c.sha1.substr(0, 8));
        SnesMachine m(c);
        CHECK(!m.map_known() && !m.checked() && m.console().pal() == (region > 1));
        CHECK(std::abs(m.frame_rate_hz() - (region > 1 ? 50.007 : 60.098)) < 0.002);
    }
    // Non-power-of-two sizes mirror their last part: 768 KB = 512 KB + 256 KB twice.
    std::vector<std::uint8_t> odd(768 * 1024, 1);
    CHECK(rom_checksum(odd) == ((512u * 1024u + 2u * 256u * 1024u) & 0xffffu));
    // LoROM addresses.
    CHECK(lorom_offset(0x008000, 0x80000) == 0 && lorom_offset(0x00ffff, 0x80000) == 0x7fff);
    CHECK(lorom_offset(0x018000, 0x80000) == 0x8000 && lorom_offset(0x808000, 0x80000) == 0);
    CHECK(lorom_offset(0x0f8000, 0x80000) == 0x78000 && lorom_offset(0x108000, 0x80000) == 0);  // repeats
    CHECK(lorom_offset(0x007fff, 0x80000) == -1 && lorom_offset(0x7e8000, 0x80000) == -1);
    CHECK(lorom_offset(0xfe8000, 0x80000) == (0x7e * 0x8000) % 0x80000 && lorom_offset(0xff0000, 0x80000) == -1);
}

// --- SPC700 ---------------------------------------------------------------------------

struct SpcTestBus : spc700::Bus {
    std::vector<std::uint8_t> mem = std::vector<std::uint8_t>(0x10000, 0);
    int accesses = 0;
    SpcTestBus() {
        ctx = this;
        read = [](void* c, std::uint16_t a) -> std::uint8_t {
            auto* b = static_cast<SpcTestBus*>(c);
            ++b->accesses;
            return b->mem[a];
        };
        write = [](void* c, std::uint16_t a, std::uint8_t v) {
            auto* b = static_cast<SpcTestBus*>(c);
            ++b->accesses;
            b->mem[a] = v;
        };
    }
    void put(std::uint16_t at, std::initializer_list<int> bytes) {
        for (int v : bytes) mem[at++] = std::uint8_t(v);
    }
};

static void test_spc700() {
    using spc700::Cpu;
    auto fresh = [](SpcTestBus& bus) {
        Cpu c;
        c.bus = &bus;
        c.pc = 0x0200;
        c.psw = 0;
        return c;
    };
    {  // ADC: carry, half carry, overflow
        SpcTestBus bus;
        Cpu c = fresh(bus);
        c.a = 0x7f;
        bus.put(0x200, {0x88, 0x01, 0x88, 0x80});  // ADC A,#1; ADC A,#$80
        CHECK(c.step() == 2 && c.a == 0x80 && (c.psw & spc700::V) && (c.psw & spc700::H) && (c.psw & spc700::N));
        c.step();
        CHECK(c.a == 0x00 && (c.psw & spc700::C) && (c.psw & spc700::Z) && (c.psw & spc700::V));
    }
    {  // SBC and CMP
        SpcTestBus bus;
        Cpu c = fresh(bus);
        c.a = 0x10;
        c.psw = spc700::C;
        bus.put(0x200, {0xa8, 0x20, 0x68, 0xf0});  // SBC A,#$20; CMP A,#$F0
        c.step();
        CHECK(c.a == 0xf0 && !(c.psw & spc700::C) && (c.psw & spc700::N));
        c.step();
        CHECK((c.psw & spc700::C) && (c.psw & spc700::Z));
    }
    {  // MUL, DIV, XCN, DAA
        SpcTestBus bus;
        Cpu c = fresh(bus);
        c.y = 200;
        c.a = 100;
        c.x = 7;
        bus.put(0x200, {0xcf, 0x9e, 0x9f});
        CHECK(c.step() == 9 && c.y == 0x4e && c.a == 0x20);  // 20000 = $4E20
        CHECK(c.step() == 12 && c.a == 190 && c.y == 238 && (c.psw & spc700::V));  // Y >= X: the overflow form
        SpcTestBus b2;
        Cpu d = fresh(b2);
        d.y = 0x00;
        d.a = 100;
        d.x = 7;
        b2.put(0x200, {0x9e, 0x9f, 0xdf});
        d.step();
        CHECK(d.a == 14 && d.y == 2 && !(d.psw & spc700::V));
        d.a = 0x12;
        d.step();
        CHECK(d.a == 0x21);
        d.a = 0x1a;
        d.psw = 0;
        d.step();
        CHECK(d.a == 0x20);  // DAA: $1A becomes $20
    }
    {  // 16-bit: MOVW, INCW across a byte, ADDW, SUBW, CMPW
        SpcTestBus bus;
        Cpu c = fresh(bus);
        bus.put(0x0010, {0xff, 0x12});
        bus.put(0x200, {0x3a, 0x10, 0xba, 0x10, 0x7a, 0x10, 0x9a, 0x10, 0x5a, 0x10});
        c.step();
        CHECK(bus.mem[0x10] == 0x00 && bus.mem[0x11] == 0x13);
        c.step();
        CHECK(c.a == 0x00 && c.y == 0x13);
        c.step();
        CHECK(c.a == 0x00 && c.y == 0x26 && !(c.psw & spc700::C));
        c.step();
        CHECK(c.a == 0x00 && c.y == 0x13 && (c.psw & spc700::C));
        c.step();
        CHECK((c.psw & spc700::Z) && (c.psw & spc700::C));
    }
    {  // CALL, RET, PCALL, TCALL, branches and their cycles, the direct page flag
        SpcTestBus bus;
        Cpu c = fresh(bus);
        c.sp = 0xef;
        bus.put(0x200, {0x3f, 0x00, 0x03});  // CALL $0300
        bus.put(0x300, {0x6f});              // RET
        CHECK(c.step() == 8 && c.pc == 0x300 && c.sp == 0xed && bus.mem[0x1ef] == 0x02 && bus.mem[0x1ee] == 0x03);
        CHECK(c.step() == 5 && c.pc == 0x203 && c.sp == 0xef);
        bus.put(0x203, {0x11});              // TCALL 1: vector at $FFDC
        bus.put(0xffdc, {0x00, 0x04});
        c.step();
        CHECK(c.pc == 0x400);
        bus.put(0x400, {0xf0, 0x10, 0xd0, 0x10});  // BEQ (not taken), BNE (taken)
        CHECK(c.step() == 2 && c.pc == 0x402);
        CHECK(c.step() == 4 && c.pc == 0x414);
        bus.put(0x414, {0x40, 0xe4, 0x05});   // SETP; MOV A,$05 reads $0105
        bus.mem[0x105] = 0x77;
        c.step();
        c.step();
        CHECK(c.a == 0x77);
    }
    {  // bit instructions
        SpcTestBus bus;
        Cpu c = fresh(bus);
        bus.put(0x200, {0xe2, 0x20, 0xb3, 0x20, 0x05, 0xaa, 0x20, 0xe0});  // SET1 $20.7; BBC $20.5 (taken); ...
        c.step();
        CHECK(bus.mem[0x20] == 0x80);
        CHECK(c.step() == 7 && c.pc == 0x20a);
        c.pc = 0x205;
        c.step();  // MOV1 C, $0020.7
        CHECK(c.psw & spc700::C);
    }
    // Every instruction that doesn't jump moves PC by its length.
    const std::uint8_t jumps[] = {0x0f, 0x1f, 0x3f, 0x4f, 0x5f, 0x6f, 0x7f, 0xef, 0xff};
    for (int op = 0; op < 256; ++op) {
        if ((op & 0x0f) == 1 || std::find(std::begin(jumps), std::end(jumps), op) != std::end(jumps)) continue;
        SpcTestBus bus;
        Cpu c = fresh(bus);
        c.x = 1;  // DIV by a non-zero
        bus.mem[0x200] = std::uint8_t(op);
        c.step();
        const int len = spc700::instruction_length(std::uint8_t(op));
        if (c.pc - 0x200 != len) std::printf("  SPC700 %02X: PC moved %d, length says %d\n", op, c.pc - 0x200, len);
        CHECK(c.pc - 0x200 == len);
    }
}

// The SNES machine on a made-up cartridge: DMA into VRAM, multiply and divide, NMI each
// frame, and frame timing; then the sound unit's upload protocol.
static void test_snes_machine() {
    snes::Cartridge cart;
    cart.rom.assign(0x8000, 0xea);
    auto put = [&](std::uint16_t at, std::initializer_list<int> bytes) {
        for (int v : bytes) cart.rom[at++ - 0x8000] = std::uint8_t(v);
    };
    put(0x8000, {0x18, 0xfb, 0xe2, 0x30,                  // CLC; XCE; SEP #$30
                 0xa9, 0x80, 0x8d, 0x15, 0x21,            // VMAIN: step after the high byte
                 0x9c, 0x16, 0x21, 0x9c, 0x17, 0x21,      // VRAM address 0
                 0xa9, 0x01, 0x8d, 0x00, 0x43,            // DMA 0: mode 1, A to B
                 0xa9, 0x18, 0x8d, 0x01, 0x43,            //   to $2118
                 0xa9, 0x00, 0x8d, 0x02, 0x43, 0xa9, 0x90, 0x8d, 0x03, 0x43, 0x9c, 0x04, 0x43,  // from $00:9000
                 0xa9, 0x04, 0x8d, 0x05, 0x43, 0x9c, 0x06, 0x43,  // 4 bytes
                 0xa9, 0x01, 0x8d, 0x0b, 0x42,            // start
                 0xa9, 0x0c, 0x8d, 0x02, 0x42, 0xa9, 0x0b, 0x8d, 0x03, 0x42,  // 12 x 11
                 0xad, 0x16, 0x42, 0x85, 0x00,
                 0xa9, 0x64, 0x8d, 0x04, 0x42, 0x9c, 0x05, 0x42, 0xa9, 0x07, 0x8d, 0x06, 0x42,  // 100 / 7
                 0xad, 0x14, 0x42, 0x85, 0x01, 0xad, 0x16, 0x42, 0x85, 0x02,
                 0xa9, 0x80, 0x8d, 0x00, 0x42,            // NMI on
                 0x80, 0xfe});                            // BRA *
    put(0x9000, {0x11, 0x22, 0x33, 0x44});
    put(0xa000, {0xe6, 0x10, 0x40});                      // NMI: INC $10; RTI
    put(0xffea, {0x00, 0xa0});
    put(0xfffc, {0x00, 0x80});
    auto owned = std::make_unique<snes::Snes>(std::move(cart));
    snes::Snes& m = *owned;
    m.run_frame();
    CHECK(m.ppu().vram[0] == 0x2211 && m.ppu().vram[1] == 0x4433);
    CHECK(m.wram()[0] == 132 && m.wram()[1] == 14 && m.wram()[2] == 2);
    CHECK(m.wram()[0x10] == 1 && m.nmi_count() == 1);
    m.run_frame();
    m.run_frame();
    CHECK(m.wram()[0x10] == 3 && m.frame() == 3);
    const std::uint64_t frame_clocks = std::uint64_t(snes::kDotsPerLine) * snes::kLinesPerFrame;
    CHECK(m.master_clock() >= 3 * frame_clocks && m.master_clock() < 3 * frame_clocks + 64);

}

// The SNES as one of the app's machines: controls, sound at 48 kHz, save states that play
// back the same.
static void test_snes_as_machine() {
    using snes::SnesMachine;
    {
        PlayerInput p;
        CHECK(SnesMachine::pad_bits(p, false) == 0);
        p.pedal = 255;
        CHECK(SnesMachine::pad_bits(p, false) == 0x8000);  // B
        p.pedal = 100;
        p.nitro = true;
        CHECK(SnesMachine::pad_bits(p, false) == 0xc000);        // B and Y: B picks in the menus
        CHECK(SnesMachine::pad_bits(p, false, true) == 0x4000);  // in a race, Y alone
        CHECK(nes::NesMachine::pad_bits(p, false) == 0x03 && nes::NesMachine::pad_bits(p, false, true) == 0x02);
        p.pedal = 255;
        CHECK(SnesMachine::pad_bits(p, false, true) == 0xc000 && nes::NesMachine::pad_bits(p, false, true) == 0x03);
        p = {};
        p.steer = -1;
        p.vertical = 1;
        CHECK(SnesMachine::pad_bits(p, true) == (0x3000 | 0x0200 | 0x0400));  // Start, Select, Left, Down
        p.steer = 1;
        p.vertical = -1;
        CHECK(SnesMachine::pad_bits(p, false) == (0x0100 | 0x0800));  // Right, Up
    }
    // A program that counts frames and adds up the first pad's high byte, so the state
    // depends on the controls.
    snes::Cartridge cart;
    cart.rom.assign(0x8000, 0xea);
    auto put = [&](std::uint16_t at, std::initializer_list<int> bytes) {
        for (int v : bytes) cart.rom[at++ - 0x8000] = std::uint8_t(v);
    };
    put(0x8000, {0x18, 0xfb, 0xe2, 0x30,              // CLC; XCE; SEP #$30
                 0xa9, 0x81, 0x8d, 0x00, 0x42,        // NMI and automatic pad reading on
                 0xe6, 0x20, 0x80, 0xfc});            // loop: INC $20; BRA loop
    put(0xa000, {0xe6, 0x10, 0xad, 0x19, 0x42, 0x18, 0x65, 0x12, 0x85, 0x12, 0x40});  // NMI: INC $10; $12 += JOY1H; RTI
    put(0xffea, {0x00, 0xa0});
    put(0xfffc, {0x00, 0x80});
    // The game's random numbers, which it never sets: awake from the start, and after a state in
    // which they were all zeros. A cartridge without its routine is left alone.
    {
        snes::Cartridge other = cart;
        CHECK(SnesMachine(std::move(other)).wram(snes::ram::kRandom) == 0);
        snes::Cartridge game = cart;
        int at = 0x1000;
        for (const int b : {0x66, 0x51, 0xa5, 0x50, 0x48, 0x6a, 0x85, 0x51, 0xa5, 0x4f, 0xaa}) game.rom[std::size_t(at++)] = std::uint8_t(b);
        SnesMachine w(std::move(game));
        CHECK(w.wram(snes::ram::kRandom) != 0 && (w.wram(snes::ram::kRandom + 4) & 1));
        w.trial_begin(0, false);  // the same race every time
        CHECK(w.wram(snes::ram::kRandom) == 0);
        std::vector<std::uint8_t> asleep;
        w.run_frame(MachineInputs{});
        CHECK(w.save_state(asleep) && w.load_state(asleep.data(), asleep.size()) && w.wram(snes::ram::kRandom) == 0);
        w.trial_reset();
        CHECK(w.wram(snes::ram::kRandom) != 0);
        CHECK(w.load_state(asleep.data(), asleep.size()) && w.wram(snes::ram::kRandom) != 0);
    }
    SnesMachine m(std::move(cart));
    CHECK(m.audio_channels() == 2 && m.players() == 2);
    CHECK(m.frame_rate_hz() > 60.09 && m.frame_rate_hz() < 60.11);
    CHECK(m.frame().direct && m.frame().width == 256 && m.frame().height == 224);
    auto inputs = [](int f) {
        MachineInputs in;
        in.player[0].pedal = f % 3 == 0 ? 255 : 0;
        in.player[0].steer = std::int8_t(f % 5 == 0 ? -1 : f % 7 == 0 ? 1 : 0);
        in.coin[0] = f % 11 == 0;
        return in;
    };
    std::vector<float> sound;
    for (int f = 0; f < 60; ++f) {
        m.run_frame(inputs(f));
        m.drain_audio(sound);
    }
    // 60 frames are 0.998 s: 31,950 samples a channel at 32 kHz, three for every two at 48 kHz.
    const double want = 60.0 / m.frame_rate_hz() * 48000.0;
    CHECK(sound.size() % 2 == 0 && std::abs(double(sound.size() / 2) - want) < 4.0);
    CHECK(m.console().wram()[0x10] == 60);

    std::vector<std::uint8_t> state;
    CHECK(m.save_state(state));
    for (int f = 60; f < 120; ++f) m.run_frame(inputs(f));
    const auto wram_a = m.console().wram();
    const std::vector<std::uint32_t> pic_a = m.frame().xrgb;
    const std::uint64_t frame_a = m.frame_number();
    CHECK(m.console().wram()[0x12] != 0);  // the pad was read
    CHECK(m.load_state(state.data(), state.size()));
    CHECK(m.frame_number() == 60);
    for (int f = 60; f < 120; ++f) m.run_frame(inputs(f));
    CHECK(m.frame_number() == frame_a && m.frame().xrgb == pic_a);
    CHECK(wram_a == m.console().wram());
    // A damaged state is refused and leaves the game as it was.
    std::vector<std::uint8_t> bad(state.begin(), state.begin() + std::ptrdiff_t(state.size() / 2));
    CHECK(!m.load_state(bad.data(), bad.size()));
    CHECK(m.frame_number() == frame_a);
}

// The sound unit: the loader's protocol, a program that runs and goes back to the loader,
// and the sound chip playing a steady sample.
static void test_snes_apu() {
    {
        auto apu = std::make_unique<snes::Apu>();
        auto run = [&](int cycles) { apu->run_until(apu->cycle() + std::uint64_t(cycles)); };
        auto write = [&](int port, int v) { apu->cpu_write(port, std::uint8_t(v)); };
        run(3000);
        CHECK(apu->cpu_read(0) == 0xaa && apu->cpu_read(1) == 0xbb && apu->loading());
        write(1, 1); write(2, 0x00); write(3, 0x03); write(0, 0xcc);
        run(100);
        CHECK(apu->cpu_read(0) == 0xcc);
        const std::uint8_t program[] = {
            0x8f, 0x01, 0xfa,  // MOV $FA,#1
            0x8f, 0x81, 0xf1,  // MOV $F1,#$81: timer 0 on, boot ROM area on
            0xe4, 0xf6,        // loop: MOV A,$F6
            0xc4, 0xf6,        //   MOV $F6,A: echo port 2
            0xe4, 0xf5,        //   MOV A,$F5
            0x68, 0x77,        //   CMP A,#$77
            0xd0, 0xf6,        //   BNE loop
            0x5f, 0xc0, 0xff,  // JMP $FFC0: back to the loader
        };
        int i = 0;
        for (std::uint8_t byte : program) {
            write(1, byte);
            write(0, i);
            run(100);
            CHECK(apu->cpu_read(0) == i);
            ++i;
        }
        CHECK(apu->uploaded() == sizeof program && apu->ram()[0x0310] == 0x5f);
        write(1, 0); write(2, 0x00); write(3, 0x03); write(0, i + 2);  // no more: start at $0300
        run(100);
        CHECK(apu->cpu_read(0) == i + 2 && !apu->loading() && apu->program_start() == 0x0300 && apu->uploads() == 1);
        write(2, 0x42);
        run(200);
        CHECK(apu->cpu_read(2) == 0x42);  // the program echoes
        write(1, 0x77);
        run(200);
        CHECK(apu->loading());
        run(3000);
        CHECK(apu->cpu_read(0) == 0xaa && apu->cpu_read(1) == 0xbb);
        std::vector<std::int16_t> sound;
        apu->drain(sound);
        const std::uint64_t samples = apu->cycle() / 32;
        CHECK(sound.size() == samples * 2);
    }
    {
        // A sample of one repeating BRR block whose every value is 2048, played by voice 0
        // at full gain at half speed: the output holds steady whatever the interpolation's
        // position between samples.
        std::vector<std::uint8_t> ram(0x10000, 0);
        snes::Dsp dsp(ram.data());
        dsp.reset();
        ram[0x200] = 0x00; ram[0x201] = 0x03; ram[0x202] = 0x00; ram[0x203] = 0x03;
        ram[0x300] = 0xb3;  // shift 11, no filter, loop, end
        for (int i = 1; i < 9; ++i) ram[std::size_t(0x300 + i)] = 0x11;
        auto reg = [&](int r, int v) { dsp.write(std::uint8_t(r), std::uint8_t(v)); };
        reg(0x00, 127); reg(0x01, 127); reg(0x02, 0x00); reg(0x03, 0x08); reg(0x04, 0);
        reg(0x05, 0x00); reg(0x07, 0x7f);
        reg(0x0c, 127); reg(0x1c, 127); reg(0x5d, 0x02); reg(0x6c, 0x20); reg(0x4c, 0x01);
        std::int16_t l = 0, r = 0;
        int lo = 99999, hi = -99999;
        for (int i = 0; i < 400; ++i) {
            dsp.sample(&l, &r);
            CHECK(l == r);
            if (i >= 20) {
                lo = std::min<int>(lo, l);
                hi = std::max<int>(hi, l);
            }
        }
        if (lo < 1960 || hi > 2040) std::printf("  DSP steady output %d..%d\n", lo, hi);
        CHECK(lo >= 1960 && hi <= 2040);
        CHECK(dsp.read(0x08) == 0x7f && (dsp.read(0x7c) & 1));  // ENVX full; ENDX set at the block's end
        reg(0x6c, 0x60);  // mute
        dsp.sample(&l, &r);
        CHECK(l == 0 && r == 0);
        reg(0x6c, 0x20);
        reg(0x5c, 0x01);  // key off: the release fades it out
        for (int i = 0; i < 300; ++i) dsp.sample(&l, &r);
        CHECK(l == 0 && dsp.read(0x08) == 0);
    }
}

// The recompiler's code for each instruction alone: one function per opcode and mode, each
// fetching its opcode and running the body the translator writes for it.
struct W65Singles {
    using Fn = int (*)(w65816_regs*, const std::uint8_t*);
    std::unique_ptr<recomp::CompiledModule> mod;
    Fn fn[256][8] = {};
    bool build(recomp::Compiler& cc) {
        static const recomp::w65::Mode kModes[5] = {0, 1, 2, 3, recomp::w65::kEmulation};
        std::string src = recomp::w65::w65816_sem_source();
        src += recomp::w65::translate_prelude();
        char name[32];
        for (int op = 0; op < 256; ++op)
            for (recomp::w65::Mode m : kModes) {
                std::snprintf(name, sizeof name, "w65i_%02x_%u", op, unsigned(m));
                src += std::string("int ") + name + "(w65816_regs* r, const uint8_t* k) {\n"
                       "    uint32_t ea; uint16_t t, u, lo; uint8_t b;\n    (void)ea; (void)t; (void)u; (void)lo; (void)b; (void)k;\n";
                src += recomp::w65::instruction_body(std::uint8_t(op), m, nullptr);
                if (m == recomp::w65::kEmulation || op == 0xfb) src += "    if (r->e) r->s = (uint16_t)(0x0100u | (r->s & 0xffu));\n";
                src += "    r->instructions++;\n    return 0;\n}\n";
            }
        mod = cc.compile(src, {});
        if (!mod) return false;
        for (int op = 0; op < 256; ++op)
            for (recomp::w65::Mode m : kModes) {
                std::snprintf(name, sizeof name, "w65i_%02x_%u", op, unsigned(m));
                fn[op][m] = reinterpret_cast<Fn>(mod->symbol(name));
                if (!fn[op][m]) return false;
            }
        return true;
    }
};

// Every opcode in every mode, from random states, through the interpreter and through the
// recompiler's code: the same registers after, and the same bus cycles (address, value and
// kind) in the same order.
static void test_w65816_recompiled() {
    recomp::Compiler cc;
    if (!cc.load()) { std::printf("FAIL embedded compiler: %s\n", cc.error().c_str()); ++g_failures; return; }
    W65Singles singles;
    if (!singles.build(cc)) { std::printf("FAIL 65816 singles: %s\n", cc.error().c_str()); ++g_failures; return; }
    struct HashBus : w65816::Bus {
        std::map<std::uint32_t, std::uint8_t> written;
        std::vector<std::uint64_t> log;  // kind << 40 | addr << 8 | value
        std::uint32_t seed = 0;
        std::uint8_t peek(std::uint32_t a) const {
            auto it = written.find(a);
            if (it != written.end()) return it->second;
            std::uint32_t h = (a ^ seed) * 2654435761u;
            return std::uint8_t(h >> 24 ^ h >> 13);
        }
        HashBus() {
            w65816::Bus::ctx = this;
            read = [](void* c, std::uint32_t a) -> std::uint8_t {
                auto* b = static_cast<HashBus*>(c);
                const std::uint8_t v = b->peek(a);
                b->log.push_back(1ull << 40 | std::uint64_t(a) << 8 | v);
                return v;
            };
            write = [](void* c, std::uint32_t a, std::uint8_t v) {
                auto* b = static_cast<HashBus*>(c);
                b->log.push_back(2ull << 40 | std::uint64_t(a) << 8 | v);
                b->written[a] = v;
            };
            io = [](void* c) { static_cast<HashBus*>(c)->log.push_back(3ull << 40); };
            fetch = [](void* c, std::uint32_t a, std::uint32_t n, std::uint8_t last) {
                auto* b = static_cast<HashBus*>(c);
                std::uint8_t v = 0;
                for (std::uint32_t i = 0; i < n; ++i) v = b->read(c, (a & 0xff0000u) | ((a + i) & 0xffffu));
                if (v != last) b->log.push_back(4ull << 40);  // the code was told a different byte
            };
        }
    };
    std::mt19937 rng(816);
    int bad = 0;
    for (int op = 0; op < 256; ++op)
        for (recomp::w65::Mode m : {recomp::w65::Mode(0), recomp::w65::Mode(1), recomp::w65::Mode(2), recomp::w65::Mode(3),
                                    recomp::w65::kEmulation})
            for (int trial = 0; trial < 12; ++trial) {
                HashBus b1, b2;
                b1.seed = b2.seed = rng();
                w65816::Cpu c1;
                c1.a = std::uint16_t(rng()); c1.x = std::uint16_t(rng()); c1.y = std::uint16_t(rng());
                c1.s = std::uint16_t(rng()); c1.d = trial & 1 ? std::uint16_t(rng()) : std::uint16_t(rng() & 0xff00);
                c1.pc = std::uint16_t(rng()); c1.pb = std::uint8_t(rng()); c1.db = std::uint8_t(rng());
                c1.p = std::uint8_t(rng());
                c1.e = m == recomp::w65::kEmulation;
                if (!c1.e) c1.p = std::uint8_t((c1.p & ~0x30) | (m & 3) << 4);
                w65_fix_mode(&c1);
                const std::uint32_t at = std::uint32_t(c1.pb) << 16 | c1.pc;
                b1.written[at] = b2.written[at] = std::uint8_t(op);
                w65816::Cpu c2 = c1;
                c1.bus = &b1;
                c2.bus = &b2;
                std::uint8_t k[4];
                for (int i = 0; i < 4; ++i) k[i] = b2.peek(std::uint32_t(c2.pb) << 16 | std::uint16_t(c2.pc + i));
                c1.step();
                singles.fn[op][m](&c2, k);
                const bool same = c1.a == c2.a && c1.x == c2.x && c1.y == c2.y && c1.s == c2.s && c1.d == c2.d &&
                                  c1.pc == c2.pc && c1.pb == c2.pb && c1.db == c2.db && c1.p == c2.p && c1.e == c2.e &&
                                  c1.waiting == c2.waiting && c1.stopped == c2.stopped &&
                                  c1.instructions == c2.instructions && b1.log == b2.log;
                if (!same && bad++ < 8)
                    std::printf("FAIL 65816 recompiled %02x (%s) mode %u: pc %04x/%04x p %02x/%02x a %04x/%04x cycles %zu/%zu\n", op,
                                w65816::mnemonic(std::uint8_t(op)), unsigned(m), c1.pc, c2.pc, c1.p, c2.p, c1.a, c2.a,
                                b1.log.size(), b2.log.size());
            }
    if (bad) g_failures += bad;
}

// The public per-instruction 65816 suite (SingleStepTests), converted to flat text, when
// given: --w65816-tests <folder>. Checks registers, memory and every bus cycle.
struct SstBus : w65816::Bus {
    std::vector<std::uint8_t> mem = std::vector<std::uint8_t>(1u << 24, 0);
    struct Cycle { long addr; int value; char kind; };
    std::vector<Cycle> log;
    SstBus() {
        w65816::Bus::ctx = this;
        read = [](void* c, std::uint32_t a) -> std::uint8_t {
            auto* b = static_cast<SstBus*>(c);
            b->log.push_back({long(a), b->mem[a], 'r'});
            return b->mem[a];
        };
        write = [](void* c, std::uint32_t a, std::uint8_t v) {
            auto* b = static_cast<SstBus*>(c);
            b->log.push_back({long(a), v, 'w'});
            b->mem[a] = v;
        };
        io = [](void* c) { static_cast<SstBus*>(c)->log.push_back({-1, -1, 'i'}); };
        fetch = [](void* c, std::uint32_t a, std::uint32_t n, std::uint8_t last) {
            auto* b = static_cast<SstBus*>(c);
            std::uint8_t v = 0;
            for (std::uint32_t i = 0; i < n; ++i) v = b->read(c, (a & 0xff0000u) | ((a + i) & 0xffffu));
            if (v != last) b->log.push_back({-2, -2, 'x'});
        };
    }
};

static int w65816_suite(const std::filesystem::path& dir, bool recompiled) {
    recomp::Compiler cc;
    W65Singles singles;
    if (recompiled && (!cc.load() || !singles.build(cc))) {
        std::printf("can't build the recompiled instructions: %s\n", cc.error().c_str());
        return 1;
    }
    std::vector<std::filesystem::path> files;
    for (const auto& e : std::filesystem::directory_iterator(dir))
        if (e.path().extension() == ".txt") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    SstBus bus;
    long total = 0, state_fail = 0, cycle_fail = 0;
    for (const auto& file : files) {
        std::ifstream in(file);
        long n = 0, sf = 0, cf = 0;
        std::string first_state, first_cycles;
        std::string tag;
        while (in >> tag) {
            std::string name, part;
            in >> name >> part;
            name += " " + part;
            in >> part;
            name += " " + part;
            auto read_regs = [&](unsigned v[10]) { in >> tag; for (int i = 0; i < 10; ++i) in >> v[i]; };
            auto read_ram = [&](std::vector<std::pair<unsigned, unsigned>>& r) {
                int k;
                in >> tag >> k;
                r.resize(std::size_t(k));
                for (auto& pr : r) in >> pr.first >> pr.second;
            };
            unsigned ini[10], fin[10];
            std::vector<std::pair<unsigned, unsigned>> ram0, ram1;
            read_regs(ini);
            read_ram(ram0);
            read_regs(fin);
            read_ram(ram1);
            int nc;
            in >> tag >> nc;
            std::vector<SstBus::Cycle> want(static_cast<std::size_t>(nc));
            for (auto& c : want) {
                std::string k;
                in >> c.addr >> c.value >> k;
                c.kind = k[0];
            }
            if (!in) break;
            ++n;
            for (auto& pr : ram0) bus.mem[pr.first] = std::uint8_t(pr.second);
            w65816::Cpu c;
            c.bus = &bus;
            c.pc = std::uint16_t(ini[0]); c.s = std::uint16_t(ini[1]); c.p = std::uint8_t(ini[2]);
            c.a = std::uint16_t(ini[3]); c.x = std::uint16_t(ini[4]); c.y = std::uint16_t(ini[5]);
            c.db = std::uint8_t(ini[6]); c.d = std::uint16_t(ini[7]); c.pb = std::uint8_t(ini[8]); c.e = std::uint8_t(ini[9]);
            w65_fix_mode(&c);  // emulation mode keeps S in page 1; 8-bit X and Y have no high byte
            bus.log.clear();
            const std::uint8_t op = bus.mem[std::uint32_t(c.pb) << 16 | c.pc];
            auto step = [&] {
                if (recompiled && !c.waiting && !c.stopped) {
                    std::uint8_t k[4];
                    for (int i = 0; i < 4; ++i) k[i] = bus.mem[std::uint32_t(c.pb) << 16 | std::uint16_t(c.pc + i)];
                    singles.fn[k[0]][recomp::w65::mode_of(c)](&c, k);
                }
                else c.step();
            };
            step();
            if (op == 0xcb || op == 0xdb) c.step();  // the suite records one cycle of the halted CPU
            if (op == 0x44 || op == 0x54)  // block moves repeat themselves until done
                for (int guard = 0; guard < 70000 && c.pc == std::uint16_t(ini[0]); ++guard) step();
            const unsigned got[10] = {c.pc, c.s, c.p, c.a, c.x, c.y, c.db, c.d, c.pb, c.e};
            std::string why;
            static const char* const kReg[10] = {"pc", "s", "p", "a", "x", "y", "dbr", "d", "pbr", "e"};
            for (int i = 0; i < 10; ++i)
                if (got[i] != fin[i]) why += std::string(" ") + kReg[i] + " " + std::to_string(got[i]) + "!=" + std::to_string(fin[i]);
            for (auto& pr : ram1)
                if (bus.mem[pr.first] != pr.second)
                    why += " [" + std::to_string(pr.first) + "] " + std::to_string(bus.mem[pr.first]) + "!=" + std::to_string(pr.second);
            if (!why.empty()) {
                ++sf;
                if (first_state.empty()) first_state = name + ":" + why;
            }
            // Cycles: the same count, kinds, and the address and value of each access.
            std::string cwhy;
            if (bus.log.size() != want.size()) cwhy = " " + std::to_string(bus.log.size()) + " cycles, want " + std::to_string(want.size());
            else
                for (std::size_t i = 0; i < want.size() && cwhy.empty(); ++i) {
                    const auto& g = bus.log[i];
                    const auto& w = want[i];
                    if (g.kind != w.kind || (w.kind != 'i' && (g.addr != w.addr || (w.value >= 0 && g.value != w.value))))
                        cwhy = " cycle " + std::to_string(i) + ": " + g.kind + " " + std::to_string(g.addr) + " want " +
                               w.kind + " " + std::to_string(w.addr);
                }
            if (!cwhy.empty()) {
                ++cf;
                if (first_cycles.empty()) first_cycles = name + ":" + cwhy;
            }
            for (auto& pr : ram0) bus.mem[pr.first] = 0;
            for (auto& pr : ram1) bus.mem[pr.first] = 0;
            for (auto& g : bus.log) if (g.addr >= 0) bus.mem[std::size_t(g.addr)] = 0;
        }
        total += n;
        state_fail += sf;
        cycle_fail += cf;
        if (sf || cf)
            std::printf("%s: %ld tests, %ld state, %ld cycles%s%s%s%s\n", file.filename().string().c_str(), n, sf, cf,
                        first_state.empty() ? "" : "\n    ", first_state.c_str(), first_cycles.empty() ? "" : "\n    ",
                        first_cycles.c_str());
    }
    std::printf("65816 suite: %ld tests, %ld with wrong state, %ld with wrong bus cycles\n", total, state_fail, cycle_fail);
    return state_fail || cycle_fail ? 1 : 0;
}

// A 24-bit BMP of a 0x00RRGGBB picture.
// 16-bit stereo PCM.
static bool write_wav(const std::filesystem::path& file, const std::vector<std::int16_t>& pcm, int rate) {
    std::ofstream f(file, std::ios::binary);
    if (!f) return false;
    auto u32 = [&](std::uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](std::uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const std::uint32_t bytes = std::uint32_t(pcm.size() * 2);
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVEfmt ", 8);
    u32(16); u16(1); u16(2); u32(std::uint32_t(rate)); u32(std::uint32_t(rate) * 4); u16(4); u16(16);
    f.write("data", 4); u32(bytes);
    f.write(reinterpret_cast<const char*>(pcm.data()), std::streamsize(bytes));
    return bool(f);
}

static bool write_bmp(const std::filesystem::path& file, const std::uint32_t* px, int w, int h) {
    std::ofstream f(file, std::ios::binary);
    if (!f) return false;
    const int row = (w * 3 + 3) & ~3;
    const std::uint32_t size = std::uint32_t(54 + row * h);
    std::uint8_t hdr[54] = {'B', 'M'};
    auto put32 = [&](int at, std::uint32_t v) { for (int i = 0; i < 4; ++i) hdr[at + i] = std::uint8_t(v >> (i * 8)); };
    put32(2, size);
    put32(10, 54);
    put32(14, 40);
    put32(18, std::uint32_t(w));
    put32(22, std::uint32_t(h));
    hdr[26] = 1;
    hdr[28] = 24;
    f.write(reinterpret_cast<const char*>(hdr), 54);
    std::vector<std::uint8_t> line(std::size_t(row), 0);
    for (int y = h - 1; y >= 0; --y) {
        for (int x = 0; x < w; ++x) {
            const std::uint32_t c = px[y * w + x];
            line[std::size_t(x) * 3] = std::uint8_t(c);
            line[std::size_t(x) * 3 + 1] = std::uint8_t(c >> 8);
            line[std::size_t(x) * 3 + 2] = std::uint8_t(c >> 16);
        }
        f.write(reinterpret_cast<const char*>(line.data()), row);
    }
    return bool(f);
}

// The picture processor on its own: a background tile, a sprite in front of it, colour
// math with the fixed colour, a window hiding part of the background, and brightness.
static void test_snes_ppu() {
    snes::Ppu p;
    p.write(0x00, 0x0f);  // full brightness
    p.write(0x05, 0x01);  // mode 1
    p.write(0x07, 0x04);  // BG1 tilemap at word $0400
    p.write(0x0b, 0x01);  // BG1 characters at word $1000
    p.write(0x01, 0x02);  // sprite characters at word $4000
    p.write(0x2c, 0x11);  // main screen: BG1 and sprites
    p.vram[0x400] = 1;    // tile 1 at the top left
    for (int i = 0; i < 8; ++i) {
        p.vram[0x1010 + std::size_t(i)] = 0x00ff;  // tile 1: colour 1 everywhere
        p.vram[0x4000 + std::size_t(i)] = 0x00ff;  // sprite tile 0: colour 1 everywhere
    }
    auto set_colour = [&](int i, std::uint16_t c) {
        p.cgram[std::size_t(i) * 2] = std::uint8_t(c);
        p.cgram[std::size_t(i) * 2 + 1] = std::uint8_t(c >> 8);
    };
    set_colour(0, 0x7c00);    // backdrop blue
    set_colour(1, 0x001f);    // red
    set_colour(129, 0x03e0);  // sprite palette 0, colour 1: green
    for (int i = 0; i < 128; ++i) p.oam[std::size_t(i) * 4 + 1] = 0xf0;  // all sprites below the screen
    p.oam[0] = 16;    // sprite 0 at x 16, y 0
    p.oam[1] = 0;
    p.oam[3] = 0x30;  // priority 3
    auto px = [&](int x) { return p.frame()[std::size_t(x)]; };
    p.render_line(1);
    CHECK(px(0) == 0xff0000 && px(7) == 0xff0000 && px(8) == 0x0000ff && px(16) == 0x00ff00 && px(24) == 0x0000ff);
    p.write(0x31, 0x01);         // colour math on BG1: add
    p.write(0x32, 0x40 | 0x1f);  // fixed colour: green 31
    p.render_line(1);
    CHECK(px(0) == 0xffff00 && px(8) == 0x0000ff && px(16) == 0x00ff00);
    p.write(0x23, 0x02);  // BG1 uses window 1
    p.write(0x26, 0);
    p.write(0x27, 3);     // window 1 from x 0 to 3
    p.write(0x2e, 0x01);  // and hides BG1 there on the main screen
    p.render_line(1);
    CHECK(px(2) == 0x0000ff && px(5) == 0xffff00);
    p.write(0x00, 0x07);  // half brightness
    p.render_line(1);
    CHECK(px(8) == 0x00007b);
    p.write(0x00, 0x8f);  // forced blank
    p.render_line(1);
    CHECK(px(8) == 0);
}

// HDMA: a table changes the brightness for the first two lines.
static void test_snes_hdma() {
    snes::Cartridge cart;
    cart.rom.assign(0x8000, 0xea);
    auto put = [&](std::uint16_t at, std::initializer_list<int> bytes) {
        for (int v : bytes) cart.rom[at++ - 0x8000] = std::uint8_t(v);
    };
    put(0x8000, {0x18, 0xfb, 0xe2, 0x30,
                 0xa9, 0x0f, 0x8d, 0x00, 0x21,                    // INIDISP: full brightness
                 0x9c, 0x21, 0x21, 0xa9, 0xff, 0x8d, 0x22, 0x21, 0xa9, 0x7f, 0x8d, 0x22, 0x21,  // backdrop white
                 0x9c, 0x00, 0x43, 0x9c, 0x01, 0x43,              // HDMA 0: one byte to $2100
                 0xa9, 0x00, 0x8d, 0x02, 0x43, 0xa9, 0x90, 0x8d, 0x03, 0x43, 0x9c, 0x04, 0x43,  // table at $00:9000
                 0xa9, 0x01, 0x8d, 0x0c, 0x42,                    // HDMA on
                 0x80, 0xfe});
    put(0x9000, {0x01, 0x0f, 0x01, 0x05, 0x00});  // 1 line at 15, then 1 line at 5, then stop
    put(0xfffc, {0x00, 0x80});
    auto owned = std::make_unique<snes::Snes>(std::move(cart));
    snes::Snes& m = *owned;
    m.run_frame();
    m.run_frame();
    const auto& f = m.ppu().frame();
    CHECK(f[0] == 0xffffff && f[256] == 0x5a5a5a && f[256 * 100] == 0x5a5a5a);
    CHECK(m.hdma_used());
}

// The game as another region's cartridge might be: for a 50 Hz console, and with its list of
// races somewhere else (the old place spoiled). Real dumps of the others aren't at hand, so
// this stands in for them: the port must find the list, and everything read from the game must
// still work at the other pace.
static void move_table(std::vector<std::uint8_t>& rom, std::size_t bank, int from, int size, int to,
                       std::initializer_list<std::uint8_t> ops) {
    const std::size_t old = bank + std::size_t(from - 0x8000), free = bank + std::size_t(to - 0x8000);
    std::copy_n(rom.begin() + std::ptrdiff_t(old), size, rom.begin() + std::ptrdiff_t(free));
    std::fill_n(rom.begin() + std::ptrdiff_t(old), size, std::uint8_t(0x33));
    for (std::size_t i = bank; i + 2 < bank + 0x8000; ++i)
        if (std::find(ops.begin(), ops.end(), rom[i]) != ops.end() && (rom[i + 1] | rom[i + 2] << 8) == from) {
            rom[i + 1] = std::uint8_t(to);
            rom[i + 2] = std::uint8_t(to >> 8);
        }
}

// A real dump, when given: --snes <file> [folder for pictures of the frames].
static int snes_dump_check(const std::filesystem::path& file, const std::filesystem::path& shots = {}) {
    snes::Cartridge c;
    std::string err;
    if (!snes::load_cart(file, &c, &err)) {
        std::printf("SNES dump: %s\n", err.c_str());
        return 1;
    }
    const auto& h = c.header;
    std::printf("SNES dump: %s (%s), %zu KB, %s%s, title \"%s\", checksum %04X %s, reset %04X NMI %04X IRQ %04X\n",
                c.name.empty() ? "not Super Off Road" : c.name.c_str(), c.source.c_str(), c.rom.size() / 1024,
                h.hirom ? "HiROM" : "LoROM", h.fastrom ? " FastROM" : "", h.title.c_str(), h.checksum,
                h.checksum_matches ? "matches" : "DOES NOT MATCH", h.reset, h.nmi, h.irq);
    if (c.id != snes::CartId::Known) return 1;

    // A second console runs on recompiled code beside the interpreted one, and the two must
    // match after every frame. Entry points met along the way are compiled in as the app does
    // it. OFFROAD_SNES_RECOMP=<entries file> starts with those in the file and keeps them there.
    const char* recomp_file = std::getenv("OFFROAD_SNES_RECOMP");
    std::unique_ptr<snes::Snes> twin;
    recomp::Compiler cc;
    std::unique_ptr<recomp::w65::Runtime> rt;
    std::string entries;
    double ms_interp = 0, ms_recomp = 0, ms_build = 0;
    std::uint64_t picture_hash = 1469598103934665603ull;
    auto build = [&] {
        auto next = std::make_unique<recomp::w65::Runtime>(twin->rom().data(), twin->rom().size());
        std::string e;
        const auto t0 = std::chrono::steady_clock::now();
        if (!next->build(cc, entries, &e)) {
            std::printf("Recompile failed: %s\n", e.substr(0, 2000).c_str());
            return false;
        }
        ms_build += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        twin->set_runtime(next.get());
        rt = std::move(next);
        return true;
    };
    {
        if (!cc.load()) {
            std::printf("Embedded compiler: %s\n", cc.error().c_str());
            return 1;
        }
        twin = std::make_unique<snes::Snes>(c);
        if (recomp_file) {
            std::ifstream in(recomp_file, std::ios::binary);
            entries.assign(std::istreambuf_iterator<char>(in), {});
        }
        if (!build()) return 1;
        std::printf("Recompiled: %zu instructions, %zu KB of C\n", rt->instruction_count(), rt->source_size() / 1024);
    }

    // Run the game and report what it has done by a few points in time.
    auto owned = std::make_unique<snes::Snes>(std::move(c));
    snes::Snes& m = *owned;
    std::printf("Reset: PC %02X:%04X, %s mode\n", m.cpu().pb, m.cpu().pc, m.cpu().e ? "emulation" : "native");
    // After the title: presses to go through the menus into a race (frame, buttons, frames
    // held), with pictures along the way.
    struct Press { int frame, buttons, held, pad = 0; };
    std::vector<Press> presses = {
        {620, 0x1000, 6},   // Start
        {700, 0x2000, 6},   // Select: driver 1 joins
        {800, 0x8000, 6}, {840, 0x8000, 6}, {880, 0x8000, 6},   // B three times: a name of A A A
        {940, 0x0800, 6},                                       // up: round to EXIT
        {1000, 0x8000, 6},                                      // B: done
        {1300, 0x0100, 6}, {1340, 0x0400, 6}, {1380, 0x0400, 6},  // shop: right, down, down
        {1440, 0x8000, 6},                                      // B: start the race
    };
    // More presses for experiments: OFFROAD_SNES_PRESSES="frame:buttons(hex):frames[:pad],...".
    // OFFROAD_SNES_WRAM=1 saves WRAM at each checkpoint into the folder too.
    if (const char* extra = std::getenv("OFFROAD_SNES_PRESSES")) {
        Press p{};
        unsigned buttons = 0;
        for (const char* at = extra; *at;) {
            p.pad = 0;
            if (std::sscanf(at, "%d:%x:%d:%d", &p.frame, &buttons, &p.held, &p.pad) >= 3) {
                p.buttons = int(buttons);
                p.pad = std::clamp(p.pad, 0, 1);
                presses.push_back(p);
            }
            const char* comma = std::strchr(at, ',');
            if (!comma) break;
            at = comma + 1;
        }
    }
    const bool dump_wram = std::getenv("OFFROAD_SNES_WRAM") != nullptr;
    // OFFROAD_SNES_POKE="frame:addr(hex):value(hex),...": write WRAM bytes before that frame.
    struct Poke { int frame; unsigned addr, value; };
    std::vector<Poke> pokes;
    if (const char* list = std::getenv("OFFROAD_SNES_POKE"))
        for (const char* at = list; *at;) {
            Poke k{};
            if (std::sscanf(at, "%d:%x:%x", &k.frame, &k.addr, &k.value) == 3) pokes.push_back(k);
            const char* comma = std::strchr(at, ',');
            if (!comma) break;
            at = comma + 1;
        }
    // OFFROAD_SNES_IDLE=1: no scripted presses at all (the title and its demo).
    const bool idle = std::getenv("OFFROAD_SNES_IDLE") != nullptr;
    // OFFROAD_SNES_NOGAS=1: don't hold B from frame 1500 on (the presses do all of it).
    const bool gas = !idle && std::getenv("OFFROAD_SNES_NOGAS") == nullptr;
    if (idle) presses.clear();
    // OFFROAD_SNES_CONFIRM=hex: press this instead of B in the menus.
    if (const char* confirm = std::getenv("OFFROAD_SNES_CONFIRM"))
        for (Press& p : presses)
            if (p.buttons == 0x8000) p.buttons = int(std::strtol(confirm, nullptr, 16));
    // OFFROAD_SNES_FRAMES=n runs longer than a minute. OFFROAD_SNES_TRACE=from:to saves WRAM
    // after every frame in that range, one after another, to trace.bin in the folder
    // (from:to:bytes keeps only the first bytes of each).
    int frames = 3600;
    if (const char* n = std::getenv("OFFROAD_SNES_FRAMES")) frames = std::max(600, std::atoi(n));
    int trace_from = -1, trace_to = -1, trace_bytes = 0x20000;
    if (const char* t = std::getenv("OFFROAD_SNES_TRACE")) std::sscanf(t, "%d:%d:%i", &trace_from, &trace_to, &trace_bytes);
    trace_bytes = std::clamp(trace_bytes, 1, 0x20000);
    std::ofstream trace;
    if (trace_from >= 0 && !shots.empty()) trace.open(shots / "trace.bin", std::ios::binary | std::ios::trunc);
    // OFFROAD_SNES_RECORD=1: record each pixel's tile, as for HD packs (the pictures must not change).
    if (std::getenv("OFFROAD_SNES_RECORD")) m.record_tiles(true);
    // OFFROAD_SNES_WATCH=addr,addr:from:to prints each write to those WRAM bytes in frames
    // from..to, with the instruction that made it (bank:address).
    // OFFROAD_SNES_PCS=from:to prints how often each instruction ran in those frames.
    struct Research {
        std::uint32_t pc = 0;
        int frame = 0, from = 0, to = -1, pcs_from = 0, pcs_to = -1;
        std::set<std::uint32_t> watch;
        std::map<std::uint32_t, long> runs;
    };
    static Research rs;
    if (const char* w = std::getenv("OFFROAD_SNES_WATCH")) {
        std::string s = w;
        const auto colon = s.find(':');
        if (colon != std::string::npos) std::sscanf(s.c_str() + colon + 1, "%d:%d", &rs.from, &rs.to);
        std::stringstream list(s.substr(0, colon));
        for (std::string a; std::getline(list, a, ',');) rs.watch.insert(std::uint32_t(std::strtoul(a.c_str(), nullptr, 16)));
    }
    if (const char* p = std::getenv("OFFROAD_SNES_PCS")) std::sscanf(p, "%d:%d", &rs.pcs_from, &rs.pcs_to);
    if (!rs.watch.empty() || rs.pcs_to >= 0) {
        m.step_hook = [](void*, const w65816::Cpu& c) {
            rs.pc = (std::uint32_t(c.pb) << 16) | c.pc;
            if (rs.frame >= rs.pcs_from && rs.frame <= rs.pcs_to) ++rs.runs[rs.pc];
        };
        m.wram_write_hook = [](void*, std::uint32_t a, std::uint8_t v, const w65816::Cpu&) {
            if (rs.frame >= rs.from && rs.frame <= rs.to && rs.watch.count(a))
                std::printf("frame %d  %04X = %02X  by %02X:%04X\n", rs.frame, a, v, rs.pc >> 16, rs.pc & 0xffff);
        };
    }
    std::vector<int> checkpoints = {1, 2, 5, 10, 30, 60, 120, 300, 600};
    for (int f = 660; f <= frames; f += 60) checkpoints.push_back(f);
    int done = 0;
    std::vector<std::int16_t> sound;
    // The events the app would act on, as they happen.
    snes::Watcher watcher;
    std::vector<GameEvent> events;
    std::string presence;
    for (int f : checkpoints) {
        while (done < f) {
            int pad[2] = {done > 1500 && gas ? 0x8000 : 0, 0};  // then hold B (the accelerator) in the race
            for (const Press& p : presses)
                if (done >= p.frame && done < p.frame + p.held) pad[p.pad] |= p.buttons;
            m.set_pad(0, std::uint16_t(pad[0]));
            m.set_pad(1, std::uint16_t(pad[1]));
            for (const Poke& k : pokes)
                if (k.frame == done) {
                    m.poke_wram(k.addr, std::uint8_t(k.value));
                    twin->poke_wram(k.addr, std::uint8_t(k.value));
                }
            const auto t0 = std::chrono::steady_clock::now();
            rs.frame = done + 1;
            m.run_frame();
            const auto t1 = std::chrono::steady_clock::now();
            ms_interp += std::chrono::duration<double, std::milli>(t1 - t0).count();
            // A hash of every picture, to show a change to the renderer leaves them all alone.
            for (const std::uint32_t px : m.ppu().frame()) picture_hash = (picture_hash ^ px) * 1099511628211ull;
            const std::size_t had = sound.size();
            m.drain_audio(sound);
            ++done;
            if (done == rs.pcs_to)
                for (const auto& [pc, n] : rs.runs) std::printf("pc %02X:%04X  %ld\n", pc >> 16, pc & 0xffff, n);
            events.clear();
            watcher.update(m.wram().data(), events);
            for (const GameEvent& e : events) {
                static const char* kinds[] = {"race start", "lap", "nitro", "result", "landing", "wall", "bump"};
                const auto& v = watcher.view();
                std::printf("Event at frame %d: %s", done, kinds[int(e.kind)]);
                if (e.truck >= 0) std::printf(", driver %d, value %d", e.truck + 1, e.value);
                if (e.kind == GameEventKind::RaceStart)
                    std::printf(" (%s%s, race %d)", snes::track_name(e.value) ? snes::track_name(e.value) : "?",
                                v.reverse ? ", reverse" : "", v.race + 1);
                if (e.kind == GameEventKind::RaceResult)
                    std::printf(" (money $%d, nitros used %d)", v.driver[e.truck].money, watcher.nitros_used(e.truck));
                std::printf("\n");
            }
            if (snes::presence_text(watcher.view()) != presence) {
                presence = snes::presence_text(watcher.view());
                std::printf("Presence at frame %d: %s\n", done, presence.c_str());
            }
            if (trace.is_open() && done >= trace_from && done <= trace_to)
                trace.write(reinterpret_cast<const char*>(m.wram().data()), std::streamsize(trace_bytes));
            {
                twin->set_pad(0, std::uint16_t(pad[0]));
                twin->set_pad(1, std::uint16_t(pad[1]));
                const auto t2 = std::chrono::steady_clock::now();
                twin->run_frame();
                ms_recomp += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t2).count();
                std::vector<std::int16_t> twin_sound;
                twin->drain_audio(twin_sound);
                const auto& a = m.cpu();
                const auto& b = twin->cpu();
                std::string why;
                if (a.a != b.a || a.x != b.x || a.y != b.y || a.s != b.s || a.d != b.d || a.pc != b.pc || a.pb != b.pb ||
                    a.db != b.db || a.p != b.p || a.e != b.e || a.instructions != b.instructions)
                    why += " registers";
                if (m.master_clock() != twin->master_clock()) why += " clock";
                if (m.wram() != twin->wram()) why += " WRAM";
                if (m.ppu().frame() != twin->ppu().frame()) why += " picture";
                if (!std::equal(twin_sound.begin(), twin_sound.end(), sound.begin() + std::ptrdiff_t(had), sound.end()) ||
                    twin_sound.size() != sound.size() - had)
                    why += " sound";
                if (!why.empty()) {
                    std::printf("Recompiled run differs after frame %d:%s (PC %02X:%04X / %02X:%04X, %llu / %llu instructions)\n",
                                done, why.c_str(), a.pb, a.pc, b.pb, b.pc, static_cast<unsigned long long>(a.instructions),
                                static_cast<unsigned long long>(b.instructions));
                    return 1;
                }
                // As the app does: what was met while playing is compiled in now and then.
                if (done % 300 == 0 && rt->has_new_entries()) {
                    entries = rt->entries_text();
                    if (!build()) return 1;
                }
            }
        }
        int vram_used = 0, colours = 0;
        for (std::uint16_t w : m.ppu().vram) vram_used += w != 0;
        for (int i = 0; i < 256; ++i) colours += (m.ppu().cgram[std::size_t(i) * 2] | m.ppu().cgram[std::size_t(i) * 2 + 1]) != 0;
        const auto& apu = m.apu();
        std::printf("Frame %3d: PC %02X:%04X, %llu instructions, NMIs %u (NMITIMEN %02X), INIDISP %02X, BGMODE %02X, "
                    "TM %02X, VRAM words %d, colours %d, sound: %s, %u bytes in %u uploads, start %04X, SPC700 PC %04X, "
                    "%zu samples%s\n",
                    f, m.cpu().pb, m.cpu().pc, static_cast<unsigned long long>(m.cpu().instructions), m.nmi_count(),
                    m.nmitimen(), m.ppu().reg[0x00], m.ppu().reg[0x05], m.ppu().reg[0x2c], vram_used, colours,
                    apu.loading() ? "loading" : "running", apu.uploaded(), apu.uploads(), apu.program_start(), apu.cpu().pc,
                    sound.size() / 2, m.hdma_used() ? ", HDMA used" : "");
        if (dump_wram && !shots.empty()) {
            std::ofstream o(shots / ("wram" + std::to_string(f) + ".bin"), std::ios::binary);
            o.write(reinterpret_cast<const char*>(m.wram().data()), std::streamsize(m.wram().size()));
        }
        if (!shots.empty())
            write_bmp(shots / ("frame" + std::to_string(f) + ".bmp"), m.ppu().frame().data(), snes::kScreenWidth,
                      snes::kScreenHeight);
    }
    long long peak = 0, sum = 0;
    for (std::int16_t v : sound) {
        peak = std::max<long long>(peak, std::abs(int(v)));
        sum += std::abs(int(v));
    }
    std::printf("Pictures: hash %016llx over %d frames; running the console took %.0f ms\n",
                static_cast<unsigned long long>(picture_hash), done, ms_interp);
    std::printf("Sound: %zu samples, peak %lld, mean level %.1f\n", sound.size() / 2, peak,
                sound.empty() ? 0.0 : double(sum) / double(sound.size()));
    {
        const auto& st = rt->stats();
        std::printf("Recompiled run matched every frame. Code: %zu instructions compiled; %llu calls into it, %llu "
                    "instructions interpreted. Time: interpreter %.0f ms, recompiled %.0f ms, compiling %.0f ms\n",
                    rt->instruction_count(), static_cast<unsigned long long>(st.compiled_calls),
                    static_cast<unsigned long long>(st.interpreted_steps), ms_interp, ms_recomp, ms_build);
        if (recomp_file) std::ofstream(recomp_file, std::ios::binary | std::ios::trunc) << rt->entries_text();
    }
    if (!shots.empty()) write_wav(shots / "sound.wav", sound, snes::Apu::kSampleRate);
    return 0;
}

static void test_args() {
    auto parse = [](std::initializer_list<const char*> list) {
        std::vector<char*> argv{const_cast<char*>("offroad-recomp")};
        for (const char* a : list) argv.push_back(const_cast<char*>(a));
        return parse_args(int(argv.size()), argv.data());
    };
    {
        const Args a = parse({"--game", "x.zip", "--data", "d"});
        CHECK(a.errors.empty() && a.romset == "x.zip" && a.data_dir == "d");
    }
    {
        const Args a = parse({"--game=C:\\My Games\\offroad.zip", "--data=/tmp/a=b"});
        CHECK(a.errors.empty() && a.romset == "C:\\My Games\\offroad.zip" && a.data_dir == "/tmp/a=b");
    }
    {
        const Args a = parse({"--romset", "old.zip", "--windowed"});
        CHECK(a.errors.empty() && a.romset == "old.zip" && a.fullscreen == false);
    }
    CHECK(!parse({"--game"}).errors.empty());
    CHECK(!parse({"--bogus"}).errors.empty());
    CHECK(parse({"--version"}).version && parse({"--version"}).errors.empty());
    {
        const Args a = parse({"--game=offroad.zip", "--snes=Super Off Road (USA).sfc", "--edition", "snes"});
        CHECK(a.errors.empty() && a.snes && *a.snes == "Super Off Road (USA).sfc" && a.edition && *a.edition == "snes");
    }
    {
        const Args a = parse({"--nes", "Super Off Road (USA).nes", "--edition=nes"});
        CHECK(a.errors.empty() && a.nes && *a.nes == "Super Off Road (USA).nes" && a.edition && *a.edition == "nes");
    }
    CHECK(!parse({"--edition", "genesis"}).errors.empty());
    CHECK(!parse({"--snes"}).errors.empty());
}

static void test_z80_next_is_io() {
    struct Case { std::initializer_list<std::uint8_t> code; bool io; };
    const Case cases[] = {
        {{0xdb, 0x10}, true},           // IN A,(n)
        {{0xd3, 0x10}, true},           // OUT (n),A
        {{0xed, 0x78}, true},           // IN A,(C)
        {{0xed, 0x41}, true},           // OUT (C),B
        {{0xed, 0x70}, true},           // IN (C)
        {{0xed, 0xb3}, true},           // OTIR
        {{0xed, 0xa2}, true},           // INI
        {{0xed, 0xbb}, true},           // OTDR
        {{0xdd, 0xd3, 0x10}, true},     // prefixed OUT
        {{0xed, 0xb0}, false},          // LDIR
        {{0xed, 0xa1}, false},          // CPI
        {{0xed, 0x43, 0, 0}, false},    // LD (nn),BC
        {{0x3e, 0xdb}, false},          // LD A,0xDB
        {{0xdd, 0x7e, 0x00}, false},    // LD A,(IX+0)
    };
    for (const auto& k : cases) {
        TestZ80 m;
        m.load(0x100, k.code);
        m.cpu.pc = 0x100;
        CHECK(m.cpu.next_is_io() == k.io);
    }
}

static void test_z80_interrupts() {
    {   // IM 1 + HOLD_LINE: taken once, 13 T-states, then released
        TestZ80 m;
        m.load(0x100, {0xed, 0x56, 0xfb, 0x00, 0x00});  // IM 1; EI; NOP; NOP
        m.cpu.pc = 0x100;
        m.cpu.step(); m.cpu.step();
        m.cpu.hold_irq();
        CHECK(m.cpu.step() == 4);           // EI shadow: NOP runs first
        CHECK(m.cpu.pc == 0x104);
        CHECK(m.cpu.step() == 13);          // then the interrupt
        CHECK(m.cpu.pc == 0x0038);
        CHECK(!m.cpu.irq_hold && !m.cpu.iff1);
    }
    {   // IM 2 vectoring
        TestZ80 m;
        m.load(0x100, {0xed, 0x5e, 0xfb, 0x00});  // IM 2; EI; NOP
        m.cpu.i = 0x30;
        m.cpu.irq_vector = 0x10;
        m.mem[0x3010] = 0x34; m.mem[0x3011] = 0x12;
        m.cpu.pc = 0x100;
        m.cpu.step(); m.cpu.step(); m.cpu.step();
        m.cpu.set_irq(true);
        CHECK(m.cpu.step() == 19);
        CHECK(m.cpu.pc == 0x1234);
    }
    {   // HALT resumes after the HALT; NMI is edge-triggered
        TestZ80 m;
        m.load(0x100, {0x76});
        m.cpu.pc = 0x100;
        m.cpu.step();
        CHECK(m.cpu.halted);
        CHECK(m.cpu.step() == 4 && m.cpu.pc == 0x101);
        m.cpu.set_nmi(true);
        CHECK(m.cpu.step() == 11);
        CHECK(m.cpu.pc == 0x0066 && !m.cpu.halted);
        CHECK(m.mem[0xefff] == 0x01 && m.mem[0xeffe] == 0x01);  // pushed 0x0101
        m.mem[0x66] = 0x00;
        CHECK(m.cpu.step() == 4);           // line still high: no second NMI
    }
    {   // reset line holds the CPU, release restarts at 0
        TestZ80 m;
        m.cpu.pc = 0x1234;
        m.cpu.set_reset(true);
        m.cpu.step();
        CHECK(m.cpu.pc == 0);
        m.cpu.set_reset(false);
        m.cpu.step();
        CHECK(m.cpu.pc == 1);
    }
}

// --- 93C46: drive the serial protocol bit by bit, as the game does ----------------------
namespace {
struct EepromDriver {
    leland::Eeprom93C46 e;
    std::uint64_t t = 100;
    void lines(int di, int clk, int cs) { e.write_lines(di, clk, cs, t); t += 50; }
    void bit(int cs, int b) { lines(b, 0, cs); lines(b, 1, cs); lines(b, 0, cs); }
    void command(int opcode, int addr) {   // start bit, 2-bit opcode, 6-bit address
        lines(0, 0, 0); lines(0, 0, 1);
        bit(1, 1);
        bit(1, (opcode >> 1) & 1); bit(1, opcode & 1);
        for (int i = 5; i >= 0; --i) bit(1, (addr >> i) & 1);
    }
    std::uint16_t read(int addr) {
        command(2, addr);
        std::uint16_t v = 0;
        for (int i = 0; i < 16; ++i) { lines(0, 1, 1); v = std::uint16_t(v << 1 | e.read_do(t)); lines(0, 0, 1); }
        lines(0, 0, 0);
        return v;
    }
    void write(int addr, std::uint16_t v) {
        command(1, addr);
        for (int i = 15; i >= 0; --i) bit(1, (v >> i) & 1);
        lines(0, 0, 0);
    }
};
} // namespace

static void test_eeprom() {
    EepromDriver d;
    std::uint8_t img[128];
    for (int i = 0; i < 128; ++i) img[i] = std::uint8_t(i);
    d.e.load_image(img);
    d.e.reset();
    CHECK(d.read(0) == 0x0001);
    CHECK(d.read(5) == 0x0a0b);
    d.write(5, 0xbeef);                       // locked after reset: ignored
    CHECK(d.read(5) == 0x0a0b);
    d.command(0, 0x30); d.lines(0, 0, 0);     // EWEN (unlock)
    d.write(5, 0xbeef);
    d.lines(0, 0, 1);
    CHECK(d.e.read_do(d.t) == 0);             // busy right after the write
    d.t += 20000;
    CHECK(d.e.read_do(d.t) == 1);             // ready once the write cycle ends
    d.lines(0, 0, 0);
    CHECK(d.read(5) == 0xbeef);
    CHECK(d.e.take_dirty());
    std::uint8_t out[128];
    d.e.save_image(out);
    CHECK(out[10] == 0xbe && out[11] == 0xef);
}

// --- 8254: output edges at the right counter clocks ----------------------------------------
namespace {
struct PitProbe {
    std::vector<std::pair<int, int>> edges;  // (time, state) for counter 0
    std::uint64_t now = 0;
    static void out(void* ctx, int counter, int state) {
        auto* p = static_cast<PitProbe*>(ctx);
        if (counter == 0) p->edges.push_back({int(p->now), state});
    }
};
} // namespace

static void test_pit8254() {
    {   // mode 3 square wave, count 4, period 1 tick: high 2, low 2
        PitProbe probe;
        leland::Pit8254 pit;
        pit.init(1, &probe, PitProbe::out);
        pit.reset(0);
        pit.write(3, 0x36, 0);   // counter 0, LSB+MSB, mode 3, binary
        pit.write(0, 4, 0);
        pit.write(0, 0, 0);
        for (probe.now = 1; probe.now <= 20; ++probe.now) pit.update(probe.now);
        int rises = 0, falls = 0;
        for (auto& e : probe.edges) (e.second ? rises : falls)++;
        CHECK(falls == 5 && rises >= 4);             // one full period every 4 clocks
        // consecutive falling edges are 4 clocks apart
        std::vector<int> fall_t;
        for (auto& e : probe.edges) if (!e.second) fall_t.push_back(e.first);
        bool spaced = fall_t.size() >= 2;
        for (size_t i = 1; i < fall_t.size(); ++i) spaced = spaced && (fall_t[i] - fall_t[i - 1] == 4);
        CHECK(spaced);
    }
    {   // mode 2 rate generator, count 10, period 2 ticks: one low pulse every 20 ticks
        PitProbe probe;
        leland::Pit8254 pit;
        pit.init(2, &probe, PitProbe::out);
        pit.reset(0);
        pit.write(3, 0x34, 0);
        pit.write(0, 10, 0);
        pit.write(0, 0, 0);
        for (probe.now = 1; probe.now <= 100; ++probe.now) pit.update(probe.now);
        std::vector<int> fall_t;
        for (auto& e : probe.edges) if (!e.second) fall_t.push_back(e.first);
        CHECK(fall_t.size() >= 4);
        bool spaced = true;
        for (size_t i = 1; i < fall_t.size(); ++i) spaced = spaced && (fall_t[i] - fall_t[i - 1] == 20);
        CHECK(spaced);
    }
    {   // latch command freezes the count for a two-byte read
        leland::Pit8254 pit;
        pit.init(1, nullptr, nullptr);
        pit.reset(0);
        pit.write(3, 0x30, 0);   // mode 0
        pit.write(0, 0x34, 0);
        pit.write(0, 0x12, 0);
        pit.write(3, 0x00, 50);  // latch counter 0 at t=50
        const int lo = pit.read(0, 60), hi = pit.read(0, 70);
        const int v = lo | (hi << 8);
        CHECK(v == 0x1234 - 49);  // one clock is spent loading the count
    }
}

static void test_mixer() {
    audio::Mixer m;
    const int s = m.add_source(0.5f);
    m.set_level(s, 250, 1.0f);           // halfway through the first 48 kHz sample
    m.advance_to(audio::Mixer::kTicksPerSample * 3);
    std::vector<float> out;
    m.drain(out);
    CHECK(out.size() == 3);
    CHECK(out[0] > 0.2499f && out[0] < 0.2501f);   // box average, then DC blocker (first sample passes)
    CHECK(out[1] > 0.0f && out[2] < out[1]);       // DC blocker decays a held level

    // A state saved under one volume and loaded under another plays at the new one.
    StateIO save = StateIO::saver();
    m.serialize(save);
    audio::Mixer loud;
    loud.add_source(1.0f);
    StateIO load = StateIO::loader(save.buffer().data(), save.buffer().size());
    loud.serialize(load);
    loud.advance_to(audio::Mixer::kTicksPerSample * 4);
    out.clear();
    loud.drain(out);
    CHECK(load.ok() && out.size() == 1 && out[0] > 0.9f && out[0] < 1.0f);  // up by the extra 0.5
}

static void test_leland_blank_romset() {
    // Zeroed ROMs execute NOPs; the machine must still keep time and produce frames.
    leland::OffroadMachine m(Romset::blank());
    MachineInputs in;
    for (int i = 0; i < 10; ++i) m.run_frame(in);
    CHECK(m.frame_number() == 10);
    // 10 frames of 6 MHz: 10 * 217088 * 6e6 / 14318181 cycles, within one line
    const double expected = 10.0 * 217088.0 * 6e6 / 14318181.0;
    CHECK(double(m.master().cycles) > expected - 400 && double(m.master().cycles) < expected + 400);
    CHECK(double(m.slave().cycles) > expected - 400 && double(m.slave().cycles) < expected + 400);
}

// Scripted inputs for state tests: a coin, start, then gas with steering that changes.
static MachineInputs scripted_input(int f) {
    MachineInputs in;
    if (f >= 600 && f < 606) in.coin[0] = true;
    if (f >= 700 && f < 706) in.player[0].nitro = true;
    in.player[0].pedal = f > 760 ? 255 : 0;
    in.player[0].dial_counts = float((f / 40) % 3) - 1.0f;
    return in;
}

// Digest of everything the player sees and hears over `frames` frames.
static std::array<std::uint8_t, 20> run_digest(Machine& m, int first, int frames) {
    Sha1 h;
    std::vector<float> audio;
    for (int f = first; f < first + frames; ++f) {
        m.run_frame(scripted_input(f));
        const auto& fb = m.frame();
        h.update(fb.pens.data(), sizeof fb.pens);
        h.update(fb.palette.data(), sizeof fb.palette);
        audio.clear();
        m.drain_audio(audio);
        h.update(audio.data(), audio.size() * sizeof(float));
    }
    return h.finish();
}

// Save, run on, load, run again: the two runs must be identical, and a state saved right
// after loading must equal the one loaded.
static bool save_state_check(Machine& m, int warmup, int frames) {
    std::vector<float> discard;
    for (int f = 0; f < warmup; ++f) { m.run_frame(scripted_input(f)); m.drain_audio(discard); }
    std::vector<std::uint8_t> state, again;
    if (!m.save_state(state)) return false;
    const auto first = run_digest(m, warmup, frames);
    if (!m.load_state(state.data(), state.size())) return false;
    m.save_state(again);
    if (again != state) return false;
    const auto second = run_digest(m, warmup, frames);
    // A damaged state is refused and leaves the machine alone.
    std::vector<std::uint8_t> bad = state;
    bad.resize(bad.size() / 2);
    if (m.load_state(bad.data(), bad.size())) return false;
    bad = state;
    bad[0] ^= 0xff;
    if (m.load_state(bad.data(), bad.size())) return false;
    return first == second;
}

// HD tile packs on a real romset. A pack made of the game's own tiles, dumped from a run,
// gives back the original picture exactly (1x), or exactly enlarged (3x). A pack of solid
// tiles changes every background pixel and no foreground one. A loaded state has the tile layout it was saved with.
static bool hd_pack_check(const Romset& r) {
    namespace fs = std::filesystem;
    const fs::path dir = test_temp() / "offroad-hd-check";
    std::error_code ec;
    fs::remove_all(dir, ec);
    constexpr int kFrames = 2400;
    auto run = [&](auto&& each) {
        leland::OffroadMachine m(r);
        m.record_tiles(true);
        std::vector<float> discard;
        for (int f = 0; f < kFrames; ++f) {
            m.run_frame(scripted_input(f));
            m.drain_audio(discard);
            if (!each(m, f)) return false;
        }
        return true;
    };
    // Dump every tile shown.
    TileDumper dump(dir / "x1");
    run([&](leland::OffroadMachine& m, int) {
        const FrameBuffer& fb = m.frame();
        if (fb.has_spans) dump.dump(fb.pens.data(), fb.palette.data(), *fb.tiles, fb.spans);
        return true;
    });
    std::printf("HD check: %zu tiles dumped\n", dump.written());
    // The same tiles three times the size, and every tile as a solid colour.
    fs::create_directories(dir / "x3", ec);
    fs::create_directories(dir / "one", ec);
    SDL_Surface* solid = SDL_CreateSurface(8, 8, SDL_PIXELFORMAT_XRGB8888);
    SDL_FillSurfaceRect(solid, nullptr, 0xffff00ffu);
    for (const auto& e : fs::directory_iterator(dir / "x1", ec)) {
        SDL_SavePNG(solid, path_to_utf8(dir / "one" / e.path().filename()).c_str());
        SDL_Surface* s = SDL_LoadPNG(path_to_utf8(e.path()).c_str());
        if (!s) return false;
        SDL_Surface* big = SDL_CreateSurface(24, 24, s->format);
        SDL_BlitSurfaceScaled(s, nullptr, big, nullptr, SDL_SCALEMODE_NEAREST);
        SDL_SavePNG(big, path_to_utf8(dir / "x3" / e.path().filename()).c_str());
        SDL_DestroySurface(big);
        SDL_DestroySurface(s);
    }
    SDL_DestroySurface(solid);
    HdPack x1, x3, one;
    std::string error;
    if (!x1.load(dir / "x1", error) || !x3.load(dir / "x3", error) || !one.load(dir / "one", error)) {
        std::printf("HD check: pack didn't load: %s\n", error.c_str());
        return false;
    }
    if (x1.count() != dump.written() || x3.scale() != 3 || x1.scale() != 1) return false;
    int compared = 0, replaced = 0;
    bool ok = true;
    std::vector<std::uint32_t> out;
    std::vector<std::uint8_t> state;
    std::vector<TileSpan> saved_spans;
    const int w = FrameBuffer::kWidth, h = FrameBuffer::kHeight;
    ok = ok && run([&](leland::OffroadMachine& m, int f) {
        const FrameBuffer& fb = m.frame();
        if (f == 1500) {
            m.save_state(state);
            saved_spans = fb.spans;
        }
        if (f == 1600) {
            // A loaded state brings its tile layout with it; then the run goes on from here.
            std::vector<std::uint8_t> now;
            m.save_state(now);
            if (!m.load_state(state.data(), state.size())) return false;
            const bool same = m.frame().spans.size() == saved_spans.size() &&
                              std::equal(saved_spans.begin(), saved_spans.end(), m.frame().spans.begin(),
                                         [](const TileSpan& a, const TileSpan& b) {
                                             return a.x == b.x && a.len == b.len && a.fx == b.fx && a.fy == b.fy &&
                                                    a.group == b.group && a.tile == b.tile;
                                         });
            m.load_state(now.data(), now.size());
            if (!same) std::printf("HD check: tile layout differs after a state load\n");
            if (!same) return false;
        }
        if (f % 37 != 0 || !fb.has_spans) return true;
        ++compared;
        x1.compose(fb.pens.data(), w, h, fb.palette.data(), *fb.tiles, fb.spans, fb.span_line.data(), out);
        for (int i = 0; i < w * h; ++i)
            if (out[std::size_t(i)] != fb.palette[fb.pens[std::size_t(i)] & 0x3ff]) {
                std::printf("HD check: 1x differs at frame %d pixel %d\n", f, i);
                return false;
            }
        x3.compose(fb.pens.data(), w, h, fb.palette.data(), *fb.tiles, fb.spans, fb.span_line.data(), out);
        for (int y = 0; y < h * 3; ++y)
            for (int x = 0; x < w * 3; ++x)
                if (out[std::size_t(y) * std::size_t(w) * 3 + std::size_t(x)] !=
                    fb.palette[fb.pens[std::size_t(y / 3) * std::size_t(w) + std::size_t(x / 3)] & 0x3ff]) {
                    std::printf("HD check: 3x differs at frame %d (%d, %d)\n", f, x, y);
                    return false;
                }
        one.compose(fb.pens.data(), w, h, fb.palette.data(), *fb.tiles, fb.spans, fb.span_line.data(), out);
        for (int i = 0; i < w * h; ++i) {
            const std::uint16_t pen = fb.pens[std::size_t(i)];
            // Background pixels all take the pack's colour; foreground ink stays as it was.
            const bool ink = (pen >> 6) != 0;
            if (out[std::size_t(i)] != (ink ? fb.palette[pen & 0x3ff] : 0xff00ffu)) {
                std::printf("HD check: the solid pack drew wrong at frame %d pixel %d\n", f, i);
                return false;
            }
            if (!ink) ++replaced;
        }
        return true;
    });
    std::printf("HD check: %d frames at 1x and 3x identical; solid pack drew %d background pixels, no ink: %s\n",
                compared, replaced, ok && replaced > 0 ? "OK" : "FAILED");
    fs::remove_all(dir, ec);
    return ok && replaced > 0;
}

// The list of sprites the HD scenes draw from: every truck's pose falls where the game drew
// its sprite, the picture is the same without it, and a loaded state finds its list again.
static bool sprite_list_check(const Romset& r) {
    leland::OffroadMachine m(r), plain(r);
    m.record_tiles(true);
    std::vector<float> discard;
    std::vector<std::uint8_t> state, now;
    std::vector<FrameSprite> saved;
    int boards = 0, board_wrong = 0, nameless = 0;  // what the lap board says, against the race clock and the trucks' records
    BoardFinder find;
    int listed = 0, trucks = 0, steep = 0, unmatched = 0;  // unmatched: frames with more or fewer trucks than shadows
    double worst = 0;
    // The race it reaches: rev 4's Fandango, the Track-Pak's Redoubt-about, whose screen sits
    // otherwise and which starts later, after its choice of truck or buggy. The Track-Pak keeps
    // its race clock three bytes on.
    const bool pak = r.version == GameVersion::TrackPak;
    const double left = pak ? -68 : -71, bottom = pak ? 242.5 : 241;
    const int clock = pak ? 0x518 : 0x515;
    for (int f = 0; f < (pak ? 6000 : 3000); ++f) {
        m.run_frame(scripted_input(f));
        plain.run_frame(scripted_input(f));
        m.drain_audio(discard);
        plain.drain_audio(discard);
        const FrameBuffer& fb = m.frame();
        if (fb.pens != plain.frame().pens || fb.palette != plain.frame().palette) {
            std::printf("Sprite list check: the picture differs at frame %d\n", f);
            return false;
        }
        if (f == 2600) {
            m.save_state(state);
            plain.save_state(now);
            saved = fb.sprites;
            if (state != now || !fb.has_sprites) {
                std::printf("Sprite list check: %s\n", state != now ? "the state differs" : "no list in the race");
                return false;
            }
        }
        if (f == 2660) {
            m.save_state(now);
            if (!m.load_state(state.data(), state.size())) return false;
            const std::vector<FrameSprite>& got = m.frame().sprites;
            const bool same = m.frame().has_sprites && std::equal(saved.begin(), saved.end(), got.begin(), got.end(), [](const FrameSprite& a, const FrameSprite& b) {
                                  return a.id == b.id && a.x == b.x && a.y == b.y && a.pose.facing == b.pose.facing;
                              });
            if (!same || !m.load_state(now.data(), now.size())) {
                std::printf("Sprite list check: a loaded state has another list\n");
                return false;
            }
        }
        if (!fb.has_sprites) continue;
        ++listed;
        find.update(fb.pens.data());
        if (find.board() >= 0 && fb.board.clock[0] <= 9) {
            ++boards;
            const std::uint8_t* ram = m.master_ram();
            const int ticks = ram[clock] | ram[clock + 1] << 8;
            const int shown = fb.board.clock[0] + (fb.board.clock[1] <= 9 ? fb.board.clock[1] * 10 : 0) + (fb.board.clock[2] <= 9 ? fb.board.clock[2] * 100 : 0);
            board_wrong += std::abs(shown - ticks * 10 / 33) > 2 || (find.name() >= 0 && find.name() != find.board()) || fb.board.laps[0] > 4;
            nameless += find.name() < 0;  // the game paints it two frames after the board
        }
        int bodies = 0, shadows = 0;
        for (const FrameSprite& s : fb.sprites) {
            if (s.gone) continue;
            bodies += s.posed;
            shadows += (s.flags & 0x0f) == 1 && (s.id & 15) == 0xd && s.id >= kTruckShadows && s.id < kTruckShadows + 32 * 16;
        }
        unmatched += bodies != shadows;
        for (const FrameSprite& s : fb.sprites) {
            if (!s.posed || s.gone) continue;
            ++trucks;
            steep += (s.id & 15) == 0xd;
            const double px = s.pose.x / 32.0, py = s.pose.y / 32.0, ph = s.pose.h / 32.0;  // track units
            const double x = px + 0.33203 * py + left, y = bottom - 0.6640625 * py - 0.75 * ph;
            worst = std::max(worst, std::hypot(x - s.x, y - s.y));
        }
    }
    const bool ok = listed > 500 && trucks > 1000 && worst < 3.0 && unmatched == 0 && boards > 300 && board_wrong == 0 && nameless <= 4;
    std::printf("Lap board check: %d frames, %d of them wrong\n", boards, board_wrong);
    std::printf("Sprite list check: %d frames, %d trucks (%d at their steepest), at most %.2f pixels from their pose, %d frames where one is missing: %s\n",
                listed, trucks, steep, worst, unmatched, ok ? "OK" : "FAILED");
    return ok;
}

// HD screens: known by their colours, parts and text by condition, and held while the game draws.
static void test_hd_screens() {
    namespace fs = std::filesystem;
    const fs::path dir = test_temp() / "offroad-screen-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    const fs::path shop = dir / "scenes" / "shop";
    fs::create_directories(shop, ec);
    auto flat = [&](const char* name, int w, int h, std::uint32_t colour) {
        SDL_Surface* s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_ARGB8888);
        SDL_FillSurfaceRect(s, nullptr, colour);
        CHECK(SDL_SavePNG(s, path_to_utf8(shop / name).c_str()));
        SDL_DestroySurface(s);
    };
    flat("background.png", 1280, 960, 0xff204060u);
    flat("lamp.png", 64, 64, 0xff00ff00u);
    std::ofstream(shop / "scene.txt", std::ios::binary)
        << "# a test\nview = 00000000000000ab\nview = 00000000000000ac\nscreen = 0 0 20 20 3 300 0 220 10 10 4 -5\n"
           "background = background.png\npart = lamp.png 100 100 20 20 if 50 50 4 4 9 10\npart = none.png 1 1 5 5\n"
           "part = lamp.png 1 1 5 5 if 1 2 3\ntext = 200 100 40 40 -9 if 50 50 4 4 9 10\nlight = 60\n";

    SDL_Surface* screen = SDL_CreateSurface(640, 480, SDL_PIXELFORMAT_XRGB8888);
    SDL_Renderer* renderer = SDL_CreateSoftwareRenderer(screen);
    CHECK(renderer != nullptr);
    if (renderer) {
        HdScenes scenes;
        CHECK(scenes.load(dir) >= 1);
        CHECK(!scenes.empty());
        scenes.wait_screens();
        std::vector<std::uint16_t> pens(320 * 240, 0);
        std::vector<std::uint8_t> owner(pens.size(), 0);
        std::vector<FrameSprite> sprites;
        std::array<std::uint32_t, 1024> palette{};
        palette.fill(0x3c3c3c);
        palette[5 << 6] = 0xff00ff;
        auto fill = [&](int x, int y, int w, int h, int colour) {
            for (int j = y; j < y + h; ++j)
                for (int i = x; i < x + w; ++i) pens[std::size_t(j * 320 + i)] = std::uint16_t(colour << 6 | 7);
        };
        palette[5 << 6 | 7] = 0xff00ff;
        std::uint64_t serial = 0;
        auto draw = [&](std::uint64_t view) {
            HdScenes::Frame f;
            f.pens = pens.data();
            f.palette = palette.data();
            f.sprites = &sprites;
            f.sprite_at = owner.data();
            f.view = view;
            f.serial = ++serial;
            SDL_SetRenderDrawColor(renderer, 1, 2, 3, 255);
            SDL_RenderClear(renderer);
            const bool drawn = scenes.draw(renderer, f, SDL_FRect{0, 0, 640, 480}, nullptr, 0);
            SDL_FlushRenderer(renderer);
            return drawn;
        };
        auto at = [&](int x, int y) {
            Uint8 r = 0, g = 0, b = 0, a = 0;
            SDL_ReadSurfacePixel(screen, x * 2, y * 2, &r, &g, &b, &a);
            return unsigned(r) << 16 | unsigned(g) << 8 | b;
        };
        CHECK(!draw(0xff));  // another background
        CHECK(draw(0xab));   // not drawn yet: black
        CHECK(at(160, 120) == 0);
        fill(0, 0, 20, 20, 3);
        CHECK(draw(0xab));
        CHECK(at(160, 120) == 0x204060);
        CHECK(at(110, 110) == 0x204060);  // the lamp is out
        fill(50, 50, 4, 4, 9);
        fill(210, 110, 8, 8, 5);  // text
        fill(230, 110, 8, 8, 9);  // ...but not this colour
        CHECK(draw(0xac));
        CHECK(at(110, 110) == 0x00ff00);
        CHECK(at(214, 114) == 0xff00ff);
        CHECK(at(234, 114) == 0x204060);
        palette.fill(0xd0d0d0);  // a camera's flash
        CHECK(draw(0xab));
        CHECK((at(160, 120) & 255) > 0xa0);
        palette.fill(0x3c3c3c);
        fill(0, 220, 10, 10, 4);  // the second condition fails: the screen is held, then given up
        CHECK(draw(0xab));
        CHECK(at(160, 120) == 0x204060);
        int held = 1;
        while (held < 200 && draw(0xab)) ++held;
        CHECK(held >= 30 && held < 200);
        fill(0, 220, 10, 10, 0);
        CHECK(draw(0xab));
        SDL_DestroyRenderer(renderer);
    }
    SDL_DestroySurface(screen);
    fs::remove_all(dir, ec);
}

// The HD lap board: found by its panel's lines whatever rubs holes in it, and drawn at any size
// with what the game's own says.
static void test_hd_board() {
    std::vector<std::uint16_t> pens(320 * 240, 5);
    auto paint = [&](int t, int part, int of) {  // the panel and the name, so much of them
        const BoardPlace& p = kBoardPlace[t];
        for (int y = 0; y < kBoardH; ++y)
            for (int x = 0; x < kBoardW && p.x + x < 320; ++x) pens[std::size_t((p.y + y) * 320 + p.x + x)] = x * of < kBoardW * part ? 4 << 6 : 5;
        for (int y = 0; y < p.name_h; ++y)
            for (int x = 0; x < p.name_w; ++x) pens[std::size_t((p.name_y + y) * 320 + p.name_x + x)] = x * of < p.name_w * part ? 9 << 6 : 5;
    };
    for (int t = 0; t < kBoards; ++t) {
        std::fill(pens.begin(), pens.end(), std::uint16_t(5));
        BoardFinder find;
        auto see = [&](int part, int of) {
            paint(t, part, of);
            find.update(pens.data());
            return find.board();
        };
        CHECK(see(0, 1) == -1 && find.name() == -1);
        CHECK(see(1, 4) == -1);
        CHECK(see(1, 1) == t && find.name() == t);
        CHECK(see(1, 3) == t);  // most of it rubbed out: still there
        CHECK(see(0, 1) == -1 && find.name() == -1);
    }

    {  // A custom track's board, where the track put it, in a picture wider than the game's.
        constexpr int kWide = 427;
        std::vector<std::uint16_t> wide(std::size_t(kWide) * 240, 5);
        const BoardPlace own{200, 30, 0, 0, 0, 0, 0};
        BoardFinder find;
        find.update(wide.data(), kWide, &own);
        CHECK(find.board() == -1);
        for (int y = 0; y < kBoardH; ++y)
            for (int x = 0; x < kBoardW; ++x) wide[std::size_t((own.y + y) * kWide + own.x + x)] = 4 << 6;
        find.update(wide.data(), kWide, &own);
        CHECK(find.board() == kBoards && find.place(kBoards).x == 200 && find.place(kBoards).y == 30 && find.name() == -1);
        find.update(wide.data(), kWide, nullptr);
        CHECK(find.board() != kBoards);
    }

    for (const float k : {0.5f, 1.0f, 3.37f, 6.0f}) {
        const Picture blank = draw_board(k);
        CHECK(blank.w >= int(kBoardW * k) && blank.h >= int(kBoardH * k) && blank.px.size() == std::size_t(blank.w) * std::size_t(blank.h));
        for (int t = 0; t < kBoards; ++t) CHECK(!draw_track_name(t, k).empty());
    }
    const float k = 6;
    const Picture blank = draw_board(k);
    RaceBoard says;
    says.clock[1] = says.clock[2] = 10;
    Picture a = blank, b = blank;
    draw_board_numbers(a, k, says);
    says.nitro[2] = 7;
    draw_board_numbers(b, k, says);
    int in = 0, out = 0;
    for (int y = 0; y < a.h; ++y)
        for (int x = 0; x < a.w; ++x) {
            const std::size_t i = std::size_t(y * a.w + x);
            if (a.px[i] == b.px[i]) continue;
            const float bx = (float(x) + .5f) / k - kBoardEdge, by = (float(y) + .5f) / k - kBoardEdge;
            (bx >= 45 && bx < 56 && by >= 21 && by < 28 ? in : out) += 1;
        }
    CHECK(in > 100 && out == 0);  // only the blue truck's nitros
    auto at = [&](float x, float y) { return blank.px[std::size_t(int((y + kBoardEdge) * k) * blank.w + int((x + kBoardEdge) * k))]; };
    CHECK(at(22.5f, 12.0f) >> 16 == 0xffff && at(36, 5) == 0xff000000u && (at(-2, -2) >> 24) < 64);
}

// A scene made here: a green screen, a box for a truck, and no pickups.
static void test_hd_scenes() {
    namespace fs = std::filesystem;
    const fs::path dir = test_temp() / "offroad-scene-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "scenes" / "one", ec);
    fs::create_directories(dir / "scenes" / "broken", ec);
    auto flat = [&](const char* name, std::uint32_t colour) {
        SDL_Surface* s = SDL_CreateSurface(320, 240, SDL_PIXELFORMAT_XRGB8888);
        SDL_FillSurfaceRect(s, nullptr, colour);
        CHECK(SDL_SavePNG(s, path_to_utf8(dir / "scenes" / "one" / name).c_str()));
        SDL_DestroySurface(s);
    };
    flat("background.png", 0xff20a040u);
    flat("depth.png", 0xff8000ffu);  // level ground at height 0, all of it in the sun
    const auto text = [](const fs::path& p, const char* s) { std::ofstream(p, std::ios::binary) << s; };
    text(dir / "scenes" / "one" / "box.mtl", "newmtl team\nKd 1 1 1\n");
    text(dir / "scenes" / "one" / "box.obj",
         "mtllib box.mtl\nusemtl team\n"
         "v -12 -6 0\nv 12 -6 0\nv 12 6 0\nv -12 6 0\nv -12 -6 8\nv 12 -6 8\nv 12 6 8\nv -12 6 8\n"
         "f 5 6 7 8\nf 1 2 6 5\nf 2 3 7 6\nf 3 4 8 7\nf 4 1 5 8\nf 4 3 2 1\n");
    text(dir / "scenes" / "one" / "scene.txt",
         "# a test\nview = 00000000000000ab\nbackground = background.png\ndepth = depth.png\ntruck = box.obj\nteam_red = 0.8 0.01 0.01\n");
    text(dir / "scenes" / "broken" / "scene.txt", "view = 00000000000000cd\nbackground = missing.png\n");

    SDL_Surface* screen = SDL_CreateSurface(640, 480, SDL_PIXELFORMAT_XRGB8888);
    SDL_Renderer* renderer = SDL_CreateSoftwareRenderer(screen);
    CHECK(renderer != nullptr);
    if (renderer) {
        HdScenes scenes;
        CHECK(scenes.load(dir) >= 1);
        CHECK(scenes.wait(0xab));
        CHECK(!scenes.wait(0xcd));
        {
            // A scene expected loads before it is shown, and is let go when it no longer is.
            HdScenes ahead;
            CHECK(ahead.load(dir) >= 1);
            CHECK(!ahead.ready(0xab));
            for (int i = 0; i < 1000 && !ahead.ready(0xab); ++i) {
                ahead.expect({0xab, 0, 0});
                SDL_Delay(5);
            }
            CHECK(ahead.ready(0xab));
            ahead.expect({0, 0, 0});
            CHECK(!ahead.ready(0xab));
        }
        std::vector<std::uint16_t> pens(320 * 240, 0);
        std::vector<std::uint8_t> owner(pens.size(), 0);
        std::array<std::uint32_t, 1024> palette{};
        palette.fill(0xffffff);
        palette[0x40] = 0x0000ff;
        std::vector<FrameSprite> sprites(2);
        FrameSprite& truck = sprites[0];
        truck.id = 0x400b;
        truck.posed = true;
        truck.pose.x = 200 * 32;
        truck.pose.y = 180 * 32;
        truck.x = std::int16_t(200 + 0.33203 * 180 - 71);
        truck.y = std::int16_t(241 - 0.6640625 * 180);
        truck.left = std::int16_t(truck.x - 10);
        truck.top = std::int16_t(truck.y - 10);
        truck.width = truck.height = 20;
        FrameSprite& money = sprites[1];  // a pickup, which this pack has no model for
        money.id = 0x4007;
        money.flags = 0x0a;
        money.x = money.left = 40;
        money.y = money.top = 200;
        money.width = money.height = 8;
        for (int y = 0; y < 240; ++y)
            for (int x = 0; x < 320; ++x) {
                const std::size_t i = std::size_t(y * 320 + x);
                auto in = [&](const FrameSprite& s) { return x >= s.left && x < s.left + s.width && y >= s.top && y < s.top + s.height; };
                if (in(truck)) pens[i] = 0x40, owner[i] = 1;   // blue: must not show
                if (in(money)) pens[i] = 0x40, owner[i] = 2;   // stays
                if (x >= 20 && x < 40 && y >= 20 && y < 30) pens[i] = 0x40;  // text: stays
            }
        HdScenes::Frame f;
        f.pens = pens.data();
        f.palette = palette.data();
        f.sprites = &sprites;
        f.sprite_at = owner.data();
        f.view = 0xab;
        f.serial = 1;
        const SDL_FRect all{0, 0, 640, 480};
        auto at = [&](int x, int y) {
            Uint8 r = 0, g = 0, b = 0;
            SDL_ReadSurfacePixel(screen, x * 2, y * 2, &r, &g, &b, nullptr);
            return std::array<int, 3>{r, g, b};
        };
        CHECK(scenes.draw(renderer, f, all, nullptr, 0));
        SDL_RenderPresent(renderer);
        const auto ground = at(300, 20), body = at(truck.x, truck.y - 3), word = at(30, 25), bag = at(44, 204);
        CHECK(std::abs(ground[0] - 0x20) < 4 && std::abs(ground[1] - 0xa0) < 4 && std::abs(ground[2] - 0x40) < 4);
        CHECK(body[0] > 60 && body[0] > body[1] * 2 && body[0] > body[2] * 2);
        CHECK(word[2] > 200 && word[0] < 40);
        CHECK(bag[2] > 200 && bag[0] < 40);
        // A flag the game leaves on the screen after dropping it from its list is still a flag.
        auto red_at_flag = [&] {
            const auto c = at(250, 108);
            return c[0] > 200 && c[1] < 40 && c[2] < 40;
        };
        palette[0x80] = 0xff0000;
        FrameSprite flag;
        flag.id = 0x4147;
        flag.flags = 0x09;
        flag.x = flag.left = 248;
        flag.y = 124;
        flag.top = 100;
        flag.width = 4;
        flag.height = 24;
        for (int y = 100; y < 124; ++y)
            for (int x = 248; x < 252; ++x) pens[std::size_t(y * 320 + x)] = 0x80, owner[std::size_t(y * 320 + x)] = 3;
        sprites.push_back(flag);
        for (f.serial = 2; f.serial < 6; ++f.serial) {
            if (f.serial == 3) {
                sprites.pop_back();
                for (std::uint8_t& o : owner)
                    if (o == 3) o = 0;
            }
            CHECK(scenes.draw(renderer, f, all, nullptr, 0));
            SDL_RenderPresent(renderer);
            CHECK(!red_at_flag());
        }
        // ...but what was no sprite's is not.
        for (int y = 100; y < 124; ++y)
            for (int x = 248; x < 252; ++x) pens[std::size_t(y * 320 + x)] = 0x81;
        palette[0x81] = 0xff0000;
        CHECK(scenes.draw(renderer, f, all, nullptr, 0));
        SDL_RenderPresent(renderer);
        CHECK(red_at_flag());
        // The lap board is drawn anew, also while the game paints its own again as a sprite; what
        // other sprites lie on it stays.
        const BoardPlace& place = kBoardPlace[0];
        RaceBoard says;
        f.board = &says;
        for (int y = 0; y < kBoardH; ++y)
            for (int x = 0; x < kBoardW; ++x) pens[std::size_t((place.y + y) * 320 + place.x + x)] = 4 << 6;
        palette[4 << 6] = 0x00ff00;
        auto panel = [&] {
            ++f.serial;
            CHECK(scenes.draw(renderer, f, all, nullptr, 0));
            SDL_RenderPresent(renderer);
            return at(place.x + 30, place.y + 9);
        };
        auto light_blue = [](const std::array<int, 3>& c) { return c[2] > 230 && c[0] > 150 && c[1] > 150; };
        CHECK(light_blue(panel()));
        FrameSprite own;
        own.id = 0x44d7;
        own.flags = 2;
        own.left = std::int16_t(place.x);
        own.top = std::int16_t(place.y);
        own.width = kBoardW;
        own.height = kBoardH;
        sprites.assign(1, own);
        for (int y = 0; y < kBoardH; ++y)
            for (int x = 0; x < kBoardW; ++x) owner[std::size_t((place.y + y) * 320 + place.x + x)] = 1;
        f.sprites = &sprites;
        CHECK(light_blue(panel()));
        sprites[0].id = 0x44c7;
        CHECK(panel()[1] > 200 && !light_blue(panel()));
        f.board = nullptr;
        sprites[0] = own;
        CHECK(!light_blue(panel()));
        // Screens without a scene, or with one that can't be read, are left to the game.
        f.view = 0xee;
        CHECK(!scenes.draw(renderer, f, all, nullptr, 0));
        f.view = 0xcd;
        CHECK(!scenes.draw(renderer, f, all, nullptr, 0));
        scenes.clear();
        CHECK(scenes.empty());
    }
    if (renderer) SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(screen);
    fs::remove_all(dir, ec);
}

// --- Mods: IPS and BPS patches ------------------------------------------------------------

// A BPS writer for the tests, with every kind of action.
struct BpsWriter {
    std::vector<std::uint8_t> b{'B', 'P', 'S', '1'};
    void num(std::uint64_t v) {
        for (;;) {
            const std::uint8_t x = v & 0x7f;
            v >>= 7;
            if (v == 0) {
                b.push_back(0x80 | x);
                return;
            }
            b.push_back(x);
            --v;
        }
    }
    void action(int kind, std::size_t len) { num(std::uint64_t(len - 1) << 2 | std::uint64_t(kind)); }
    void rel(std::int64_t d) { num(std::uint64_t(d < 0 ? -d : d) << 1 | (d < 0 ? 1 : 0)); }
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) b.push_back(std::uint8_t(v >> (8 * i)));
    }
};
static std::uint32_t test_crc(const std::vector<std::uint8_t>& v) {
    return std::uint32_t(mz_crc32(MZ_CRC32_INIT, v.data(), v.size()));
}

static void test_patches() {
    std::vector<std::uint8_t> src(64);
    for (std::size_t i = 0; i < src.size(); ++i) src[i] = std::uint8_t(i * 7);
    std::string err;
    // IPS: two records, a run, and growing the file.
    {
        std::vector<std::uint8_t> p{'P', 'A', 'T', 'C', 'H'};
        auto rec = [&](std::uint32_t off, std::vector<std::uint8_t> bytes) {
            p.insert(p.end(), {std::uint8_t(off >> 16), std::uint8_t(off >> 8), std::uint8_t(off),
                               std::uint8_t(bytes.size() >> 8), std::uint8_t(bytes.size())});
            p.insert(p.end(), bytes.begin(), bytes.end());
        };
        rec(2, {0xAA, 0xBB});
        p.insert(p.end(), {0, 0, 10, 0, 0, 0, 4, 0x55});  // four 0x55 at 10
        rec(66, {0x11});                                  // past the end: grows to 67
        p.insert(p.end(), {'E', 'O', 'F'});
        auto d = src;
        CHECK(apply_ips(d, p, &err));
        CHECK(d.size() == 67 && d[2] == 0xAA && d[3] == 0xBB && d[10] == 0x55 && d[13] == 0x55 && d[14] == src[14]);
        CHECK(d[64] == 0 && d[66] == 0x11 && d[0] == src[0]);
        // A cut-down patch fails and leaves the data alone.
        auto cut = p;
        cut.resize(cut.size() - 5);
        auto d2 = src;
        CHECK(!apply_ips(d2, cut, &err) && d2 == src);
        // Truncation after EOF.
        auto t = std::vector<std::uint8_t>{'P', 'A', 'T', 'C', 'H', 'E', 'O', 'F', 0, 0, 32};
        auto d3 = src;
        CHECK(apply_ips(d3, t, &err) && d3.size() == 32 && d3[31] == src[31]);
    }
    // BPS: source read, target read, source copy (backwards too) and an overlapping target copy.
    {
        std::vector<std::uint8_t> want;
        BpsWriter w;
        w.num(src.size());
        const std::size_t target_size = 8 + 3 + 6 + 5 + 4;
        w.num(target_size);
        w.num(3);
        w.b.insert(w.b.end(), {'a', 'b', 'c'});  // metadata, skipped
        w.action(0, 8);                          // source read: src[0..8)
        want.insert(want.end(), src.begin(), src.begin() + 8);
        w.action(1, 3);                          // target read: 3 new bytes
        w.b.insert(w.b.end(), {1, 2, 3});
        want.insert(want.end(), {1, 2, 3});
        w.action(2, 6);                          // source copy from 40
        w.rel(40);
        want.insert(want.end(), src.begin() + 40, src.begin() + 46);
        w.action(2, 5);                          // source copy from 20: 26 back from 46
        w.rel(-26);
        want.insert(want.end(), src.begin() + 20, src.begin() + 25);
        w.action(3, 4);                          // target copy from 9, overlapping nothing
        w.rel(9);
        for (int i = 0; i < 4; ++i) want.push_back(want[9 + std::size_t(i)]);
        CHECK(want.size() == target_size);
        w.u32(test_crc(src));
        w.u32(test_crc(want));
        w.u32(test_crc(w.b));
        auto d = src;
        CHECK(apply_bps(d, w.b, &err));
        CHECK(d == want);
        // The wrong source: refused, untouched.
        auto other = src;
        other[5] ^= 1;
        const auto before = other;
        CHECK(!apply_bps(other, w.b, &err) && other == before);
        CHECK(err.find("different") != std::string::npos);
        // A damaged patch: refused.
        auto bad = w.b;
        bad[10] ^= 0x40;
        auto d2 = src;
        CHECK(!apply_bps(d2, bad, &err) && d2 == src);
    }
    CHECK(split_mod_list(" a | b c||d ") == (std::vector<std::string>{"a", "b c", "d"}));
    CHECK(join_mod_list({"a", "b c"}) == "a|b c");
    CHECK(split_mod_list("").empty());
}

// Mod folders: an arcade patch for one ROM file (spread over every other byte of the sound
// CPU's region) lands on just that file's bytes; a patch for a file the version lacks, and
// a damaged one, are named as errors; SNES and NES patches go to the cartridges.
static void test_mod_folders() {
    const auto dir = test_temp() / "offroad-mods-test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir / "B mod", ec);
    std::filesystem::create_directories(dir / "a mod", ec);
    std::filesystem::create_directories(dir / "empty", ec);
    auto write = [](const std::filesystem::path& p, const std::vector<std::uint8_t>& d) {
        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size()));
    };
    // Byte 1 of 03-22113-03.u13t (rev 4 sound CPU, even bytes from 0x40000) becomes 0x42.
    write(dir / "a mod" / "03-22113-03.u13t.ips", {'P', 'A', 'T', 'C', 'H', 0, 0, 1, 0, 1, 0x42, 'E', 'O', 'F'});
    write(dir / "a mod" / "03-99999-01.u1.ips", {'P', 'A', 'T', 'C', 'H', 'E', 'O', 'F'});
    write(dir / "a mod" / "snes.ips", {'P', 'A', 'T', 'C', 'H', 0, 0, 0, 0, 1, 0x99, 'E', 'O', 'F'});
    {
        std::ofstream ini(dir / "a mod" / "mod.ini");
        ini << "# a test\nname = Test Mod\nauthor = Someone\nversion=1.2\n";
    }
    write(dir / "B mod" / "03-22105-02.u93.ips", {'P', 'A', 'T', 'C', 'H', 0, 0});  // damaged
    const auto mods = find_mods(dir);
    CHECK(mods.size() == 2);  // the empty folder isn't a mod
    if (mods.size() != 2) return;
    CHECK(mods[0].id == "a mod" && mods[0].title == "Test Mod" && mods[0].author == "Someone" && mods[0].version == "1.2");
    CHECK(mods[0].arcade_patches.size() == 2 && mods[0].snes_patches.size() == 1);
    CHECK(mods[1].id == "B mod" && mods[1].title == "B mod");

    Romset r = Romset::blank(GameVersion::Rev4);
    const Romset before = r;
    const auto res = apply_arcade_mods(mods, r);
    CHECK(res.applied.size() == 1 && res.errors.size() == 2 && res.hash != 0);
    auto& audio = r.region(Region::AudioCpu);
    CHECK(audio[0x40000 + 2] == 0x42);
    std::size_t changed = 0;
    for (int g = 0; g < int(Region::Count); ++g)
        for (std::size_t i = 0; i < r.regions[g].size(); ++i) changed += r.regions[g][i] != before.regions[g][i];
    CHECK(changed == 1);
    // Same patches, same hash; none, no hash.
    Romset r2 = Romset::blank(GameVersion::Rev4);
    CHECK(apply_arcade_mods(mods, r2).hash == res.hash);
    CHECK(apply_arcade_mods({}, r2).hash == 0);

    std::vector<std::uint8_t> rom(0x8000, 0);
    const auto sres = apply_snes_mods(mods, rom);
    CHECK(sres.applied.size() == 1 && rom[0] == 0x99 && sres.hash != 0);

    // NES patches count from the .nes file's header: byte 16 is the ROM's first. A BPS patch
    // made from the ROM alone works too, and one for something else is refused.
    write(dir / "B mod" / "nes.ips", {'P', 'A', 'T', 'C', 'H', 0, 0, 16, 0, 1, 0x77, 'E', 'O', 'F'});
    auto crc = [](const std::vector<std::uint8_t>& d) { return std::uint32_t(mz_crc32(0, d.data(), d.size())); };
    auto bps_for = [&](const std::vector<std::uint8_t>& from, std::uint8_t last) {  // the same but for its last byte
        std::vector<std::uint8_t> to = from, p = {'B', 'P', 'S', '1'};
        to.back() = last;
        auto num = [&](std::uint64_t v) {
            for (;; --v) {
                const std::uint8_t x = v & 0x7f;
                v >>= 7;
                if (v == 0) { p.push_back(x | 0x80); break; }
                p.push_back(x);
            }
        };
        num(from.size());
        num(to.size());
        num(0);
        num((from.size() - 2) << 2);  // read all but the last byte from the source
        num(1);                       // and one from the patch
        p.push_back(last);
        auto u32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) p.push_back(std::uint8_t(v >> 8 * i)); };
        u32(crc(from));
        u32(crc(to));
        u32(crc(p));
        return p;
    };
    std::vector<std::uint8_t> nes_file(16 + 0x8000, 0x11);
    std::vector<std::uint8_t> patched(nes_file);
    patched[16] = 0x77;
    std::filesystem::create_directories(dir / "c mod", ec);
    write(dir / "c mod" / "nes.bps", bps_for({patched.begin() + 16, patched.end()}, 0x55));
    std::filesystem::create_directories(dir / "d mod", ec);
    write(dir / "d mod" / "nes.bps", bps_for(std::vector<std::uint8_t>(0x9000, 3), 4));
    const auto with_nes = find_mods(dir);
    const auto nres = apply_nes_mods(with_nes, nes_file);
    patched.back() = 0x55;
    CHECK(with_nes.size() == 4 && nres.applied.size() == 2 && nres.errors.size() == 1 && nres.hash != 0);
    CHECK(nes_file == patched);
    // A patch on its own: whose it is.
    const auto lone = dir / "lone.bps";
    write(lone, bps_for(std::vector<std::uint8_t>(131088, 3), 4));
    CHECK(std::string(lone_patch_console(lone, false)) == "nes");
    write(lone, bps_for(std::vector<std::uint8_t>(524288, 3), 4));
    CHECK(std::string(lone_patch_console(lone, true)) == "snes");
    write(dir / "far.ips", {'P', 'A', 'T', 'C', 'H', 4, 0, 16, 0, 1, 0x77, 'E', 'O', 'F'});
    CHECK(std::string(lone_patch_console(dir / "far.ips", true)) == "snes");
    for (const char* n : {"near.ips", "Trucks NES.ips", "Trucks SNES.ips"})
        write(dir / n, {'P', 'A', 'T', 'C', 'H', 0, 0, 16, 0, 1, 0x77, 'E', 'O', 'F'});
    CHECK(std::string(lone_patch_console(dir / "near.ips", true)) == "nes" && std::string(lone_patch_console(dir / "near.ips", false)) == "snes");
    CHECK(std::string(lone_patch_console(dir / "Trucks NES.ips", false)) == "nes");
    CHECK(std::string(lone_patch_console(dir / "Trucks SNES.ips", true)) == "snes");
    std::filesystem::remove_all(dir, ec);
}

// Adding mods from elsewhere: in a place like Downloads, a mod's folder (named by its
// mod.ini), a zip holding a mod in a folder of its own, and a lone SNES patch two folders
// down are found; a zip of something else, a plain folder and hidden ones aren't. Each is
// copied into a mod folder that find_mods then reads; a name already taken gets " 2"; and a
// mod zip dropped into the mods folder is unpacked once.
// Time Trial's best times: five a track, best first, a tie after the earlier time, kept in a file.
static void test_best_times() {
    BestTimes b;
    CHECK(b.add(4, 3000, "2026-12-01") == 0);
    CHECK(b.add(4, 2900, "2026-12-02") == 0);
    CHECK(b.add(4, 3000, "2026-12-03") == 2);  // after the equal time already there
    CHECK(b.add(4, 3100, "") == 3 && b.add(4, 3200, "") == 4);
    CHECK(b.add(4, 3300, "") == -1);  // a sixth, slower: not kept
    CHECK(b.add(4, 2800, "") == 0 && b.list(4).size() == 5 && b.list(4).back().ticks == 3100);
    CHECK(b.list(12).empty());
    CHECK(b.add(12, 4000, "2026-12-04") == 0);
    const auto file = test_temp() / "offroad_best_times_test" / "best-times.txt";
    std::error_code ec;
    std::filesystem::remove_all(file.parent_path(), ec);
    CHECK(b.save(file));
    BestTimes c;
    c.load(file);
    CHECK(c.list(4).size() == 5 && c.list(4)[1].ticks == 2900 && c.list(4)[1].date == "2026-12-02");
    CHECK(c.list(12).size() == 1 && c.list(12)[0].date == "2026-12-04");
    BestTimes none;
    none.load(file.parent_path() / "missing.txt");
    CHECK(none.empty());
    std::filesystem::remove_all(file.parent_path(), ec);
    // The game's results screen: 2,944 ticks is 89.21 s.
    CHECK(leland::race_time_text(2944) == "1:29.21");
    CHECK(leland::race_time_text(3028) == "1:31.75");
    CHECK(leland::race_time_text(33) == "0:01.00");
    // Leaderboards take milliseconds, with the same hundredths as the results screen.
    CHECK(leland::race_time_ms(3028) == 91757 && leland::race_time_ms(2944) == 89212);
    CHECK(time_text_ms(62032) == "1:02.03" && time_text_ms(684960) == "11:24.96");
    {
        // The list draft has a Time Trial board for every track and direction: 100 + the
        // arcade's 16, 200 + the SNES's 32 but Boulder Hill reversed (9 + 16).
        std::ifstream f(std::filesystem::path(OFFROAD_SOURCE_DIR) / "packaging" / "achievements.json");
        const std::string list((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        auto board = [&](int id) {
            const std::size_t at = list.find("{\"id\": " + std::to_string(id) + ", \"title\"", list.find("\"leaderboards\""));
            return at != std::string::npos && list.find("\"millisecs\"", at) < list.find('}', at);
        };
        bool all = !list.empty();
        for (int t = 0; t < 16; ++t) all = all && board(100 + t);
        for (int t = 0; t < 32; ++t) all = all && board(200 + t) == (t != 25);
        for (int t = 0; t < 16; ++t) all = all && board(300 + t);
        CHECK(all);
    }
    CHECK(std::string(leland::layout_name(7)) == "Wipeout" && leland::layout_name(8) == nullptr);
    CHECK(today_date().size() == 10);
}

static void test_mod_sources() {
    namespace fs = std::filesystem;
    const fs::path root = test_temp() / "offroad-mod-sources";
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path dl = root / "Downloads", mods = root / "mods";
    fs::create_directories(dl / "Cool Mod" / "extra", ec);
    fs::create_directories(dl / "stuff" / "deeper", ec);
    fs::create_directories(dl / ".hidden", ec);
    auto write = [](const fs::path& p, const std::string& d) { std::ofstream(p, std::ios::binary) << d; };
    const std::string ips = std::string("PATCH") + std::string("\0\0\0\0\1\x77", 6) + "EOF";
    write(dl / "Cool Mod" / "mod.ini", "name = Cool Mod Deluxe\n");
    write(dl / "Cool Mod" / "snes.ips", ips);
    write(dl / "Cool Mod" / "readme.exe", "not copied");
    write(dl / "stuff" / "deeper" / "Big Hack.ips", ips);
    write(dl / ".hidden" / "x.ips", ips);
    write(dl / "photo.jpg", "jpg");
    auto zip = [&](const fs::path& p, const std::vector<std::pair<std::string, std::string>>& files) {
        mz_zip_archive z{};
        bool ok = mz_zip_writer_init_heap(&z, 0, 0);
        for (const auto& [n, d] : files) ok = ok && mz_zip_writer_add_mem(&z, n.c_str(), d.data(), d.size(), mz_uint(MZ_BEST_SPEED));
        void* buf = nullptr;
        size_t size = 0;
        ok = ok && mz_zip_writer_finalize_heap_archive(&z, &buf, &size);
        if (ok) write(p, std::string(static_cast<const char*>(buf), size));
        mz_zip_writer_end(&z);
        CHECK(ok);
    };
    zip(dl / "pack.zip", {{"pack/mod.ini", "name=Pack\n"}, {"pack/03-22113-03.u13t.ips", ips}, {"pack/run.sh", "no"}});
    zip(dl / "notes.zip", {{"readme.txt", "hello"}});

    const auto found = find_mod_sources({{dl, "Downloads"}});
    CHECK(found.size() == 3);
    if (found.size() != 3) return;
    CHECK(found[0].name == "Big Hack" && found[0].kind == ModSource::Kind::Patch && found[0].place == "Downloads");
    CHECK(found[1].name == "Cool Mod Deluxe" && found[1].kind == ModSource::Kind::Folder);
    CHECK(found[2].name == "pack" && found[2].kind == ModSource::Kind::Zip);
    std::string folder, error;
    for (const auto& f : found) CHECK(install_mod(f, mods, &folder, &error));
    CHECK(fs::exists(mods / "Big Hack" / "snes.ips"));
    CHECK(fs::exists(mods / "Cool Mod Deluxe" / "mod.ini") && !fs::exists(mods / "Cool Mod Deluxe" / "readme.exe"));
    CHECK(fs::exists(mods / "pack" / "03-22113-03.u13t.ips") && !fs::exists(mods / "pack" / "run.sh"));
    CHECK(install_mod(found[2], mods, &folder, &error) && folder == "pack 2");
    // A zip of something else can't be added.
    CHECK(!install_mod({ModSource::Kind::Zip, dl / "notes.zip", "notes", "Downloads"}, mods, &folder, &error));
    CHECK(!fs::exists(mods / "notes"));
    fs::copy_file(dl / "pack.zip", mods / "dropped.zip", ec);
    CHECK(unpack_dropped_mods(mods) == 1 && fs::exists(mods / "dropped" / "mod.ini"));
    CHECK(unpack_dropped_mods(mods) == 0);
    const auto all = find_mods(mods);
    CHECK(all.size() == 5);
    if (all.size() == 5) CHECK(all[1].title == "Cool Mod Deluxe" && all[1].snes_patches.size() == 1);
    fs::remove_all(root, ec);
}

// --- Netplay -----------------------------------------------------------------------------

// A toy machine for netplay tests: its RAM is churned by every control, so any difference
// in what it was given shows in the hash, and it makes 100 samples of sound a frame.
class ToyMachine final : public Machine {
public:
    explicit ToyMachine(std::uint64_t seed, int seats = 3) : seats_(seats) { ram_.fill(seed); }
    const char* name() const override { return "toy"; }
    int players() const override { return seats_; }
    void run_frame(const MachineInputs& in) override {
        std::uint64_t x = ram_[frame_ % ram_.size()] ^ frame_;
        for (int p = 0; p < seats_; ++p) {
            std::uint32_t bits;
            std::memcpy(&bits, &in.player[p].dial_counts, 4);
            x = x * 6364136223846793005ull + bits + in.player[p].pedal * 3u + (in.player[p].nitro ? 7u : 0u) +
                (in.coin[p] ? 11u : 0u) + std::uint64_t(in.player[p].steer + 2) * 13u + std::uint64_t(p);
        }
        for (auto& r : ram_) r = (r ^ x) * 1099511628211ull + 1;
        if (std::int64_t(frame_) == glitch_at) ram_[0] ^= 1;  // a game that drifts
        ++frame_;
        for (int i = 0; i < 100; ++i) audio_.push_back(float(frame_));
    }
    const FrameBuffer& frame() const override { return *fb_; }
    std::uint64_t frame_number() const override { return frame_; }
    void drain_audio(std::vector<float>& out) override {
        out.insert(out.end(), audio_.begin(), audio_.end());
        audio_.clear();
    }
    bool save_state(std::vector<std::uint8_t>& out) override {
        out.resize(sizeof ram_ + sizeof frame_);
        std::memcpy(out.data(), ram_.data(), sizeof ram_);
        std::memcpy(out.data() + sizeof ram_, &frame_, sizeof frame_);
        return true;
    }
    bool load_state(const std::uint8_t* d, std::size_t n) override {
        if (n != sizeof ram_ + sizeof frame_) return false;
        std::memcpy(ram_.data(), d, sizeof ram_);
        std::memcpy(&frame_, d + sizeof ram_, sizeof frame_);
        return true;
    }
    std::int64_t glitch_at = -1;
    std::uint64_t sync_hash() const override {
        std::uint64_t h = 0;
        for (auto r : ram_) h = h * 31 + r;
        return h;
    }

private:
    int seats_;
    std::array<std::uint64_t, 64> ram_{};
    std::uint64_t frame_ = 0;
    std::vector<float> audio_;
    std::unique_ptr<FrameBuffer> fb_ = std::make_unique<FrameBuffer>();  // big: off the stack
};

// A network between several links: each packet takes `delay` ms plus up to `jitter`, and may be
// lost, sent twice, or overtaken by later ones.
struct TestWire {
    struct Packet {
        std::uint64_t at;
        int from;
        std::vector<std::uint8_t> data;
    };
    std::vector<Packet> to[6];
    unsigned cut = 0;  // a bit per side whose packets, both ways, all get lost
    std::uint64_t now = 0;
    std::uint32_t rng = 12345;
    int delay_ms = 40, jitter_ms = 30, loss_pct = 5, dup_pct = 2;
    std::uint32_t next() { return rng = rng * 1664525u + 1013904223u; }
    void put(int from, int side, const std::vector<std::uint8_t>& p) {
        if ((cut >> from & 1) || (cut >> side & 1)) return;
        if (int(next() % 100) < loss_pct) return;
        const int copies = int(next() % 100) < dup_pct ? 2 : 1;
        for (int c = 0; c < copies; ++c)
            to[side].push_back({now + std::uint64_t(delay_ms + int(next() % std::uint32_t(jitter_ms + 1))) * 1'000'000ull, from, p});
    }
    bool take(int side, int& from, std::vector<std::uint8_t>& p) {
        auto& q = to[side];
        auto it = std::min_element(q.begin(), q.end(), [](const Packet& a, const Packet& b) { return a.at < b.at; });
        if (it == q.end() || it->at > now) return false;
        p = std::move(it->data);
        from = it->from;
        q.erase(it);
        return true;
    }
};
struct TestLink final : net::Link {
    TestWire& wire;
    int side;
    TestLink(TestWire& w, int s) : wire(w), side(s) {}
    void send(int to, const std::vector<std::uint8_t>& p) override { wire.put(side, to, p); }
    bool receive(int& from, std::vector<std::uint8_t>& p) override { return wire.take(side, from, p); }
};

// Two to four sides over a bad network, each pressing its own random controls: they must
// agree on every frame (no desync), roll back when guesses were wrong, keep one frame's sound
// per frame, and end with the game a plain run of the agreed controls gives.
static void test_netplay_run(int players, int net_case) {
    const std::string label = "netplay, " + std::to_string(players) + " players, case " + std::to_string(net_case);
    TestWire wire;
    if (net_case == 1) { wire.delay_ms = 5; wire.jitter_ms = 0; wire.loss_pct = 0; wire.dup_pct = 0; }
    if (net_case == 2) { wire.delay_ms = 90; wire.jitter_ms = 60; wire.loss_pct = 15; wire.dup_pct = 5; }
    // Two guests are twice as far from each other as from the host.
    if (net_case == 2 && players >= 3) { wire.delay_ms = 45; wire.jitter_ms = 30; }
    std::vector<std::unique_ptr<ToyMachine>> m;
    std::vector<std::unique_ptr<TestLink>> link;
    std::vector<std::unique_ptr<net::Session>> side;
    std::vector<std::uint8_t> start;
    for (int i = 0; i < players; ++i) {
        m.push_back(std::make_unique<ToyMachine>(std::uint64_t(i + 1), std::max(players, 3)));  // a guest's own game differs until the host's arrives
        link.push_back(std::make_unique<TestLink>(wire, i));
        side.push_back(std::make_unique<net::Session>(*m.back(), *link.back(), i == 0, 77, 2));
    }
    m[0]->save_state(start);
    const std::size_t n = std::size_t(players);
    std::vector<std::array<net::SeatInput, kMaxPlayers>> agreed;
    std::vector<std::vector<float>> audio(n);
    std::uint32_t rng = 99;
    auto rnd = [&] { return rng = rng * 1103515245u + 12345u; };
    auto random_input = [&] {
        net::SeatInput in;
        in.player.dial_counts = float(int(rnd() >> 24) % 13 - 6);
        in.player.pedal = std::uint8_t(rnd() >> 24);
        in.player.nitro = (rnd() >> 28) == 0;
        in.coin = (rnd() >> 27) == 0;
        in.player.steer = std::int8_t(int(rnd() >> 30) - 1);
        return in;
    };
    std::vector<net::SeatInput> held;
    for (int i = 0; i < players; ++i) held.push_back(random_input());
    auto all = [&](auto&& what) { return std::all_of(side.begin(), side.end(), [&](const auto& s) { return what(*s); }); };
    // As the app runs it: the screen at 60 Hz, the game at 65.956 Hz (one or two frames a
    // tick), and the guests' clocks 0.5% and 1% fast, as computers' clocks differ.
    int ticks = 0;
    std::vector<double> due(n, 0.0);
    std::uint64_t tried = 0;
    for (; ticks < 6000 && !all([](const net::Session& s) { return s.frames_played() >= 1500; }); ++ticks) {
        wire.now += 16'666'667;
        for (auto& s : side) s->poll(wire.now);
        // Controls change now and then, as a player's do.
        for (auto& h : held)
            if (rnd() % 8 == 0) h = random_input();
        // Frames count from the last one to join, so compare from when all are in.
        const bool together = all([&](const net::Session& s) { return s.running() && std::popcount(s.present()) == players; });
        if (!together) {
            for (auto& s : side) {
                std::vector<float> discard;
                s->take_audio(discard);
            }
            continue;
        }
        for (std::size_t i = 0; i < n; ++i) {
            net::Session& s = *side[i];
            due[i] += 16'666'667.0 * (1.0 + 0.005 * double(i));
            while (due[i] >= 15'161'500.0) {
                due[i] -= 15'161'500.0;
                ++tried;
                s.step(held[std::size_t(s.local_seat())], wire.now);
            }
        }
        std::uint32_t settled = ~0u;
        for (const auto& s : side) settled = std::min(settled, s->confirmed());
        while (agreed.size() < settled) {
            const std::uint32_t f = std::uint32_t(agreed.size());
            agreed.emplace_back();
            for (int seat = 0; seat < kMaxPlayers; ++seat) agreed.back()[std::size_t(seat)] = side[0]->input_used(f, seat);
            for (const auto& s : side)
                for (int seat = 0; seat < kMaxPlayers; ++seat) CHECK(s->input_used(f, seat) == agreed.back()[std::size_t(seat)]);
        }
        for (std::size_t i = 0; i < n; ++i) side[i]->take_audio(audio[i]);
    }
    CHECK(all([](const net::Session& s) { return s.running(); }));
    for (const auto& s : side)
        if (!s->running()) std::printf("%s: player %d: %s\n", label.c_str(), s->local_seat() + 1, s->reason().c_str());
    CHECK(all([](const net::Session& s) { return s.frame() >= 1500; }));
    // Few frames lost to waiting: for the network, and to stay in step with the fast clocks.
    std::uint64_t frames = 0, waits = 0, rollbacks = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const net::Session& s = *side[i];
        frames += s.frames_played();
        waits += s.waits();
        rollbacks += s.rollbacks();
        CHECK(s.hashes_checked() >= 20);
        if (net_case != 1) CHECK(s.rollbacks() > 0);
        // Sound: exactly one frame's worth for each frame played, none from replays.
        CHECK(audio[i].size() == std::size_t(s.frame()) * 100);
    }
    const double kept = double(frames) / double(tried);
    CHECK(kept > 0.97);
    // A plain run of the agreed controls from the host's start gives the same game.
    ToyMachine ref(0, std::max(players, 3));
    CHECK(ref.load_state(start.data(), start.size()));
    CHECK(agreed.size() > 1000);
    for (const auto& a : agreed) {
        MachineInputs in;
        for (int s = 0; s < kMaxPlayers; ++s) {
            in.player[s] = a[std::size_t(s)].player;
            in.coin[s] = a[std::size_t(s)].coin;
        }
        ref.run_frame(in);
    }
    for (const auto& s : side) CHECK(s->frame_hash(std::uint32_t(agreed.size()) - 1) == ref.sync_hash());
    std::printf("%s: %zu frames agreed in %d ticks, %.1f%% played on time, %llu waits, %llu rollbacks, ping %d ms\n",
                label.c_str(), agreed.size(), ticks, kept * 100.0, static_cast<unsigned long long>(waits),
                static_cast<unsigned long long>(rollbacks), side[0]->ping_ms());
}

// Guests coming and going: a race for two, joined by a third, whose link dies; someone else
// takes the seat, another is turned away, and then each leaves in turn.
static void test_netplay_seats() {
    TestWire wire;
    std::vector<std::unique_ptr<ToyMachine>> m;
    std::vector<std::unique_ptr<TestLink>> link;
    std::vector<std::unique_ptr<net::Session>> side;
    auto add = [&] {
        const int i = int(side.size());
        m.push_back(std::make_unique<ToyMachine>(std::uint64_t(i + 1)));
        link.push_back(std::make_unique<TestLink>(wire, i));
        side.push_back(std::make_unique<net::Session>(*m.back(), *link.back(), i == 0, 8, 2));
    };
    std::uint32_t t = 0;
    auto play = [&](int ticks) {
        for (int k = 0; k < ticks; ++k, ++t) {
            wire.now += 15'160'000;
            for (auto& s : side) s->poll(wire.now);
            for (std::size_t i = 0; i < side.size(); ++i) {
                net::SeatInput in;
                in.player.pedal = std::uint8_t((t / 9 + i * 50) * 31);
                in.player.nitro = (t / 5 + i) % 7 == 0;
                side[i]->step(in, wire.now);
            }
        }
    };
    // The sides named play the same frames, with the same players there.
    auto same_game = [&](std::initializer_list<std::size_t> who, unsigned present) {
        std::uint32_t settled = ~0u;
        for (const std::size_t i : who) {
            if (!side[i]->running() || side[i]->present() != present) {
                std::printf("netplay seats: side %zu: state %d, players %u, %s\n", i, int(side[i]->state()), side[i]->present(),
                            side[i]->reason().c_str());
                return false;
            }
            settled = std::min(settled, side[i]->confirmed());
        }
        if (settled < 100) return false;
        for (const std::size_t i : who)
            if (side[i]->frame_hash(settled - 1) != side[0]->frame_hash(settled - 1) || side[i]->frame_hash(settled - 1) == 0)
                return false;
        return true;
    };
    add();
    add();
    play(400);
    CHECK(same_game({0, 1}, 0b011));
    const std::uint64_t before = m[0]->frame_number();

    add();  // the third, mid-race: the game goes on from where it was
    play(400);
    CHECK(same_game({0, 1, 2}, 0b111));
    CHECK(side[1]->local_seat() == 1 && side[2]->local_seat() == 2);
    CHECK(m[0]->frame_number() > before + 300 && m[2]->frame_number() > before + 300);
    CHECK(side[0]->frame() < 400 && side[0]->frames_played() > 700);

    add();  // a fourth: no seat
    play(700);  // it asks for some seconds, in case a player has just dropped out
    CHECK(side[3]->state() == net::SessionState::Ended && side[3]->reason() == "the host's game is full");
    CHECK(same_game({0, 1, 2}, 0b111));

    wire.cut = 1u << 1;  // player 2's link dies: the others stand waiting, then race on
    play(150);
    CHECK(side[0]->waiting_for(wire.now) == 1 && side[2]->waiting_for(wire.now) >= 0);
    play(700);
    CHECK(side[1]->state() == net::SessionState::Ended);
    CHECK(same_game({0, 2}, 0b101));
    CHECK(side[0]->waiting_for(wire.now) == -1 && side[2]->waiting_for(wire.now) == -1);
    CHECK(side[0]->input_used(side[0]->confirmed() - 1, 1) == net::SeatInput{});  // hands off

    add();  // someone takes the empty seat
    play(400);
    CHECK(side[4]->local_seat() == 1);
    CHECK(same_game({0, 2, 4}, 0b111));

    side[2]->leave();  // player 3 says goodbye: no wait for the others
    play(30);
    CHECK(side[0]->present() == 0b011 && side[4]->present() == 0b011);
    play(300);
    CHECK(same_game({0, 4}, 0b011));

    side[0]->leave();  // the host goes: over for all
    play(30);
    CHECK(side[4]->state() == net::SessionState::Ended && side[4]->reason() == "the host left");

    // The last guest leaving ends it for the host.
    wire = TestWire{};
    side.clear();
    link.clear();
    m.clear();
    add();
    add();
    play(200);
    side[1]->leave();
    play(30);
    CHECK(side[0]->state() == net::SessionState::Ended && side[0]->reason() == "the other player left");

    // A game that drifts on one of two guests: that guest is out, the others race on.
    wire = TestWire{};
    side.clear();
    link.clear();
    m.clear();
    add();
    add();
    add();
    m[1]->glitch_at = 500;
    play(1200);
    CHECK(side[1]->state() == net::SessionState::Desynced);
    CHECK(side[0]->running() && side[2]->running() && std::popcount(side[0]->present()) == 2);
    std::printf("netplay seats: joined, left, vanished and rejoined; drift: %s\n", side[1]->reason().c_str());
}

static void test_netplay() {
    // Every packet of controls names three seats, on the two-seat SNES as well.
    static_assert(net::Session::wire_seats(2) == 3 && net::Session::wire_seats(3) == 3 && net::Session::wire_seats(4) == 4);
    for (const int players : {2, 3, 4})
        for (int net_case = 0; net_case < 3; ++net_case) test_netplay_run(players, net_case);
    test_netplay_seats();
    // Starting up over a very lossy link, many times: every packet of the start may be lost.
    {
        int started = 0;
        for (std::uint32_t seed = 1; seed <= 20; ++seed) {
            TestWire wire;
            wire.rng = seed * 7919u;
            wire.loss_pct = 30;
            ToyMachine a(1), b(2), c(3);
            TestLink la(wire, 0), lb(wire, 1), lc(wire, 2);
            net::Session host(a, la, true, 4, 2), guest(b, lb, false, 4, 2), third(c, lc, false, 4, 2);
            const bool three = seed % 2 == 0;
            auto going = [&] {
                return host.frame() >= 200 && guest.frame() >= 200 &&
                       (!three || (third.frame() >= 200 && host.present() == 0b111));
            };
            for (int t = 0; t < 1500 && !going(); ++t) {
                wire.now += 16'666'667;
                for (net::Session* s : {&host, &guest, &third}) {
                    if (s == &third && !three) continue;
                    s->poll(wire.now);
                    s->step({}, wire.now);
                }
            }
            if (going()) ++started;
            else std::printf("netplay lossy start %u: host %d %u (%s), guest %d %u (%s)\n", seed, int(host.state()),
                             host.frame(), host.reason().c_str(), int(guest.state()), guest.frame(), guest.reason().c_str());
        }
        CHECK(started == 20);
    }
    // Over real sockets on this computer (127.0.0.1 only).
    {
        net::UdpLink hl, gl, gl2;
        std::string err;
        CHECK(hl.host(0, err, true));
        const std::uint16_t port = hl.port();
        CHECK(port != 0);
        CHECK(gl.join("127.0.0.1:" + std::to_string(port), 1, err, true));
        CHECK(gl2.join("127.0.0.1:" + std::to_string(port), 1, err, true));
        ToyMachine a(1), b(2), c(3);
        net::Session host(a, hl, true, 3, 2), guest(b, gl, false, 3, 2), third(c, gl2, false, 3, 2);
        std::uint64_t now = 1;
        for (int t = 0; t < 4000 && (host.frame() < 300 || guest.frame() < 300 || third.frame() < 300); ++t) {
            now += 1'000'000;
            net::SeatInput in;
            in.player.pedal = std::uint8_t(t);
            for (net::Session* s : {&host, &guest, &third}) {
                s->poll(now);
                s->step(in, now);
            }
            if (t % 50 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(host.running() && guest.running() && third.running() && host.present() == 0b111);
        CHECK(host.frame() >= 300 && guest.frame() >= 300 && third.frame() >= 300);
        CHECK(gl.host_address().text() == "127.0.0.1:" + std::to_string(port));
        std::printf("netplay over 127.0.0.1:%u: %u + %u + %u frames\n", unsigned(port), host.frame(), guest.frame(),
                    third.frame());
    }
    // A game that drifts on one side is caught.
    {
        TestWire wire;
        ToyMachine a(1), b(2);
        b.glitch_at = 500;
        TestLink la(wire, 0), lb(wire, 1);
        net::Session host(a, la, true, 5, 2), guest(b, lb, false, 5, 2);
        for (int t = 0; t < 2000; ++t) {
            wire.now += 15'160'000;
            host.poll(wire.now);
            guest.poll(wire.now);
            host.step({}, wire.now);
            guest.step({}, wire.now);
            if (host.state() == net::SessionState::Desynced || guest.state() == net::SessionState::Desynced) break;
        }
        CHECK(host.state() == net::SessionState::Desynced || guest.state() == net::SessionState::Desynced);
        std::printf("netplay drift: %s\n", (host.state() == net::SessionState::Desynced ? host : guest).reason().c_str());
    }
    // Another game: refused.
    {
        TestWire wire;
        ToyMachine a(1), b(2);
        TestLink la(wire, 0), lb(wire, 1);
        net::Session host(a, la, true, 1, 2), guest(b, lb, false, 2, 2);
        for (int t = 0; t < 200 && guest.state() != net::SessionState::Ended; ++t) {
            wire.now += 15'000'000;
            host.poll(wire.now);
            guest.poll(wire.now);
        }
        CHECK(guest.state() == net::SessionState::Ended);
        CHECK(host.state() == net::SessionState::Connecting);
    }
}

// Netplay with a real game: two machines from the same files, the guest's started on its
// own and then given the host's, over a bad network, both players coining up and racing
// with changing controls. Both must agree throughout and match a plain run.
// HD packs for the SNES: a pack of the game's own tiles, dumped from its pictures, gives the
// pictures back exactly (at 1x and 3x, with fades); a pack of solid tiles changes exactly the
// pixels the record names, and only those.
template <class M, class Cart>
static bool console_hd_check(const char* name, const Cart& cart, const std::function<MachineInputs(int)>& input) {
    namespace fs = std::filesystem;
    const fs::path dir = test_temp() / (std::string("offroad-hd-check-") + name);
    std::error_code ec;
    fs::remove_all(dir, ec);
    constexpr int kFrames = 3000;
    auto run = [&](auto&& each) {
        const auto console = std::make_unique<M>(cart);
        M& m = *console;
        m.record_tiles(true);
        std::vector<float> discard;
        for (int f = 0; f < kFrames; ++f) {
            m.run_frame(input(f));
            m.drain_audio(discard);
            if (!each(m, f)) return false;
        }
        return true;
    };
    TileDumper dump(dir / "x1");
    run([&](M& m, int) {
        if (m.frame().pixel_tiles) dump.dump_pixels(*m.frame().pixel_tiles);
        return true;
    });
    std::printf("%s HD check: %zu tiles dumped\n", name, dump.written());
    fs::create_directories(dir / "x3", ec);
    fs::create_directories(dir / "one", ec);
    SDL_Surface* solid = SDL_CreateSurface(8, 8, SDL_PIXELFORMAT_ARGB8888);
    SDL_FillSurfaceRect(solid, nullptr, 0xffff00ffu);
    for (const auto& e : fs::directory_iterator(dir / "x1", ec)) {
        SDL_SavePNG(solid, path_to_utf8(dir / "one" / e.path().filename()).c_str());
        SDL_Surface* s = SDL_LoadPNG(path_to_utf8(e.path()).c_str());
        if (!s) return false;
        SDL_Surface* big = SDL_CreateSurface(24, 24, s->format);
        SDL_SetSurfaceBlendMode(s, SDL_BLENDMODE_NONE);
        SDL_BlitSurfaceScaled(s, nullptr, big, nullptr, SDL_SCALEMODE_NEAREST);
        SDL_SavePNG(big, path_to_utf8(dir / "x3" / e.path().filename()).c_str());
        SDL_DestroySurface(big);
        SDL_DestroySurface(s);
    }
    SDL_DestroySurface(solid);
    HdPack x1, x3, one;
    std::string error;
    if (!x1.load(dir / "x1", error) || !x3.load(dir / "x3", error) || !one.load(dir / "one", error)) {
        std::printf("%s HD check: pack didn't load: %s\n", name, error.c_str());
        return false;
    }
    if (x1.count() != dump.written() || x3.scale() != 3 || x1.scale() != 1) return false;
    int compared = 0, dimmed = 0;
    std::size_t replaced = 0, recorded = 0;
    std::vector<std::uint32_t> out;
    const bool ok = run([&](M& m, int f) {
        const FrameBuffer& fb = m.frame();
        if (f % 31 != 0 || !fb.pixel_tiles) return true;
        const PixelTiles& t = *fb.pixel_tiles;
        const int w = fb.width, h = fb.height;
        ++compared;
        for (int y = 0; y < h; ++y) dimmed += t.bright[std::size_t(y)] < 15 && t.bright[std::size_t(y)] > 0;
        x1.compose_pixels(fb.xrgb.data(), w, h, t, out);
        for (int i = 0; i < w * h; ++i)
            if (out[std::size_t(i)] != fb.xrgb[std::size_t(i)]) {
                std::printf("%s HD check: 1x differs at frame %d pixel %d: %06x, not %06x\n", name, f, i,
                            unsigned(out[std::size_t(i)]), unsigned(fb.xrgb[std::size_t(i)]));
                return false;
            }
        x3.compose_pixels(fb.xrgb.data(), w, h, t, out);
        for (int y = 0; y < h * 3; ++y)
            for (int x = 0; x < w * 3; ++x)
                if (out[std::size_t(y) * std::size_t(w) * 3 + std::size_t(x)] !=
                    fb.xrgb[std::size_t(y / 3) * std::size_t(w) + std::size_t(x / 3)]) {
                    std::printf("%s HD check: 3x differs at frame %d (%d, %d)\n", name, f, x, y);
                    return false;
                }
        one.compose_pixels(fb.xrgb.data(), w, h, t, out);
        for (int i = 0; i < w * h; ++i) {
            const bool named = t.pixel[std::size_t(i)] != 0;
            recorded += named;
            const bool changed = out[std::size_t(i)] != fb.xrgb[std::size_t(i)];
            replaced += changed;
            // A named pixel takes the solid colour (dimmed like its line); others stay.
            if (!named && changed) {
                std::printf("%s HD check: frame %d pixel %d changed without a tile\n", name, f, i);
                return false;
            }
        }
        return true;
    });
    std::printf("%s HD check: %d frames at 1x and 3x identical (%d dimmed lines); solid pack drew %zu of %zu "
                "recorded pixels: %s\n", name,
                compared, dimmed, replaced, recorded, ok ? "OK" : "FAILED");
    if (!std::getenv("OFFROAD_HD_KEEP")) fs::remove_all(dir, ec);  // =1: keep the dumps to look at
    return ok && compared > 50 && replaced > recorded / 2;
}

static bool snes_hd_check(const snes::Cartridge& cart) {
    return console_hd_check<snes::SnesMachine>("SNES", cart, [](int f) {
        MachineInputs in;
        // The title and demo, then Start now and then, and the gas held.
        in.player[0].nitro = (f % 240) < 4 && f > 900;
        in.coin[0] = (f % 300) < 4 && f > 900;
        in.player[0].pedal = f > 1500 ? 255 : 0;
        return in;
    });
}

template <class Make>
static bool netplay_machine_check(const char* label, Make make, int warmup, int players) {
    TestWire wire;
    std::vector<decltype(make())> m;
    std::vector<std::unique_ptr<TestLink>> link;
    std::vector<std::unique_ptr<net::Session>> side;
    for (int i = 0; i < players; ++i) m.push_back(make());
    auto ref = make();
    std::vector<float> discard;
    for (int f = 0; f < warmup; ++f) {  // the host is further on: the guests must take its game
        m[0]->run_frame(scripted_input(f));
        m[0]->drain_audio(discard);
    }
    std::vector<std::uint8_t> start;
    m[0]->save_state(start);
    for (int i = 0; i < players; ++i) {
        link.push_back(std::make_unique<TestLink>(wire, i));
        side.push_back(std::make_unique<net::Session>(*m[std::size_t(i)], *link.back(), i == 0, 9, 2));
    }
    std::vector<std::array<net::SeatInput, kMaxPlayers>> agreed;
    std::uint32_t rng = 7;
    auto rnd = [&] { return rng = rng * 1103515245u + 12345u; };
    auto controls = [&](int seat, std::uint32_t f) {
        net::SeatInput in;
        in.coin = (f % 400) < 6 && f < 900 + std::uint32_t(seat) * 50;  // coins early on
        in.player.nitro = (f >= 500 && f < 506) || (f % 300 == 7);          // start, then nitros
        in.player.pedal = f > 700 ? 255 : 0;
        in.player.dial_counts = float(int(rnd() >> 29) - 4);
        in.player.steer = std::int8_t(int(rnd() >> 30) % 3 - 1);
        return in;
    };
    std::array<net::SeatInput, kMaxPlayers> held{};
    auto all = [&](auto&& what) { return std::all_of(side.begin(), side.end(), [&](const auto& s) { return what(*s); }); };
    const auto t0 = std::chrono::steady_clock::now();
    for (int t = 0; t < 4000 && !all([](const net::Session& s) { return s.frame() >= 2400; }); ++t) {
        wire.now += 15'160'000;
        for (auto& s : side) s->poll(wire.now);
        if (!all([&](const net::Session& s) { return s.running() && std::popcount(s.present()) == players; })) {
            if (t > 300) break;
            continue;
        }
        for (auto& s : side) {
            const std::size_t seat = std::size_t(s->local_seat());
            if (rnd() % 6 == 0) held[seat] = controls(int(seat), s->frame());
            s->step(held[seat], wire.now);
        }
        std::uint32_t settled = ~0u;
        for (const auto& s : side) settled = std::min(settled, s->confirmed());
        while (agreed.size() < settled) {
            const std::uint32_t f = std::uint32_t(agreed.size());
            agreed.emplace_back();
            for (int seat = 0; seat < kMaxPlayers; ++seat) agreed.back()[std::size_t(seat)] = side[0]->input_used(f, seat);
            for (const auto& s : side)
                for (int seat = 0; seat < kMaxPlayers; ++seat)
                    if (!(s->input_used(f, seat) == agreed.back()[std::size_t(seat)])) {
                        std::printf("Netplay check (%s): the sides played frame %u differently\n", label, f);
                        return false;
                    }
        }
    }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!all([](const net::Session& s) { return s.running() && s.frame() >= 2400; })) {
        for (const auto& s : side)
            std::printf("Netplay check (%s): player %d: state %d, frame %u, %s\n", label, s->local_seat() + 1, int(s->state()),
                        s->frame(), s->reason().c_str());
        return false;
    }
    ref->load_state(start.data(), start.size());
    for (const auto& a : agreed) {
        MachineInputs in;
        for (int s = 0; s < kMaxPlayers; ++s) {
            in.player[s] = a[std::size_t(s)].player;
            in.coin[s] = a[std::size_t(s)].coin;
        }
        ref->run_frame(in);
        ref->drain_audio(discard);
    }
    const std::uint32_t last = std::uint32_t(agreed.size()) - 1;
    const bool same = all([&](const net::Session& s) { return s.frame_hash(last) == ref->sync_hash(); });
    std::string each;
    for (const auto& s : side)
        each += (each.empty() ? "" : "; ") + std::string("player ") + std::to_string(s->local_seat() + 1) + " " +
                std::to_string(s->rollbacks()) + " rollbacks, " + std::to_string(s->hashes_checked()) + " hashes, " +
                std::to_string(s->waits()) + " waits";
    std::printf("Netplay check (%s, %d machines, 40-70 ms and 5%% loss): %zu frames agreed, %s, %.1f s: %s\n", label, players,
                agreed.size(), each.c_str(), secs, same ? "identical to a plain run" : "DIFFERENT");
    return same && side[0]->hashes_checked() >= 30;
}

static bool netplay_romset_check(const Romset& r) {
    auto make = [&] { return std::make_unique<leland::OffroadMachine>(r); };
    return netplay_machine_check("arcade", make, 600, 2) && netplay_machine_check("arcade", make, 600, 3);
}

static void test_leland_save_state() {
    leland::OffroadMachine m(Romset::blank());
    CHECK(save_state_check(m, 30, 30));
    // A state from another machine's romset size is refused.
    std::vector<std::uint8_t> st;
    m.save_state(st);
    TestMachine other(Romset::blank());
    CHECK(!other.load_state(st.data(), st.size()));
}

// Rewind: states come back newest first, byte for byte, and the oldest are dropped.
static void test_rewind_buffer() {
    RewindBuffer r(3);
    std::vector<std::uint8_t> out;
    CHECK(!r.pop(out));
    for (int i = 0; i < 5; ++i) {
        std::vector<std::uint8_t> st(10000 + std::size_t(i), std::uint8_t(i));
        for (std::size_t k = 0; k < st.size(); k += 7) st[k] = std::uint8_t(k * 31 + std::size_t(i));
        r.push(st);
    }
    CHECK(r.size() == 3);
    CHECK(r.bytes() < 3 * 10000);
    for (int i = 4; i >= 2; --i) {
        CHECK(r.pop(out));
        CHECK(out.size() == 10000 + std::size_t(i));
        bool same = true;
        for (std::size_t k = 0; k < out.size(); ++k)
            if (out[k] != (k % 7 == 0 ? std::uint8_t(k * 31 + std::size_t(i)) : std::uint8_t(i))) same = false;
        CHECK(same);
    }
    CHECK(!r.pop(out));
    CHECK(r.bytes() == 0);

    // A machine taken back through the buffer runs on exactly as before.
    leland::OffroadMachine m(Romset::blank());
    for (int f = 0; f < 10; ++f) m.run_frame({});
    std::vector<std::uint8_t> st, a, b;
    m.save_state(st);
    r.push(st);
    for (int f = 0; f < 5; ++f) m.run_frame({});
    m.save_state(a);
    CHECK(r.pop(out));
    CHECK(m.load_state(out.data(), out.size()));
    for (int f = 0; f < 5; ++f) m.run_frame({});
    m.save_state(b);
    CHECK(a == b);
}

// The SNES game's events, on hand-made WRAM: a two-player race on a reversed track, laps,
// a nitro, positions, the result read once the prize is in; the title's demo reports nothing.
static void test_snes_watcher() {
    namespace R = snes::ram;
    std::vector<std::uint8_t> m(0x20000, 0);
    auto set_money = [&](int d, const char* digits) {
        for (int i = 0; i < 6; ++i) m[std::size_t(R::kMoney + R::kMoneyStride * d + i)] = std::uint8_t(digits[i]);
    };
    snes::Watcher w;
    std::vector<GameEvent> ev;
    m[R::kRacers] = 3;
    m[R::kPlayers] = 3;  // drivers 1 and 2
    m[R::kMode] = 0x15;
    m[R::kTrack] = 12;
    m[R::kReverse] = 1;
    for (int d = 0; d < 4; ++d) {
        m[std::size_t(R::kLap + d)] = 1;
        m[std::size_t(R::kNitro + d)] = d < 2 ? 0x10 : 0x15;
        set_money(d, "\x01\0\0\0\0\0");
    }
    w.update(m.data(), ev);
    CHECK(ev.empty() && !w.view().racing && w.view().humans() == 2);
    CHECK(w.view().driver[0].money == 100000 && w.view().driver[2].nitro == 15);
    CHECK(snes::presence_text(w.view()) == "Between races");
    m[R::kMode] = R::kRacing;
    w.update(m.data(), ev);
    CHECK(ev.size() == 1 && ev[0].kind == GameEventKind::RaceStart && ev[0].value == 12);
    CHECK(std::string(snes::track_name(12)) == "Leapin' Lizards" && w.view().reverse);
    CHECK(w.view().driver[0].position == -1);  // no running order yet
    CHECK(snes::presence_text(w.view()) == "Leapin' Lizards (reverse), lap 1 of 4 (2 players)");
    ev.clear();
    const std::uint8_t order[4] = {1, 0, 3, 2};
    for (int i = 0; i < 4; ++i) m[std::size_t(R::kOrder + i)] = order[i];
    m[R::kLap + 0] = 2;
    m[R::kLap + 2] = 2;     // a computer driver: no event
    m[R::kNitro + 1] = 0x09;  // 10 -> 9 (BCD)
    w.update(m.data(), ev);
    CHECK(ev.size() == 2 && ev[0].kind == GameEventKind::Lap && ev[0].truck == 0 && ev[0].value == 1);
    CHECK(ev[1].kind == GameEventKind::Nitro && ev[1].truck == 1 && ev[1].value == 9 && w.nitros_used(1) == 1);
    CHECK(snes::presence_text(w.view()) == "Leapin' Lizards (reverse), lap 2 of 4, 2nd place (2 players)");
    ev.clear();
    m[R::kNitro + 1] = 0x10;  // picked one up: no event
    w.update(m.data(), ev);
    CHECK(ev.empty());
    // The race ends with driver 2 leading, driver 1 second; the prizes arrive two frames later,
    // not yet carried.
    m[R::kMode] = 0x05;
    w.update(m.data(), ev);
    CHECK(ev.empty() && !w.view().racing);
    m[std::size_t(R::kMoney + R::kMoneyStride * 1 + 1)] = 15;  // +$150,000
    m[std::size_t(R::kMoney + 1)] = 10;                         // +$100,000
    for (int f = 1; f < R::kResultDelay; ++f) w.update(m.data(), ev);
    CHECK(ev.empty());
    w.update(m.data(), ev);
    CHECK(ev.size() == 2 && ev[0].kind == GameEventKind::RaceResult && ev[0].truck == 0 && ev[0].value == 2);
    CHECK(ev[1].truck == 1 && ev[1].value == 1);
    CHECK(w.place(1) == 1 && w.place(0) == 2 && w.place(3) == 3 && w.place(2) == 4);  // the computer's too
    CHECK(w.view().driver[0].money == 200000 && w.view().driver[1].money == 250000);
    // A borrow in progress: a digit of -1 still reads right.
    set_money(0, "\x01\xff\0\0\0\0");
    w.update(m.data(), ev);
    CHECK(w.view().driver[0].money == 90000);
    // Loading a state while results wait drops them.
    ev.clear();
    m[R::kMode] = R::kRacing;
    w.update(m.data(), ev);
    m[R::kMode] = 0x05;
    w.update(m.data(), ev);
    w.resync();
    for (int f = 0; f < R::kResultDelay + 2; ++f) w.update(m.data(), ev);
    CHECK(ev.size() == 1 && ev[0].kind == GameEventKind::RaceStart);

    // The title's demo: nobody joined, the game flag clear, 99 nitros each.
    std::vector<std::uint8_t> d(0x20000, 0);
    snes::Watcher demo;
    std::vector<GameEvent> dev;
    d[R::kMode] = 0x05;
    demo.update(d.data(), dev);
    d[R::kMode] = R::kRacing;
    for (int i = 0; i < 4; ++i) d[std::size_t(R::kNitro + i)] = 0x99;
    demo.update(d.data(), dev);
    d[R::kNitro] = 0x98;
    d[R::kLap] = 2;
    demo.update(d.data(), dev);
    CHECK(dev.empty() && demo.view().attract && !demo.view().racing);
    CHECK(snes::presence_text(demo.view()) == "On the title screen");
}

// Game events from RAM, on hand-made RAM: a race starts, a player laps, uses nitro and
// finishes; the same in attract mode (a demo race) reports nothing.
// Up and Down on the arcade's menus: rows of the grids, the country list, the shop's columns.
static void test_menu_jump() {
    std::vector<std::uint8_t> m(0x1000, 0);
    auto screen = [&](int player, std::uint16_t task, int cursor, int list = 0) {
        const int base = 0x100 * (player + 1);
        m[base + 5] = std::uint8_t(task);
        m[base + 6] = std::uint8_t(task >> 8);
        m[base + 0x6e] = std::uint8_t(cursor);
        m[base + 0x77] = std::uint8_t(list);
    };
    auto target = [&](int player, int vertical) {
        const auto j = leland::menu_jump(m.data(), player, vertical);
        return j ? j->target * j->dir : -1000;  // the sign carries the way it steps
    };
    screen(0, 0x4653, 0);                   // initials, on A
    CHECK(target(0, 1) == 5);               // down to F
    CHECK(target(0, -1) == -1000);          // nothing above the top row
    screen(0, 0x4653, 24);                  // on Y
    CHECK(target(0, 1) == 28);              // down to SKIP at the end of the short last row
    screen(0, 0x4653, 25);                  // on Z, in the last row
    CHECK(target(0, 1) == -1000);
    CHECK(target(0, -1) == -20);            // up to U
    screen(0, 0x4d8a, 1);                   // months, three to a row: on FEB
    CHECK(target(0, 1) == 4);               // MAY
    screen(1, 0x508d, 57);                  // player 2's year
    CHECK(target(1, -1) == -52);
    screen(1, 0x508d, 30);                  // the top row shown at first: up scrolls to 25
    CHECK(target(1, -1) == -25);
    screen(1, 0x508d, 3);                   // 00-04 is the top
    CHECK(target(1, -1) == -1000);
    screen(2, 0x5690, 0, 7);                // country, on the last of 8
    CHECK(target(2, 1) == -1000);
    CHECK(target(2, -1) == -6);
    screen(0, 0x4019, 0);                   // shop: Nitro, top left
    CHECK(target(0, 1) == -1);              // down to Tires: one step back round the ring
    CHECK(target(0, -1) == -1000);
    screen(0, 0x4019, 3);                   // Top Speed, middle right
    CHECK(target(0, 1) == 5);               // down to Start Next Race: a step forward
    CHECK(target(0, -1) == -4);             // up to Accel: a step back
    screen(0, 0x4653, 0);
    const auto j = leland::menu_jump(m.data(), 0, 1, 5);  // from a walk's target, not the cursor
    CHECK(j && j->target == 10);
    screen(0, 0x1234, 0);                   // any other screen
    CHECK(target(0, 1) == -1000);
}

static void test_game_watcher() {
    namespace R = leland::ram;
    std::vector<std::uint8_t> m(0x1000, 0);
    auto set_racing = [&](bool on) { m[R::kStateRoutine] = on ? 0x89 : 0xc9; m[R::kStateRoutine + 1] = on ? 0x78 : 0x77; };
    leland::GameWatcher w;
    std::vector<leland::GameEvent> ev;
    m[R::truck(0) + R::kHuman] = 1;
    m[R::truck(0) + R::kNitro] = 20;
    set_racing(false);
    w.update(m.data(), ev);
    CHECK(ev.empty());
    set_racing(true);
    m[R::kLayout] = 6 + 8;  // the other way round
    w.update(m.data(), ev);
    CHECK(ev.size() == 1 && ev[0].kind == leland::GameEventKind::RaceStart && ev[0].value == 6);
    CHECK(std::string(w.view().track_name) == "Huevos Grande");
    ev.clear();
    m[R::truck(0) + R::kLaps] = 1;
    m[R::truck(0) + R::kNitro] = 19;
    m[R::truck(3) + R::kLaps] = 1;  // Ironman: not a player, no event
    w.update(m.data(), ev);
    CHECK(ev.size() == 2 && ev[0].kind == leland::GameEventKind::Lap && ev[0].truck == 0 && ev[0].value == 1);
    CHECK(ev[1].kind == leland::GameEventKind::Nitro && ev[1].value == 19 && w.nitros_used(0) == 1);
    CHECK(leland::presence_text(w.view()) == "Huevos Grande, lap 2 of 4, 1st place");
    ev.clear();
    // A hard landing: falling at -100, then bouncing at +30.
    auto set_vz = [&](int v) { m[R::truck(0) + R::kVerticalSpeed] = std::uint8_t(v & 0xff); m[R::truck(0) + R::kVerticalSpeed + 1] = std::uint8_t((v >> 8) & 0xff); };
    set_vz(-100);
    w.update(m.data(), ev);
    CHECK(ev.empty());
    set_vz(30);
    w.update(m.data(), ev);
    CHECK(ev.size() == 1 && ev[0].kind == leland::GameEventKind::Landing && ev[0].value == 100);
    ev.clear();
    set_vz(-40);  // a small bump: no event
    w.update(m.data(), ev);
    set_vz(20);
    w.update(m.data(), ev);
    CHECK(ev.empty());
    // A wall: the contact counter starting reports once, counting up doesn't.
    m[R::truck(0) + R::kWallContact] = 1;
    w.update(m.data(), ev);
    m[R::truck(0) + R::kWallContact] = 2;
    w.update(m.data(), ev);
    CHECK(ev.size() == 1 && ev[0].kind == leland::GameEventKind::WallHit && ev[0].truck == 0);
    ev.clear();
    // Red and grey touch (pair 2): only the red truck has a player.
    m[R::kBumpPairs + 2] = 1;
    w.update(m.data(), ev);
    w.update(m.data(), ev);
    CHECK(ev.size() == 1 && ev[0].kind == leland::GameEventKind::Bump && ev[0].truck == 0 && ev[0].value == 3);
    ev.clear();
    m[R::truck(0) + R::kPlace] = 2;
    set_racing(false);
    w.update(m.data(), ev);
    CHECK(ev.size() == 1 && ev[0].kind == leland::GameEventKind::RaceResult && ev[0].value == 2);

    // Demo race in attract mode: nothing.
    leland::GameWatcher demo;
    std::vector<std::uint8_t> d(0x1000, 0);
    d[R::kAttract] = 1;
    d[R::truck(0) + R::kHuman] = 1;
    demo.update(d.data(), ev);
    ev.clear();
    d[R::kStateRoutine] = 0x89; d[R::kStateRoutine + 1] = 0x78;
    d[R::truck(0) + R::kLaps] = 1;
    demo.update(d.data(), ev);
    CHECK(ev.empty());
    CHECK(leland::presence_text(demo.view()) == "On the title screen");
}

// The game events over a scripted race with the real game: start on Fandango, three
// nitros, one lap (gas held, steering untouched), hard landings, fourth place.
static bool game_events_check(const Romset& r) {
    leland::OffroadMachine m(r);
    if (!m.map()) return true;  // nobody has mapped this version
    leland::GameWatcher w;
    w.set_map(*m.map());
    std::vector<leland::GameEvent> ev;
    for (int f = 0; f < 9000; ++f) {
        MachineInputs in;
        if (f >= 600 && f < 606) in.coin[0] = true;
        if ((f >= 700 && f < 706) || (f >= 3500 && f < 3506) || (f >= 4000 && f < 4006) || (f >= 4500 && f < 4506))
            in.player[0].nitro = true;
        in.player[0].pedal = f > 760 ? 255 : 0;
        m.run_frame(in);
        w.update(m.master_ram(), ev);
    }
    std::string got;
    int landings = 0, walls = 0, bumps = 0;
    for (const auto& e : ev) {
        if (e.kind == leland::GameEventKind::Landing) { ++landings; continue; }
        if (e.kind == leland::GameEventKind::WallHit) { ++walls; continue; }
        if (e.kind == leland::GameEventKind::Bump) { ++bumps; continue; }
        got += std::to_string(int(e.kind)) + ":" + std::to_string(e.truck) + ":" + std::to_string(e.value) + " ";
    }
    // Rev 4 and the Track-Pak start with 20 nitros, rev 3 with 25.
    const std::string want = r.version == GameVersion::Rev3       ? "0:-1:4 2:0:24 2:0:23 2:0:22 1:0:1 3:0:4 "
                             : r.version == GameVersion::TrackPak ? "0:-1:2 2:0:19 2:0:18 2:0:17 3:0:4 "
                                                                  : "0:-1:4 2:0:19 2:0:18 2:0:17 1:0:1 3:0:4 ";
    const bool ok = got == want && landings >= 3 && walls >= 1;
    std::printf("Game events (race start, nitros, a lap, %d landings, %d walls, %d bumps, result): %s\n", landings, walls, bumps,
                ok ? "as expected" : ("DIFFERENT: " + got).c_str());
    return ok;
}

// Time Trial with the real game: a coin and joining, then the race loads on the chosen track
// with the computer trucks parked and the records set aside; end_trial puts them back.
// A ghost's looks side by side (OFFROAD_GHOST_SHEET=folder), to see what was kept.
static void ghost_sheet(const Ghost& g, const char* name) {
    const char* dir = std::getenv("OFFROAD_GHOST_SHEET");
    if (!dir) return;
    constexpr int kCell = 40, kCols = 16;
    const int n = int(std::min<std::size_t>(g.looks(), 256));
    const int rows = (n + kCols - 1) / kCols;
    std::vector<std::uint32_t> px(std::size_t(kCell * kCols) * std::size_t(kCell * std::max(rows, 1)), 0x00402040);
    for (int i = 0; i < n; ++i) {
        const GhostLook& l = g.look(std::uint16_t(i));
        for (int y = 0; y < std::min(l.h, kCell - 1); ++y)
            for (int x = 0; x < std::min(l.w, kCell - 1); ++x) {
                const std::uint32_t c = l.argb[std::size_t(y * l.w + x)];
                if (c) px[std::size_t(((i / kCols) * kCell + y) * kCell * kCols + (i % kCols) * kCell + x)] = c & 0xffffff;
            }
    }
    write_bmp(std::filesystem::path(dir) / name, px.data(), kCell * kCols, kCell * std::max(rows, 1));
}

// A ghost through save and load: the same frames and looks.
static bool ghost_round_trip(const Ghost& g) {
    const auto file = test_temp() / "offroad_ghost_test.ghost";
    Ghost back;
    bool ok = g.save(file) && back.load(file) && back.frames() == g.frames() && back.looks() == g.looks() &&
              back.time == g.time && back.screen_w == g.screen_w;
    for (std::size_t i = 0; ok && i < g.frames(); ++i)
        ok = back.at(i)->x == g.at(i)->x && back.at(i)->y == g.at(i)->y && back.at(i)->look == g.at(i)->look;
    for (std::size_t i = 0; ok && i < g.looks(); ++i) ok = back.look(std::uint16_t(i)).argb == g.look(std::uint16_t(i)).argb;
    std::error_code ec;
    std::printf("  ghost: %zu frames, %zu looks, %llu bytes saved\n", g.frames(), g.looks(),
                (unsigned long long)std::filesystem::file_size(file, ec));
    std::filesystem::remove(file, ec);
    return ok;
}

// Time Trial's ghost on the arcade: Ironman's run on Wipeout, recorded frame by frame from
// the foreground layer, with a look on nearly every frame and few looks in all.
static bool ghost_check(const Romset& r) {
    leland::OffroadMachine m(r);
    if (!m.map()) return true;
    const int winner_time = m.map()->winner_time;
    bool ok = m.begin_trial(7);
    int parked_at = -1;
    for (int f = 0; f < 4000 && parked_at < 0; ++f) {
        MachineInputs in;
        in.coin[0] = f >= 600 && f < 606;
        in.player[0].nitro = f >= 700 && f < 706;
        m.run_frame(in);
        if (m.park_computer_trucks(true)) parked_at = f;
    }
    GhostRecorder rec;
    int seen = 0, time = 0;
    for (int f = 0; f < 9000 && parked_at > 0; ++f) {
        m.run_frame(MachineInputs{});
        GhostLook look;
        int x = 0, y = 0, facing = 0;
        double ax = 0, ay = 0;
        if (m.truck_picture(3, look, x, y, ax, ay, facing)) ++seen;
        else look = GhostLook{};
        rec.add(look, x, y, facing, ax, ay);
        rec.count_scenery(m.frame().pens.data(), m.frame().width, m.frame().height, 0x3c0);
        const std::uint8_t* mr = m.master_ram();
        if (mr[winner_time] | mr[winner_time + 1]) {
            time = mr[winner_time] | (mr[winner_time + 1] << 8);
            break;
        }
    }
    const Ghost g = rec.finish(time, m.frame().width, m.frame().height);
    m.end_trial();
    ok = ok && g.time > 0 && seen > int(g.frames()) * 9 / 10 && g.looks() < 1000 && ghost_round_trip(g);
    ghost_sheet(g, "arcade-ghost.bmp");
    std::printf("Ghost check (arcade, Ironman on %s in %s, a look on %d of %zu frames): %s\n",
                leland::layout_name(7, *m.map()), leland::race_time_text(g.time).c_str(), seen, g.frames(), ok ? "as expected" : "DIFFERENT");
    return ok;
}

// Tracks of the player's own: written and read back, built the same every time, and the
// rules kept.
static void test_custom_track() {
    for (const track::TrackDesc& s : track::samples()) {
        track::TrackDesc back;
        std::string why;
        CHECK(track::parse(track::write(s), back, &why));
        CHECK(track::write(back) == track::write(s));
        track::BuiltTrack a, b;
        CHECK(track::build(s, a, &why));
        CHECK(track::build(back, b, &why));
        CHECK(a.id == b.id && a.picture == b.picture && a.patches.size() == b.patches.size());
        CHECK(a.picture.size() == std::size_t(a.screen_w) * 240u);
        CHECK(a.zones >= 9 && a.lap > 40 && a.lap < 250);
        CHECK(a.terrain_bytes > 0 && a.terrain_bytes <= 0x978c - 0x2000);
        std::printf("  custom track %s: lap %.1f cells, %d zones, %d bytes of ground, %zu patches\n", s.name.c_str(), a.lap, a.zones,
                    a.terrain_bytes, a.patches.size());
    }
    track::TrackDesc narrow = track::samples()[0];
    narrow.half_width = 2;
    track::BuiltTrack n;
    std::string why;
    CHECK(!track::build(narrow, n, &why) && !why.empty());
    track::TrackDesc off = track::samples()[0];
    for (track::Point& q : off.path) q.x -= 3;
    off.start.x -= 3;
    CHECK(!track::build(off, n, &why) && why.find("screen") != std::string::npos);
    track::TrackDesc bad;
    CHECK(!track::parse("name = x\nwidth = 3 4\npath = 1 2, 3 4, 5 6\n", bad, &why));
    CHECK(!track::parse("colour = red\n", bad, &why));
    // A file from anyone: numbers no track could use are refused, not drawn.
    const std::string good = track::write(track::samples()[0]);
    for (const char* line : {"sign = 1e9 20 HELLO", "sign = 20 -1e300 HELLO", "rocks = 20 20 2000 4", "rocks = 20 3 5 1e300",
                             "mound = 1e9 20 3 5", "hill = 20 20 1e6 5", "pool = 20 20 -1", "bump = 1e9 2 10", "whoops = 5 9 1e9",
                             "table = 0 1e12 20", "water = -1e9 4", "round = 1e300", "round = 0", "width = 1e9", "width = -4",
                             "start = 1e9 5", "path = 1e9 5, 20 5, 20 20", "path = 5 5, 20 5 900, 20 20"}) {
        why.clear();
        CHECK(!track::parse(good + line + "\n", bad, &why) && !why.empty());
    }
    std::string many = good, corners = "path = 5 5";
    for (std::size_t i = 0; i <= track::kMostPieces; ++i) many += "mound = 20 20 2 5\n";
    for (std::size_t i = 0; i < track::kMostCorners; ++i) corners += ", 20 20";
    CHECK(!track::parse(many, bad, &why) && !track::parse(corners + "\n", bad, &why));
    // The editor stops at the same number, so what it saves can always be opened again.
    track::Editor full(track::samples()[0]);
    for (std::size_t i = 0; i < track::kMostPieces + 10; ++i) full.add(track::Piece::Mound, {20, 20});
    CHECK(full.full() && track::parse(track::write(full.track()), bad, &why));
}

// The launcher backs up what its file lists: everything a player would miss is there, and the
// first three stay first, as copies are matched by their place in the list.
static void test_launcher_saves() {
    std::ifstream in(OFFROAD_SOURCE_DIR "/packaging/recomplauncher.json", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::size_t from = text.find("\"saves\""), to = text.find(']', from);
    CHECK(from != std::string::npos && to != std::string::npos);
    if (from == std::string::npos || to == std::string::npos) return;
    const std::string list = text.substr(from, to - from);
    std::size_t last = 0;
    for (const char* name : {"eeprom.bin", "battery.bin", "versions", "best-times.txt", "ghosts", "states", "tracks", "modded"}) {
        const std::size_t at = list.find("\"{data}/" + std::string(name) + "\"");
        CHECK(at != std::string::npos && at > last);
        last = at;
    }
}

// The track builder's editing: taking hold, moving, adding, undo; and the pieces on the road
// staying where they are on the map when the road or the start line moves.
// The controller's pointer: it settles on a mark near where the stick is let go, is slower
// beside one, and is held by none of them.
static void test_pad_pointer() {
    const std::vector<PadTarget> marks{{100, 100}, {130, 100}};
    constexpr double dt = 1 / 60.0;
    for (int a = 0; a < 16; ++a) {  // let go 10 pixels off, on any side
        PadPointer p{100 + 10 * std::cos(a * .3927), 100 + 10 * std::sin(a * .3927)};
        for (int i = 0; i < 30; ++i) CHECK(!p.move(.05, -.05, dt, marks));
        CHECK(std::hypot(p.x - 100, p.y - 100) < .1);
    }
    PadPointer far{100, 80};
    for (int i = 0; i < 60; ++i) far.move(0, 0, dt, marks);
    CHECK(far.x == 100 && far.y == 80);
    auto frames = [&](double push, const std::vector<PadTarget>& m) {  // from x 70 to x 130, over a mark
        PadPointer p{70, 100};
        int n = 0;
        while (p.x < 130 && n < 5000) p.move(push, 0, dt, m), ++n;
        return n;
    };
    for (const double push : {.3, .5, 1.0}) {
        const int plain = frames(push, {}), past = frames(push, {{100, 100}});
        CHECK(past > plain && past < plain * 2);
    }
    PadPointer leave{100, 100};  // a gentle push is enough to get off one
    int n = 0;
    while (leave.x < 109 && n < 600) leave.move(.4, 0, dt, {{100, 100}}), ++n;
    CHECK(n < 60);
    PadPointer across{0, 120};  // a wide track's picture in about two seconds
    for (n = 0; across.x < 427; ++n) across.move(1, 0, dt, {});
    CHECK(n > 100 && n < 140);
    CHECK(PadPointer::nearest(115, 100, {{100, 100, 1.5}, {130, 100}}, 20)->x == 130);
}

// A thumb on a trackpad: resting and pressing don't move the pointer, a slow slide is precise,
// a sweep goes further.
static void test_pad_slide() {
    constexpr double dt = 1 / 120.0;
    PadSlide s;
    s.touch(.5, .5);
    for (int i = 0; i < 60; ++i) s.to(.5 + .006 * std::sin(i), .5 + .006 * std::cos(i * 1.3));  // resting
    auto [x, y] = s.take(dt);
    CHECK(x == 0 && y == 0);
    double moved = 0;  // slowly across a tenth of the pad, a little each time
    for (int i = 1; i <= 50; ++i) {
        s.to(.5 + .1 * i / 50, .5);
        moved += s.take(dt).first;
    }
    CHECK(moved > .088 * PadSlide::kSlow && moved < .1 * PadSlide::kSlow * 1.1);  // without a jump
    s.press();  // pressed down: the thumb rolls a little
    s.to(s.fx + .03, s.fy - .02);
    CHECK(s.take(dt).first == 0);
    PadSlide fast;  // swept across half the pad in a tenth of a second
    fast.touch(.2, .5);
    double far = 0;
    for (int i = 1; i <= 12; ++i) {
        fast.to(.2 + .5 * i / 12, .5);
        far += fast.take(dt).first;
    }
    CHECK(far > moved * 5 * 1.6);
    fast.lift();
    fast.to(.9, .9);  // a new touch starts where the thumb lands, not where it left
    CHECK(fast.take(dt).first == 0);
    PadPointer p{100, 100};  // and past a mark, slower
    p.slide(5, 0, {{103, 100}});
    CHECK(p.x > 101 && p.x < 104);
    PadPointer q{100, 100};
    q.slide(5, 0, {});
    CHECK(q.x == 105);
}

// The keyboard on the screen: every letter a name can have is on it once, and each key can be
// got to from any other.
static void test_pad_keys() {
    const auto& k = pad_keys();
    std::string letters;
    for (const PadKey& q : k)
        if (q.kind == PadKey::Letter) letters += q.text;
    std::sort(letters.begin(), letters.end());
    CHECK(letters == "!&'-.0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ");
    CHECK(k[10].text == "Q");
    std::set<int> seen{0};
    std::vector<int> todo{0};
    while (!todo.empty()) {
        const int at = todo.back();
        todo.pop_back();
        for (const auto& [dx, dy] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
            const int to = pad_key_next(at, dx, dy);
            CHECK(to >= 0 && to < int(k.size()) && to != at);
            if (dx) CHECK(pad_key_next(to, -dx, 0) == at);
            if (seen.insert(to).second) todo.push_back(to);
        }
    }
    CHECK(seen.size() == k.size());
    CHECK(k[std::size_t(pad_key_next(10, 0, 1))].text == "A" && k[std::size_t(pad_key_next(0, 0, -1))].text == "&");
}

// The HD picture of a custom track: the size of the game's screen k times over, the same each
// time, and made of road, grass and walls where the ground has them.
static void test_track_hd() {
    for (const std::size_t n : {std::size_t(0), std::size_t(1)}) {  // 4:3 and widescreen
        const track::TrackDesc& t = track::samples()[n];
        track::HdTrack a, b;
        CHECK(track::draw_hd(t, 1, a) && track::draw_hd(t, 2, b));
        CHECK(a.w == track::screen_width(t.world) && a.h == 240 && b.w == a.w * 2 && b.h == 480);
        CHECK(a.back.size() == std::size_t(a.w * a.h) && a.height.size() == a.back.size() && a.sunlit.size() == a.back.size());
        track::HdTrack again;
        track::draw_hd(t, 1, again);
        CHECK(again.back == a.back && again.height == a.height && again.sunlit == a.sunlit);
        int dirt = 0, grass = 0, red = 0, shade = 0;
        for (std::size_t i = 0; i < a.back.size(); ++i) {
            const int r = int(a.back[i] >> 16 & 255), g = int(a.back[i] >> 8 & 255), bl = int(a.back[i] & 255);
            dirt += r > g + 20 && g > bl + 20;
            grass += g > r && g > bl + 30;
            red += r > 120 && g < 60 && bl < 60;
            shade += a.sunlit[i] < 128;
        }
        const int all = a.w * a.h;
        CHECK(dirt > all / 4 && grass > all / 10 && red > all / 200 && shade > all / 50 && shade < all / 2);
        // At the start line: the road, on the ground.
        double sx, sy;
        track::screen_of(t.start.x, t.start.y, 0, sx, sy);
        const float h = a.height[std::size_t(int(sy) * a.w + int(sx))];
        CHECK(h > -4 && h < 4);
    }
    track::TrackDesc none;
    track::HdTrack out;
    CHECK(!track::draw_hd(none, 1, out));
}

static void test_track_editor() {
    using namespace track;
    auto built = [](const TrackDesc& t, std::string* why = nullptr, Point* where = nullptr) {
        BuiltTrack b;
        return build(t, b, why, where);
    };
    for (const bool wide : {false, true}) CHECK(built(starter_track(wide)));

    Editor e(starter_track(false));
    const std::string first = write(e.track());
    CHECK(!e.changed() && !e.can_undo());
    auto bump_at = [&] { return e.place_of({Ref::Along, 0}); };
    auto apart = [](Point a, Point b) { return std::hypot(a.x - b.x, a.y - b.y); };
    const Point bump = bump_at();

    // Every mark is found where it is drawn.
    Field f = make_field(e.track(), e.road());
    for (const Handle& h : e.handles(&f)) {
        const Ref r = e.pick(&f, h.sx, h.sy, 7, false);
        CHECK(r == h.ref);
    }
    CHECK(!e.pick(&f, 5, 200, 7, false));

    // A press that moves nothing changes nothing.
    CHECK(e.grab({Ref::Corner, 3}));
    e.drop();
    CHECK(!e.can_undo() && e.selected() == (Ref{Ref::Corner, 3}));
    CHECK(e.grab({Ref::Middle, 2}));
    CHECK(e.track().path.size() == 10);
    e.drop();
    CHECK(e.track().path.size() == 9 && !e.changed());

    // A corner far round the lap moved: the jump stays put on the map. Put back, all is as it was.
    e.grab({Ref::Corner, 7});
    e.drag({3, -4});
    CHECK(std::abs(e.track().path[7].x - 17) < .01 && std::abs(e.track().path[7].y - 21) < .01);
    CHECK(apart(bump, bump_at()) < .6);
    e.cancel();
    CHECK(write(e.track()) == first);
    e.grab({Ref::Corner, 7});
    e.drag({3, -4});
    e.drop();
    CHECK(e.changed() && e.can_undo());
    CHECK(e.undo() && write(e.track()) == first && e.redo() && e.changed());
    CHECK(e.undo());

    // The start line goes only where there is a straight for it, and nothing else moves.
    e.grab({Ref::Start, 0});
    e.drag({6, 0});
    CHECK(std::abs(e.track().start.x - 26) < .6 && apart(bump, bump_at()) < .6);
    e.drag({13, 20});  // up where the road turns: the nearest straight
    CHECK(std::abs(e.road().tan[0].y) < .2);
    e.drop();
    CHECK(apart(e.place_of({Ref::Start, 0}), e.track().start) < .3);
    CHECK(e.undo());

    // The other way round: the jump is still there, and the track still builds.
    CHECK(e.change(Setting::Direction, 1) && e.road().tan[0].x < 0);
    CHECK(apart(bump, bump_at()) < .6 && built(e.track()));
    CHECK(e.undo() && write(e.track()) == first);

    // New pieces: on the road only where there is road.
    CHECK(!e.add(Piece::Bump, {23, 11}) && !e.can_undo());
    const int all = int(Piece::Count);
    for (int p = 1; p < all; ++p) CHECK(e.add(Piece(p), {30, 29.5}));
    CHECK(e.track().features.size() == 6 && e.track().objects.size() == 6 && e.track().signs.size() == 2);
    for (int p = 1; p < all; ++p) CHECK(e.undo());
    CHECK(write(e.track()) == first);
    for (int p = 1; p < all; ++p) {  // each alone, small and large, can be raced
        e.add(Piece(p), {24, 37});
        std::string why;
        CHECK(built(e.track(), &why));
        for (const int dir : {1, -1}) {
            for (int k = 0; k < 60; ++k)
                for (const Setting& s : e.settings())
                    if (!s.words) e.change(s.id, dir);
            // As large as it goes, a high road at the far end of the map can leave the screen; that's said.
            const bool ok = built(e.track(), &why) || (Piece(p) == Piece::Raised && dir > 0 && why.find("screen") != std::string::npos);
            if (!ok) std::printf("  %s %d: %s\n", piece_name(Piece(p)), dir, why.c_str());
            CHECK(ok);
        }
        const int steps = int(e.settings().size());
        for (int k = 0; k < 400 && e.can_undo(); ++k) e.undo();
        CHECK(steps >= 1 && write(e.track()) == first);
    }
    // A setting stepped again and again is one step to undo; so is a row of nudges.
    e.select({Ref::Thing, 0});
    for (int k = 0; k < 5; ++k) CHECK(e.change(Setting::Size, 1));
    for (int k = 0; k < 5; ++k) CHECK(e.nudge({.25, 0}));
    CHECK(e.undo() && e.undo() && !e.can_undo() && write(e.track()) == first);

    // Words: only what the game can write, and not too many.
    e.select({});
    e.set_words(Setting::Name, "  Mud_& Glory: the long one ");
    CHECK(e.track().name == "Mud& Glory t" || e.track().name.size() <= kNameLetters);
    e.select({Ref::Board, 0});
    e.set_words(Setting::Words, "turbo");
    CHECK(e.track().signs[0].text == "TURBO");
    TrackDesc back;
    CHECK(parse(write(e.track()), back, nullptr) && write(back) == write(e.track()));

    // Corners can go, down to three; the start line can't.
    CHECK(!e.remove({Ref::Start, 0}));
    while (e.track().path.size() > 3) CHECK(e.remove({Ref::Corner, 0}));
    CHECK(!e.remove({Ref::Corner, 0}));

    // What stops a track from being raced says where.
    TrackDesc off = starter_track(false);
    off.path[1].x = off.path[2].x = 44;
    std::string why;
    Point where{-1, -1};
    CHECK(!built(off, &why, &where) && where.x > 40 && where.y < 25);
    TrackDesc wet = starter_track(false);
    wet.objects.push_back({Object::Pool, {18, 5.3}, 2, 0});
    CHECK(!built(wet, &why, &where) && why.find("start") != std::string::npos);
}

// Walls on a custom track turn a truck along the line they are drawn in, whatever its angle,
// and none lets it through: a truck is driven at both walls from places all round two tracks,
// steering into them, and each turn a wall gives it is held against the wall's own line.
static bool wall_check(const Romset& r) {
    if (r.version != GameVersion::Rev4) return true;
    constexpr double kTurn = 6.283185307 / 256;
    auto wrap = [](double a) { return a - 256 * std::round(a / 256); };
    int turns = 0, off = 0, through = 0, runs = 0;
    bool ok = true;
    for (track::TrackDesc t : {track::starter_track(false), track::samples()[0]}) {
        t.features.clear(), t.objects.clear();  // level ground: only the walls turn it
        auto b = std::make_shared<track::BuiltTrack>();
        const track::Road road = track::make_road(t);
        const track::Field f = track::make_field(t, road);
        leland::OffroadMachine m(r);
        ok = ok && track::build(t, *b, nullptr) && m.set_custom_track(b) && m.begin_trial(track::kSlot);
        if (!ok) break;
        m.reset();
        bool parked = false;
        for (int q = 0; q < 4000 && !parked; ++q) {
            MachineInputs in;
            in.coin[0] = q >= 600 && q < 606;
            in.player[0].nitro = q >= 700 && q < 706;
            m.run_frame(in);
            parked = m.park_computer_trucks(false);
        }
        ok = ok && parked;
        MachineInputs in;
        in.player[0].pedal = 255;
        for (int q = 0; q < 240; ++q) m.run_frame(in);
        std::vector<std::uint8_t> start;
        m.save_state(start);
        const int truck = leland::ram::truck(0);
        auto word = [&](int at, int v) {
            m.poke_master(std::uint16_t(0xe000 + truck + at), std::uint8_t(v));
            m.poke_master(std::uint16_t(0xe000 + truck + at + 1), std::uint8_t(v >> 8));
        };
        auto cells = [&](int at) { return (m.master_ram()[truck + at] | m.master_ram()[truck + at + 1] << 8) / 256.0; };
        for (std::size_t k = 6; k < road.c.size(); k += 37)
            for (const int side : {1, -1})
                for (const double angle : {14.0, 32.0}) {  // 20 and 45 degrees
                    m.load_state(start.data(), start.size());
                    const int dir = int(std::lround(std::atan2(road.tan[k].y, road.tan[k].x) / kTurn + side * angle)) & 255;
                    word(leland::ram::kX, int(road.c[k].x * 256));
                    word(leland::ram::kY, int(road.c[k].y * 256));
                    word(leland::ram::kHeight, 0);
                    word(0x1a, dir << 8), word(0x38, dir << 8), word(0x3c, 0x2c00);  // facing, direction, speed
                    in.player[0].dial_counts = float(-side * 2);
                    ++runs;
                    double before = dir;
                    bool out = false;
                    for (int q = 0; q < 70; ++q) {
                        m.run_frame(in);
                        const double x = cells(leland::ram::kX), y = cells(leland::ram::kY), now = m.master_ram()[truck + 0x39];
                        if (m.master_ram()[truck + leland::ram::kWallContact] && std::abs(wrap(now - before)) > 5) {
                            // The wall it met: square to it is toward the road's middle, from just ahead.
                            const double ax = x + std::cos(before * kTurn) * .9, ay = y + std::sin(before * kTurn) * .9;
                            double best = 1e9, square = 0;
                            for (std::size_t i = 0; i < road.c.size(); ++i)
                                if (const double d = std::hypot(road.c[i].x - ax, road.c[i].y - ay) - road.half[i]; d < best)
                                    best = d, square = std::atan2(road.c[i].y - ay, road.c[i].x - ax) / kTurn;
                            const double in_at = wrap(before - square);
                            if (std::abs(in_at) <= 112) {  // else head on: it bounces back
                                ++turns;
                                off += std::abs(wrap(now - square - (in_at > 0 ? 56 : -56))) > 21;  // 30 degrees
                            }
                        }
                        out = out || f.get(f.edge, std::clamp(x, 0.0, double(t.world)), std::clamp(y, 0.0, double(track::kCells))) > 1;
                        before = now;
                    }
                    through += out;
                }
    }
    ok = ok && turns > 40 && off * 20 < turns && !through;
    std::printf("Custom wall check (%d runs at the walls, %d turns, %d more than 30 degrees off the wall's line, %d through a wall): %s\n", runs, turns, off, through,
                ok ? "as expected" : "DIFFERENT");
    return ok;
}

// A custom track raced by the game's own code, recompiled: Ironman alone drives four laps of
// each sample; the picture behind the trucks is the track's; save states know their track; and
// the ROM is the game's own again afterwards. A widescreen track's trucks go past the old
// world's edge, are drawn past the old screen's, and race as they do on the interpreter.
static bool custom_track_check(const Romset& r) {
    leland::OffroadMachine m(r), plain(r);
    if (r.version != GameVersion::Rev4) {
        const bool refused = !m.set_custom_track(std::make_shared<track::BuiltTrack>());
        std::printf("Custom track check (only revision 4 takes them): %s\n", refused ? "as expected" : "DIFFERENT");
        return refused;
    }
    // Recompiled as the app has it: with the code a race meets (the physics' edges among it),
    // found in a Time Trial on the game's own Wipeout.
    recomp::Compiler cc;
    std::unique_ptr<recomp::Runtime> rt[2];
    std::string entries[2];
    const bool loaded = cc.load();
    for (int pass = 0; pass < 2 && loaded; ++pass) {
        std::string err;
        for (int n = 0; n < 2; ++n) {
            rt[n] = std::make_unique<recomp::Runtime>(m.code_layout(n));
            if (!rt[n]->build(cc, entries[n], &err)) rt[n].reset();
            m.set_runtime(n, rt[n].get());
        }
        if (pass || !rt[0] || !m.begin_trial(track::kSlot)) break;
        m.reset();
        for (int f = 0; f < 6000; ++f) {
            MachineInputs in;
            in.coin[0] = f >= 600 && f < 606;
            in.player[0].nitro = f >= 700 && f < 706;
            m.run_frame(in);
        }
        m.end_trial();
        m.reset();
        for (int n = 0; n < 2; ++n) entries[n] = rt[n] ? rt[n]->entries_text() : std::string();
    }
    const std::vector<std::uint8_t> master = m.master_rom(), slave = m.slave_rom();
    const int winner_time = m.map()->winner_time;
    struct Run {
        bool ok = false;
        int time = 0, frames = 0, shown = 0, laps = 0, wide_px = 0;
        double far_x = 0;
    };
    auto race = [&](leland::OffroadMachine& mm, const track::TrackDesc& d, std::string& why) {
        Run u;
        auto t = std::make_shared<track::BuiltTrack>();
        u.ok = track::build(d, *t, &why) && mm.set_custom_track(t) && mm.begin_trial(track::kSlot);
        mm.reset();
        int parked_at = -1;
        for (int f = 0; f < 4000 && u.ok && parked_at < 0; ++f) {
            MachineInputs in;
            in.coin[0] = f >= 600 && f < 606;
            in.player[0].nitro = f >= 700 && f < 706;
            mm.run_frame(in);
            if (mm.park_computer_trucks(true)) parked_at = f;
        }
        u.ok = u.ok && parked_at > 0;
        std::vector<std::uint8_t> mid;
        for (int f = 0; f < 12000 && u.ok; ++f, ++u.frames) {
            mm.run_frame(MachineInputs{});
            const FrameBuffer& fb = mm.frame();
            u.shown += fb.direct && fb.width == t->screen_w;
            if (f == 600) mm.save_state(mid);
            if (fb.direct && fb.width > FrameBuffer::kWidth)  // the port's own drawing past 320
                for (int y = 0; y < FrameBuffer::kHeight; ++y)
                    for (int x = FrameBuffer::kWidth; x < fb.width; ++x) {
                        const std::size_t i = std::size_t(y * fb.width + x);
                        u.wide_px += fb.xrgb[i] != t->picture[i];
                    }
            if (const char* dir = std::getenv("OFFROAD_CUSTOM_SHOTS"); dir && fb.direct && (f == 1 || f == 60 || f == 300 || f == 1500))
                write_bmp(std::filesystem::path(dir) / (d.name + "-" + std::to_string(f) + ".bmp"), fb.xrgb.data(), fb.width, fb.height);
            const std::uint8_t* mr = mm.master_ram();
            const std::uint8_t* iron = mr + leland::ram::truck(3);
            u.far_x = std::max(u.far_x, double(std::int16_t(iron[leland::ram::kX] | iron[leland::ram::kX + 1] << 8)) / 256);
            u.laps = std::max(u.laps, int(iron[leland::ram::kLaps]));
            if (mr[winner_time] | mr[winner_time + 1]) {
                u.time = mr[winner_time] | (mr[winner_time + 1] << 8);
                break;
            }
        }
        u.ok = u.ok && u.time > 0 && u.shown > u.frames * 9 / 10;
        // A state from this track loads only with it.
        u.ok = u.ok && !mid.empty() && mm.load_state(mid.data(), mid.size());
        mm.end_trial();
        mm.set_custom_track(nullptr);
        u.ok = u.ok && !mm.load_state(mid.data(), mid.size());
        u.ok = u.ok && mm.master_rom() == master && mm.slave_rom() == slave;
        mm.reset();
        return u;
    };
    bool ok = rt[0] != nullptr;
    for (const track::TrackDesc& d : track::samples()) {
        std::string why;
        Run u = race(m, d, why);
        std::string wide;
        if (d.world > track::kCells) {
            const Run v = race(plain, d, why);
            u.ok = u.ok && v.ok && v.time == u.time && u.far_x > track::kCells + 1 && u.wide_px > 1000;
            char b[160];
            std::snprintf(b, sizeof b, ", %.1f cells across at most, %d pixels drawn past 320, the interpreter %s", u.far_x,
                          u.wide_px, v.time == u.time ? "the same" : "DIFFERENT");
            wide = b;
        }
        std::printf("Custom track check (%s: Ironman alone, %s, the picture on %d of %d frames, %d laps%s): %s%s\n", d.name.c_str(),
                    u.time ? leland::race_time_text(u.time).c_str() : "no finish", u.shown, u.frames, u.laps, wide.c_str(),
                    u.ok ? "as expected" : "DIFFERENT", why.empty() ? "" : (" (" + why + ")").c_str());
        ok = ok && u.ok;
    }
    return ok;
}

static bool time_trial_check(const Romset& r) {
    namespace ram = leland::ram;
    leland::OffroadMachine m(r);
    std::vector<std::uint8_t> records(m.battery().size());
    for (std::size_t i = 0; i < records.size(); ++i) records[i] = std::uint8_t(i * 7);
    m.load_battery(records.data(), records.size());
    if (!m.map()) return true;
    const std::uint32_t list = m.map()->race_list;
    const std::uint8_t first = m.master_rom()[list];
    bool ok = m.begin_trial(7);
    int parked_at = -1;
    for (int f = 0; f < 4000 && parked_at < 0; ++f) {
        MachineInputs in;
        in.coin[0] = f >= 600 && f < 606;
        in.player[0].nitro = f >= 700 && f < 706;
        m.run_frame(in);
        if (m.park_computer_trucks()) parked_at = f;
    }
    ok = ok && parked_at > 0;
    for (int f = 0; f < 300; ++f) {
        MachineInputs in;
        in.player[0].pedal = 255;
        m.run_frame(in);
    }
    const std::uint8_t* mr = m.master_ram();
    ok = ok && mr[ram::kLayout] == 7 && mr[ram::truck(0) + ram::kHuman] != 0;
    for (int t = 1; t < ram::kTrucks; ++t) {
        const std::uint8_t* tr = mr + ram::truck(t);
        ok = ok && (tr[ram::kRoutine] | (tr[ram::kRoutine + 1] << 8)) == m.map()->ret && tr[ram::kX + 1] == 0x7f &&
             tr[ram::kY + 1] == 0x7f;
    }
    ok = ok && m.battery() != records;  // the game ran on cleared records
    m.end_trial();
    ok = ok && m.battery() == records && m.master_rom()[list] == first && !m.in_trial();
    std::printf("Time Trial check (%s, start line after %d frames, trucks parked, records kept): %s\n",
                leland::layout_name(7, *m.map()), parked_at,
                ok ? "as expected" : "DIFFERENT");
    return ok;
}

// The computer's trucks on the SNES: they fire nitros, and grey, Ironman's, gets faster than the
// others. With the game's random numbers all zeros they never do either. The same controls the
// app would give, from the title into a first race the player sits out (with no player ahead
// of them, they keep the nitros for the last lap).
static bool snes_rivals_check(const snes::Cartridge& c) {
    snes::SnesMachine m(c);
    snes::Watcher w;
    std::vector<GameEvent> events;
    int start = -1, end = -1, level = 0;
    for (int f = 0; f < 9000 && end < 0; ++f) {
        MachineInputs in;
        auto at = [&](std::initializer_list<int> frames) {
            return std::any_of(frames.begin(), frames.end(), [&](int g) { return f >= g && f < g + 6; });
        };
        in.coin[0] = at({620, 700});
        in.player[0].nitro = at({800, 840, 880, 1000, 1440});
        in.player[0].steer = at({1300}) ? 1 : 0;
        in.player[0].vertical = at({940}) ? -1 : at({1340, 1380}) ? 1 : 0;
        m.run_frame(in);
        events.clear();
        w.update(m.console().wram().data(), events);
        level = std::max(level, int(m.wram(0x0627 + 3)));  // how fast grey may go
        for (const auto& e : events) {
            if (e.kind == GameEventKind::RaceStart) start = f;
            if (e.kind == GameEventKind::RaceResult) end = f;
        }
    }
    const bool ok = start > 0 && end > start && w.nitros_used(1) + w.nitros_used(2) + w.nitros_used(3) > 0 && level > 0 && w.place(3) == 1;
    std::printf("SNES computer trucks (nitros red %d, blue %d, yellow %d, grey %d; places %d %d %d %d; grey's level %d): %s\n", w.nitros_used(0),
                w.nitros_used(1), w.nitros_used(2), w.nitros_used(3), w.place(0), w.place(1), w.place(2), w.place(3), level,
                ok ? "as expected" : "WRONG");
    return ok;
}

// Time Trial on the SNES: from the reset button to Wipeout's start line, the other trucks
// parked off the track and red given to the computer; red finishes the race and the race
// clock stops with it.
static bool snes_time_trial_check(const snes::Cartridge& c) {
    namespace ram = snes::ram;
    snes::SnesMachine m(c);
    bool ok = m.race_for(4, false) == 0 && m.race_for(7, true) == 16 && m.race_for(9, true) == -1;
    m.trial_begin(7, false, true);  // red on autopilot
    int start = -1;
    for (int f = 0; f < 3000 && start < 0; ++f)
        if (m.trial_frame()) start = f;
    ok = ok && start > 0 && m.wram(ram::kTrack) == 7 && m.wram(ram::kRacers) == 0x0e;
    int finish = -1, ms = 0, seen = 0;
    Ghost g;
    g.screen_w = m.frame().width;
    g.screen_h = m.frame().height;
    for (int f = 0; f < 12000 && finish < 0; ++f) {
        m.run_frame(MachineInputs{});
        m.trial_park();
        GhostLook look;
        int x = 0, y = 0;
        if (m.truck_picture(0, look, x, y)) ++seen;
        else look = GhostLook{};
        g.add(x, y, look);
        for (int d = 0; d < ram::kDrivers; ++d)
            if (m.wram(ram::kLap + d) > ram::kLapsPerRace) finish = f;
    }
    if (finish >= 0) {
        ms = snes::race_time_ms(m.console().wram().data());
        for (int f = 0; f < 3; ++f) m.run_frame(MachineInputs{});
        ok = ok && ms > 0 && snes::race_time_ms(m.console().wram().data()) == ms;
    }
    ok = ok && finish > 0 && m.wram(ram::kLap) > ram::kLapsPerRace;
    for (int d = 1; d < ram::kDrivers; ++d) ok = ok && m.wram(ram::kLap + d) == 1 && m.wram(ram::kX + 2 * d + 1) >= 0x58;
    if (!ok)
        std::printf("  race_for %d %d %d, track %d racers %02X, laps %d %d %d %d, X hi %02X %02X\n", m.race_for(4, false),
                    m.race_for(7, true), m.race_for(9, true), m.wram(ram::kTrack), m.wram(ram::kRacers), m.wram(ram::kLap),
                    m.wram(ram::kLap + 1), m.wram(ram::kLap + 2), m.wram(ram::kLap + 3), m.wram(ram::kX + 3), m.wram(ram::kX + 5));
    g.time = ms;
    const bool ghost_ok = seen > int(g.frames()) * 9 / 10 && g.looks() < 1000 && ghost_round_trip(g);
    ghost_sheet(g, "snes-ghost.bmp");
    std::printf("SNES Time Trial check (Wipeout, start line after %d frames, red finished in %s, others parked): %s\n",
                start, time_text_ms(ms).c_str(), ok ? "as expected" : "DIFFERENT");
    std::printf("SNES ghost check (red's sprite on %d of %zu frames): %s\n", seen, g.frames(), ghost_ok ? "as expected" : "DIFFERENT");
    ok = ok && ghost_ok;
    return ok;
}

// The runtime path with no game files: a blank romset (all NOPs, with the scanline
// interrupts going through RST 38h) must run identically recompiled and interpreted.
static void test_leland_recompiled_blank() {
    recomp::Compiler cc;
    if (!cc.load()) { std::printf("FAIL embedded compiler: %s\n", cc.error().c_str()); ++g_failures; return; }
    leland::OffroadMachine a(Romset::blank()), b(Romset::blank());
    recomp::Runtime rt0(b.code_layout(0)), rt1(b.code_layout(1));
    std::string err;
    CHECK(rt0.build(cc, "", &err) && rt1.build(cc, "", &err));
    b.set_runtime(0, &rt0);
    b.set_runtime(1, &rt1);
    CHECK(run_digest(a, 0, 120) == run_digest(b, 0, 120));
    std::vector<std::uint8_t> sa, sb;
    a.save_state(sa);
    b.save_state(sb);
    CHECK(sa == sb);
    CHECK(rt0.stats().compiled_calls > 0 && rt1.stats().compiled_calls > 0);
}

// With a real romset: the game must boot to its title screen.
static int boot_check(const Romset& r) {
    leland::OffroadMachine m(r);
    MachineInputs in;
    for (int i = 0; i < 300; ++i) m.run_frame(in);
    std::set<std::uint32_t> colours;
    for (auto pen : m.frame().pens) colours.insert(m.frame().palette[pen & 0x3ff]);
    std::printf("Boot check: %zu colours on screen after 300 frames\n", colours.size());
    return colours.size() >= 8 ? 0 : 1;
}

// Recompiled against interpreted, with the scripted inputs: coin, start, then racing.
// Everything seen and heard, and the machine state at the end, must be identical:
// recompiled from the vectors alone, again with the entries that run recorded, and
// from a save state the interpreter made halfway.
static bool recomp_check(const Romset& r, int frames) {
    recomp::Compiler cc;
    if (!cc.load()) { std::printf("Recompiler: %s\n", cc.error().c_str()); return false; }
    struct Run {
        std::unique_ptr<leland::OffroadMachine> m;
        std::unique_ptr<recomp::Runtime> rt[2];
    };
    auto make = [&](bool recompiled, const std::string* entries) {
        Run run;
        run.m = std::make_unique<leland::OffroadMachine>(r);
        if (recompiled) {
            for (int n = 0; n < 2; ++n) {
                run.rt[n] = std::make_unique<recomp::Runtime>(run.m->code_layout(n));
                std::string err;
                if (!run.rt[n]->build(cc, entries ? entries[n] : std::string(), &err))
                    std::printf("Recompiler: %.300s\n", err.c_str());
                run.m->set_runtime(n, run.rt[n].get());
            }
        }
        return run;
    };
    const int half = frames / 2;
    std::vector<std::uint8_t> mid_state, end_ref, end;

    Run ref = make(false, nullptr);
    const auto ref_first = run_digest(*ref.m, 0, half);
    ref.m->save_state(mid_state);
    const auto ref_second = run_digest(*ref.m, half, frames - half);
    ref.m->save_state(end_ref);

    bool ok = true;
    std::string entries[2];
    for (int pass = 0; pass < 2; ++pass) {
        Run rc = make(true, pass ? entries : nullptr);
        const auto d1 = run_digest(*rc.m, 0, half);
        const auto d2 = run_digest(*rc.m, half, frames - half);
        rc.m->save_state(end);
        const bool same = d1 == ref_first && d2 == ref_second && end == end_ref;
        std::uint64_t calls = 0, steps = 0;
        for (int n = 0; n < 2; ++n) {
            calls += rc.rt[n]->stats().compiled_calls;
            steps += rc.rt[n]->stats().interpreted_steps;
            entries[n] = rc.rt[n]->entries_text();
        }
        std::printf("Recompiled run %d (%zu + %zu instructions, %llu calls, %llu interpreted steps): %s\n", pass + 1,
                    rc.rt[0]->instruction_count(), rc.rt[1]->instruction_count(),
                    static_cast<unsigned long long>(calls), static_cast<unsigned long long>(steps),
                    same ? "identical" : "DIFFERENT");
        ok = ok && same && rc.rt[0]->built() && rc.rt[1]->built();
    }
    Run resumed = make(true, entries);
    const bool loaded = resumed.m->load_state(mid_state.data(), mid_state.size());
    const auto d2 = run_digest(*resumed.m, half, frames - half);
    resumed.m->save_state(end);
    const bool same = loaded && d2 == ref_second && end == end_ref;
    std::printf("Recompiled from the interpreter's save state: %s\n", same ? "identical" : "DIFFERENT");
    return ok && same;
}

// How the loader finds and picks versions, using the real rev 4 files: a romset named
// differently, a MAME clone folder that holds nothing of its own (the parent zip next to it
// supplies every file), and asking for a version that isn't there.
// The HD scenes are found by their tracks' backgrounds: every track's is the one its scene is
// named for, in both revisions, the Track-Pak and both directions. And the race about to load
// is known before it shows, so its scene can be loaded.
static bool track_view_check(const Romset& r) {
    if (!leland::ram_map(r.version)) return true;
    const leland::RamMap& map = *leland::ram_map(r.version);
    const bool pak = r.version == GameVersion::TrackPak;
    bool ok = true;
    for (int t = 0; t < 2 * leland::kLayoutCount; ++t) {
        leland::OffroadMachine m(r);
        m.record_tiles(true);
        m.begin_trial(t);
        bool on_line = false, known = false;
        for (int f = 0; f < 4000 && !on_line; ++f) {
            MachineInputs in;
            in.coin[0] = f >= 600 && f < 606;
            in.player[0].nitro = f >= 700 && f < 706;
            if (f == 650) known = leland::coming_layouts(m.master_ram(), m.master_rom(), map)[1] == t;
            m.run_frame(in);
            on_line = m.park_computer_trucks();
        }
        for (int f = 0; f < 60; ++f) m.run_frame(MachineInputs{});
        const std::uint64_t view = view_hash(*m.frame().tiles, m.frame().spans);
        if (scene_view(view) == track_view(t, pak) && known && m.master_ram()[leland::ram::kLayout] == t) continue;
        std::printf("  %s%s: background %016llx, %s\n", leland::layout_name(t & 7, map), t >= 8 ? " reversed" : "",
                    static_cast<unsigned long long>(view), known ? "known ahead" : "NOT KNOWN AHEAD");
        ok = false;
    }
    // The list's end jumps back to its start: a pointer there reads the first entry.
    leland::OffroadMachine m(r);
    std::vector<std::uint8_t> ram(0x1000);
    const std::uint32_t end = map.race_list + 32;
    ram[std::size_t(map.race_next)] = std::uint8_t(end);
    ram[std::size_t(map.race_next) + 1] = std::uint8_t(end >> 8);
    const auto coming = leland::coming_layouts(ram.data(), m.master_rom(), map);
    const int first = pak ? 2 : 4;  // Redoubt-about, the Track-Pak's first race; Fandango, both revisions'
    const bool wraps = coming[0] == first && coming[1] == first;
    if (!wraps) std::printf("  the race order's end reads %d, its start %d\n", coming[0], coming[1]);
    std::printf("HD scenes' backgrounds (16 layouts), known before each race: %s\n", ok && wraps ? "as expected" : "DIFFERENT");
    return ok && wraps;
}

static bool romset_lookup_check(const std::filesystem::path& zip, GameVersion own) {
    namespace fs = std::filesystem;
    // The set under its own name, and two others asked for that aren't there.
    const GameVersion other = own == GameVersion::Rev3 ? GameVersion::Rev4 : GameVersion::Rev3;
    const GameVersion third = own == GameVersion::TrackPak ? GameVersion::Rev4 : GameVersion::TrackPak;
    const std::string id = std::string(game_set(own).id) + ".zip", other_id = game_set(other).id;
    std::error_code ec;
    const fs::path dir = test_temp() / "offroad-romset-lookup";
    fs::remove_all(dir, ec);
    fs::create_directories(dir / other_id, ec);
    fs::copy_file(zip, dir / id, ec);
    fs::copy_file(zip, dir / "my game.zip", ec);
    bool ok = !ec;
    Romset r;
    auto rep = load_romset(dir / "my game.zip", &r);
    ok = ok && rep.ok() && rep.version == own && r.version == own &&
         rep.available.size() == 1 && rep.unexpected_files.empty();
    rep = load_romset(dir / other_id, &r);
    ok = ok && rep.ok() && rep.version == own;
    rep = load_romset(dir / id, &r, third);
    ok = ok && rep.ok() && rep.version == own;
    // A ROMs folder chosen as the source, holding the zip and other files.
    fs::create_directories(dir / "ROMs", ec);
    fs::copy_file(zip, dir / "ROMs" / id, ec);
    std::ofstream(dir / "ROMs" / "notes.txt") << "not a ROM";
    rep = load_romset(dir / "ROMs", &r);
    ok = ok && !ec && rep.ok() && rep.version == own && rep.unexpected_files.size() == 1;
    fs::remove(dir / id, ec);
    rep = load_romset(dir / other_id, &r);  // nothing left to find
    ok = ok && !rep.ok() && rep.opened;
    fs::remove_all(dir, ec);
    std::printf("Romset lookup (renamed zip, clone folder, sibling zips, a folder holding the zip): %s\n", ok ? "as expected" : "WRONG");
    return ok;
}

static float peak(const std::vector<float>& v) {
    float p = 0;
    for (const float s : v) p = std::max(p, std::abs(s));
    return p;
}

// Music and effects volumes on the arcade's sound board: plays every sound the game can ask
// for alone, through the port as the main board does, with the music off and with the effects
// off. Each must come out whole on one side and silent on the other.
static bool arcade_sound_split_check(const Romset& r) {
    bool ok = true;
    int songs = 0, effects = 0;
    for (int command = 1; command < 0x6c; ++command) {
        // 1 is the cabinet's sound test, 2 and 3 stop sounds, 4 is a tone for the service menu.
        if (command < 5) continue;
        float peaks[2] = {};
        for (int side = 0; side < 2; ++side) {
            audio::Mixer mixer;
            leland::LelandSoundBoard board(r.region(Region::AudioCpu), &mixer);
            if (!board.splits_sound()) {
                std::printf("Music and effects: this sound program isn't known\n");
                return false;
            }
            board.set_sound_mix(side == 0 ? 1.0f : 0.0f, side == 0 ? 0.0f : 1.0f);
            std::uint64_t now = 0;
            auto run = [&](double seconds) { board.run_until(now += std::uint64_t(seconds * 6e6)); };
            auto send = [&](int low, int high) {
                board.command_hi_w(std::uint8_t(high));
                board.command_lo_w(std::uint8_t(low));
            };
            board.control_w(0x78);
            run(0.01);
            send(0xff, 0xff);
            board.control_w(0xf8);
            run(0.2);
            send(0, 0);
            run(0.05);
            std::vector<float> sound;
            mixer.drain(sound);
            sound.clear();
            send(command | 0x80, 0x40);
            board.control_w(0xd8);  // the interrupt that says a command is there
            run(0.0001);
            board.control_w(0xf8);
            run(3.0);
            mixer.drain(sound);
            peaks[side] = peak(sound);
        }
        if (peaks[0] == 0.0f && peaks[1] == 0.0f) continue;  // not a sound
        const bool song = command >= 0x50;
        (song ? songs : effects)++;
        if (peaks[song ? 0 : 1] < 0.001f || peaks[song ? 1 : 0] != 0.0f) {
            std::printf("  sound command %02X: music side %.4f, effects side %.4f\n", command, peaks[0], peaks[1]);
            ok = false;
        }
    }
    std::printf("Music and effects, arcade: %d songs and %d effects, each on its own side only: %s\n", songs, effects,
                ok ? "as expected" : "WRONG");
    return ok && songs == (r.version == GameVersion::Rev3 ? 20 : 26) && effects > 20;
}

// The same on the SNES: the console run three times over the same presses, whole, music only
// and effects only. The game must run the same, the two parts must add up to the whole, and
// the effects must be silent while only the title's music plays.
static bool snes_sound_split_check(const snes::Cartridge& c) {
    std::unique_ptr<snes::Snes> all[3];  // whole, music only, effects only
    for (auto& s : all) s = std::make_unique<snes::Snes>(c);
    static const int presses[][2] = {{620, 0x1000}, {700, 0x2000}, {800, 0x8000}, {840, 0x8000}, {880, 0x8000}, {940, 0x0800},
                                     {1000, 0x8000}, {1300, 0x0100}, {1340, 0x0400}, {1380, 0x0400}, {1440, 0x8000}};
    bool same = true;
    long samples = 0, clipped = 0;
    int off = 0, title_effects = 0, music_peak = 0, effects_peak = 0, effect_frames = 0;
    for (int f = 0; f < 4200; ++f) {
        int pad = f > 1500 ? 0x8000 : 0;
        for (const auto& p : presses)
            if (f >= p[0] && f < p[0] + 6) pad |= p[1];
        if (f > 1600 && f % 400 < 6) pad |= 0x0100;
        std::vector<std::int16_t> out[3];
        for (int i = 0; i < 3; ++i) {
            // As the app does, every frame: the sound program isn't loaded yet at the start.
            if (i > 0) all[i]->set_sound_mix(i == 1 ? 1.0f : 0.0f, i == 1 ? 0.0f : 1.0f);
            all[i]->set_pad(0, std::uint16_t(pad));
            all[i]->run_frame();
            all[i]->drain_audio(out[i]);
        }
        same = same && out[0].size() == out[1].size() && out[0].size() == out[2].size();
        if (!same) break;
        int frame_peak = 0;
        for (std::size_t i = 0; i < out[0].size(); ++i) {
            // The console clips loud moments at 32767 x 127 / 128; those can't add up.
            if (std::max({std::abs(int(out[0][i])), std::abs(int(out[1][i])), std::abs(int(out[2][i]))}) >= 32500) ++clipped;
            else off = std::max(off, std::abs(out[0][i] - out[1][i] - out[2][i]));
            ++samples;
            music_peak = std::max(music_peak, std::abs(int(out[1][i])));
            frame_peak = std::max(frame_peak, std::abs(int(out[2][i])));
        }
        if (f < 600) title_effects = std::max(title_effects, frame_peak);
        effects_peak = std::max(effects_peak, frame_peak);
        effect_frames += frame_peak > 100;
    }
    for (int i = 1; i < 3; ++i) same = same && all[i]->wram() == all[0]->wram() && all[i]->apu().ram() == all[0]->apu().ram();
    // Each part is rounded on its own, voice by voice and again at the end.
    const bool ok = same && off <= 4 && clipped * 50 < samples && title_effects == 0 && music_peak > 1000 && effects_peak > 1000;
    std::printf("Music and effects, SNES: the game %s, the parts add up to within %d (%.2f%% of samples clip), peaks %d and %d, effects in %d of 4200 "
                "frames and %d in the title: %s\n",
                same ? "runs the same" : "DIFFERS", off, 100.0 * double(clipped) / double(std::max(samples, 1L)), music_peak, effects_peak, effect_frames, title_effects,
                ok ? "as expected" : "WRONG");
    return ok;
}

// And on the NES: from the title into a race, whole, music only and effects only.
static bool nes_sound_split_check(const nes::Cartridge& c, const std::function<MachineInputs(int)>& input) {
    std::unique_ptr<nes::NesMachine> all[3];
    for (auto& m : all) m = std::make_unique<nes::NesMachine>(c);
    if (!all[0]->splits_sound()) {
        std::printf("Music and effects, NES: this sound program isn't known\n");
        return false;
    }
    bool same = true;
    float off = 0, title_effects = 0, music_peak = 0, effects_peak = 0;
    int effect_frames = 0;
    for (int f = 0; f < 6000 && same; ++f) {
        std::vector<float> out[3];
        for (int i = 0; i < 3; ++i) {
            if (i > 0) all[i]->set_sound_mix(i == 1 ? 1.0f : 0.0f, i == 1 ? 0.0f : 1.0f);
            all[i]->run_frame(input(f));
            all[i]->drain_audio(out[i]);
        }
        same = out[0].size() == out[1].size() && out[0].size() == out[2].size();
        if (!same) break;
        if (f < 30) continue;  // the triangle's resting level, settling as the volumes are first set
        float frame_peak = 0;
        for (std::size_t i = 0; i < out[0].size(); ++i) {
            if (std::abs(out[0][i]) < 0.99f) off = std::max(off, std::abs(out[0][i] - out[1][i] - out[2][i]));
            music_peak = std::max(music_peak, std::abs(out[1][i]));
            frame_peak = std::max(frame_peak, std::abs(out[2][i]));
        }
        if (f < 600) title_effects = std::max(title_effects, frame_peak);
        effects_peak = std::max(effects_peak, frame_peak);
        effect_frames += frame_peak > 0.003f;
    }
    for (int i = 1; i < 3; ++i) same = same && all[i]->console().ram() == all[0]->console().ram();
    const bool ok = same && off < 0.001f && title_effects < 0.001f && music_peak > 0.05f && effects_peak > 0.05f && effect_frames > 500;
    std::printf("Music and effects, NES: the game %s, the parts add up to within %.5f, peaks %.2f and %.2f, effects in %d of 6000 frames, "
                "%.4f in the title: %s\n",
                same ? "runs the same" : "DIFFERS", double(off), double(music_peak), double(effects_peak), effect_frames,
                double(title_effects), ok ? "as expected" : "WRONG");
    return ok;
}

int nes_unit_tests();  // test_nes.cpp
int input_unit_tests();  // test_input.cpp
int net_unit_tests();  // test_net.cpp
int hd_unit_tests();   // test_hd.cpp
int state_unit_tests();  // test_state.cpp
int state_romset_tests(const Romset& r);
int state_snes_tests(const snes::Cartridge& c);
int state_nes_tests(const nes::Cartridge& c);

// The NES game on recompiled code beside the interpreter: everything in the console the same
// after every frame. First what `input` does for its frames, then the controls at random, to
// see more of the game. Entries met on the way are compiled in, as the app does it.
// OFFROAD_NES_FRAMES=n sets how long, OFFROAD_NES_SEED=n picks other random controls.
static bool nes_recompiled_check(const nes::Cartridge& cart, MachineInputs (*input)(int), int scripted) {
    recomp::Compiler cc;
    if (!cc.load()) {
        std::printf("Embedded compiler: %s\n", cc.error().c_str());
        return false;
    }
    const char* n = std::getenv("OFFROAD_NES_FRAMES");
    const char* seed = std::getenv("OFFROAD_NES_SEED");
    const int frames = n ? std::atoi(n) : scripted * 2;
    std::mt19937 rng(seed ? unsigned(std::atoi(seed)) : 1989u);
    // After the runtimes' compiled code, which the machine points into.
    std::unique_ptr<recomp::m65::Runtime> rt;
    auto plain = std::make_unique<nes::NesMachine>(cart), fast = std::make_unique<nes::NesMachine>(cart);
    std::string entries;
    int builds = 0;
    std::size_t first = 0;
    double ms_build = 0, ms[2] = {};
    std::uint64_t interpreted = 0, outside = 0;
    auto build = [&] {
        auto next = std::make_unique<recomp::m65::Runtime>(fast->prg().data(), fast->prg().size());
        std::string err;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = next->build(cc, entries, &err);
        ms_build = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (!ok) {
            std::printf("Recompile failed: %s\n", err.substr(0, 2000).c_str());
            return false;
        }
        fast->set_runtime(next.get());
        if (rt) {
            interpreted += rt->stats().interpreted_steps;
            outside += rt->stats().misses;
        }
        rt = std::move(next);
        if (builds++ == 0) first = rt->instruction_count();
        return true;
    };
    if (!build()) return false;
    std::vector<std::uint8_t> s1, s2;
    std::vector<float> sound[2];
    MachineInputs in;
    for (int f = 0; f < frames; ++f) {
        if (f < scripted) {
            in = input(f);
        } else if (f % 12 == 0) {
            for (int p = 0; p < kMaxPlayers; ++p) {
                in.player[p].pedal = rng() % 4 ? 255 : 0;
                in.player[p].nitro = rng() % 12 == 0;
                in.player[p].steer = std::int8_t(int(rng() % 3) - 1);
                in.player[p].vertical = std::int8_t(int(rng() % 3) - 1);
                in.coin[p] = rng() % 40 == 0;
            }
        }
        int i = 0;
        for (nes::NesMachine* m : {plain.get(), fast.get()}) {
            const auto t0 = std::chrono::steady_clock::now();
            m->run_frame(in);
            ms[i] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            sound[i].clear();
            m->drain_audio(sound[i++]);
        }
        plain->save_state(s1);
        fast->save_state(s2);
        if (s1 != s2 || plain->frame().xrgb != fast->frame().xrgb || sound[0] != sound[1]) {
            std::printf("Recompiled NES code: DIFFERENT after frame %d, pc %04x and %04x\n", f, plain->console().cpu().pc,
                        fast->console().cpu().pc);
            return false;
        }
        if (f % 60 == 59 && rt->has_new_entries()) {
            entries = rt->entries_text();
            if (!build()) return false;
        }
    }
    interpreted += rt->stats().interpreted_steps;
    outside += rt->stats().misses;
    const double all = double(plain->console().cpu().instructions);
    std::printf("Recompiled NES code: %zu instructions at first, %zu after %d builds (%zu KB of C, %.0f ms); %d frames identical, "
                "%.2f%% of instructions interpreted (%.2f%% for code not yet compiled); %.2f ms a frame, interpreter %.2f ms\n",
                first, rt->instruction_count(), builds, rt->source_size() / 1024, ms_build, frames, 100 * double(interpreted) / all,
                100 * double(outside) / all, ms[1] / frames, ms[0] / frames);
    return true;
}

// A real NES dump, when given: --nes <file> [folder for pictures]. From the title through the
// choice of players, a name, a flag and into a race with the gas held; then a save state in
// the race, and four consoles online.
// The events read from the game's RAM: left alone through the title and two rounds of its
// demo, then over a whole race, which the game's own driver runs for player 1 (its choice
// between a pad and the computer, at 3:A983, is patched to the computer).
// What an HD scene is told of the NES's sprites in a race: the trucks' own pixels are theirs,
// and pickups (nitros, money) and dust are listed as such, each on pixels it shows.
template <class Input>
static bool nes_scene_sprites_check(const nes::Cartridge& c, const Input& input) {
    const auto m = std::make_unique<nes::NesMachine>(c);
    m->record_tiles(true);
    std::vector<float> discard;
    int frames = 0, bare = 0, pickups = 0, clouds = 0, empty = 0;
    int seen = 0, covered = 0, torn = 0;  // trucks; those a wall hides some of; with a pixel both shown and hidden
    for (int f = 0; f < 6000; ++f) {
        m->run_frame(input(f));
        m->drain_audio(discard);
        const FrameBuffer& fb = m->frame();
        if (!fb.scene || !fb.has_sprites) continue;
        ++frames;
        std::vector<int> own(fb.sprites.size() + 1, 0);
        for (const std::uint8_t o : fb.sprite_at)
            if (o < own.size()) ++own[o];
        int trucks = 0;
        for (std::size_t i = 0; i < fb.sprites.size(); ++i) {
            if (fb.sprites[i].truck) {
                trucks += own[i + 1];
                bool hides = false, both = false;
                for (std::size_t y = 0; y < 24; ++y) {
                    hides |= fb.sprites[i].hidden[y] != 0;
                    both |= (fb.sprites[i].hidden[y] & fb.sprites[i].shown[y]) != 0;
                }
                ++seen;
                covered += hides;
                torn += both;
                continue;
            }
            const bool pickup = fb.sprites[i].id == 0x44f7 || fb.sprites[i].id == 0x4007;
            pickups += pickup;
            clouds += fb.sprites[i].id >= 0x4177 && fb.sprites[i].id <= 0x4287;
            empty += pickup && own[i + 1] == 0;
        }
        bare += trucks < 60;
    }
    const bool ok = frames > 1000 && bare * 20 < frames && pickups > 100 && clouds > 100 && empty * 4 < pickups && covered * 200 > seen && covered * 2 < seen && torn == 0;
    std::printf("NES HD sprites check: %d frames, %d without trucks, %d pickups (%d hidden), %d clouds, %.1f%% of the trucks partly behind walls (%d torn): %s\n", frames, bare, pickups, empty, clouds, 100.0 * covered / std::max(seen, 1), torn, ok ? "OK" : "FAILED");
    return ok;
}

// Time Trial on the NES: from power-on to the start line of every track, each way. On some,
// red on autopilot to the finish: alone on screen, its look matching the picture, the others
// silent and out of the way, and the list of races put back.
static bool nes_time_trial_check(const nes::Cartridge& c) {
    namespace ram = nes::ram;
    nes::NesMachine m(c);
    bool ok = m.trial_known();
    std::vector<std::uint8_t> power, first, again;
    m.save_state(power);
    for (int t = 0; t < 2 * nes::kTrackCount && ok; ++t) {
        const bool whole = t == 4 || t == 5 || t == 15;
        m.trial_begin(t & 7, t >= 8, true);
        int start = -1;
        for (int f = 0; f < 3000 && start < 0; ++f)
            if (m.trial_frame()) start = f;
        const auto& r = m.console().ram();
        ok = start > 0 && r[ram::kTrack] == t && m.prg() == c.prg;
        Ghost g;
        g.screen_w = m.frame().width;
        g.screen_h = m.frame().height;
        int finish = -1, seen = 0, others = 0, noisy = 0;
        long shown = 0, match = 0;
        for (int f = 0; f < (whole ? 6600 : 600) && finish < 0; ++f) {
            MachineInputs in;
            for (int p = 1; p < 4; ++p) in.player[p].pedal = 255, in.player[p].steer = 1;  // nobody else has a say
            m.run_frame(in);
            if (r[ram::kTruck + ram::kLap] > ram::kLapsPerRace) {
                finish = f;  // the game's sprite table is half made in this one
                break;
            }
            GhostLook look;
            int x = 0, y = 0;
            for (int d = 1; d < ram::kTrucks; ++d) {
                others += m.truck_picture(d, look, x, y);
                noisy += r[ram::kKnock + d] != 0;
            }
            if (m.truck_picture(0, look, x, y)) {
                ++seen;
                for (int i = 0; i < look.w * look.h; ++i) {
                    const int px = x + i % look.w, py = y + i / look.w;
                    if (!look.argb[std::size_t(i)] || px > 255 || py > 239) continue;
                    ++shown;
                    match += (look.argb[std::size_t(i)] & 0xffffff) == (m.frame().xrgb[std::size_t(py * 256 + px)] & 0xffffff);
                }
            } else {
                look = GhostLook{};
            }
            g.add(x, y, look);
        }
        const int ms = nes::race_time_ms(r.data());
        for (int f = 0; f < 3; ++f) m.run_frame(MachineInputs{});
        if (whole) ok = ok && finish > 0 && ms > 40000 && ms < nes::kTimeLimitMs && nes::race_time_ms(r.data()) == ms;
        // Dust and the like may be drawn over the truck (at Cliffhanger's start the most), but it shows nearly whole.
        ok = ok && others == 0 && noisy == 0 && seen > int(g.frames()) * 9 / 10 && match > shown * 17 / 20 && g.looks() < 1000;
        for (int d = 1; d < ram::kTrucks; ++d) ok = ok && r[std::size_t(ram::kTruck + ram::kTruckSize * d + ram::kLap)] == 1;
        if (t == 4) {
            g.time = ms;
            ok = ok && ghost_round_trip(g);
            ghost_sheet(g, "nes-ghost.bmp");
        }
        if (whole || !ok || std::getenv("OFFROAD_TRIAL_ALL"))
            std::printf("  %s%s: start line after %d frames, red finished in %s, drawn on %d of %zu frames, %.1f%% of it seen, %zu looks%s\n",
                        nes::track_name(t & 7), t >= 8 ? " (reverse)" : "", start, time_text_ms(ms).c_str(), seen, g.frames(),
                        100.0 * double(match) / double(std::max(1L, shown)), g.looks(), ok ? "" : " WRONG");
        if (!ok) std::printf("  track %d, others drawn %d, knocked %d\n", r[ram::kTrack], others, noisy);
    }
    // Left at any time, the console is as new; and two trials start alike.
    m.trial_reset();
    std::vector<std::uint8_t> now;
    m.save_state(now);
    ok = ok && now == power && m.prg() == c.prg;
    for (auto* to : {&first, &again}) {
        m.trial_begin(5, false);
        while (!m.trial_frame() && m.frame_number() < 4000) {}
        m.save_state(*to);
    }
    ok = ok && first == again;
    std::printf("NES Time Trial check (all 16 start lines, 3 whole races): %s\n", ok ? "as expected" : "DIFFERENT");
    return ok;
}

static bool nes_events_check(nes::Cartridge c, const std::function<MachineInputs(int)>& input) {
    std::vector<GameEvent> ev;
    bool demo_ok = true;
    {
        auto m = std::make_unique<nes::NesMachine>(c);
        nes::Watcher w;
        w.set_screens(m->screens());
        for (int f = 0; f < 20000; ++f) {
            m->run_frame({});
            w.update(m->console().ram().data(), ev);
            demo_ok = demo_ok && (f < 10 || (m->attract_mode() && w.view().attract));
        }
        demo_ok = demo_ok && ev.empty();
    }
    // cpx #4; beq; cpx $072d; bcs; lda: the second compare becomes sec, nop, nop. Each cartridge has it elsewhere.
    const std::uint8_t pad_or_computer[] = {0xe0, 0x04, 0xf0, 0xee, 0xec, 0x2d, 0x07, 0xb0, 0x08, 0xbd}, computer[] = {0x38, 0xea, 0xea};
    const auto at = std::search(c.prg.begin(), c.prg.end(), std::begin(pad_or_computer), std::end(pad_or_computer));
    if (at == c.prg.end()) {
        std::printf("Events, NES: the code that picks pad or computer wasn't found: WRONG\n");
        return false;
    }
    std::copy(std::begin(computer), std::end(computer), at + 4);
    auto m = std::make_unique<nes::NesMachine>(c);
    nes::Watcher w;
    w.set_screens(m->screens());
    int count[7] = {}, place = 0, money = 0, laps = 0, last = -1, end = 0;
    bool laps_ok = true;
    std::string track, presence;
    for (int f = 0; f < 9000 && place == 0; ++f) {
        m->run_frame(input(f));
        ev.clear();
        w.update(m->console().ram().data(), ev);
        if (w.position(0) >= 0) last = w.position(0) + 1;
        if (w.view().racing && w.view().truck[0].laps == 3) presence = nes::presence_text(w);
        for (const auto& e : ev) {
            ++count[int(e.kind)];
            if (e.kind == GameEventKind::RaceStart) track = nes::track_name(e.value) ? nes::track_name(e.value) : "?";
            if (e.kind == GameEventKind::Lap) laps_ok = laps_ok && e.value == ++laps;
            if (e.kind == GameEventKind::RaceResult) {
                place = e.value;
                money = w.view().truck[0].money;
                end = f;
            }
        }
    }
    const auto n = [&](GameEventKind k) { return count[int(k)]; };
    const bool ok = demo_ok && track == "Fandango" && laps_ok && laps >= 3 && place >= 1 && place <= 4 && place == last && money >= 70000 &&
                    n(GameEventKind::RaceStart) == 1 && n(GameEventKind::RaceResult) == 1;
    std::printf("Events, NES: the demo %s; a race on %s: %d laps, %d nitros, %d long jumps, %d walls, %d bumps, place %d at frame %d "
                "(last seen running %d), $%d; \"%s\": %s\n",
                demo_ok ? "reports nothing" : "REPORTS SOMETHING", track.c_str(), laps, n(GameEventKind::Nitro), n(GameEventKind::Landing),
                n(GameEventKind::WallHit), n(GameEventKind::Bump), place, end, last, money, presence.c_str(), ok ? "as expected" : "WRONG");
    return ok;
}

static bool snes_other_region_check(const snes::Cartridge& usa) {
    snes::Cartridge c = usa;
    const int at = 0xe0b4;  // filler bytes
    move_table(c.rom, 0, 0x8216, snes::ram::kRaceTableSize, at, {0xbd, 0xb9, 0xbf});
    c.rom[0x7fd9] = c.header.region = 2;
    c.checked = false;
    c.folder = "snes-europe";
    snes::SnesMachine m(c);
    std::vector<float> sound;
    for (int f = 0; f < 500; ++f) m.run_frame(MachineInputs{});
    m.drain_audio(sound);
    const double per_second = double(sound.size()) / 2 / 500 * m.frame_rate_hz();
    bool ok = m.map_known() && m.console().pal() && std::abs(m.frame_rate_hz() - 50.007) < 0.001 &&
              std::abs(per_second - 48000) < 100;
    std::printf("SNES at 50 Hz (a stand-in for Europe's: list of races moved to %04X): %.3f frames and %.0f samples a second, map %s\n",
                at, m.frame_rate_hz(), per_second, m.map_known() ? "found" : "NOT FOUND");
    ok = snes_time_trial_check(c) && ok;
    ok = netplay_machine_check("SNES at 50 Hz", [&] { return std::make_unique<snes::SnesMachine>(c); }, 600, 2) && ok;
    // A cartridge that keeps the laps elsewhere: it says it doesn't know, rather than misread.
    auto odd = usa;
    int patched = 0;
    for (std::size_t i = 0; i + 2 < odd.rom.size(); ++i)
        if ((odd.rom[i + 1] | odd.rom[i + 2] << 8) == snes::ram::kLap && (odd.rom[i] == 0xbd || odd.rom[i] == 0xfe || odd.rom[i] == 0x9d || odd.rom[i] == 0xb9 || odd.rom[i] == 0xad || odd.rom[i] == 0xdd)) {
            odd.rom[i + 1] ^= 0x04;
            ++patched;
        }
    const bool refused = patched > 0 && !snes::SnesMachine(odd).map_known();
    std::printf("SNES with its laps kept elsewhere (%d places changed): %s\n", patched, refused ? "noticed" : "NOT NOTICED");
    return ok && refused;
}

// As snes_other_region_check.
static bool nes_other_region_check(const nes::Cartridge& usa, MachineInputs (*input)(int)) {
    nes::Cartridge c = usa;
    c.pal = true;
    c.checked = false;
    c.folder = "nes-europe";
    nes::NesMachine m(c);
    std::vector<float> sound;
    for (int f = 0; f < 500; ++f) m.run_frame(MachineInputs{});
    m.drain_audio(sound);
    const double per_second = double(sound.size()) / 500 * m.frame_rate_hz();
    // The list of races somewhere else: only found, not played, as this cartridge has no room
    // to spare and it lands on something else.
    nes::Cartridge moved = c;
    move_table(moved.prg, moved.prg.size() - 0x8000, 0xfb69, nes::ram::kRaceTableSize, 0xcaa8, {0xbd, 0xb9, 0xbe, 0xbc});
    const bool found = nes::NesMachine(moved).trial_known();
    bool ok = found && m.map_known() && m.trial_known() && m.console().pal() && std::abs(m.frame_rate_hz() - 50.007) < 0.001 &&
              std::abs(per_second - 48000) < 100;
    std::printf("NES at 50 Hz (a stand-in for Europe's): %.3f frames and %.0f samples a second, map %s, list of races %s when moved\n",
                m.frame_rate_hz(), per_second, m.map_known() && m.trial_known() ? "found" : "NOT FOUND", found ? "found" : "NOT FOUND");
    ok = nes_recompiled_check(c, input, 3000) && ok;
    ok = nes_time_trial_check(c) && ok;
    ok = netplay_machine_check("NES at 50 Hz", [&] { return std::make_unique<nes::NesMachine>(c); }, 600, 4) && ok;
    auto odd = usa;
    int patched = 0;
    for (std::size_t i = 0; i + 2 < odd.prg.size(); ++i)
        if ((odd.prg[i + 1] | odd.prg[i + 2] << 8) == nes::ram::kTrack && (odd.prg[i] == 0xad || odd.prg[i] == 0xae || odd.prg[i] == 0xac || odd.prg[i] == 0x8d)) {
            odd.prg[i + 1] ^= 0x04;
            ++patched;
        }
    const bool refused = patched > 0 && !nes::NesMachine(odd).map_known();
    std::printf("NES with its track kept elsewhere (%d places changed): %s\n", patched, refused ? "noticed" : "NOT NOTICED");
    return ok && refused;
}

static int nes_dump_check(const std::filesystem::path& file, const std::filesystem::path& shots = {}) {
    nes::Cartridge c;
    std::string err;
    if (!nes::load_cart(file, &c, &err)) {
        std::printf("NES dump: %s\n", err.c_str());
        return 1;
    }
    std::printf("NES dump: %s (%s), %u KB, board %d.%d, reset %04X NMI %04X IRQ %04X\n",
                c.name.empty() ? "not a known Super Off Road" : c.name.c_str(), c.source.c_str(), c.header.prg_kb,
                c.header.mapper, c.header.submapper, c.header.reset, c.header.nmi, c.header.irq);
    if (c.id != nes::CartId::Known) return 1;
    struct Press { int frame, held; bool start, gas, nitro; int x, y; };
    static constexpr Press kPresses[] = {
        {500, 6, true, false, false, 0, 0}, {620, 6, true, false, false, 0, 0},      // Start: one player
        {780, 10, false, true, false, 0, 0}, {850, 120, false, false, false, 0, 1},  // a name
        {1000, 10, false, true, false, 0, 0}, {1200, 10, false, true, false, 0, 0}, {1350, 10, false, true, false, 0, 0},
        {1500, 120, false, false, false, 0, 1}, {1640, 40, false, false, false, 1, 0},  // down to FINISH
        {1700, 10, false, true, false, 0, 0}, {1900, 10, false, true, false, 0, 0}, {2100, 10, false, true, false, 0, 0},
        {2640, 360, false, true, false, 0, 0}, {2700, 10, false, true, true, 0, 0},  // gas, and a nitro
    };
    auto input = [](int f) {
        MachineInputs in;
        for (const auto& p : kPresses)
            if (f >= p.frame && f < p.frame + p.held) {
                in.coin[0] = in.coin[0] || p.start;
                if (p.gas) in.player[0].pedal = 255;
                in.player[0].nitro = in.player[0].nitro || p.nitro;
                if (p.x) in.player[0].steer = std::int8_t(p.x);
                if (p.y) in.player[0].vertical = std::int8_t(p.y);
            }
        return in;
    };
    auto m = std::make_unique<nes::NesMachine>(c);
    std::vector<float> sound;
    std::vector<std::int16_t> pcm;
    int wrong = 0;
    double ms = 0;
    for (int f = 0; f < 3000; ++f) {
        const auto t0 = std::chrono::steady_clock::now();
        m->run_frame(input(f));
        ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        sound.clear();
        m->drain_audio(sound);
        for (const float v : sound) {
            pcm.push_back(std::int16_t(v * 32767));
            pcm.push_back(std::int16_t(v * 32767));
        }
        const bool title = m->attract_mode(), racing = nes::RaceView::read(m->console().ram().data(), m->screens()).racing;
        if ((f > 10 && f < 500 && !title) || (f > 560 && title) || (f > 2600 && !racing) || (f < 2500 && racing)) {
            if (!wrong++) std::printf("  first wrong at frame %d: title %d, racing %d\n", f, title, racing);
        }
        if (!shots.empty() && f % 100 == 99)
            write_bmp(shots / ("nes" + std::to_string(f + 1) + ".bmp"), m->frame().xrgb.data(), 256, 240);
    }
    int peak = 0;
    for (const auto v : pcm) peak = std::max(peak, std::abs(int(v)));
    const int nitros = m->console().ram()[nes::ram::kTruck + nes::ram::kNitro];
    std::printf("From the title into a race: %s; %d nitros left of 25; sound peak %d; %.2f ms a frame\n",
                wrong ? "WRONG" : "as expected", nitros, peak, ms / 3000);
    if (!shots.empty()) write_wav(shots / "nes.wav", pcm, Machine::kAudioRate);
    const bool recompiled = nes_recompiled_check(c, input, 3000);
    const bool events = nes_events_check(c, input);
    const bool split = nes_sound_split_check(c, input) && state_nes_tests(c) == 0;
    const bool hd = console_hd_check<nes::NesMachine>("NES", c, input) && nes_scene_sprites_check(c, input);
    const bool trial = nes_time_trial_check(c);
    const bool region = !c.ranked || nes_other_region_check(c, input);  // made from the USA dump
    const bool state = save_state_check(*m, 0, 1200);
    std::printf("Save state check, NES (20 s of racing): %s\n", state ? "identical" : "DIFFERENT");
    const bool net_ok = netplay_machine_check("NES", [&] { return std::make_unique<nes::NesMachine>(c); }, 600, 4);
    return wrong == 0 && nitros == 24 && peak > 3000 && recompiled && events && split && hd && trial && region && state && net_ok ? 0 : 1;
}

// This run's own temporary folder, so that two runs at once don't share files.
const std::filesystem::path& test_temp() {
    static const struct Dir {
        std::filesystem::path path = std::filesystem::temp_directory_path() / ("offroad-tests-" + std::to_string(std::random_device{}()));
        Dir() { std::filesystem::create_directories(path); }
        ~Dir() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } dir;
    return dir.path;
}

// A folder with somebody's whole collection: the game is found wherever its name comes in it.
static void test_game_files() {
    const auto dir = test_temp() / "collection";
    std::filesystem::create_directories(dir / "S" / "deep");
    auto touch = [](const std::filesystem::path& p) { std::ofstream(p) << "x"; };
    for (int i = 0; i < 900; ++i) touch(dir / ("A Game " + std::to_string(i) + ".sfc"));
    touch(dir / "readme.txt");
    FolderScan scan;
    CHECK(game_files_in(dir, 0, &scan).size() == 500 && scan.found == 900 && scan.skipped == 400);  // none by its name
    touch(dir / "Super Off Road (USA).zip");
    touch(dir / "S" / "deep" / "Super Off-Road.nes");
    touch(dir / "S" / "Something Else.sfc");
    CHECK(game_files_in(dir, 0, &scan).size() == 1 && scan.found == 901);
    CHECK(game_files_in(dir, 3, &scan).size() == 2 && scan.found == 903 && scan.skipped == 901);
    CHECK(game_files_in(dir / "S", 3).size() == 2);  // a small one: the folder's own files whatever their names
    CHECK(game_files_in(dir / "nowhere", 3, &scan).empty() && scan.found == 0);
    // The log's lines hold no address or file name.
    Settings s;
    s.net_address = "203.0.113.9:47800";
    s.romset = "C:/Users/Somebody/offroad.zip";
    std::string all;
    for (const auto& line : settings_summary(s)) all += line + "\n";
    CHECK(all.find("203.0") == std::string::npos && all.find("Somebody") == std::string::npos);
    CHECK(all.find("nitro=a") != std::string::npos && all.find("gas=righttrigger") != std::string::npos);
}

int main(int argc, char** argv) {
    if ((argc == 3 || argc == 4) && std::string(argv[1]) == "--nes") {
        auto path = [&](int i) { return std::filesystem::path(std::u8string(argv[i], argv[i] + std::strlen(argv[i]))); };
        return nes_dump_check(path(2), argc == 4 ? path(3) : std::filesystem::path());
    }
    if (argc == 2 && std::string(argv[1]) == "--net") return net_unit_tests() ? 1 : 0;
    if (argc == 4 && std::string(argv[1]) == "--w65816-tests" && std::string(argv[3]) == "recompiled")
        return w65816_suite(std::filesystem::path(std::u8string(argv[2], argv[2] + std::strlen(argv[2]))), true);
    if (argc == 3 && std::string(argv[1]) == "--w65816-tests")
        return w65816_suite(std::filesystem::path(std::u8string(argv[2], argv[2] + std::strlen(argv[2]))), false);
    if ((argc == 3 || argc == 4) && std::string(argv[1]) == "--snes") {
        const std::filesystem::path file(std::u8string(argv[2], argv[2] + std::strlen(argv[2])));
        const int rc = snes_dump_check(file, argc == 4 ? std::filesystem::path(std::u8string(argv[3], argv[3] + std::strlen(argv[3])))
                                                       : std::filesystem::path());
        if (rc != 0) return rc;
        snes::Cartridge c;
        std::string err;
        if (!snes::load_cart(file, &c, &err)) return 1;
        const bool hd_ok = snes_hd_check(c);
        const bool net_ok = netplay_machine_check("SNES", [&] { return std::make_unique<snes::SnesMachine>(c); }, 600, 2);
        const bool trial_ok = snes_time_trial_check(c) && snes_rivals_check(c);
        const bool split_ok = snes_sound_split_check(c) && state_snes_tests(c) == 0;
        const bool region_ok = !c.ranked || snes_other_region_check(c);  // made from the USA dump
        return hd_ok && net_ok && trial_ok && split_ok && region_ok ? 0 : 1;
    }
    if (argc == 3 && std::string(argv[1]) == "--romset") {
        Romset r;
        auto rep = load_romset(std::filesystem::path(std::u8string(argv[2], argv[2] + std::strlen(argv[2]))), &r);
        std::printf("%s", rep.details().c_str());
        if (!rep.ok()) return 1;
        if (boot_check(r) != 0) return 1;
        leland::OffroadMachine m(r);
        const bool ok = save_state_check(m, 900, 1200);
        std::printf("Save state check (coin, start, 20 s of racing): %s\n", ok ? "identical" : "DIFFERENT");
        const bool rc_ok = recomp_check(r, 7200);
        const bool ev_ok = (int(game_events_check(r)) & int(time_trial_check(r)) & int(ghost_check(r)) & int(custom_track_check(r)) & int(wall_check(r))) != 0;
        const bool lookup_ok = romset_lookup_check(std::filesystem::path(std::u8string(argv[2], argv[2] + std::strlen(argv[2]))), r.version);
        const bool hd_ok = hd_pack_check(r) && sprite_list_check(r) && track_view_check(r);
        const bool net_ok = netplay_romset_check(r);
        const bool split_ok = arcade_sound_split_check(r) && state_romset_tests(r) == 0;
        return ok && rc_ok && ev_ok && lookup_ok && hd_ok && net_ok && split_ok ? 0 : 1;
    }
    test_sha1();
    test_crc32();
    test_code_marks();
    test_timing();
    test_sim_clock_long_run();
    test_sim_clock_display_rates();
    test_sim_clock_stall_and_speed();
    test_sim_clock_snes_rate();
    test_romset_table();
    test_romset_missing_source();
    test_bgr233();
    test_machine_runs();
    test_settings_roundtrip();
    test_image_ops();
    test_step_repeat();
    test_audio_post();
    test_z80_timing();
    test_args();
    test_bindings();
    test_wheel();
    test_symbols();
    test_hd_art();
    test_custom_track();
    test_launcher_saves();
    test_pad_pointer();
    test_pad_slide();
    test_pad_keys();
    test_track_hd();
    test_track_editor();
    test_snes_cart();
    test_w65816_cycles();
    test_w65816_arithmetic();
    test_w65816_modes();
    test_w65816_control();
    test_spc700();
    test_snes_machine();
    test_snes_apu();
    test_snes_as_machine();
    test_w65816_recompiled();
    test_snes_ppu();
    test_snes_hdma();
    test_z80_next_is_io();
    test_z80_interrupts();
    test_game_files();
    test_z80_decode();
    test_codemap();
    test_tcc_semantics();
    test_touch_layout();
    test_touch_pad();
    test_translator();
    test_eeprom();
    test_pit8254();
    test_mixer();
    test_leland_blank_romset();
    test_leland_save_state();
    test_rewind_buffer();
    test_menu_jump();
    test_netplay();
    test_patches();
    test_mod_folders();
    test_mod_sources();
    test_best_times();
    test_game_watcher();
    test_hd_board();
    test_hd_scenes();
    test_hd_screens();
    test_snes_watcher();
    test_leland_recompiled_blank();
    g_failures += nes_unit_tests();
    g_failures += input_unit_tests();
    g_failures += net_unit_tests();
    g_failures += hd_unit_tests();
    g_failures += state_unit_tests();
    if (g_failures == 0) std::printf("All tests passed\n");
    return g_failures == 0 ? 0 : 1;
}
