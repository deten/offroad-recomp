// Save states: any the machines are given, whole or spoiled, must be loaded or refused without
// harm; sound with run-ahead; the arcade's records across a load; and code compiled while a
// custom track is in the ROM. The first set needs no game files; the others run the same on a dump.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "core/romset.h"
#include "core/state_io.h"
#include "machine/leland/offroad_machine.h"
#include "machine/nes/nes_machine.h"
#include "machine/snes/snes_machine.h"
#include "recomp/runtime.h"
#include "recomp/tcc.h"
#include "track/custom_track.h"

const std::filesystem::path& test_temp();  // in test_main.cpp

using namespace offroad;

static int failures = 0;
#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            ++failures;                                                  \
        }                                                                \
    } while (0)

namespace {

using State = std::vector<std::uint8_t>;
using Make = std::function<std::unique_ptr<Machine>()>;

State state_of(Machine& m) {
    State s;
    m.save_state(s);
    return s;
}

// Coins, start and driving at random, held for a few frames each.
MachineInputs play(int f, std::mt19937& rng, MachineInputs in) {
    if (f % 12) return in;
    for (int p = 0; p < 3; ++p) {
        in.player[p].pedal = rng() % 4 ? 255 : 0;
        in.player[p].nitro = rng() % 6 == 0;
        in.player[p].steer = std::int8_t(int(rng() % 3) - 1);
        in.player[p].vertical = std::int8_t(int(rng() % 3) - 1);
        in.player[p].dial_counts = float(in.player[p].steer) * 1.5f;
        in.coin[p] = rng() % 30 == 0;
    }
    return in;
}

std::size_t after_tag(const State& s, std::uint32_t tag) {
    for (std::size_t i = 0; i + 4 <= s.size(); ++i)
        if (std::memcmp(&s[i], &tag, 4) == 0) return i + 4;
    return s.size();
}

// Where the values that aren't plain memory are, a [from, to) range each.
using Ranges = std::vector<std::pair<std::size_t, std::size_t>>;
Ranges arcade_fields(const State& s) {
    const std::size_t m = after_tag(s, state_tag("MAIN")), c = after_tag(s, state_tag("CPUS")), e = after_tag(s, state_tag("DEVS"));
    return {{m + 0x16400, m + 0x16400 + 120}, {c, e - 4}, {e, s.size()}};
}
Ranges snes_fields(const State& s) {
    const std::size_t p = after_tag(s, state_tag("PPU1")), a = after_tag(s, 0x41505531);
    return {{48, 80}, {p - 400, p}, {p + 0x10000, p + 0x10000 + 1400}, {a + 0x10000, s.size()}};
}
Ranges nes_fields(const State& s) {
    const std::size_t p = after_tag(s, state_tag("NPPU")), a = after_tag(s, state_tag("NAPU")), b = after_tag(s, state_tag("NBUS"));
    return {{48, p}, {p + 0x2800, a}, {a, b}, {b + 0x800, s.size()}};
}

// Real states of a machine, each with a few values changed: every one is loaded and run, or
// refused with the machine as it was, and no frame takes long.
void test_spoiled(const char* name, const Make& make, Ranges (*fields)(const State&), int warmup, int count) {
    std::mt19937 rng(1989);
    auto src = make(), m = make();
    MachineInputs in;
    std::vector<float> sound;
    std::vector<State> states;
    int real_refused = 0;
    for (int f = 0; f < warmup; ++f) {
        in = play(f, rng, in);
        src->run_frame(in);
        sound.clear();
        src->drain_audio(sound);
        if (f % 7) continue;
        const State s = state_of(*src);
        real_refused += !m->load_state(s.data(), s.size()) || state_of(*m) != s;
        if (f % (warmup / 20 / 7 * 7 + 7) == 0) states.push_back(s);
    }
    static constexpr std::uint64_t kValues[] = {0, 1, 2, 7, 0x10, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0x8000, 0xffff, 0x10000, 0x7fffffff,
                                                0x80000000, 0xffffffff, 0x7fc00000, std::uint64_t(1) << 40, 0x7fffffffffffffff, ~std::uint64_t(0)};
    int loaded = 0, moved = 0;
    double worst = 0;
    for (int n = 0; n < count; ++n) {
        State s = states[rng() % states.size()];
        const Ranges at = fields(s);
        for (int k = 1 + int(rng() % 3); k; --k) {
            const auto& r = at[rng() % at.size()];
            const std::size_t i = r.first + rng() % (r.second - r.first), width = std::min<std::size_t>(std::size_t(1) << rng() % 4, s.size() - i);
            const std::uint64_t v = rng() % 3 ? kValues[rng() % std::size(kValues)] : std::uint64_t(rng()) << 32 | rng();
            if (rng() % 4) std::memcpy(&s[i], &v, width);
            else s[i] ^= std::uint8_t(1u << rng() % 8);
        }
        const State before = n % 4 ? State() : state_of(*m);
        if (!m->load_state(s.data(), s.size())) {
            moved += n % 4 == 0 && state_of(*m) != before;
            continue;
        }
        ++loaded;
        for (int f = 0; f < 3; ++f) {
            const auto t = std::chrono::steady_clock::now();
            m->run_frame(in);
            worst = std::max(worst, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count());
            sound.clear();
            m->drain_audio(sound);
        }
    }
    const bool ok = real_refused == 0 && moved == 0 && loaded > 0 && loaded < count && worst < 1500;
    std::printf("Spoiled states, %s: %d of %d loaded, slowest frame %.1f ms, %d refusals left a mark, %d real states refused: %s\n", name,
                loaded, count, worst, moved, real_refused, ok ? "as expected" : "WRONG");
    CHECK(ok);
}

// Run-ahead saves, plays frames nobody hears and loads: what is heard must be the same, with
// the music and effects at their own volumes too. And a load drops the sound from before it.
void test_run_ahead(const char* name, const Make& make, int frames) {
    int differ = 0, stale = 0;
    for (const bool split : {false, true}) {
        auto plain = make(), ahead = make();
        std::mt19937 rng(5);
        MachineInputs in;
        std::vector<float> a, b, unheard;
        for (int f = 0; f < frames; ++f) {
            in = play(f, rng, in);
            for (Machine* m : {plain.get(), ahead.get()}) {
                if (split) m->set_sound_mix(0.3f, 0.8f);
                m->run_frame(in);
            }
            const State s = state_of(*ahead);
            a.clear();
            b.clear();
            plain->drain_audio(a);
            ahead->drain_audio(b);
            for (int k = 0; k <= f % 3; ++k) ahead->run_frame(in);
            unheard.clear();
            if (f % 2) ahead->drain_audio(unheard);
            ahead->load_state(s.data(), s.size());
            unheard.clear();
            ahead->drain_audio(unheard);
            stale += !unheard.empty();
            differ += a != b;
        }
    }
    const bool ok = differ == 0 && stale == 0;
    std::printf("Sound with run-ahead, %s: %d frames of %d differ, %d loads left old sound: %s\n", name, differ, frames * 2, stale, ok ? "as expected" : "WRONG");
    CHECK(ok);
}

// --- made-up games ---------------------------------------------------------------------------

snes::Cartridge snes_program() {
    snes::Cartridge c;
    c.rom.assign(0x8000, 0xea);
    auto put = [&](int at, std::initializer_list<int> bytes) {
        for (int v : bytes) c.rom[std::size_t(at++ - 0x8000)] = std::uint8_t(v);
    };
    put(0x8000, {0x18, 0xfb, 0xe2, 0x30, 0xa2, 0xff, 0x9a,                   // CLC; XCE; SEP #$30; stack
                 0xa9, 0x00, 0x8d, 0x00, 0x43, 0xa9, 0x18, 0x8d, 0x01, 0x43,  // DMA 0: A to $2118
                 0xa9, 0x90, 0x8d, 0x03, 0x43, 0xa9, 0x40, 0x8d, 0x05, 0x43,  // from $9000, 64 bytes
                 0xa9, 0x01, 0x8d, 0x0b, 0x42,
                 0xa9, 0x40, 0x8d, 0x10, 0x43, 0xa9, 0x32, 0x8d, 0x11, 0x43,  // HDMA 1, indirect, to $2132
                 0xa9, 0x91, 0x8d, 0x13, 0x43, 0xa9, 0x02, 0x8d, 0x0c, 0x42,
                 0xa9, 0x0f, 0x8d, 0x00, 0x21, 0xa9, 0x81, 0x8d, 0x00, 0x42,  // screen on; NMI and pads on
                 0xe6, 0x20, 0x8d, 0x40, 0x21, 0x80, 0xf9});                  // loop: INC $20; STA $2140; BRA loop
    put(0x9100, {0x10, 0x00, 0x90, 0x90, 0x00, 0x90, 0x00});                  // the HDMA's table
    put(0xa000, {0xe6, 0x10, 0xad, 0x19, 0x42, 0x18, 0x65, 0x12, 0x85, 0x12, 0x40});
    put(0xffea, {0x00, 0xa0});
    put(0xfffc, {0x00, 0x80});
    return c;
}

nes::Cartridge nes_program() {
    std::vector<std::uint8_t> b(16 + 0x20000 / 4 * 4, 0xea);
    const std::uint8_t head[16] = {'N', 'E', 'S', 0x1a, 8, 0, 0x70, 0};  // AxROM, 128 KB
    std::copy(std::begin(head), std::end(head), b.begin());
    for (int bank = 0; bank < 4; ++bank) {
        auto put = [&](int at, std::initializer_list<int> bytes) {
            for (int v : bytes) b[std::size_t(16 + bank * 0x8000 + at++ - 0x8000)] = std::uint8_t(v);
        };
        put(0x8000, {0x78, 0xa2, 0xff, 0x9a, 0xa9, 0x1f, 0x8d, 0x15, 0x40,                  // SEI; stack; every channel on
                     0xa9, 0xbf, 0x8d, 0x00, 0x40, 0xa9, 0x40, 0x8d, 0x02, 0x40, 0xa9, 0x08, 0x8d, 0x03, 0x40,
                     0xa9, 0x3f, 0x8d, 0x0c, 0x40, 0xa9, 0x05, 0x8d, 0x0e, 0x40, 0x8d, 0x0f, 0x40,
                     0xa9, 0x90, 0x8d, 0x00, 0x20, 0xa9, 0x1e, 0x8d, 0x01, 0x20,            // NMI and the picture on
                     0xe6, 0x30, 0x4c, 0x2b, 0x80});                                        // loop: INC $30; JMP loop
        put(0x9100, {0x48, 0xe6, 0x10, 0xa5, 0x10, 0x8d, 0x02, 0x40, 0xa9, 0x02, 0x8d, 0x14, 0x40, 0x68, 0x40});
        put(0xfffa, {0x00, 0x91, 0x00, 0x80, 0x00, 0x91});
    }
    nes::Cartridge c;
    std::string err;
    CHECK(nes::parse_cart(b, &c, &err));
    return c;
}

// Every ROM full of noise, so that the processors run into all sorts of code.
Romset noise_romset() {
    Romset r = Romset::blank();
    std::mt19937 rng(7);
    for (const Region g : {Region::Master, Region::Slave, Region::AudioCpu, Region::BgGfx, Region::BgProm})
        for (std::uint8_t& v : r.region(g)) v = std::uint8_t(rng());
    return r;
}

// --- states ----------------------------------------------------------------------------------

// A refusal says nothing to the disk either, and what the older versions wrote still loads.
void test_refusals() {
    const std::filesystem::path dir = test_temp() / "refusals";
    std::filesystem::create_directories(dir);
    leland::OffroadMachine m(Romset::blank());
    m.run_frame({});
    State s = state_of(m);
    m.save_nvram(dir);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);
    s[after_tag(s, state_tag("DEVS")) + 128] = 0x77;  // no such step of the EEPROM's
    CHECK(!m.load_state(s.data(), s.size()));
    m.save_nvram(dir);
    CHECK(std::filesystem::is_empty(dir));

    snes::SnesMachine sn(snes_program());
    std::vector<float> sound;
    for (int f = 0; f < 3; ++f) sn.run_frame({});
    sn.drain_audio(sound);
    State v1 = state_of(sn);
    v1.resize(v1.size() - 8);  // version 1 ended before the sound's change of rate
    v1[4] = 1;
    CHECK(sn.load_state(v1.data(), v1.size()));

    nes::NesMachine ne(nes_program());
    for (int f = 0; f < 3; ++f) ne.run_frame({});
    v1 = state_of(ne);
    v1.pop_back();  // and here before the channels' effects
    v1[4] = 1;
    CHECK(ne.load_state(v1.data(), v1.size()));
}

void test_records() {
    leland::OffroadMachine m(Romset::blank());
    using Load = Machine::SlotLoad;
    constexpr std::size_t kFirst = 0x2c, kSize = 99;
    auto records = [&](const char* first, const char* second) {
        std::vector<std::uint8_t> b(0x4000, 0);
        b[0] = 0xa5;
        b[1] = 0x5a;
        for (std::size_t r = 0; r < 165; ++r) std::memcpy(&b[kFirst + r * kSize + 2], "AAA\xff\0\0", 6);
        if (first) std::memcpy(&b[kFirst + 2], first, 3);
        if (second) std::memcpy(&b[kFirst + kSize + 2], second, 3);
        return b;
    };
    std::uint8_t cells[128], got[128];
    for (int i = 0; i < 128; ++i) cells[i] = std::uint8_t(i * 3);
    const auto old = records("BOB", nullptr), now = records("BOB", "SUE"), other = records("SUE", nullptr);
    m.run_frame({});
    m.load_battery(old.data(), old.size());
    m.poke_master(0xe03e, 0);  // a game, with Bob in it
    const State game = state_of(m);
    m.poke_master(0xe03e, 1);
    const State attract = state_of(m);

    m.load_battery(now.data(), now.size());
    m.load_eeprom(cells);
    CHECK(m.load_state_keeping_records(game.data(), game.size()) == Load::RecordsKept);
    m.save_eeprom(got);
    CHECK(m.battery() == now && std::memcmp(cells, got, 128) == 0);
    bool copied = true;  // the game's own copy: each word inverted, low byte first
    for (std::size_t i = 0; i < 128; ++i) copied = copied && m.master_ram()[0x900 + i] == std::uint8_t(~cells[i ^ 1]);
    CHECK(copied);

    m.load_battery(other.data(), other.size());  // Bob's place is Sue's now
    CHECK(m.load_state_keeping_records(game.data(), game.size()) == Load::StateRecords && m.battery() == old);
    m.load_battery(other.data(), other.size());
    CHECK(m.load_state_keeping_records(attract.data(), attract.size()) == Load::RecordsKept && m.battery() == other);
    CHECK(m.load_state_keeping_records(attract.data(), attract.size() / 2) == Load::Refused && m.battery() == other);
    CHECK(m.load_state(game.data(), game.size()) && m.battery() == old);  // rewind's takes everything
}

// --- recompiled code and custom tracks -------------------------------------------------------

struct Pair {  // the same machine on recompiled code and on the interpreter
    leland::OffroadMachine fast, plain;
    std::unique_ptr<recomp::Runtime> rt[2];
    recomp::Compiler& cc;
    std::string entries[2];
    Pair(const Romset& r, recomp::Compiler& c) : fast(r), plain(r), cc(c) {}
    ~Pair() {
        for (int n = 0; n < 2; ++n) fast.set_runtime(n, nullptr);
    }
    void track(const std::shared_ptr<track::BuiltTrack>& t) { CHECK(fast.set_custom_track(t) && plain.set_custom_track(t)); }
    // As the app does it: made here, built on another thread while `meanwhile` runs, then used.
    void build(const std::function<void()>& meanwhile = {}) {
        std::unique_ptr<recomp::Runtime> next[2];
        for (int n = 0; n < 2; ++n) {
            if (rt[n]) entries[n] = rt[n]->entries_text();
            next[n] = std::make_unique<recomp::Runtime>(fast.code_layout(n));
        }
        bool ok = false;
        std::thread work([&] {
            std::string err;
            ok = next[0]->build(cc, entries[0], &err) && next[1]->build(cc, entries[1], &err);
        });
        if (meanwhile) meanwhile();
        work.join();
        CHECK(ok);
        for (int n = 0; n < 2; ++n) {
            fast.set_runtime(n, next[n].get());
            rt[n] = std::move(next[n]);
        }
    }
    bool same(const std::function<MachineInputs(int)>& input, int frames, const std::function<void(leland::OffroadMachine&)>& each = {}) {
        std::vector<float> a, b;
        for (int f = 0; f < frames; ++f) {
            for (leland::OffroadMachine* m : {&fast, &plain}) {
                m->run_frame(input(f));
                if (each) each(*m);
            }
            a.clear();
            b.clear();
            fast.drain_audio(a);
            plain.drain_audio(b);
            if (a != b || fast.frame().pens != plain.frame().pens) return false;
        }
        return state_of(fast) == state_of(plain);
    }
};

// A game of one loop that counts in C, and a made-up track that has it count in A and B too.
void test_track_code() {
    recomp::Compiler cc;
    if (!cc.load()) {
        CHECK(false);
        return;
    }
    Romset r = Romset::blank();
    const std::uint8_t code[] = {0x00, 0x00, 0x00, 0x0c, 0x18, 0xfa};  // 0100: NOP; NOP; NOP; INC C; JR 0100
    const std::uint8_t start[] = {0xc3, 0x00, 0x01};                   // 0000: JP 0100
    std::copy(std::begin(code), std::end(code), r.region(Region::Master).begin() + 0x100);
    std::copy(std::begin(start), std::end(start), r.region(Region::Master).begin());
    auto t = std::make_shared<track::BuiltTrack>();
    t->patches = {{false, 0x100, {0x3c, 0x04, 0x3c}}};  // INC A; INC B; INC A
    t->code_bytes = {0x100, 0x101, 0x102};
    t->id = 0x1234;
    const auto none = [](int) { return MachineInputs{}; };
    for (int when = 0; when < 4; ++when) {  // the build before, with, as and after the track is there
        Pair p(r, cc);
        if (when == 1 || when == 3) p.track(t);
        if (when == 3) p.track(nullptr);
        p.build(when == 2 ? std::function<void()>([&] { for (int i = 0; i < 200; ++i) p.track(i % 2 ? nullptr : t); }) : nullptr);
        for (int i = 0; i < 4; ++i) {
            p.track(i % 2 ? nullptr : t);
            CHECK(p.same(none, 5));
        }
        const auto before = p.rt[0]->stats().compiled_calls;
        CHECK(p.same(none, 5) && p.rt[0]->stats().compiled_calls > before);
    }
}

} // namespace

int state_unit_tests() {
    const snes::Cartridge sc = snes_program();
    const nes::Cartridge nc = nes_program();
    const Romset noise = noise_romset();
    const Make arcade = [&] { return std::make_unique<leland::OffroadMachine>(noise); };
    const Make snes = [&] { return std::make_unique<snes::SnesMachine>(sc); };
    const Make nes = [&] { return std::make_unique<nes::NesMachine>(nc); };
    test_spoiled("arcade", arcade, arcade_fields, 150, 600);
    test_spoiled("SNES", snes, snes_fields, 150, 400);
    test_spoiled("NES", nes, nes_fields, 150, 1000);
    test_run_ahead("arcade", arcade, 60);
    test_run_ahead("SNES", snes, 60);
    test_run_ahead("NES", nes, 60);
    test_refusals();
    test_records();
    test_track_code();
    return failures;
}

int state_snes_tests(const snes::Cartridge& c) {
    const Make make = [&] { return std::make_unique<snes::SnesMachine>(c); };
    test_spoiled("SNES", make, snes_fields, 2400, 400);
    test_run_ahead("SNES", make, 1500);
    return failures;
}

int state_nes_tests(const nes::Cartridge& c) {
    const Make make = [&] { return std::make_unique<nes::NesMachine>(c); };
    test_spoiled("NES", make, nes_fields, 2400, 1000);
    test_run_ahead("NES", make, 2500);
    return failures;
}

namespace {

// The HD scenes draw a truck over the pixels that are its own: any the machine didn't give an
// owner would show as the game drew it. Counts them in races, and shows that a build with the
// lists as they are leaves next to none.
void test_truck_owners(const Romset& r) {
    leland::OffroadMachine m(r);
    if (!m.map()) return;
    m.record_tiles(true);
    std::mt19937 rng(3);
    MachineInputs in;
    std::vector<float> sound;
    std::vector<std::uint8_t> truck(std::size_t(FrameBuffer::kWidth) * FrameBuffer::kHeight, 0);  // the pen of a truck's pixel
    long owned = 0, left = 0;
    int races = 0;
    for (int f = 0; f < 12000; ++f) {
        in = play(f, rng, in);
        m.run_frame(in);
        sound.clear();
        m.drain_audio(sound);
        const std::uint8_t* ram = m.master_ram();
        const FrameBuffer& fb = m.frame();
        if ((ram[leland::ram::kStateRoutine] | ram[leland::ram::kStateRoutine + 1] << 8) != m.map()->race_routine || !fb.has_sprites) {
            std::fill(truck.begin(), truck.end(), std::uint8_t(0));
            continue;
        }
        ++races;
        for (std::size_t i = 0; i < truck.size(); ++i) {
            const int pen = fb.pens[i] >> 6, owner = fb.sprite_at[i];
            if (owner) {
                truck[i] = fb.sprites[std::size_t(owner - 1)].posed ? std::uint8_t(pen) : std::uint8_t(0);
                owned += truck[i] != 0;
            } else if (!pen || pen != truck[i]) {
                truck[i] = 0;
            } else {
                ++left;
            }
        }
    }
    const bool ok = races > 5000 && owned > 1000000 && left * 1000 < owned;
    std::printf("Trucks' pixels with no owner: %ld, of %ld, in %d frames of racing: %s\n", left, owned, races, ok ? "as expected" : "TOO MANY");
    CHECK(ok);
}

// A new game's records survive an older state, and the game goes on with them.
void test_records_in_game(const Romset& r) {
    leland::OffroadMachine m(r);
    if (!m.map()) return;
    std::mt19937 rng(3);
    MachineInputs in;
    std::vector<float> sound;
    std::vector<State> states;
    for (int f = 0; f < 16000; ++f) {
        in = play(f, rng, in);
        m.run_frame(in);
        sound.clear();
        m.drain_audio(sound);
        if (f % 997 == 400) states.push_back(state_of(m));
    }
    const std::vector<std::uint8_t> records = m.battery();
    const State now = state_of(m);
    std::uint8_t cells[128], got[128];
    m.save_eeprom(cells);
    int kept = 0, lost = 0, upset = 0;
    for (const State& s : states) {
        m.load_state(now.data(), now.size());
        if (m.load_state_keeping_records(s.data(), s.size()) != Machine::SlotLoad::RecordsKept) continue;
        ++kept;
        m.save_eeprom(got);
        lost += m.battery() != records || std::memcmp(cells, got, 128) != 0;
        // Switched off and on again, the game finds nothing to put right.
        leland::OffroadMachine again(r);
        again.load_battery(m.battery().data(), m.battery().size());
        again.load_eeprom(got);
        for (int f = 0; f < 400; ++f) again.run_frame({});
        again.save_eeprom(cells);
        upset += again.battery() != records || std::memcmp(cells, got, 128) != 0;
    }
    const bool ok = kept * 10 >= int(states.size()) * 8 && !lost && !upset;
    std::printf("Loading %zu older states: the records kept with %d, lost %d times, put right by the game %d times: %s\n", states.size(), kept, lost,
                upset, ok ? "as expected" : "WRONG");
    CHECK(ok);
}

// A race on a custom track and one on the game's own, with the code built while the other was in.
void test_track_code_in_game(const Romset& r) {
    recomp::Compiler cc;
    auto t = std::make_shared<track::BuiltTrack>();
    std::string why;
    if (r.version != GameVersion::Rev4 || !cc.load()) return;
    const std::vector<track::TrackDesc> all = track::samples();
    const auto wide = std::find_if(all.begin(), all.end(), [](const track::TrackDesc& d) { return d.world > track::kCells; });
    CHECK(wide != all.end() && track::build(*wide, *t, &why));
    const auto input = [](int f) {
        MachineInputs in;
        in.coin[0] = f >= 600 && f < 606;
        in.player[0].nitro = f >= 700 && f < 706;
        in.player[0].pedal = f > 760 ? 255 : 0;
        in.player[0].dial_counts = float(f / 40 % 3) - 1;
        return in;
    };
    Pair p(r, cc);
    double share[2] = {};
    auto race = [&](bool on) {
        p.track(on ? t : nullptr);
        for (leland::OffroadMachine* m : {&p.fast, &p.plain}) {
            m->begin_trial(track::kSlot);
            m->reset();
        }
        const auto was = p.rt[0]->stats();
        const std::uint64_t cycles = p.fast.master().cycles;
        const bool ok = p.same(input, 5000);
        const auto now = p.rt[0]->stats();
        share[on] = 1 - double(now.interpreted_steps - was.interpreted_steps) * 8 / double(p.fast.master().cycles - cycles);  // about 8 cycles each
        for (leland::OffroadMachine* m : {&p.fast, &p.plain}) m->end_trial();
        return ok;
    };
    p.build();
    bool ok = race(false) && race(true);  // what a race runs is met, and compiled below
    p.build();
    ok = ok && race(true) && race(false);   // built with the track on, which then comes off
    p.track(nullptr);
    p.build([&] { p.track(t); });
    ok = ok && race(true) && race(false);
    ok = ok && share[0] > 0.9 && share[1] > 0.9;
    std::printf("Code compiled with a custom track on and off: the game %s; about %.1f%% and %.1f%% of the master's time on it\n",
                ok ? "the same as the interpreter's" : "DIFFERENT", 100 * share[1], 100 * share[0]);
    CHECK(ok);
}

} // namespace

int state_romset_tests(const Romset& r) {
    const Make make = [&] { return std::make_unique<leland::OffroadMachine>(r); };
    test_spoiled("arcade", make, arcade_fields, 2400, 1500);
    test_run_ahead("arcade", make, 2500);
    test_truck_owners(r);
    test_records_in_game(r);
    test_track_code_in_game(r);
    return failures;
}
