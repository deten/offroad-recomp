// Unit tests. They never need game files; pass --romset <path> to also verify a real romset.
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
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
#include "machine/leland/eeprom_93c46.h"
#include "machine/leland/pit8254.h"
#include "machine/leland/offroad_machine.h"
#include "machine/leland/offroad_ram.h"
#include "machine/test_machine.h"
#include "present/image_ops.h"
#include "input/step_repeat.h"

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
    const auto file = std::filesystem::temp_directory_path() / "offroad-recomp-test-config.ini";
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
    a.audio_device = "Speakers (USB Audio)";
    a.enhanced.gamma = 130;
    a.colour_filter = ColourFilter::Deutan;
    a.mouse_steer = true;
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
    CHECK(b.audio_device == "Speakers (USB Audio)" && b.enhanced.gamma == 130 && b.colour_filter == ColourFilter::Deutan);
    CHECK(b.mouse_steer && b.keys == a.keys && b.pad_buttons == a.pad_buttons);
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

static void test_bindings() {
    // The defaults are the controls the game always had.
    const auto keys = default_keys();
    CHECK(parse_keys(keys[std::size_t(Bind::Gas)]) == (std::vector<SDL_Scancode>{SDL_SCANCODE_UP, SDL_SCANCODE_Z}));
    CHECK(parse_keys(keys[std::size_t(Bind::Nitro)]).size() == 3);
    CHECK(keys_label("Space,X,Left Ctrl") == "Space, X or Left Ctrl" && keys_label("") == "None");
    CHECK(parse_keys("Up, Nonsense ,Z").size() == 2);
    const auto pads = default_pad_buttons();
    const PadBinding gas = parse_pad(pads[std::size_t(Bind::Gas)]);
    CHECK(gas.valid && gas.trigger && gas.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    const PadBinding nitro = parse_pad(pads[std::size_t(Bind::Nitro)]);
    CHECK(nitro.valid && !nitro.trigger && nitro.button == SDL_GAMEPAD_BUTTON_SOUTH);
    CHECK(!parse_pad("").valid && !parse_pad("nonsense").valid);
    // Labels follow the controller family.
    CHECK(pad_label("righttrigger", SDL_GAMEPAD_TYPE_XBOXONE) == "RT" && pad_label("righttrigger", SDL_GAMEPAD_TYPE_PS5) == "R2");
    CHECK(pad_label("a", SDL_GAMEPAD_TYPE_PS4) == "Cross" && pad_label("back", SDL_GAMEPAD_TYPE_PS5) == "Create");
    CHECK(pad_label("leftshoulder", SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO) == "L");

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

// Game events from RAM, on hand-made RAM: a race starts, a player laps, uses nitro and
// finishes; the same in attract mode (a demo race) reports nothing.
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
    m[R::kTrackA] = 104; m[R::kTrackB] = 178;
    w.update(m.data(), ev);
    CHECK(ev.size() == 1 && ev[0].kind == leland::GameEventKind::RaceStart && ev[0].value == 1);
    CHECK(std::string(leland::track_name(ev[0].value)) == "Huevos Grande");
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
    leland::GameWatcher w;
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
    const std::string want = "0:-1:0 2:0:19 2:0:18 2:0:17 1:0:1 3:0:4 ";
    const bool ok = got == want && landings >= 3 && walls >= 1;
    std::printf("Game events (race start, nitros, a lap, %d landings, %d walls, %d bumps, result): %s\n", landings, walls, bumps,
                ok ? "as expected" : ("DIFFERENT: " + got).c_str());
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
static bool romset_lookup_check(const std::filesystem::path& zip) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path() / "offroad-romset-lookup";
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "offroad3", ec);
    fs::copy_file(zip, dir / "offroad.zip", ec);
    fs::copy_file(zip, dir / "my game.zip", ec);
    bool ok = !ec;
    Romset r;
    auto rep = load_romset(dir / "my game.zip", &r);
    ok = ok && rep.ok() && rep.version == GameVersion::Rev4 && r.version == GameVersion::Rev4 &&
         rep.available.size() == 1 && rep.unexpected_files.empty();
    rep = load_romset(dir / "offroad3", &r);  // rev 3 asked for by name, only rev 4 present
    ok = ok && rep.ok() && rep.version == GameVersion::Rev4;
    rep = load_romset(dir / "offroad.zip", &r, GameVersion::TrackPak);
    ok = ok && rep.ok() && rep.version == GameVersion::Rev4;
    fs::remove(dir / "offroad.zip", ec);
    rep = load_romset(dir / "offroad3", &r);  // nothing left to find
    ok = ok && !rep.ok() && rep.opened;
    fs::remove_all(dir, ec);
    std::printf("Romset lookup (renamed zip, clone folder, sibling zips): %s\n", ok ? "as expected" : "WRONG");
    return ok;
}

int main(int argc, char** argv) {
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
        const bool ev_ok = game_events_check(r);
        const bool lookup_ok = romset_lookup_check(std::filesystem::path(std::u8string(argv[2], argv[2] + std::strlen(argv[2]))));
        return ok && rc_ok && ev_ok && lookup_ok ? 0 : 1;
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
    test_image_ops();
    test_step_repeat();
    test_audio_post();
    test_z80_timing();
    test_args();
    test_bindings();
    test_z80_next_is_io();
    test_z80_interrupts();
    test_z80_decode();
    test_codemap();
    test_tcc_semantics();
    test_translator();
    test_eeprom();
    test_pit8254();
    test_mixer();
    test_leland_blank_romset();
    test_leland_save_state();
    test_rewind_buffer();
    test_game_watcher();
    test_leland_recompiled_blank();
    if (g_failures == 0) std::printf("All tests passed\n");
    return g_failures == 0 ? 0 : 1;
}
