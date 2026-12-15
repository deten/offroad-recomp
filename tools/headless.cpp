// Headless runner: boots the machine from a romset, runs N frames and writes
// selected frames as BMP files. Used for bring-up and regression checks.
//   offroad-headless <romset> <frames> <outdir> [every=60] [coin_at=-1] [start_at=-1]
// OFFROAD_INPUTS="from-to:what[=value],..." adds scripted controls for frames from..to
// (inclusive), for player 1 unless what ends in 2 or 3: pedal[=0..255], nitro, steer=counts,
// coin, service. Example: "600-605:coin,700-705:nitro,760-9999:pedal,800-860:steer=2".
// OFFROAD_HD_DUMP=<folder> writes each background tile shown, for HD tile packs.
// OFFROAD_POKE="frame:addr=value,..." writes master RAM bytes (hex) before that frame runs.
// OFFROAD_FIRST_RACE=<hex> makes the first race of a game run on that track (E045's numbers).
// OFFROAD_TRIAL=<hex> runs a Time Trial on that track: cleared records, the computer trucks
// parked as the race loads (printed). Give it a coin and nitro as usual.
// OFFROAD_FG=1 writes only the CPU-drawn foreground layer (trucks and text) in the pictures.
#include <array>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "core/romset.h"
#include "machine/leland/offroad_machine.h"
#include "present/hd_pack.h"
#include "recomp/runtime.h"

using namespace offroad;

static void write_bmp(const std::filesystem::path& path, const FrameBuffer& fb) {
    const int w = FrameBuffer::kWidth, h = FrameBuffer::kHeight;
    const std::uint32_t row = std::uint32_t(w) * 3, size = row * std::uint32_t(h);
    std::uint8_t hdr[54] = {'B', 'M'};
    auto put32 = [&](int off, std::uint32_t v) { for (int i = 0; i < 4; ++i) hdr[off + i] = std::uint8_t(v >> (8 * i)); };
    put32(2, 54 + size); put32(10, 54); put32(14, 40); put32(18, std::uint32_t(w)); put32(22, std::uint32_t(h));
    hdr[26] = 1; hdr[28] = 24; put32(34, size);
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(hdr), 54);
    std::string line(row, '\0');
    for (int y = h - 1; y >= 0; --y) {
        for (int x = 0; x < w; ++x) {
            const std::uint16_t pen = fb.pens[std::size_t(y * w + x)];
            // OFFROAD_FG=1: the CPU-drawn foreground layer only (trucks, text), the rest black.
            static const bool fg_only = std::getenv("OFFROAD_FG") != nullptr;
            const std::uint32_t c = fg_only && (pen & 0x3c0) == 0 ? 0 : fb.palette[pen & 0x3ff];
            line[std::size_t(x) * 3 + 0] = char(c & 0xff);
            line[std::size_t(x) * 3 + 1] = char((c >> 8) & 0xff);
            line[std::size_t(x) * 3 + 2] = char((c >> 16) & 0xff);
        }
        f.write(line.data(), std::streamsize(row));
    }
}

static void write_wav(const std::filesystem::path& path, const std::vector<float>& samples, int rate) {
    std::ofstream f(path, std::ios::binary);
    auto u32 = [&](std::uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](std::uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const std::uint32_t bytes = std::uint32_t(samples.size() * 2);
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVEfmt ", 8); u32(16); u16(1); u16(1);
    u32(std::uint32_t(rate)); u32(std::uint32_t(rate * 2)); u16(2); u16(16); f.write("data", 4); u32(bytes);
    for (float s : samples) {
        const float c = s > 1.0f ? 1.0f : s < -1.0f ? -1.0f : s;
        u16(std::uint16_t(std::int16_t(c * 32767.0f)));
    }
}

int main(int argc, char** argv) {
    if (argc < 4) {
        std::printf("usage: offroad-headless <romset> <frames> <outdir> [every=60] [coin_at=-1] [start_at=-1]\n");
        return 2;
    }
    Romset roms;
    const RomsetReport rep = load_romset(argv[1], &roms);
    if (!rep.ok()) { std::printf("%s\n", rep.details().c_str()); return 1; }
    const int frames = std::atoi(argv[2]);
    const std::filesystem::path out = argv[3];
    const int every = argc > 4 ? std::atoi(argv[4]) : 60;
    const int coin_at = argc > 5 ? std::atoi(argv[5]) : -1;
    const int start_at = argc > 6 ? std::atoi(argv[6]) : -1;
    std::filesystem::create_directories(out);

    leland::OffroadMachine m(roms);
    // OFFROAD_IOTRACE=<first>,<count>: per-frame histogram of master I/O by (pc, port).
    static std::map<std::tuple<int, int, int>, int> hist;
    int trace_first = -1, trace_count = 0;
    if (const char* t = std::getenv("OFFROAD_IOTRACE")) std::sscanf(t, "%d,%d", &trace_first, &trace_count);
    // OFFROAD_STATEDUMP=<file>: per-vblank state in the same layout as the MAME dump script.
    std::ofstream state_dump;
    if (const char* d = std::getenv("OFFROAD_STATEDUMP")) {
        state_dump.open(d, std::ios::binary);
        m.vblank_hook_ctx = &state_dump;
        m.vblank_hook = [](void* ctx, const leland::OffroadMachine& mm) {
            auto& f = *static_cast<std::ofstream*>(ctx);
            f.write(reinterpret_cast<const char*>(mm.master_ram()), 0x1000);
            f.write(reinterpret_cast<const char*>(mm.slave_ram()), 0x1000);
            f.write(reinterpret_cast<const char*>(mm.vram()), 0x10000);
            f.write(reinterpret_cast<const char*>(mm.palette_ram()), 0x400);
            const char tail[5] = {char(mm.xscroll() & 0xff), char(mm.xscroll() >> 8), char(mm.yscroll() & 0xff),
                                  char(mm.yscroll() >> 8), char(mm.gfxbank())};
            f.write(tail, 5);
        };
    }
    // OFFROAD_ROMDUMP=<prefix>: write the master and slave program ROM regions as loaded
    // (<prefix>.master, <prefix>.slave), for reading the game's code. Stays on your PC.
    if (const char* d = std::getenv("OFFROAD_ROMDUMP")) {
        std::ofstream(std::string(d) + ".master", std::ios::binary)
            .write(reinterpret_cast<const char*>(m.master_rom().data()), std::streamsize(m.master_rom().size()));
        std::ofstream(std::string(d) + ".slave", std::ios::binary)
            .write(reinterpret_cast<const char*>(m.slave_rom().data()), std::streamsize(m.slave_rom().size()));
    }
    // OFFROAD_MIXLOG=1: per frame, how much each mixer source moved (main-board DACs 0-1,
    // sound board DACs 2-7 and its 10-bit DAC 8 playing effects, the same seven playing
    // music 9-15), for telling the channels apart.
    const bool mixlog = std::getenv("OFFROAD_MIXLOG") != nullptr;
    // OFFROAD_SOLO=<source>: mute every other mixer source, to hear one channel alone in audio.wav.
    if (const char* solo = std::getenv("OFFROAD_SOLO")) {
        const int keep = std::atoi(solo);
        for (int s = 0; s < m.mixer().source_count(); ++s)
            if (s != keep) m.mixer().set_gain(s, 0.0f);
    }
    // OFFROAD_SOUNDMIX=<music>,<effects>: their volumes, 1 = as the game mixes them.
    if (const char* x = std::getenv("OFFROAD_SOUNDMIX")) {
        float music = 1.0f, effects = 1.0f;
        std::sscanf(x, "%f,%f", &music, &effects);
        m.set_sound_mix(music, effects);
        if (!m.splits_sound()) std::printf("this romset's sound program isn't known: music and effects stay together\n");
    }
    // OFFROAD_RAMDUMP=<file>: master then slave RAM (4 KB each) after every frame.
    std::ofstream ram_dump;
    if (const char* d = std::getenv("OFFROAD_RAMDUMP")) ram_dump.open(d, std::ios::binary);
    std::unique_ptr<TileDumper> tile_dump;
    if (const char* d = std::getenv("OFFROAD_HD_DUMP")) {
        tile_dump = std::make_unique<TileDumper>(std::filesystem::path(d));
        m.record_tiles(true);
    }
    // OFFROAD_COVERAGE=<file>: how much of what runs code discovery finds. Entries from
    // <file> are used if it exists; where execution enters code that was not found is
    // recorded and written back, as the dispatcher will do.
    struct Coverage {
        recomp::CodeMap map[2];
        std::uint64_t steps[2]{}, known[2]{}, rom_unknown[2]{}, other[2]{};
        bool was_known[2]{true, true};
        std::set<recomp::CodeKey> recorded[2];
    };
    std::unique_ptr<Coverage> cov;
    const char* cov_file = std::getenv("OFFROAD_COVERAGE");
    if (cov_file) {
        cov.reset(new Coverage{{recomp::CodeMap(m.code_layout(0)), recomp::CodeMap(m.code_layout(1))}});
        std::ifstream f(cov_file);
        std::string text[2], line;
        while (std::getline(f, line))
            if (line.size() > 2) text[line[0] == 's' ? 1 : 0] += line.substr(2) + "\n";
        for (int n = 0; n < 2; ++n) {
            cov->map[n].add_vectors();
            cov->map[n].load_entries(text[n]);
            cov->map[n].discover();
        }
        m.step_hook_ctx = cov.get();
        m.step_hook = [](void* ctx, int n, const z80::Cpu& c) {
            auto& cv = *static_cast<Coverage*>(ctx);
            if (c.halted || c.reset_line) return;
            ++cv.steps[n];
            recomp::CodeKey k;
            bool known = true;
            if (!cv.map[n].layout().key_at(c.bus->rd, c.pc, &k)) ++cv.other[n];
            else if (cv.map[n].contains(k)) ++cv.known[n];
            else {
                ++cv.rom_unknown[n];
                known = false;
                if (cv.was_known[n]) cv.recorded[n].insert(k);
            }
            cv.was_known[n] = known;
        };
    }
    // OFFROAD_RECOMP=<entries file>: run both CPUs on recompiled code. Entries found
    // while running are written back to the file for the next run.
    recomp::Compiler cc;
    std::unique_ptr<recomp::Runtime> rt[2];
    const char* rc_file = std::getenv("OFFROAD_RECOMP");
    if (rc_file) {
        if (!cc.load()) { std::printf("%s\n", cc.error().c_str()); return 1; }
        std::ifstream f(rc_file);
        std::string text[2], line;
        while (std::getline(f, line))
            if (line.size() > 2) text[line[0] == 's' ? 1 : 0] += line.substr(2) + "\n";
        for (int n = 0; n < 2; ++n) {
            const auto b0 = std::chrono::steady_clock::now();
            rt[n] = std::make_unique<recomp::Runtime>(m.code_layout(n));
            std::string err;
            if (!rt[n]->build(cc, text[n], &err)) { std::printf("recompile failed: %.500s\n", err.c_str()); return 1; }
            std::printf("%s: %zu instructions, %zu KB of C, compiled in %.0f ms\n", n ? "slave" : "master",
                        rt[n]->instruction_count(), rt[n]->source_size() / 1024,
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - b0).count());
            m.set_runtime(n, rt[n].get());
        }
    }
    const bool trial = std::getenv("OFFROAD_TRIAL") != nullptr;
    if (trial) std::printf("trial: %s\n", m.begin_trial(int(std::strtol(std::getenv("OFFROAD_TRIAL"), nullptr, 16))) ? "begun" : "not known");
    bool parked = false;
    if (const char* fr = std::getenv("OFFROAD_FIRST_RACE"))
        std::printf("first race %s: %s\n", fr, m.set_first_race(int(std::strtol(fr, nullptr, 16))) ? "set" : "not known for this version");
    // OFFROAD_WATCH=e03e,e041,...: print each change of these master RAM bytes.
    std::vector<int> watch;
    if (const char* w = std::getenv("OFFROAD_WATCH")) {
        std::string list = w;
        for (std::size_t pos = 0; pos < list.size();) {
            const std::size_t end = std::min(list.find(',', pos), list.size());
            const int a = int(std::strtol(list.substr(pos, end - pos).c_str(), nullptr, 16));
            if (a >= 0xe000 && a < 0xf000) watch.push_back(a);
            pos = end + 1;
        }
    }
    std::vector<int> watched(watch.size(), -1);

    struct ScriptedInput { int from, to, player; std::string what; float value; };
    std::vector<ScriptedInput> scripted;
    if (const char* si = std::getenv("OFFROAD_INPUTS")) {
        std::string list = si;
        for (std::size_t pos = 0; pos < list.size();) {
            const std::size_t end = std::min(list.find(',', pos), list.size());
            const std::string item = list.substr(pos, end - pos);
            pos = end + 1;
            ScriptedInput x{};
            const std::size_t colon = item.find(':');
            if (colon == std::string::npos || std::sscanf(item.c_str(), "%d-%d", &x.from, &x.to) != 2) continue;
            x.what = item.substr(colon + 1);
            x.value = 255;
            const std::size_t eq = x.what.find('=');
            if (eq != std::string::npos) { x.value = float(std::atof(x.what.c_str() + eq + 1)); x.what.resize(eq); }
            x.player = 0;
            if (!x.what.empty() && (x.what.back() == '2' || x.what.back() == '3')) {
                x.player = x.what.back() - '1';
                x.what.pop_back();
            }
            scripted.push_back(x);
        }
    }
    struct Poke { int frame; int addr; int value; };
    std::vector<Poke> pokes;
    if (const char* p = std::getenv("OFFROAD_POKE")) {
        std::string list = p;
        for (std::size_t pos = 0; pos < list.size();) {
            const std::size_t end = std::min(list.find(',', pos), list.size());
            int frame = 0;
            unsigned addr = 0, value = 0;
            if (std::sscanf(list.substr(pos, end - pos).c_str(), "%d:%x=%x", &frame, &addr, &value) == 3)
                pokes.push_back(Poke{frame, int(addr), int(value)});
            pos = end + 1;
        }
    }
    std::vector<float> audio;
    const auto t0 = std::chrono::steady_clock::now();
    for (int f = 0; f < frames; ++f) {
        MachineInputs in;
        if (coin_at >= 0 && f >= coin_at && f < coin_at + 6) in.coin[0] = true;
        if (start_at >= 0 && f >= start_at && f < start_at + 6) in.player[0].nitro = true;
        for (const auto& x : scripted) {
            if (f < x.from || f > x.to) continue;
            auto& p = in.player[x.player];
            if (x.what == "pedal") p.pedal = std::uint8_t(x.value);
            else if (x.what == "nitro") p.nitro = true;
            else if (x.what == "steer") p.dial_counts += x.value;
            else if (x.what == "coin") in.coin[x.player] = true;
            else if (x.what == "service") in.service = true;
        }
        for (const auto& k : pokes)
            if (k.frame == f) m.poke_master(std::uint16_t(k.addr), std::uint8_t(k.value));
        const bool tracing = f >= trace_first && f < trace_first + trace_count;
        static int cmd_frame = 0;
        cmd_frame = f;
        if (std::getenv("OFFROAD_SOUNDCMDS")) {
            // Sound board commands: the low byte (port F2) then the high byte (F4).
            m.io_trace = [](void*, std::uint16_t pc, std::uint8_t port, std::uint8_t v, bool w) {
                static int lo = 0;
                if (w && port == 0xf2) lo = v;
                if (w && port == 0xf4) std::printf("cmd frame %d pc=%04x %02x%02x\n", cmd_frame, pc, v, lo);
            };
        } else if (tracing) {
            m.io_trace = [](void*, std::uint16_t pc, std::uint8_t port, std::uint8_t v, bool w) {
                ++hist[{pc, port | (w ? 0x100 : 0), w ? v : -1}];
            };
        } else {
            m.io_trace = nullptr;
        }
        m.run_frame(in);
        if (trial && !parked && m.park_computer_trucks()) {
            parked = true;
            std::printf("frame %5d  computer trucks parked\n", f);
        }
        if (tile_dump && m.frame().has_spans)
            tile_dump->dump(m.frame().pens.data(), m.frame().palette.data(), *m.frame().tiles, m.frame().spans);
        m.drain_audio(audio);
        if (mixlog) {
            std::array<float, audio::Mixer::kMaxSources> act{};
            m.mixer().take_activity(act);
            std::printf("mix %d", f + 1);
            for (int s = 0; s < m.mixer().source_count(); ++s) std::printf(" %.1f", act[std::size_t(s)]);
            std::printf("\n");
        }
        if (ram_dump.is_open()) {
            ram_dump.write(reinterpret_cast<const char*>(m.master_ram()), 0x1000);
            ram_dump.write(reinterpret_cast<const char*>(m.slave_ram()), 0x1000);
        }
        for (std::size_t w = 0; w < watch.size(); ++w) {
            const int v = m.master_ram()[watch[w] - 0xe000];
            if (v != watched[w]) {
                std::printf("frame %5d  %04x = %02x\n", f + 1, watch[w], v);
                watched[w] = v;
            }
        }
        if (tracing && f == trace_first + trace_count - 1) {
            for (const auto& [k, n] : hist)
                std::printf("  pc=%04x %s port %02x %s n=%d\n", std::get<0>(k), (std::get<1>(k) & 0x100) ? "OUT" : "IN ",
                            std::get<1>(k) & 0xff,
                            std::get<2>(k) >= 0 ? (std::string("v=") + std::to_string(std::get<2>(k))).c_str() : "", n);
        }
        if (every > 0 && (f + 1) % every == 0) {
            char name[64];
            std::snprintf(name, sizeof name, "frame_%05d.bmp", f + 1);
            write_bmp(out / name, m.frame());
            std::printf("frame %5d  master pc=%04x halt=%d iff=%d  slave pc=%04x halt=%d\n", f + 1, m.master().pc,
                        m.master().halted, m.master().iff1, m.slave().pc, m.slave().halted);
        }
    }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("%d frames in %.2f s (%.1fx real time)\n", frames, secs, frames / timing::kFrameRateHz / secs);
    double peak = 0, sum2 = 0;
    for (float s : audio) { peak = std::max(peak, double(std::abs(s))); sum2 += double(s) * s; }
    std::printf("audio: %zu samples, peak %.3f, rms %.4f\n", audio.size(), peak,
                audio.empty() ? 0.0 : std::sqrt(sum2 / double(audio.size())));
    write_wav(out / "audio.wav", audio, Machine::kAudioRate);
    if (rc_file) {
        std::string out_text;
        for (int n = 0; n < 2; ++n) {
            const auto& st = rt[n]->stats();
            std::printf("%s: %llu compiled calls, %llu interpreted steps, %llu idle steps skipped, %llu misses\n",
                        n ? "slave" : "master", static_cast<unsigned long long>(st.compiled_calls),
                        static_cast<unsigned long long>(st.interpreted_steps),
                        static_cast<unsigned long long>(st.idle_steps), static_cast<unsigned long long>(st.misses));
            std::istringstream lines(rt[n]->entries_text());
            std::string line;
            while (std::getline(lines, line)) out_text += (n ? "s " : "m ") + line + "\n";
        }
        std::ofstream(rc_file, std::ios::binary) << out_text;
    }
    if (cov) {
        std::string out_text;
        for (int n = 0; n < 2; ++n) {
            auto& cm = cov->map[n];
            const double total = double(cov->steps[n]);
            std::printf("%s: %zu entries, %zu instructions in %zu units; of %llu run: %.2f%% found, "
                        "%.2f%% ROM not found, %.2f%% outside ROM; %zu new entries recorded\n",
                        n ? "slave" : "master", cm.entries().size(), cm.instruction_count(), cm.units().size(),
                        static_cast<unsigned long long>(cov->steps[n]), 100.0 * double(cov->known[n]) / total,
                        100.0 * double(cov->rom_unknown[n]) / total, 100.0 * double(cov->other[n]) / total,
                        cov->recorded[n].size());
            for (const auto& k : cov->recorded[n]) cm.add_entry(k);
            std::istringstream lines(cm.save_entries());
            std::string line;
            while (std::getline(lines, line)) out_text += (n ? "s " : "m ") + line + "\n";
        }
        std::ofstream(cov_file, std::ios::binary) << out_text;
    }
    return 0;
}
