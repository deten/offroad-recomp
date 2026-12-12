// Headless runner: boots the machine from a romset, runs N frames and writes
// selected frames as BMP files. Used for bring-up and regression checks.
//   offroad-headless <romset> <frames> <outdir> [every=60] [coin_at=-1] [start_at=-1]
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <tuple>

#include "core/romset.h"
#include "machine/leland/offroad_machine.h"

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
            const std::uint32_t c = fb.palette[fb.pens[std::size_t(y * w + x)] & 0x3ff];
            line[std::size_t(x) * 3 + 0] = char(c & 0xff);
            line[std::size_t(x) * 3 + 1] = char((c >> 8) & 0xff);
            line[std::size_t(x) * 3 + 2] = char((c >> 16) & 0xff);
        }
        f.write(line.data(), std::streamsize(row));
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
    const auto t0 = std::chrono::steady_clock::now();
    for (int f = 0; f < frames; ++f) {
        MachineInputs in;
        if (coin_at >= 0 && f >= coin_at && f < coin_at + 6) in.coin[0] = true;
        if (start_at >= 0 && f >= start_at && f < start_at + 6) in.player[0].nitro = true;
        const bool tracing = f >= trace_first && f < trace_first + trace_count;
        if (tracing) {
            m.io_trace = [](void*, std::uint16_t pc, std::uint8_t port, std::uint8_t v, bool w) {
                ++hist[{pc, port | (w ? 0x100 : 0), w ? v : -1}];
            };
        } else {
            m.io_trace = nullptr;
        }
        m.run_frame(in);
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
    return 0;
}
