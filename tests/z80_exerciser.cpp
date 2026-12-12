// Runs a CP/M .com Z80 exerciser (ZEXDOC / ZEXALL) on our Z80 core.
// The test programs are not part of this repository; pass the file path.
//   z80_exerciser path/to/zexall.com
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "cpu/z80/z80.h"
#include "cpu/z80/z80_ops.h"

using namespace offroad;

namespace {
std::uint8_t g_mem[0x10000];
std::uint8_t io_in(void*, std::uint16_t) { return 0xff; }
void io_out(void*, std::uint16_t, std::uint8_t) {}
std::uint8_t mem_rd(void*, std::uint16_t a) { return g_mem[a]; }
void mem_wr(void*, std::uint16_t a, std::uint8_t v) { g_mem[a] = v; }
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: z80_exerciser <zexdoc.com|zexall.com>\n");
        return 2;
    }
    std::ifstream f(argv[1], std::ios::binary);
    if (!f) { std::printf("cannot open %s\n", argv[1]); return 2; }
    std::vector<char> prog((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::memcpy(g_mem + 0x100, prog.data(), prog.size());
    g_mem[0x0005] = 0xc9;  // BDOS entry: RET (we trap before executing it)

    z80::Bus bus;
    bus.read = mem_rd; bus.write = mem_wr; bus.in = io_in; bus.out = io_out;
    bus.map_read(0, 0x10000, g_mem);
    bus.map_write(0, 0x10000, g_mem);

    z80::Cpu cpu;
    cpu.bus = &bus;
    cpu.reset();
    cpu.pc = 0x100;
    cpu.sp = 0xf000;

    std::string out;
    int errors = 0;
    const auto start = std::chrono::steady_clock::now();
    for (;;) {
        if (cpu.pc == 0x0000) break;  // warm boot = program finished
        if (cpu.pc == 0x0005) {
            if (cpu.c == 2) { std::putchar(cpu.e); out += char(cpu.e); }
            else if (cpu.c == 9) {
                for (std::uint16_t a = cpu.de(); g_mem[a] != '$'; ++a) { std::putchar(g_mem[a]); out += char(g_mem[a]); }
            }
            std::fflush(stdout);
        }
        cpu.step();
    }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    for (size_t pos = 0; (pos = out.find("ERROR", pos)) != std::string::npos; ++pos) ++errors;
    std::printf("\n%llu T-states in %.1f s (%.0f MHz equivalent). %d error(s).\n",
                (unsigned long long)cpu.cycles, secs, double(cpu.cycles) / secs / 1e6, errors);
    return errors == 0 ? 0 : 1;
}
