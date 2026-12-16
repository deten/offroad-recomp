// Unit tests for the NES: the 6502 against the 65816 core's emulation mode (which plays the
// public 65816 test suite), its cycles and bus accesses, then the cartridge, picture, sound
// and the whole console on made-up cartridges. They need no game files.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <miniz.h>

#include "core/paths.h"
#include "cpu/m6502/m6502.h"
#include "cpu/w65816/w65816.h"
#include "machine/nes/nes.h"
#include "machine/nes/nes_machine.h"
#include "recomp/m6502_runtime.h"
#include "recomp/m6502_translate.h"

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

struct Access {
    std::uint16_t addr;
    std::uint8_t v;
    bool write;
    bool operator==(const Access&) const = default;
};

struct TestBus : m6502::Bus {
    std::vector<std::uint8_t> mem = std::vector<std::uint8_t>(0x10000, 0);
    std::vector<Access> log;
    TestBus() {
        ctx = this;
        read = [](void* c, std::uint16_t a) -> std::uint8_t {
            auto* b = static_cast<TestBus*>(c);
            b->log.push_back({a, b->mem[a], false});
            return b->mem[a];
        };
        write = [](void* c, std::uint16_t a, std::uint8_t v) {
            auto* b = static_cast<TestBus*>(c);
            b->log.push_back({a, v, true});
            b->mem[a] = v;
        };
    }
    void put(std::uint16_t at, std::initializer_list<int> bytes) {
        for (int v : bytes) mem[at++] = std::uint8_t(v);
    }
};

m6502::Cpu cpu_at(TestBus& bus, std::uint16_t pc) {
    m6502::Cpu c;
    c.bus = &bus;
    c.pc = pc;
    c.s = 0xfd;
    return c;
}

// --- 6502 -------------------------------------------------------------------------------

constexpr std::uint8_t kOfficial[] = {
    0x69, 0x65, 0x75, 0x6d, 0x7d, 0x79, 0x61, 0x71, 0x29, 0x25, 0x35, 0x2d, 0x3d, 0x39, 0x21, 0x31, 0x0a, 0x06, 0x16,
    0x0e, 0x1e, 0x90, 0xb0, 0xf0, 0x24, 0x2c, 0x30, 0xd0, 0x10, 0x00, 0x50, 0x70, 0x18, 0xd8, 0x58, 0xb8, 0xc9, 0xc5,
    0xd5, 0xcd, 0xdd, 0xd9, 0xc1, 0xd1, 0xe0, 0xe4, 0xec, 0xc0, 0xc4, 0xcc, 0xc6, 0xd6, 0xce, 0xde, 0xca, 0x88, 0x49,
    0x45, 0x55, 0x4d, 0x5d, 0x59, 0x41, 0x51, 0xe6, 0xf6, 0xee, 0xfe, 0xe8, 0xc8, 0x4c, 0x6c, 0x20, 0xa9, 0xa5, 0xb5,
    0xad, 0xbd, 0xb9, 0xa1, 0xb1, 0xa2, 0xa6, 0xb6, 0xae, 0xbe, 0xa0, 0xa4, 0xb4, 0xac, 0xbc, 0x4a, 0x46, 0x56, 0x4e,
    0x5e, 0xea, 0x09, 0x05, 0x15, 0x0d, 0x1d, 0x19, 0x01, 0x11, 0x48, 0x08, 0x68, 0x28, 0x2a, 0x26, 0x36, 0x2e, 0x3e,
    0x6a, 0x66, 0x76, 0x6e, 0x7e, 0x40, 0x60, 0xe9, 0xe5, 0xf5, 0xed, 0xfd, 0xf9, 0xe1, 0xf1, 0x38, 0xf8, 0x78, 0x85,
    0x95, 0x8d, 0x9d, 0x99, 0x81, 0x91, 0x86, 0x96, 0x8e, 0x84, 0x94, 0x8c, 0xaa, 0xa8, 0xba, 0x8a, 0x9a, 0x98};

// Every documented instruction on random registers and memory leaves the same registers and
// memory as on the 65816 in emulation mode, but for where the two chips differ.
void test_against_65816() {
    static_assert(std::size(kOfficial) == 151);
    struct Wide : w65816::Bus {
        std::vector<std::uint8_t> mem;
        Wide() {
            w65816::Bus::ctx = this;
            read = [](void* c, std::uint32_t a) -> std::uint8_t { return static_cast<Wide*>(c)->mem[a & 0xffff]; };
            write = [](void* c, std::uint32_t a, std::uint8_t v) { static_cast<Wide*>(c)->mem[a & 0xffff] = v; };
            io = [](void*) {};
        }
    } wide;
    TestBus bus;
    std::mt19937 rng(6502);
    for (auto& b : bus.mem) b = std::uint8_t(rng());
    wide.mem = bus.mem;
    int bad = 0;
    for (const std::uint8_t op : kOfficial) {
        for (int n = 0; n < 300 && bad < 10; ++n) {
            m6502::Cpu a;
            a.bus = &bus;
            a.pc = std::uint16_t(0x0300 + rng() % 0xf000);
            a.a = std::uint8_t(rng());
            a.x = std::uint8_t(rng());
            a.y = std::uint8_t(rng());
            a.s = std::uint8_t(rng());
            a.p = std::uint8_t((rng() & ~unsigned(M65_D | M65_B)) | M65_U);  // decimal: the NES's chip hasn't got it
            const int operand = int(rng() & 0xffff);
            if (op == 0x6c && (operand & 0xff) == 0xff) continue;  // the 6502 stays in the page there
            for (int i = 0; i < 3; ++i) {
                const int v = i == 0 ? op : operand >> (8 * (i - 1)) & 0xff;
                bus.mem[std::uint16_t(a.pc + i)] = wide.mem[std::uint16_t(a.pc + i)] = std::uint8_t(v);
            }
            w65816::Cpu b;
            b.bus = &wide;
            b.pc = a.pc;
            b.a = a.a;
            b.x = a.x;
            b.y = a.y;
            b.s = std::uint16_t(0x100 | a.s);
            b.p = std::uint8_t(a.p | 0x30);
            bus.log.clear();
            a.step();
            b.step();
            const std::uint8_t mask = op == 0x00 ? 0xc7 : 0xcf;  // BRK clears D on the 65816
            bool same = a.pc == b.pc && a.a == std::uint8_t(b.a) && a.x == std::uint8_t(b.x) && a.y == std::uint8_t(b.y) &&
                        a.s == std::uint8_t(b.s) && (a.p & mask) == (b.p & mask);
            for (const auto& w : bus.log) same = same && bus.mem[w.addr] == wide.mem[w.addr];
            if (!same) {
                std::printf("FAIL 6502 %s ($%02X) differs from the 65816: pc %04x/%04x a %02x/%02x x %02x/%02x y %02x/%02x "
                            "s %02x/%02x p %02x/%02x\n",
                            m6502::mnemonic(op), op, a.pc, b.pc, a.a, b.a & 0xff, a.x, b.x & 0xff, a.y, b.y & 0xff, a.s,
                            b.s & 0xff, a.p, b.p);
                ++bad;
                wide.mem = bus.mem;
            }
        }
    }
    CHECK(wide.mem == bus.mem);  // and nothing else was touched
    failures += bad;
}

void test_cycle_counts() {
    // With no page crossed and N, V, C and Z clear, so BPL, BVC, BCC and BNE are taken. 0: the
    // chip stops.
    static constexpr std::uint8_t kCycles[256] = {
        7, 6, 0, 8, 3, 3, 5, 5, 3, 2, 2, 2, 4, 4, 6, 6, 3, 5, 0, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7,
        6, 6, 0, 8, 3, 3, 5, 5, 4, 2, 2, 2, 4, 4, 6, 6, 2, 5, 0, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7,
        6, 6, 0, 8, 3, 3, 5, 5, 3, 2, 2, 2, 3, 4, 6, 6, 3, 5, 0, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7,
        6, 6, 0, 8, 3, 3, 5, 5, 4, 2, 2, 2, 5, 4, 6, 6, 2, 5, 0, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7,
        2, 6, 2, 6, 3, 3, 3, 3, 2, 2, 2, 2, 4, 4, 4, 4, 3, 6, 0, 6, 4, 4, 4, 4, 2, 5, 2, 5, 5, 5, 5, 5,
        2, 6, 2, 6, 3, 3, 3, 3, 2, 2, 2, 2, 4, 4, 4, 4, 2, 5, 0, 5, 4, 4, 4, 4, 2, 4, 2, 4, 4, 4, 4, 4,
        2, 6, 2, 8, 3, 3, 5, 5, 2, 2, 2, 2, 4, 4, 6, 6, 3, 5, 0, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7,
        2, 6, 2, 8, 3, 3, 5, 5, 2, 2, 2, 2, 4, 4, 6, 6, 2, 5, 0, 8, 4, 4, 6, 6, 2, 4, 2, 7, 4, 4, 7, 7};
    for (int op = 0; op < 256; ++op) {
        TestBus bus;
        bus.put(0x8000, {op, 0x10, 0x02});
        bus.put(0x10, {0x00, 0x03});  // (zp) pointers
        auto c = cpu_at(bus, 0x8000);
        c.step();
        if (kCycles[op] == 0) {
            CHECK(c.jammed);
            continue;
        }
        if (bus.log.size() != kCycles[op] || c.jammed) {
            std::printf("FAIL 6502 %s ($%02X): %d cycles, not %d\n", m6502::mnemonic(std::uint8_t(op)), op,
                        int(bus.log.size()), kCycles[op]);
            ++failures;
        }
        // As long as its length says, for all that go on to the next instruction.
        if (op != 0x00 && op != 0x20 && op != 0x40 && op != 0x60 && op != 0x4c && op != 0x6c && (op & 0x1f) != 0x10)
            CHECK(c.pc == 0x8000 + m6502::instruction_length(std::uint8_t(op)));
    }
}

void test_bus_traces() {
    auto run = [](TestBus& bus, m6502::Cpu& c) {
        bus.log.clear();
        c.step();
        return bus.log;
    };
    auto r = [](int a, int v) { return Access{std::uint16_t(a), std::uint8_t(v), false}; };
    auto w = [](int a, int v) { return Access{std::uint16_t(a), std::uint8_t(v), true}; };
    using Trace = std::vector<Access>;
    TestBus bus;
    auto c = cpu_at(bus, 0x8000);
    // LDA abs,X over a page: a read in the wrong page first.
    bus.put(0x8000, {0xbd, 0xff, 0x02});
    bus.mem[0x0200] = 0x11;
    bus.mem[0x0300] = 0x22;
    c.x = 1;
    CHECK((run(bus, c) == Trace{r(0x8000, 0xbd), r(0x8001, 0xff), r(0x8002, 0x02), r(0x0200, 0x11), r(0x0300, 0x22)}));
    CHECK(c.a == 0x22);
    // INC abs,X: the extra read always, and the old value written back before the new.
    bus.put(0x8000, {0xfe, 0x10, 0x03});
    bus.mem[0x0311] = 0x7f;
    c.pc = 0x8000;
    CHECK((run(bus, c) == Trace{r(0x8000, 0xfe), r(0x8001, 0x10), r(0x8002, 0x03), r(0x0311, 0x7f), r(0x0311, 0x7f),
                                w(0x0311, 0x7f), w(0x0311, 0x80)}));
    // LDA (zp,X) wraps in page 0.
    bus.put(0x8000, {0xa1, 0xfe});
    bus.mem[0xff] = 0x45;
    bus.mem[0x00] = 0x06;
    bus.mem[0x0645] = 0x99;
    c.pc = 0x8000;
    CHECK((run(bus, c) == Trace{r(0x8000, 0xa1), r(0x8001, 0xfe), r(0xfe, 0), r(0xff, 0x45), r(0x00, 0x06), r(0x0645, 0x99)}));
    // JMP (ind) doesn't leave the page.
    bus.put(0x8000, {0x6c, 0xff, 0x06});
    bus.mem[0x06ff] = 0x34;
    bus.mem[0x0600] = 0x12;
    bus.mem[0x0700] = 0x56;
    c.pc = 0x8000;
    run(bus, c);
    CHECK(c.pc == 0x1234);
    // JSR: a read of the stack before the pushes, the high byte of the target last.
    bus.put(0x8000, {0x20, 0x00, 0x90});
    c.pc = 0x8000;
    c.s = 0xfd;
    CHECK((run(bus, c) == Trace{r(0x8000, 0x20), r(0x8001, 0x00), r(0x01fd, 0), w(0x01fd, 0x80), w(0x01fc, 0x02), r(0x8002, 0x90)}));
    // A branch over a page takes four cycles.
    bus.put(0x80f0, {0xd0, 0x20});
    c.pc = 0x80f0;
    c.p = M65_U;
    CHECK(run(bus, c).size() == 4 && c.pc == 0x8112);
}

void test_undocumented() {
    TestBus bus;
    auto c = cpu_at(bus, 0x8000);
    auto run = [&](std::initializer_list<int> code) {
        bus.put(0x8000, code);
        c.pc = 0x8000;
        c.step();
    };
    c.a = 0x0f;
    bus.mem[0x10] = 0x81;
    run({0x07, 0x10});  // SLO
    CHECK(bus.mem[0x10] == 0x02 && c.a == 0x0f && (c.p & M65_C));
    run({0x27, 0x10});  // RLA
    CHECK(bus.mem[0x10] == 0x05 && c.a == 0x05 && !(c.p & M65_C));
    run({0x47, 0x10});  // SRE
    CHECK(bus.mem[0x10] == 0x02 && c.a == 0x07 && (c.p & M65_C));
    run({0x67, 0x10});  // RRA: 2 with C in is 0x81, C out; then 7 + 0x81
    CHECK(bus.mem[0x10] == 0x81 && c.a == 0x88);
    c.a = 0x80;
    run({0xc7, 0x10});  // DCP
    CHECK(bus.mem[0x10] == 0x80 && (c.p & M65_Z) && (c.p & M65_C));
    run({0xe7, 0x10});  // ISC: 0x80 - 0x81
    CHECK(bus.mem[0x10] == 0x81 && c.a == 0xff && !(c.p & M65_C));
    run({0xa7, 0x10});  // LAX
    CHECK(c.a == 0x81 && c.x == 0x81);
    c.a = 0xf0;
    c.x = 0x3c;
    run({0x87, 0x11});  // SAX
    CHECK(bus.mem[0x11] == 0x30);
    run({0xcb, 0x10});  // SBX: (A & X) - 0x10
    CHECK(c.x == 0x20 && (c.p & M65_C));
    c.a = 0xff;
    c.p |= M65_C;
    run({0x6b, 0xc0});  // ARR
    CHECK(c.a == 0xe0 && (c.p & M65_C) && !(c.p & M65_V));
    run({0x02});
    const auto pc = c.pc;
    c.step();
    CHECK(c.jammed && c.pc == pc);
}

void test_interrupts() {
    TestBus bus;
    bus.put(0xfffa, {0x00, 0x90, 0x00, 0x80, 0x00, 0xa0});  // NMI $9000, reset $8000, IRQ $A000
    for (int i = 0; i < 0x40; ++i) bus.mem[std::size_t(0x8000 + i)] = 0xea;
    auto c = cpu_at(bus, 0);
    c.s = 0;
    c.reset();
    CHECK(c.pc == 0x8000 && c.s == 0xfd && bus.log.size() == 7);
    // An NMI is taken after the instruction it comes up in, and pushes B clear.
    c.nmi_pending = 1;
    c.step();
    CHECK(c.pc == 0x8001);
    bus.log.clear();
    c.step();
    CHECK(c.pc == 0x9000 && bus.log.size() == 7 && !(bus.mem[0x01fb] & M65_B) && (c.p & M65_I) && !c.nmi_pending);
    CHECK(bus.mem[0x01fd] == 0x80 && bus.mem[0x01fc] == 0x01);
    // CLI lets the waiting IRQ in one instruction later.
    bus.put(0x8000, {0x58, 0xea, 0xea});
    c = cpu_at(bus, 0x8000);
    c.irq_line = 1;
    c.step();
    c.step();
    CHECK(c.pc == 0x8002);
    c.step();
    CHECK(c.pc == 0xa000);
    // SEI is too late for one already waiting.
    bus.put(0x8000, {0xea, 0x78, 0xea});
    c = cpu_at(bus, 0x8000);
    c.p = M65_U;
    c.step();
    c.irq_line = 1;
    c.step();
    c.step();
    CHECK(c.pc == 0xa000 && (bus.mem[0x01fb] & M65_I));
    // BRK pushes B set and skips a byte; an NMI then takes its vector.
    bus.put(0x8000, {0x00, 0xff});
    c = cpu_at(bus, 0x8000);
    c.step();
    CHECK(c.pc == 0xa000 && (bus.mem[0x01fb] & M65_B) && bus.mem[0x01fc] == 0x02);
    c = cpu_at(bus, 0x8000);
    c.nmi_pending = 1;
    c.step();
    CHECK(c.pc == 0x9000 && (bus.mem[0x01fb] & M65_B));
}

// --- cartridge --------------------------------------------------------------------------

// An iNES file of `banks` 32 KB banks, all alike but for byte $9000: the bank's number.
std::vector<std::uint8_t> ines(std::vector<std::uint8_t> bank, int banks, int mapper = 7, int submapper = 2) {
    bank.resize(0x8000, 0xea);
    std::vector<std::uint8_t> f{'N', 'E', 'S', 0x1a, std::uint8_t(banks * 2), 0, std::uint8_t((mapper & 15) << 4),
                                std::uint8_t((mapper & 0xf0) | 0x08), std::uint8_t(submapper << 4), 0, 0, 7, 0, 0, 0, 0};
    for (int i = 0; i < banks; ++i) {
        bank[0x1000] = std::uint8_t(i);
        f.insert(f.end(), bank.begin(), bank.end());
    }
    return f;
}

void test_cart() {
    using namespace nes;
    Cartridge c;
    std::string err;
    std::vector<std::uint8_t> bank(0x8000, 0);
    bank[0x7ffa] = 0x12;
    bank[0x7ffb] = 0x90;
    bank[0x7ffd] = 0x80;
    CHECK(parse_cart(ines(bank, 4), &c, &err));
    CHECK(c.prg.size() == 0x20000 && c.header.nes20 && c.header.mapper == 7 && c.header.submapper == 2);
    CHECK(c.header.nmi == 0x9012 && c.header.reset == 0x8000 && c.header.chr_kb == 0 && c.id == CartId::Other);
    const std::string credit = "* Conversion by Paul Machacek *";
    std::copy(credit.begin(), credit.end(), bank.begin() + 0x100);
    CHECK(parse_cart(ines(bank, 4), &c, &err) && c.id == CartId::Similar);
    CHECK(!parse_cart(ines(bank, 4, 4), &c, &err));  // another board
    auto cut = ines(bank, 4);
    cut.resize(cut.size() - 1);
    CHECK(!parse_cart(cut, &c, &err));
    cut[0] = 'X';
    CHECK(!parse_cart(cut, &c, &err));
    // An old header with text in its spare bytes: only the low half of the mapper counts.
    auto old = ines(bank, 2);
    std::memcpy(old.data() + 7, "DiskDude!", 9);
    CHECK(parse_cart(old, &c, &err) && c.header.mapper == 7 && !c.header.nes20);

    // The console it was made for, by the header: NES 2.0's byte 12, or the old byte 9.
    auto europe = ines(bank, 4);
    CHECK(parse_cart(europe, &c, &err) && !c.pal && !c.checked && c.folder == "nes-" + c.sha1.substr(0, 8));
    europe[12] = 1;
    CHECK(parse_cart(europe, &c, &err) && c.pal);
    {
        NesMachine m(c);
        CHECK(m.console().pal() && !m.map_known() && !m.trial_known() && std::abs(m.frame_rate_hz() - 50.007) < 0.002);
    }
    europe[12] = 2;  // "either": the American one
    CHECK(parse_cart(europe, &c, &err) && !c.pal);
    europe[7] &= 0xf0;  // an old header
    for (int i = 8; i < 16; ++i) europe[std::size_t(i)] = 0;
    CHECK(parse_cart(europe, &c, &err) && !c.pal);
    europe[9] = 1;
    CHECK(parse_cart(europe, &c, &err) && c.pal);

    // Which file in a folder is the game: by what is inside, as the versions' zips have much
    // the same name.
    namespace fs = std::filesystem;
    const fs::path dir = test_temp() / "offroad-nes-find";
    fs::remove_all(dir);
    fs::create_directories(dir);
    auto zip = [&](const char* name, const char* member, const std::vector<std::uint8_t>& bytes) {
        const std::string path = (dir / name).string();
        return mz_zip_add_mem_to_archive_file_in_place(path.c_str(), member, bytes.data(), bytes.size(), nullptr, 0, 6) != 0;
    };
    CHECK(zip("A Super Off Road (USA).zip", "game.sfc", {1, 2, 3}));
    CHECK(zip("B Super Off Road (USA).zip", "game.nes", ines(bank, 4)));
    auto fits = [](const fs::path& p) {
        Cartridge x;
        std::string e;
        return load_cart(p, &x, &e) && x.id != CartId::Other && e.empty() ? x.source == "better.nes" ? 2 : 1 : 0;
    };
    auto found = find_dump_in(dir, {".nes"}, fits);
    CHECK(found && found->filename() == "B Super Off Road (USA).zip");
    const auto other = ines(std::vector<std::uint8_t>(0x8000, 0), 4);
    std::ofstream(dir / "another game.nes", std::ios::binary)
        .write(reinterpret_cast<const char*>(other.data()), std::streamsize(other.size()));
    found = find_dump_in(dir, {".nes"}, fits);
    CHECK(found && found->filename() == "B Super Off Road (USA).zip");
    CHECK(zip("C Super Off Road (Europe).zip", "better.nes", ines(bank, 4)));  // a better find
    found = find_dump_in(dir, {".nes"}, fits);
    CHECK(found && found->filename() == "C Super Off Road (Europe).zip");
    CHECK(!find_dump_in(dir / "missing", {".nes"}, fits));
    fs::remove_all(dir);
}

// --- picture ----------------------------------------------------------------------------

void ppu_to(nes::Ppu& p, int line, int dot) {
    do p.tick();
    while (p.line() != line || p.dot() != dot);
}
void ppu_addr(nes::Ppu& p, int a) {
    p.read(2);
    p.write(6, std::uint8_t(a >> 8));
    p.write(6, std::uint8_t(a));
}
void ppu_scroll(nes::Ppu& p, int x, int y, int ctrl) {
    p.read(2);
    p.write(0, std::uint8_t(ctrl));
    p.write(5, std::uint8_t(x));
    p.write(5, std::uint8_t(y));
}

void test_ppu() {
    auto owned = std::make_unique<nes::Ppu>();
    nes::Ppu& p = *owned;
    // Tile 1 is solid colour 1, tile 2 is colour 2 in its left column only.
    for (std::size_t i = 0; i < 8; ++i) {
        p.chr[16 + i] = 0xff;
        p.chr[32 + 8 + i] = 0x80;
    }
    ppu_addr(p, 0x3f00);
    for (int v : {0x0f, 0x21, 0x22, 0x23}) p.write(7, std::uint8_t(v));
    ppu_addr(p, 0x3f05);
    p.write(7, 0x2a);
    ppu_addr(p, 0x3f11);
    for (int v : {0x16, 0x27}) p.write(7, std::uint8_t(v));
    p.vram[0] = 1;
    p.vram[33] = 1;                       // second row, second column
    p.vram[2] = 1;                        // third column,
    p.vram[0x3c0] = 0x04;                 // in the second palette: its attribute square's top right
    p.oam.fill(0xff);
    auto sprite = [&](std::size_t i, int y, int tile, int attr, int x) {
        p.oam[i * 4] = std::uint8_t(y);
        p.oam[i * 4 + 1] = std::uint8_t(tile);
        p.oam[i * 4 + 2] = std::uint8_t(attr);
        p.oam[i * 4 + 3] = std::uint8_t(x);
    };
    sprite(0, 99, 2, 0x40, 200);  // mirrored, nothing behind it
    ppu_scroll(p, 0, 0, 0);
    p.write(1, 0x1e);
    ppu_to(p, 240, 0);
    ppu_to(p, 240, 0);  // the first picture began before the scroll was set
    auto px = [&](int x, int y) { return int(p.frame()[std::size_t(y) * 256 + std::size_t(x)]); };
    CHECK(px(0, 0) == 0x21 && px(7, 7) == 0x21 && px(8, 0) == 0x0f && px(0, 8) == 0x0f && px(8, 8) == 0x21 && px(16, 0) == 0x2a);
    CHECK(px(207, 100) == 0x27 && px(200, 100) == 0x0f && px(207, 107) == 0x27 && px(207, 108) == 0x0f && px(207, 99) == 0x0f);
    CHECK(!(p.read(2) & 0x40));
    // Scrolled by (3, 2), with sprite 0 over the picture now, behind the background.
    sprite(0, 2, 1, 0x20, 2);
    ppu_to(p, 250, 0);
    ppu_scroll(p, 3, 2, 0);
    ppu_to(p, 3, 3);
    CHECK(!(p.read(2) & 0x40));
    p.tick();  // its first pixel over the background: (2, 3)
    CHECK(p.read(2) & 0x40);
    ppu_to(p, 240, 0);
    CHECK(px(4, 5) == 0x21 && px(5, 0) == 0x0f && px(0, 6) == 0x0f && px(5, 6) == 0x21);
    CHECK(px(4, 3) == 0x21 && px(5, 3) == 0x16 && px(9, 3) == 0x16 && px(10, 3) == 0x0f);  // hidden, then seen
    CHECK(p.read(2) & 0x40);
    ppu_to(p, 0, 0);
    CHECK(!(p.read(2) & 0xe0));  // cleared before the next picture
    // Nine sprites on a line: eight are drawn, and the chip says so.
    for (std::size_t i = 0; i < 9; ++i) sprite(i, 49, 1, 0, int(100 + i * 10));
    ppu_to(p, 240, 0);
    CHECK(px(170, 50) == 0x16 && px(180, 50) == 0x0f && (p.read(2) & 0x20));
    // The left eight pixels can be hidden, and the colours greyed or tinted.
    ppu_to(p, 250, 0);
    p.write(1, 0x18 | 0x01 | 0x80);
    ppu_to(p, 240, 0);
    CHECK(px(0, 0) == (0x00 | 4 << 6) && px(13, 2) == (0x20 | 4 << 6));
    p.write(1, 0);

    // Memory through $2007: reads come one late except the palette, which has mirrors.
    ppu_addr(p, 0x2123);
    p.write(7, 0x77);
    p.write(7, 0x78);
    ppu_addr(p, 0x2923);  // the same place: one screen serves all four
    p.read(7);
    CHECK(p.read(7) == 0x77);
    CHECK(p.read(7) == 0x78);
    ppu_addr(p, 0x3f01);
    CHECK((p.read(7) & 0x3f) == 0x21);
    ppu_addr(p, 0x3f10);
    p.write(7, 0x05);
    CHECK(p.palette[0] == 0x05);
    p.set_screen(1);
    ppu_addr(p, 0x2123);
    p.write(7, 0x11);
    CHECK(p.vram[0x123] == 0x77 && p.vram[0x523] == 0x11);
    p.write(0, 4);  // steps of 32
    ppu_addr(p, 0x2000);
    p.write(7, 1);
    p.write(7, 2);
    CHECK(p.vram[0x400] == 1 && p.vram[0x420] == 2);

    // The frame: 341 x 262 dots, a dot less every other time while the picture is on; the
    // blank's flag comes up at line 241, dot 1, and is cleared by reading.
    auto frame_dots = [&] {
        int n = 0;
        const auto f = p.frames();
        while (p.frames() == f) {
            p.tick();
            ++n;
        }
        return n;
    };
    p.reset();
    frame_dots();
    const int still = frame_dots();
    CHECK(still == 341 * 262 && frame_dots() == still);
    p.write(1, 0x08);
    const int a = frame_dots(), b = frame_dots();
    CHECK(a + b == 2 * 341 * 262 - 1);
    p.write(0, 0x80);
    ppu_to(p, 241, 1);
    CHECK(!p.nmi_line());
    p.tick();
    CHECK(p.nmi_line());
    CHECK(p.read(2) & 0x80);
    CHECK(!p.nmi_line() && !(p.read(2) & 0x80));
    ppu_to(p, 241, 1);
    CHECK(!(p.read(2) & 0x80));  // read a dot early: it doesn't come up this time
    p.tick();
    CHECK(!p.nmi_line());
}

// --- sound ------------------------------------------------------------------------------

void test_apu() {
    nes::Apu a;
    a.reset();
    auto run = [&](int cycles) {
        for (int i = 0; i < cycles; ++i) a.tick();
    };
    std::vector<float> s;
    constexpr int kSecond = 1789773;
    auto tone = [&] {  // Hz, from the crossings in the second half of a second
        s.clear();
        run(kSecond);
        a.drain(s);
        int up = 0;
        for (std::size_t i = s.size() / 2 + 1; i < s.size(); ++i) up += s[i - 1] < 0 && s[i] >= 0;
        return up * 2;
    };
    CHECK(tone() == 0);
    CHECK(std::abs(int(s.size()) - 48000) <= 1);
    a.write(0x4015, 0x0f);
    a.write(0x4000, 0xbf);  // half duty, held, volume 15
    a.write(0x4002, 253);
    a.write(0x4003, 0);
    CHECK(std::abs(tone() - 440) <= 2);
    const auto [lo, hi] = std::minmax_element(s.begin() + 24000, s.end());
    CHECK(*hi - *lo > 0.14f && *hi - *lo < 0.20f);  // 0.149, and the ringing at its edges
    a.write(0x4002, 5);                             // too high: silent
    run(1000);
    CHECK(a.levels()[0] == 0);
    a.write(0x4000, 0xb0);
    a.write(0x4008, 0xff);  // triangle: an octave lower for the same period
    a.write(0x400a, 253);
    a.write(0x400b, 0);
    CHECK(std::abs(tone() - 220) <= 2);

    // Lengths: 2 half-frames, a half-frame being 1/120 s.
    a.reset();
    a.write(0x4015, 0x0f);
    a.write(0x4017, 0x40);
    a.write(0x4004, 0x1f);
    a.write(0x4007, 0x18);
    run(14000);
    CHECK(a.lengths_running() == 2);
    run(20000);
    CHECK(a.lengths_running() == 0);
    a.write(0x4007, 0x18);
    CHECK(a.lengths_running() == 2);
    a.write(0x4015, 0);  // off: the length goes at once, and can't be set
    CHECK(a.lengths_running() == 0);
    a.write(0x4007, 0x18);
    CHECK(a.lengths_running() == 0);
    // The envelope fades from 15 to 0; the sweep moves the pitch.
    auto loudest = [&](std::size_t channel) {
        int peak = 0;
        for (int i = 0; i < 9000; ++i) {
            a.tick();
            peak = std::max(peak, a.levels()[channel]);
        }
        return peak;
    };
    a.reset();
    a.write(0x4015, 0x0f);
    a.write(0x400c, 0x00);
    a.write(0x400e, 0x00);
    a.write(0x400f, 0x08);
    CHECK(loudest(3) == 15);
    run(150000);
    CHECK(loudest(3) == 0);
    a.write(0x4000, 0xbf);
    a.write(0x4002, 253);
    a.write(0x4003, 0);
    CHECK(loudest(0) == 15);
    a.write(0x4001, 0x81);  // up by half the period, each half-frame: out of range after a few
    run(kSecond / 4);
    CHECK(loudest(0) == 0);

    // The frame counter's interrupt, once a 60th of a second, cleared by reading $4015.
    a.reset();
    a.write(0x4017, 0);
    run(29800);
    CHECK(!a.irq());
    run(100);
    CHECK(a.irq());
    CHECK(a.read_status() & 0x40);
    CHECK(!a.irq());

    // Samples: 17 bytes of ones push the level up by 2 a bit, then an interrupt.
    a.reset();
    a.write(0x4017, 0x40);
    a.write(0x4010, 0x8f);
    a.write(0x4011, 0);
    a.write(0x4012, 0x01);
    a.write(0x4013, 0x01);
    a.write(0x4015, 0x10);
    CHECK(a.wants_sample() && a.sample_address() == 0xc040);
    int fetched = 0;
    for (int i = 0; i < 54 * 8 * 20; ++i) {
        if (a.wants_sample()) {
            a.give_sample(0xff);
            ++fetched;
        }
        a.tick();
    }
    CHECK(fetched == 17 && a.irq() && a.levels()[4] == 126);
    CHECK((a.read_status() & 0x90) == 0x80);
}

// Many dots or cycles at once leave the chips as one at a time does, whatever is written in
// between, and nothing the CPU watches for moves before until_event() says it may.
void test_batches(bool pal) {
    auto bytes = [](auto& chip) {
        StateIO s = StateIO::saver();
        chip.serialize(s);
        return s.buffer();
    };
    std::mt19937 rng(341);
    {
        auto a = std::make_unique<nes::Ppu>(), b = std::make_unique<nes::Ppu>();
        a->set_pal(pal);
        b->set_pal(pal);
        for (auto& v : a->chr) v = std::uint8_t(rng());
        for (auto& v : a->vram) v = std::uint8_t(rng());
        for (auto& v : a->oam) v = std::uint8_t(rng());
        for (auto& v : a->palette) v = rng() & 0x3f;
        b->chr = a->chr;
        b->vram = a->vram;
        b->oam = a->oam;
        b->palette = a->palette;
        int bad = 0;
        for (int i = 0; i < 60000 && !bad; ++i) {
            const std::uint32_t due = b->until_event();
            const std::uint32_t n = i % 50 == 0 ? due : rng() % (i % 7 == 0 ? 3000 : 60);
            const bool line = a->nmi_line();
            const auto frames = a->frames();
            for (std::uint32_t k = 0; k < n; ++k) {
                a->tick();
                if (k + 1 < due) bad += a->nmi_line() != line || a->frames() != frames;
            }
            b->run(n);
            if (rng() % 3 == 0) {
                const int reg = int(rng() % 8);
                const auto v = std::uint8_t(reg == 1 ? (rng() % 4 ? rng() | 0x18 : rng()) : rng());
                if (reg == 2 || rng() % 8 == 0) bad += a->read(reg) != b->read(reg);
                else {
                    a->write(reg, v);
                    b->write(reg, v);
                }
            }
            if (i % 16 == 0) bad += bytes(*a) != bytes(*b);
        }
        CHECK(bad == 0 && a->frames() > 50);
    }
    nes::Apu a, b;
    a.set_pal(pal);
    b.set_pal(pal);
    std::vector<float> sa, sb;
    int bad = 0;
    for (int i = 0; i < 60000 && !bad; ++i) {
        const std::uint32_t due = b.until_event();
        const std::uint32_t n = i % 10 == 0 ? std::min(due, 40000u) : rng() % (i % 7 == 0 ? 3000 : 60);
        const bool irq = a.irq(), wants = a.wants_sample();
        for (std::uint32_t k = 0; k < n; ++k) {
            a.tick();
            if (k + 1 < due) bad += a.irq() != irq || a.wants_sample() != wants;
        }
        b.run(n);
        bad += a.wants_sample() != b.wants_sample();
        if (a.wants_sample()) {
            const auto v = std::uint8_t(rng());
            a.give_sample(v);
            b.give_sample(v);
        }
        if (rng() % 3 == 0) {
            int reg = 0x4000 + int(rng() % 0x18);
            if (reg == 0x4014 || reg == 0x4016) reg = 0x4015;
            auto v = std::uint8_t(rng());
            if (reg == 0x4015 && rng() % 4) v |= 0x1f;
            if (reg == 0x4015 && rng() % 4 == 0) bad += a.read_status() != b.read_status();
            a.write(std::uint16_t(reg), v);
            b.write(std::uint16_t(reg), v);
        }
        if (i % 16 == 0) {
            sa.clear();
            sb.clear();
            a.drain(sa);
            b.drain(sb);
            bad += bytes(a) != bytes(b) || sa != sb;
        }
    }
    CHECK(bad == 0);
}

// --- the console ------------------------------------------------------------------------

// A program that sets a picture up, copies sprites each frame and reads both controller
// ports 25 times into $40 and $60; $10 counts frames, $12 adds up what the pads say.
nes::Cartridge program(int submapper) {
    std::vector<std::uint8_t> b(0x8000, 0xea);
    auto put = [&](int at, std::initializer_list<int> bytes) {
        for (int v : bytes) b[std::size_t(at++ - 0x8000)] = std::uint8_t(v);
        return at;
    };
    const int loop = put(0x8000, {0x78, 0xa2, 0xff, 0x9a,  // SEI; LDX #$FF; TXS
                                  0x2c, 0x02, 0x20, 0x10, 0xfb,                    // wait for the blank, twice
                                  0x2c, 0x02, 0x20, 0x10, 0xfb,
                                  0xa9, 0x13, 0x8d, 0x01, 0xa0,                    // LDA #$13; STA $A001: bank, screen 1
                                  0xad, 0x00, 0x90, 0x85, 0x20,                    // $20 = the bank's number
                                  0xa9, 0x3f, 0x8d, 0x06, 0x20, 0xa9, 0x00, 0x8d, 0x06, 0x20,  // palette entry 0
                                  0xa9, 0x21, 0x8d, 0x07, 0x20,
                                  0xa9, 0x24, 0x8d, 0x06, 0x20, 0xa9, 0x00, 0x8d, 0x06, 0x20,  // a byte on the screen
                                  0xa9, 0x55, 0x8d, 0x07, 0x20,
                                  0xa9, 0x80, 0x8d, 0x00, 0x20});                  // NMI on
    put(loop, {0xe6, 0x30, 0x4c, loop & 0xff, loop >> 8});                         // INC $30; JMP loop
    put(0x9100, {0x48, 0x8a, 0x48, 0xe6, 0x10,                                     // NMI: save A, X; INC $10
                 0xa5, 0x10, 0x8d, 0x00, 0x03,                                     // $0300 = frames: the first sprite's Y
                 0xa9, 0x00, 0x8d, 0x03, 0x20, 0xa9, 0x03, 0x8d, 0x14, 0x40,       // sprites from page 3
                 0xa9, 0x01, 0x8d, 0x16, 0x40, 0xa9, 0x00, 0x8d, 0x16, 0x40,       // strobe
                 0xa2, 0x00,                                                       // 25 reads of each port
                 0xad, 0x16, 0x40, 0x95, 0x40, 0xad, 0x17, 0x40, 0x95, 0x60,
                 0xe8, 0xe0, 0x19, 0xd0, 0xf1,
                 0xa5, 0x47, 0x18, 0x65, 0x12, 0x65, 0x40, 0x85, 0x12,             // $12 += Right + A
                 0x68, 0xaa, 0x68, 0x40});
    put(0xa001, {0x11});  // what the write's bus conflict leaves of $13
    put(0xfffa, {0x00, 0x91, 0x00, 0x80, 0x00, 0x91});
    nes::Cartridge c;
    std::string err;
    CHECK(nes::parse_cart(ines(b, 4, 7, submapper), &c, &err));
    return c;
}

void test_console() {
    auto m = std::make_unique<nes::Nes>(program(2));
    m->set_pad(0, 0x81);  // A, Right
    m->set_pad(1, 0x02);  // B
    m->set_pad(2, 0x10);  // Up
    m->set_pad(3, 0x40);  // Left
    for (int i = 0; i < 10; ++i) m->run_frame();
    const auto& r = m->ram();
    CHECK(m->bank() == 1 && r[0x20] == 1);
    CHECK(m->ppu().palette[0] == 0x21 && m->ppu().vram[0x400] == 0x55 && m->ppu().frame()[0] == 0x21);
    CHECK(r[0x10] >= 6 && r[0x10] <= 9);
    CHECK(m->ppu().oam[0] == r[0x10] && m->ppu().oam[4] == 0);
    auto word = [&](int at) {
        std::uint32_t v = 0;
        for (int i = 0; i < 24; ++i) v |= std::uint32_t(r[std::size_t(at + i)] & 1) << i;
        return v;
    };
    CHECK(word(0x40) == 0x081081 && word(0x60) == 0x044002);  // pad, the adapter's pad, its mark
    CHECK((r[0x58] & 1) && (r[0x40] & 0xe0) == 0x40);         // ones after that; the bus's top bits
    // A frame is 29,780.7 cycles, give or take an instruction.
    const auto c0 = m->cycles();
    for (int i = 0; i < 100; ++i) m->run_frame();
    CHECK(std::abs(double(m->cycles() - c0) - 100 * 341 * 262 / 3.0) < 8);

    // Without the conflict the whole value lands.
    auto plain = std::make_unique<nes::Nes>(program(1));
    for (int i = 0; i < 10; ++i) plain->run_frame();
    CHECK(plain->bank() == 3 && plain->ram()[0x20] == 3);
}

void test_machine() {
    using nes::NesMachine;
    PlayerInput p;
    CHECK(NesMachine::pad_bits(p, false) == 0 && NesMachine::pad_bits(p, true) == 0x08);
    p.pedal = 255;
    p.steer = -1;
    p.vertical = 1;
    CHECK(NesMachine::pad_bits(p, false) == (0x01 | 0x40 | 0x20));
    p = {};
    p.nitro = true;
    p.steer = 1;
    p.vertical = -1;
    CHECK(NesMachine::pad_bits(p, false) == (0x03 | 0x80 | 0x10));

    const auto& rgb = nes::palette_rgb();
    auto red = [&](int i) { return int(rgb[std::size_t(i)] >> 16); };
    auto green = [&](int i) { return int(rgb[std::size_t(i)] >> 8 & 0xff); };
    auto blue = [&](int i) { return int(rgb[std::size_t(i)] & 0xff); };
    CHECK(rgb[0x0f] == 0 && rgb[0x1d] == 0 && rgb[0x20] == 0xffffff && rgb[0x30] == 0xffffff);
    CHECK(std::abs(red(0) - blue(0)) <= 1 && red(0) < red(0x10));
    CHECK(blue(0x12) > red(0x12) && red(0x16) > blue(0x16) && green(0x1a) > red(0x1a) && green(0x1a) > blue(0x1a));
    CHECK(red(0x40 | 0x20) > blue(0x40 | 0x20));  // the red emphasis dims the others

    NesMachine m(program(2));
    CHECK(m.audio_channels() == 1 && m.players() == 4 && !m.splits_sound());
    CHECK(std::abs(m.frame_rate_hz() - 60.0988) < 0.001);
    CHECK(m.frame().direct && m.frame().width == 256 && m.frame().height == 240);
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
    CHECK(std::abs(double(sound.size()) - 60.0 / m.frame_rate_hz() * 48000.0) < 400);  // the first frame is short
    std::vector<std::uint8_t> state;
    CHECK(m.save_state(state));
    auto play = [&] {
        sound.clear();
        for (int f = 60; f < 120; ++f) {
            m.run_frame(inputs(f));
            m.drain_audio(sound);
        }
        return std::pair(m.frame().xrgb, sound);
    };
    const auto first = play();
    const auto hash = m.sync_hash();
    CHECK(m.console().ram()[0x12] != 0);
    CHECK(m.load_state(state.data(), state.size()) && m.frame_number() == 60);
    CHECK(play() == first && m.sync_hash() == hash);
    std::vector<std::uint8_t> bad(state.begin(), state.begin() + std::ptrdiff_t(state.size() / 2));
    CHECK(!m.load_state(bad.data(), bad.size()) && m.sync_hash() == hash);
    bad = state;
    bad[0] ^= 0xff;
    CHECK(!m.load_state(bad.data(), bad.size()) && m.sync_hash() == hash);
}

// --- recompiled code --------------------------------------------------------------------

// Every opcode, from random states and with the interrupt lines moving in the middle of it,
// through the interpreter and through the recompiler's code: the same registers after, and
// the same bus accesses in the same order.
void test_recompiled_singles(recomp::Compiler& cc) {
    namespace m65 = recomp::m65;
    constexpr std::uint16_t kPc = 0x80f0;  // near the end of a page: branches cross it or not
    std::string src = m65::m6502_sem_source();
    char name[16];
    for (int op = 0; op < 256; ++op) {
        std::snprintf(name, sizeof name, "m65i_%02x", op);
        src += std::string("int ") + name + "(m6502_regs* r, const uint8_t* k) {\n    (void)k;\n" +
               m65::instruction_body(std::uint8_t(op), kPc, nullptr);
        if (!m65::sets_pc(std::uint8_t(op)))
            src += "    r->pc = " + std::to_string(kPc + m6502::instruction_length(std::uint8_t(op))) + ";\n";
        src += "    r->instructions++;\n    return 0;\n}\n";
    }
    const auto mod = cc.compile(src, {});
    if (!mod) {
        std::printf("FAIL 6502 singles: %s\n", cc.error().substr(0, 1000).c_str());
        ++failures;
        return;
    }
    struct LineBus : TestBus {
        m6502::Cpu* cpu = nullptr;
        std::array<std::uint8_t, 12> lines{};  // by access: bit 0 an NMI, bit 1 the IRQ line
        LineBus() {
            read = [](void* c, std::uint16_t a) -> std::uint8_t { return static_cast<LineBus*>(static_cast<TestBus*>(c))->access(a, 0, false); };
            write = [](void* c, std::uint16_t a, std::uint8_t v) { static_cast<LineBus*>(static_cast<TestBus*>(c))->access(a, v, true); };
            fetch = [](void* c, m6502_regs* r, std::uint16_t a, std::uint32_t n) {
                for (; n; --n, ++a) {
                    static_cast<LineBus*>(static_cast<TestBus*>(c))->access(a, 0, false);
                    m65_poll(r);
                }
            };
        }
        std::uint8_t access(std::uint16_t a, std::uint8_t v, bool w) {
            const std::uint8_t l = lines[std::min(log.size(), lines.size() - 1)];
            if (w) mem[a] = v;
            log.push_back({a, mem[a], w});
            if (l & 1) cpu->nmi_pending = 1;
            cpu->irq_line = l >> 1 & 1;
            return mem[a];
        }
    } b1, b2;
    std::mt19937 rng(2003);
    for (auto& b : b1.mem) b = std::uint8_t(rng());
    b2.mem = b1.mem;
    int bad = 0;
    for (int op = 0; op < 256; ++op) {
        std::snprintf(name, sizeof name, "m65i_%02x", op);
        const auto fn = reinterpret_cast<int (*)(m6502_regs*, const std::uint8_t*)>(mod->symbol(name));
        CHECK(fn != nullptr);
        if (!fn) return;
        for (int n = 0; n < 200; ++n) {
            b1.mem[kPc] = b2.mem[kPc] = std::uint8_t(op);
            for (std::uint16_t i = 1; i < 3; ++i) b1.mem[kPc + i] = b2.mem[kPc + i] = std::uint8_t(rng());
            for (auto& l : b1.lines) l = std::uint8_t((rng() % 12 == 0) | (rng() % 3 == 0) << 1);
            b2.lines = b1.lines;
            m6502::Cpu c1;
            c1.pc = kPc;
            c1.a = std::uint8_t(rng());
            c1.x = std::uint8_t(rng());
            c1.y = std::uint8_t(rng());
            c1.s = std::uint8_t(rng());
            c1.p = std::uint8_t((rng() & ~unsigned(M65_B)) | M65_U);
            c1.poll = rng() & 1;
            m6502::Cpu c2 = c1;
            c1.bus = &b1;
            c2.bus = &b2;
            b1.cpu = &c1;
            b2.cpu = &c2;
            b1.log.clear();
            b2.log.clear();
            const std::uint8_t k[3] = {b2.mem[kPc], b2.mem[kPc + 1], b2.mem[kPc + 2]};
            c1.step();
            fn(&c2, k);
            const bool same = c1.pc == c2.pc && c1.a == c2.a && c1.x == c2.x && c1.y == c2.y && c1.s == c2.s && c1.p == c2.p &&
                              c1.jammed == c2.jammed && c1.poll == c2.poll && c1.poll_before == c2.poll_before &&
                              c1.nmi_pending == c2.nmi_pending && c1.instructions == c2.instructions && b1.log == b2.log;
            if (!same && bad++ < 8)
                std::printf("FAIL 6502 recompiled %02x (%s): pc %04x/%04x p %02x/%02x a %02x/%02x poll %d%d/%d%d cycles %zu/%zu\n", op,
                            m6502::mnemonic(std::uint8_t(op)), c1.pc, c2.pc, c1.p, c2.p, c1.a, c2.a, c1.poll_before, c1.poll,
                            c2.poll_before, c2.poll, b1.log.size(), b2.log.size());
            for (const auto& w : b1.log) b2.mem[w.addr] = b1.mem[w.addr];
        }
    }
    failures += bad;
}

// Finding code, and whole consoles: one on recompiled code beside an interpreted one.
void test_recompiled_console(recomp::Compiler& cc) {
    namespace m65 = recomp::m65;
    {
        std::vector<std::uint8_t> rom(0x10000, 0x02);
        auto put = [&](std::size_t at, std::initializer_list<int> bytes) {
            for (int v : bytes) rom[at++] = std::uint8_t(v);
        };
        put(0x8000, {0x20, 0x10, 0x80, 0xd0, 0x03, 0x6c, 0x00, 0x03, 0x4c, 0x20, 0x80});  // bank 1: JSR; BNE +3; JMP (); JMP
        put(0x8010, {0x8d, 0x00, 0x80, 0x60});  // STA $8000; RTS
        put(0x8020, {0x20, 0x00, 0x03, 0xea, 0x40});  // JSR to RAM; NOP; RTI
        put(0xfffc, {0x00, 0x80});
        m65::CodeMap map(rom.data(), rom.size());
        map.add_vectors();
        map.discover();
        for (const std::uint32_t at : {0x8000, 0x8003, 0x8005, 0x8008, 0x8010, 0x8013, 0x8020, 0x8023, 0x8024}) CHECK(map.contains(at));
        CHECK(!map.contains(0x8002) && !map.contains(0x8025));
        m65::CodeMap again(rom.data(), rom.size());
        again.load_entries(map.save_entries() + "zzz\nfffff\n");
        again.discover();
        CHECK(again.instruction_count() == map.instruction_count());
        const std::uint8_t sta_rom[] = {0x8d, 0x00, 0x80}, sta_ram[] = {0x8d, 0xff, 0x7f}, sta_x[] = {0x9d, 0x80, 0x7f},
                           lda[] = {0xad, 0x00, 0x80}, inc_ind[] = {0x91, 0x10, 0x00};
        CHECK(m65::may_switch_bank(sta_rom) && !m65::may_switch_bank(sta_ram) && m65::may_switch_bank(sta_x));
        CHECK(!m65::may_switch_bank(lda) && m65::may_switch_bank(inc_ind));
    }
    auto plain = std::make_unique<nes::NesMachine>(program(2)), fast = std::make_unique<nes::NesMachine>(program(2));
    m65::Runtime rt(fast->prg().data(), fast->prg().size());
    std::string err;
    const bool built = rt.build(cc, "", &err);
    if (!built) std::printf("FAIL 6502 program: %s\n", err.substr(0, 1000).c_str());
    CHECK(built);
    fast->set_runtime(&rt);
    std::mt19937 rng(7);
    std::vector<std::uint8_t> s1, s2;
    bool same = true;
    for (int f = 0; f < 300 && same; ++f) {
        MachineInputs in;
        for (auto& p : in.player) {
            p.pedal = rng() & 1 ? 255 : 0;
            p.steer = std::int8_t(int(rng() % 3) - 1);
        }
        plain->run_frame(in);
        fast->run_frame(in);
        plain->save_state(s1);
        fast->save_state(s2);
        same = s1 == s2 && plain->frame().xrgb == fast->frame().xrgb;
        if (f == 150) fast->load_state(s1.data(), s1.size());
    }
    CHECK(same);
    // All but the interrupts ran compiled (the switch to bank 1, too), and nothing was missing.
    CHECK(rt.stats().compiled_calls > 0 && rt.stats().interpreted_steps < 310 && rt.stats().misses == 0 && !rt.has_new_entries());
}

void test_recompiled() {
    recomp::Compiler cc;
    if (!cc.load()) {
        std::printf("FAIL embedded compiler: %s\n", cc.error().c_str());
        ++failures;
        return;
    }
    test_recompiled_singles(cc);
    test_recompiled_console(cc);
}

} // namespace

// The game's events, on hand-made RAM: a two-player race on a reversed track with laps, a
// nitro, landings, a wall and bumps, the running order, a pause, and the result read once the
// results screen is up; the demo reports nothing.
void test_watcher() {
    namespace R = nes::ram;
    using K = GameEventKind;
    std::vector<std::uint8_t> m(0x800, 0);
    auto screen = [&](std::uint16_t a) {
        m[R::kScreen] = std::uint8_t(a);
        m[R::kScreen + 1] = std::uint8_t(a >> 8);
    };
    auto rec = [&](int t, int field) -> std::uint8_t& { return m[std::size_t(R::kTruck + R::kTruckSize * t + field)]; };
    nes::Watcher w;
    std::vector<GameEvent> ev;
    auto step = [&] {
        ev.clear();
        w.update(m.data(), ev);
    };
    screen(R::Screens{}.menu);
    m[R::kPlaying] = 0xff;
    m[R::kPlayers] = 2;
    step();
    CHECK(ev.empty() && !w.view().attract && w.view().humans() == 2);
    CHECK(nes::presence_text(w) == "Getting ready to race");
    m[R::kRace] = 1;
    m[R::kPlayers] = 175;  // the picture unpacked over it
    step();
    CHECK(ev.empty() && w.view().humans() == 0 && nes::presence_text(w) == "Between races");
    m[R::kPlayers] = 2;
    m[R::kTrack] = 8 + 5;
    for (int t = 0; t < 4; ++t) {
        rec(t, R::kLap) = 1;
        rec(t, R::kNitro) = 25;
        rec(t, R::kCheckpoint) = t ? 4 : 0;
    }
    screen(R::Screens{}.race);
    step();
    CHECK(ev.size() == 1 && ev[0].kind == K::RaceStart && ev[0].value == 5 && w.view().reverse);
    CHECK(std::string(nes::track_name(5)) == "Fandango" && nes::track_name(8) == nullptr);
    CHECK(w.position(0) == -1);
    CHECK(nes::presence_text(w) == "Fandango (reverse), lap 1 of 4 (2 players)");
    // Checkpoints count up on a reversed track; trucks level on them keep their order.
    rec(2, R::kCheckpoint) = 8;
    step();
    CHECK(ev.empty() && w.position(2) == 0 && w.position(1) == 1 && w.position(3) == 2 && w.position(0) == 3);
    rec(0, R::kCheckpoint) = 8;
    step();
    CHECK(w.position(2) == 0 && w.position(0) == 1);
    rec(0, R::kLap) = 2;
    rec(0, R::kCheckpoint) = 0;
    rec(2, R::kLap) = 2;  // the computer's: no event
    rec(1, R::kNitro) = 24;
    step();
    CHECK(ev.size() == 2 && ev[0].kind == K::Lap && ev[0].truck == 0 && ev[0].value == 1);
    CHECK(ev[1].kind == K::Nitro && ev[1].truck == 1 && ev[1].value == 24 && w.nitros_used(1) == 1);
    CHECK(nes::presence_text(w) == "Fandango (reverse), lap 2 of 4, 2nd place (2 players)");
    // In the air and down: a long jump, one with a pause in it, a hop, then a computer truck's.
    auto jump = [&](int t, int frames, int paused = 0) {
        rec(t, R::kAirborne) = 1;
        for (int i = 0; i < frames + paused; ++i) {
            screen(i >= frames / 2 && i < frames / 2 + paused ? R::Screens{}.paused : R::Screens{}.race);
            step();
            CHECK(ev.empty());
        }
        rec(t, R::kAirborne) = 0;
        step();
    };
    jump(0, 20);
    CHECK(ev.size() == 1 && ev[0].kind == K::Landing && ev[0].truck == 0 && ev[0].value == 91);
    jump(1, 17, 50);
    CHECK(ev.size() == 1 && ev[0].truck == 1 && ev[0].value == 64);
    jump(1, 10, 50);
    CHECK(ev.empty());
    jump(2, 20);
    CHECK(ev.empty());
    // A wall, and the knock wearing off.
    for (const int k : {3, 2, 1, 0}) {
        m[R::kKnock + 1] = std::uint8_t(k);
        step();
        CHECK(ev.size() == (k == 3 ? 1u : 0u));
        if (k == 3 && !ev.empty()) CHECK(ev[0].kind == K::WallHit && ev[0].truck == 1);
    }
    // Yellow runs into blue, then blue into red: the knock is the bump's, not a wall's.
    m[R::kContact + 4 * 2 + 1] = 1;
    m[R::kKnock + 2] = 3;
    step();
    CHECK(ev.size() == 1 && ev[0].kind == K::Bump && ev[0].truck == 1 && ev[0].value == 2);
    m[R::kContact + 4 * 2 + 1] = 2;
    step();
    CHECK(ev.empty());
    m[R::kContact + 4 * 2 + 1] = 0;
    m[R::kContact + 4 * 0 + 2] = 1;
    m[R::kKnock + 0] = 3;
    step();
    CHECK(ev.size() == 1 && ev[0].kind == K::Bump && ev[0].truck == 0 && ev[0].value == 2);
    // A pause is still the race.
    screen(R::Screens{}.paused);
    step();
    CHECK(ev.empty() && w.view().racing);
    screen(R::Screens{}.race);
    step();
    CHECK(ev.empty());
    // The race over: nothing until the results screen, which has the order and the prizes.
    screen(0x81cd);
    for (int i = 0; i < 25; ++i) {
        step();
        CHECK(ev.empty() && !w.view().racing);
    }
    screen(R::Screens{}.menu);
    const std::uint8_t order[4] = {1, 3, 0, 2};
    for (int i = 0; i < 4; ++i) m[std::size_t(R::kOrder + i)] = order[i];
    rec(1, R::kMoney + 2) = 1;
    rec(1, R::kMoney + 3) = 6;
    for (int i = 1; i < R::kResultDelay; ++i) {
        step();
        CHECK(ev.empty());
    }
    step();
    CHECK(ev.size() == 2 && ev[0].kind == K::RaceResult && ev[0].truck == 0 && ev[0].value == 3);
    CHECK(ev.size() == 2 && ev[1].truck == 1 && ev[1].value == 1 && w.view().truck[1].money == 160000);
    for (int i = 0; i < 10; ++i) {
        step();
        CHECK(ev.empty());
    }
    // A player who has quit is the computer's; loading a state while results wait drops them.
    m[R::kOut] = 0xff;
    screen(R::Screens{}.race);
    step();
    CHECK(ev.size() == 1 && w.view().humans() == 1 && !w.view().truck[0].human);
    screen(0x81cd);
    step();
    w.resync();
    screen(R::Screens{}.menu);
    for (int i = 0; i < 10; ++i) {
        step();
        CHECK(ev.empty());
    }
    // The demo: nobody playing.
    m[R::kPlaying] = 0;
    screen(R::Screens{}.race);
    step();
    rec(1, R::kLap) = 4;
    rec(1, R::kNitro) = 9;
    step();
    screen(R::Screens{}.menu);
    for (int i = 0; i < 10; ++i) {
        step();
        CHECK(ev.empty());
    }
    CHECK(nes::presence_text(w) == "On the title screen");
}

int nes_unit_tests() {
    test_against_65816();
    test_cycle_counts();
    test_bus_traces();
    test_undocumented();
    test_interrupts();
    test_cart();
    test_ppu();
    test_apu();
    test_batches(false);
    test_batches(true);
    test_console();
    test_machine();
    test_watcher();
    test_recompiled();
    return failures;
}
