// 80186 core tests. Run with --bench to also print a throughput figure.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <vector>

#include "cpu/i186/i186.h"

using offroad::i186::Bus;
using offroad::i186::Cpu;

static int g_failures = 0;
static int g_checks = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        ++g_checks;                                                                 \
        if (!(cond)) {                                                              \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);             \
            ++g_failures;                                                           \
        }                                                                           \
    } while (0)

namespace {

enum : std::uint16_t { F_CF = 0x001, F_PF = 0x004, F_AF = 0x010, F_ZF = 0x040, F_SF = 0x080, F_TF = 0x100,
                       F_IF = 0x200, F_DF = 0x400, F_OF = 0x800 };
constexpr std::uint16_t kArith = F_OF | F_SF | F_ZF | F_AF | F_PF | F_CF;

constexpr int AX = Cpu::AX, CX = Cpu::CX, DX = Cpu::DX, BX = Cpu::BX, SP = Cpu::SP, BP = Cpu::BP, SI = Cpu::SI, DI = Cpu::DI;
constexpr int ES = Cpu::ES, CS = Cpu::CS, SS = Cpu::SS, DS = Cpu::DS;

// Tiny hand assembler for the few forms the tests need.
struct Asm {
    std::vector<std::uint8_t> b;
    Asm& db(std::initializer_list<int> v) {
        for (int x : v) b.push_back(std::uint8_t(x));
        return *this;
    }
    Asm& mov(int r, int v) { return db({0xb8 + r, v & 0xff, (v >> 8) & 0xff}); }
    Asm& outw(int port, int v) { mov(DX, port); mov(AX, v); return db({0xef}); }  // OUT DX,AX
    Asm& inw(int port) { mov(DX, port); return db({0xed}); }                      // IN AX,DX
    Asm& marker(int port) { return db({0xe6, port}); }                            // OUT imm8,AL
};

void pcb_unmask_int0(Asm& a) { a.outw(0xff38, 0x0000); }  // I0CON: unmasked, edge, priority 0

struct IoWrite {
    std::uint16_t port, value, mask;
    std::uint64_t cycle;
};
struct Edge {
    int which, state;
    std::uint64_t cycle;  // Cpu::cycles (instruction boundary) at the callback
    std::uint64_t exact;  // Cpu::current_cycle() at the callback
};

struct Board {
    std::vector<std::uint8_t> mem = std::vector<std::uint8_t>(1u << 20, 0);
    Bus bus;
    Cpu cpu;
    std::vector<IoWrite> io_writes;
    std::vector<IoWrite> io_reads;
    std::uint16_t io_read_value = 0;
    std::vector<Edge> tmr;
    std::vector<std::pair<int, std::uint16_t>> cs;

    Board() {
        for (int p = 0; p < 256; ++p) {
            bus.rd[p] = &mem[std::size_t(p) << 12];
            bus.wr[p] = &mem[std::size_t(p) << 12];
        }
        bus.ctx = this;
        bus.io_r16 = [](void* c, std::uint16_t port, std::uint16_t mask) -> std::uint16_t {
            auto* b = static_cast<Board*>(c);
            b->io_reads.push_back({port, 0, mask, b->cpu.cycles});
            return b->io_read_value;
        };
        bus.io_w16 = [](void* c, std::uint16_t port, std::uint16_t v, std::uint16_t mask) {
            auto* b = static_cast<Board*>(c);
            b->io_writes.push_back({port, v, mask, b->cpu.cycles});
        };
        bus.chip_select = [](void* c, int offset, std::uint16_t data) {
            static_cast<Board*>(c)->cs.push_back({offset, data});
        };
        bus.tmrout = [](void* c, int which, int state) {
            auto* b = static_cast<Board*>(c);
            b->tmr.push_back({which, state, b->cpu.cycles, b->cpu.current_cycle()});
        };
        cpu.bus = &bus;
        cpu.reset();
    }
    Board(const Board&) = delete;
    Board& operator=(const Board&) = delete;

    void load(std::uint32_t addr, const std::vector<std::uint8_t>& bytes) {
        for (std::size_t i = 0; i < bytes.size(); ++i) mem[(addr + i) & 0xfffff] = bytes[i];
    }
    void load(std::uint32_t addr, const Asm& a) { load(addr, a.b); }
    void w16(std::uint32_t addr, std::uint16_t v) {
        mem[addr & 0xfffff] = std::uint8_t(v);
        mem[(addr + 1) & 0xfffff] = std::uint8_t(v >> 8);
    }
    std::uint16_t r16(std::uint32_t addr) const { return std::uint16_t(mem[addr & 0xfffff] | (mem[(addr + 1) & 0xfffff] << 8)); }
    void set_vector(int n, std::uint16_t seg, std::uint16_t off) {
        w16(std::uint32_t(n) * 4, off);
        w16(std::uint32_t(n) * 4 + 2, seg);
    }
    // Code at 1000:0000, stack at 7000:0100, data segments at 2000/3000.
    void start(const Asm& a, std::uint16_t seg = 0x1000, std::uint16_t off = 0) {
        load((std::uint32_t(seg) << 4) + off, a);
        cpu.set_sreg(CS, seg);
        cpu.set_ip(off);
        cpu.set_sreg(SS, 0x7000);
        cpu.set_reg(SP, 0x0100);
        cpu.set_sreg(DS, 0x2000);
        cpu.set_sreg(ES, 0x3000);
    }
    bool run_to_halt(int max_steps = 1000000) {
        for (int i = 0; i < max_steps && !cpu.halted(); ++i) cpu.step();
        return cpu.halted();
    }
    void run_for(std::uint64_t clocks) { cpu.run_until(cpu.cycles + clocks); }
};

// Executes `code` (n steps) with the given registers/flags and returns the board for checks.
std::unique_ptr<Board> exec(std::initializer_list<int> code, std::initializer_list<std::pair<int, int>> regs,
                            std::uint16_t flags = 0xf002, int steps = 1) {
    auto b = std::make_unique<Board>();
    Asm a;
    a.db(code);
    b->start(a);
    for (auto [r, v] : regs) b->cpu.set_reg(r, std::uint16_t(v));
    b->cpu.set_flags(flags);
    for (int i = 0; i < steps; ++i) b->cpu.step();
    return b;
}

std::uint16_t arith(const Board& b) { return b.cpu.flags() & kArith; }

// --- tests ---------------------------------------------------------------------------------

void test_reset_vector() {
    Board b;
    CHECK(b.cpu.cs() == 0xffff);
    CHECK(b.cpu.ip() == 0x0000);
    CHECK(b.cpu.pc() == 0xffff0);
    CHECK(b.cpu.flags() == 0xf002);
    CHECK(b.cpu.relocation() == 0x20ff);
    CHECK(b.cpu.chip_selects().upper == 0xfffb);
    b.load(0xffff0, {0xea, 0x00, 0x04, 0x00, 0x00});  // JMP 0000:0400
    b.load(0x00400, {0x90, 0xf4});                    // NOP; HLT
    CHECK(b.cpu.step() == 14);                         // JMP far
    CHECK(b.cpu.pc() == 0x400);
    CHECK(b.cpu.step() == 2);  // NOP
    b.cpu.step();
    CHECK(b.cpu.halted());

    // Held in reset: nothing executes, time still passes; release restarts at FFFF:0000.
    b.cpu.set_reset(true);
    CHECK(b.cpu.pc() == 0xffff0);
    CHECK(!b.cpu.halted());
    const std::uint64_t t = b.cpu.cycles;
    b.run_for(1000);
    CHECK(b.cpu.cycles == t + 1000);
    CHECK(b.cpu.pc() == 0xffff0);
    b.cpu.set_reset(false);
    b.cpu.step();
    CHECK(b.cpu.pc() == 0x400);
}

void test_alu_flags() {
    {   // ADD AL,1: 7F -> 80
        auto b = exec({0x04, 0x01}, {{AX, 0x007f}});
        CHECK((b->cpu.reg(AX) & 0xff) == 0x80);
        CHECK(arith(*b) == (F_OF | F_SF | F_AF));
    }
    {   // ADD AL,1: FF -> 00
        auto b = exec({0x04, 0x01}, {{AX, 0x00ff}});
        CHECK((b->cpu.reg(AX) & 0xff) == 0x00);
        CHECK(arith(*b) == (F_CF | F_ZF | F_AF | F_PF));
    }
    {   // ADC AL,0 with CF: FF -> 00
        auto b = exec({0x14, 0x00}, {{AX, 0x00ff}}, 0xf003);
        CHECK((b->cpu.reg(AX) & 0xff) == 0x00);
        CHECK(arith(*b) == (F_CF | F_ZF | F_AF | F_PF));
    }
    {   // ADD AX,BX (01 D8): 7FFF + 1
        auto b = exec({0x01, 0xd8}, {{AX, 0x7fff}, {BX, 0x0001}});
        CHECK(b->cpu.reg(AX) == 0x8000);
        CHECK(arith(*b) == (F_OF | F_SF | F_AF | F_PF));
        CHECK(b->cpu.cycles == 3);
    }
    {   // SUB AL,1: 00 -> FF
        auto b = exec({0x2c, 0x01}, {{AX, 0x0000}});
        CHECK((b->cpu.reg(AX) & 0xff) == 0xff);
        CHECK(arith(*b) == (F_CF | F_SF | F_AF | F_PF));
    }
    {   // SUB AX,1: 8000 -> 7FFF
        auto b = exec({0x2d, 0x01, 0x00}, {{AX, 0x8000}});
        CHECK(b->cpu.reg(AX) == 0x7fff);
        CHECK(arith(*b) == (F_OF | F_AF | F_PF));
    }
    {   // SBB AL,0 with CF: 00 -> FF
        auto b = exec({0x1c, 0x00}, {{AX, 0x0000}}, 0xf003);
        CHECK((b->cpu.reg(AX) & 0xff) == 0xff);
        CHECK(arith(*b) == (F_CF | F_SF | F_AF | F_PF));
    }
    {   // SBB AX,BX (19 D8) without CF
        auto b = exec({0x19, 0xd8}, {{AX, 0x1000}, {BX, 0x0001}});
        CHECK(b->cpu.reg(AX) == 0x0fff);
        CHECK(arith(*b) == (F_AF | F_PF));
    }
    {   // CMP AL,80h with AL=7F: result FF, AL unchanged
        auto b = exec({0x3c, 0x80}, {{AX, 0x007f}});
        CHECK((b->cpu.reg(AX) & 0xff) == 0x7f);
        CHECK(arith(*b) == (F_CF | F_OF | F_SF | F_PF));
    }
    {   // CMP AX,AX -> ZF
        auto b = exec({0x39, 0xc0}, {{AX, 0x1234}});
        CHECK(arith(*b) == (F_ZF | F_PF));
    }
    {   // INC AX: 7FFF -> 8000, CF preserved
        auto b = exec({0x40}, {{AX, 0x7fff}}, 0xf003);
        CHECK(b->cpu.reg(AX) == 0x8000);
        CHECK(arith(*b) == (F_OF | F_SF | F_AF | F_PF | F_CF));
    }
    {   // DEC BX: 8000 -> 7FFF, CF preserved (clear)
        auto b = exec({0x4b}, {{BX, 0x8000}});
        CHECK(b->cpu.reg(BX) == 0x7fff);
        CHECK(arith(*b) == (F_OF | F_AF | F_PF));
    }
    {   // INC BYTE: FE C0 (INC AL) FF -> 00, CF preserved
        auto b = exec({0xfe, 0xc0}, {{AX, 0x12ff}});
        CHECK(b->cpu.reg(AX) == 0x1200);
        CHECK(arith(*b) == (F_ZF | F_AF | F_PF));
    }
    {   // NEG AL: 01 -> FF
        auto b = exec({0xf6, 0xd8}, {{AX, 0x0001}});
        CHECK((b->cpu.reg(AX) & 0xff) == 0xff);
        CHECK(arith(*b) == (F_CF | F_SF | F_AF | F_PF));
    }
    {   // NEG AL: 80 -> 80 with OF
        auto b = exec({0xf6, 0xd8}, {{AX, 0x0080}});
        CHECK((b->cpu.reg(AX) & 0xff) == 0x80);
        CHECK(arith(*b) == (F_CF | F_OF | F_SF));
    }
    {   // NEG AX: 0 -> 0, CF clear
        auto b = exec({0xf7, 0xd8}, {{AX, 0x0000}}, 0xf003);
        CHECK(b->cpu.reg(AX) == 0);
        CHECK(arith(*b) == (F_ZF | F_PF));
    }
    {   // AND/OR/XOR clear CF/OF/AF
        auto b = exec({0x25, 0x0f, 0x00}, {{AX, 0x12f3}}, 0xfff3 & ~F_TF & ~F_IF & ~F_DF);
        CHECK(b->cpu.reg(AX) == 0x0003);
        CHECK(arith(*b) == F_PF);
        auto c = exec({0x0d, 0x00, 0x80}, {{AX, 0x0001}});
        CHECK(c->cpu.reg(AX) == 0x8001);
        CHECK(arith(*c) == F_SF);
        auto d = exec({0x31, 0xc0}, {{AX, 0x5555}});  // XOR AX,AX
        CHECK(d->cpu.reg(AX) == 0);
        CHECK(arith(*d) == (F_ZF | F_PF));
    }
    {   // ADD AL,8 ; DAA -> 0x17
        auto b = exec({0x04, 0x08, 0x27}, {{AX, 0x0009}}, 0xf002, 2);
        CHECK((b->cpu.reg(AX) & 0xff) == 0x17);
        CHECK((b->cpu.flags() & F_CF) == 0);
    }
    {   // 82 /0 with a negative immediate: MAME sets CF (quirk kept)
        auto b = exec({0x82, 0xc0, 0x80}, {{AX, 0x0010}});
        CHECK((b->cpu.reg(AX) & 0xff) == 0x90);
        CHECK((b->cpu.flags() & F_CF) != 0);
    }
}

void test_mul_div() {
    {   // MUL BL
        auto b = exec({0xf6, 0xe3}, {{AX, 0x0080}, {BX, 0x0002}});
        CHECK(b->cpu.reg(AX) == 0x0100);
        CHECK((b->cpu.flags() & (F_CF | F_OF)) == (F_CF | F_OF));
        CHECK(b->cpu.cycles == 26);
    }
    {   // MUL BL, no high part
        auto b = exec({0xf6, 0xe3}, {{AX, 0x0010}, {BX, 0x0002}});
        CHECK(b->cpu.reg(AX) == 0x0020);
        CHECK((b->cpu.flags() & (F_CF | F_OF)) == 0);
    }
    {   // MUL CX
        auto b = exec({0xf7, 0xe1}, {{AX, 0x1234}, {CX, 0x0100}});
        CHECK(b->cpu.reg(AX) == 0x3400);
        CHECK(b->cpu.reg(DX) == 0x0012);
        CHECK((b->cpu.flags() & (F_CF | F_OF)) == (F_CF | F_OF));
        CHECK(b->cpu.cycles == 35);
    }
    {   // IMUL BL: -1 * 2 = -2 (MAME sets CF/OF whenever AH != 0)
        auto b = exec({0xf6, 0xeb}, {{AX, 0x00ff}, {BX, 0x0002}});
        CHECK(b->cpu.reg(AX) == 0xfffe);
        CHECK((b->cpu.flags() & (F_CF | F_OF)) == (F_CF | F_OF));
    }
    {   // IMUL CX: -2 * 3 = -6
        auto b = exec({0xf7, 0xe9}, {{AX, 0xfffe}, {CX, 0x0003}});
        CHECK(b->cpu.reg(AX) == 0xfffa);
        CHECK(b->cpu.reg(DX) == 0xffff);
    }
    {   // DIV BL: 263 / 16
        auto b = exec({0xf6, 0xf3}, {{AX, 0x0107}, {BX, 0x0010}});
        CHECK(b->cpu.reg(AX) == 0x0710);
        CHECK(b->cpu.cycles == 29);
    }
    {   // DIV CX: 65536 / 3
        auto b = exec({0xf7, 0xf1}, {{AX, 0x0000}, {DX, 0x0001}, {CX, 0x0003}});
        CHECK(b->cpu.reg(AX) == 0x5555);
        CHECK(b->cpu.reg(DX) == 0x0001);
        CHECK(b->cpu.cycles == 38);
    }
    {   // IDIV BL: -7 / 2 = -3 r -1
        auto b = exec({0xf6, 0xfb}, {{AX, 0xfff9}, {BX, 0x0002}});
        CHECK(b->cpu.reg(AX) == 0xfffd);
    }
    {   // IDIV CX: -100000 / 7 = -14285 r -5
        auto b = exec({0xf7, 0xf9}, {{DX, 0xfffe}, {AX, 0x7960}, {CX, 0x0007}});
        CHECK(b->cpu.reg(AX) == 0xc833);
        CHECK(b->cpu.reg(DX) == 0xfffb);
    }
    // Divide errors: INT 0 with the return address after the instruction (MAME/8086 style).
    struct Case {
        std::initializer_list<int> code;
        std::uint16_t ax, dx, bx;
    };
    const Case cases[] = {
        {{0xf6, 0xf3}, 0x1234, 0, 0x0000},  // DIV BL by zero
        {{0xf6, 0xf3}, 0x1000, 0, 0x0002},  // DIV BL overflow
        {{0xf7, 0xf3}, 0x0000, 2, 0x0002},  // DIV BX overflow
        {{0xf6, 0xfb}, 0x8000, 0, 0x00ff},  // IDIV BL: -32768 / -1 overflow
        {{0xf7, 0xfb}, 0x0000, 0x8000, 0xffff},  // IDIV BX: INT32_MIN / -1
        {{0xd4, 0x00}, 0x0012, 0, 0},       // AAM 0
    };
    for (const Case& c : cases) {
        auto b = std::make_unique<Board>();
        Asm a;
        a.db(c.code);
        b->start(a);
        b->set_vector(0, 0x4000, 0x0010);
        b->cpu.set_reg(AX, c.ax);
        b->cpu.set_reg(DX, c.dx);
        b->cpu.set_reg(BX, c.bx);
        b->cpu.set_flags(0xf202);
        b->cpu.step();
        CHECK(b->cpu.cs() == 0x4000);
        CHECK(b->cpu.ip() == 0x0010);
        CHECK(b->cpu.reg(SP) == 0x00fa);
        CHECK(b->r16(0x700fa) == 0x0002);  // IP after the instruction
        CHECK(b->r16(0x700fc) == 0x1000);  // CS
        CHECK(b->r16(0x700fe) == 0xf202);  // FLAGS
        CHECK((b->cpu.flags() & F_IF) == 0);
        CHECK(b->cpu.reg(AX) == c.ax);
    }
}

void test_strings() {
    {   // REP MOVSB
        Board b;
        Asm a;
        a.db({0xf3, 0xa4, 0xf4});
        b.start(a);
        const char* s = "HELLOWORLD";
        for (int i = 0; i < 10; ++i) b.mem[0x20000 + i] = std::uint8_t(s[i]);
        b.cpu.set_reg(SI, 0);
        b.cpu.set_reg(DI, 0x10);
        b.cpu.set_reg(CX, 10);
        b.cpu.step();
        CHECK(std::memcmp(&b.mem[0x30010], s, 10) == 0);
        CHECK(b.cpu.reg(CX) == 0);
        CHECK(b.cpu.reg(SI) == 10);
        CHECK(b.cpu.reg(DI) == 0x1a);
        CHECK(b.cpu.ip() == 2);
        CHECK(b.cpu.cycles == 2u + 10u * 14u);  // OVERRIDE + n * MOVS8
    }
    {   // REP STOSW
        Board b;
        Asm a;
        a.db({0xf3, 0xab});
        b.start(a);
        b.cpu.set_reg(AX, 0xbeef);
        b.cpu.set_reg(DI, 0x100);
        b.cpu.set_reg(CX, 4);
        b.cpu.step();
        for (int i = 0; i < 4; ++i) CHECK(b.r16(0x30100 + 2u * unsigned(i)) == 0xbeef);
        CHECK(b.r16(0x30108) == 0);
        CHECK(b.cpu.reg(DI) == 0x108);
    }
    {   // REPE CMPSB stops at the first mismatch
        Board b;
        Asm a;
        a.db({0xf3, 0xa6});
        b.start(a);
        std::memcpy(&b.mem[0x20000], "ABCD", 4);
        std::memcpy(&b.mem[0x30000], "ABXD", 4);
        b.cpu.set_reg(SI, 0);
        b.cpu.set_reg(DI, 0);
        b.cpu.set_reg(CX, 4);
        b.cpu.step();
        CHECK(b.cpu.reg(CX) == 1);
        CHECK(b.cpu.reg(SI) == 3);
        CHECK((b.cpu.flags() & F_ZF) == 0);
        CHECK(b.cpu.ip() == 2);
    }
    {   // REPNE SCASB finds a byte
        Board b;
        Asm a;
        a.db({0xf2, 0xae});
        b.start(a);
        std::memcpy(&b.mem[0x30000], "abcdef", 6);
        b.cpu.set_reg(AX, 'd');
        b.cpu.set_reg(DI, 0);
        b.cpu.set_reg(CX, 6);
        b.cpu.step();
        CHECK(b.cpu.reg(CX) == 2);
        CHECK(b.cpu.reg(DI) == 4);
        CHECK((b.cpu.flags() & F_ZF) != 0);
        CHECK(b.cpu.ip() == 2);
    }
    {   // STD; LODSB decrements
        Board b;
        Asm a;
        a.db({0xfd, 0xac, 0xad});
        b.start(a);
        b.mem[0x20005] = 0x42;
        b.w16(0x20003, 0x1234);
        b.cpu.set_reg(SI, 5);
        b.cpu.step();
        b.cpu.step();
        CHECK((b.cpu.reg(AX) & 0xff) == 0x42);
        CHECK(b.cpu.reg(SI) == 4);
        b.cpu.set_reg(SI, 3);
        b.cpu.step();
        CHECK(b.cpu.reg(AX) == 0x1234);
        CHECK(b.cpu.reg(SI) == 1);
    }
    {   // REP with CX = 0 does nothing
        Board b;
        Asm a;
        a.db({0xf3, 0xa4});
        b.start(a);
        b.cpu.set_reg(CX, 0);
        b.cpu.set_reg(SI, 0);
        b.cpu.set_reg(DI, 0);
        b.cpu.step();
        CHECK(b.cpu.reg(SI) == 0);
        CHECK(b.cpu.ip() == 2);
    }
    {   // REP ES: MOVSB (override after REP) and ES: REP MOVSB (override before)
        for (int order = 0; order < 2; ++order) {
            Board b;
            Asm a;
            if (order == 0) a.db({0xf3, 0x26, 0xa4});
            else a.db({0x26, 0xf3, 0xa4});
            b.start(a);
            std::memcpy(&b.mem[0x30000], "xyz", 3);
            std::memcpy(&b.mem[0x20000], "abc", 3);
            b.cpu.set_reg(SI, 0);
            b.cpu.set_reg(DI, 0x40);
            b.cpu.set_reg(CX, 3);
            b.run_for(1000);
            CHECK(std::memcmp(&b.mem[0x30040], "xyz", 3) == 0);
            CHECK(b.cpu.reg(CX) == 0);
            CHECK(b.cpu.ip() >= 3);
        }
    }
    {   // An interrupted REP resumes from the prefix: split the run into small slices
        Board b;
        Asm a;
        a.db({0xf3, 0xa5, 0xf4});
        b.start(a);
        for (int i = 0; i < 200; ++i) b.w16(0x20000 + 2u * unsigned(i), std::uint16_t(i * 3));
        b.cpu.set_reg(SI, 0);
        b.cpu.set_reg(DI, 0);
        b.cpu.set_reg(CX, 200);
        for (int i = 0; i < 400 && !b.cpu.halted(); ++i) b.cpu.run_until(b.cpu.cycles + 37);
        CHECK(b.cpu.halted());
        bool same = true;
        for (int i = 0; i < 200; ++i) same = same && b.r16(0x30000 + 2u * unsigned(i)) == std::uint16_t(i * 3);
        CHECK(same);
        CHECK(b.cpu.reg(CX) == 0);
    }
}

void test_segment_override() {
    Board b;
    Asm a;
    a.db({0x26, 0x8a, 0x07});        // ES: MOV AL,[BX]
    a.db({0x8a, 0x66, 0x02});        // MOV AH,[BP+2]   (SS default)
    a.db({0x3e, 0x8a, 0x4e, 0x02});  // DS: MOV CL,[BP+2]
    a.db({0x2e, 0x8a, 0x2e, 0x00, 0x00});  // CS: MOV CH,[0000]
    b.start(a);
    b.cpu.set_sreg(ES, 0x4000);
    b.cpu.set_sreg(DS, 0x5000);
    b.cpu.set_reg(BX, 0x10);
    b.cpu.set_reg(BP, 0x20);
    b.mem[0x40010] = 0x5a;
    b.mem[0x50010] = 0xa5;
    b.mem[0x70022] = 0x77;
    b.mem[0x50022] = 0x88;
    for (int i = 0; i < 7; ++i) b.cpu.step();
    CHECK((b.cpu.reg(AX) & 0xff) == 0x5a);
    CHECK((b.cpu.reg(AX) >> 8) == 0x77);
    CHECK((b.cpu.reg(CX) & 0xff) == 0x88);
    CHECK((b.cpu.reg(CX) >> 8) == 0x26);  // first code byte
    CHECK(b.cpu.ip() == 15);
}

void test_calls_and_interrupts() {
    {   // CALL far / RETF
        Board b;
        Asm a;
        a.db({0x9a, 0x00, 0x00, 0x00, 0x20, 0xf4});
        b.start(a);
        b.load(0x20000, {0xcb});
        CHECK(b.cpu.step() == 23);
        CHECK(b.cpu.cs() == 0x2000);
        CHECK(b.cpu.ip() == 0);
        CHECK(b.cpu.reg(SP) == 0xfc);
        CHECK(b.r16(0x700fc) == 5);
        CHECK(b.r16(0x700fe) == 0x1000);
        CHECK(b.cpu.step() == 22);
        CHECK(b.cpu.cs() == 0x1000);
        CHECK(b.cpu.ip() == 5);
        CHECK(b.cpu.reg(SP) == 0x100);
    }
    {   // CALL near / RET imm16
        Board b;
        Asm a;
        a.db({0xe8, 0x01, 0x00, 0xf4, 0xc2, 0x04, 0x00});
        b.start(a);
        b.cpu.step();
        CHECK(b.cpu.ip() == 4);
        CHECK(b.r16(0x700fe) == 3);
        b.cpu.step();
        CHECK(b.cpu.ip() == 3);
        CHECK(b.cpu.reg(SP) == 0x104);
    }
    {   // INT 21h / IRET restores flags
        Board b;
        Asm a;
        a.db({0xcd, 0x21, 0xf4});
        b.start(a);
        b.set_vector(0x21, 0x2000, 0x0010);
        b.load(0x20010, {0xcf});
        b.cpu.set_flags(0xf203);
        b.cpu.step();
        CHECK(b.cpu.cs() == 0x2000);
        CHECK(b.cpu.ip() == 0x10);
        CHECK((b.cpu.flags() & F_IF) == 0);
        CHECK(b.r16(0x700fa) == 2);
        CHECK(b.r16(0x700fc) == 0x1000);
        CHECK(b.r16(0x700fe) == 0xf203);
        b.cpu.step();
        CHECK(b.cpu.cs() == 0x1000);
        CHECK(b.cpu.ip() == 2);
        CHECK(b.cpu.flags() == 0xf203);
        CHECK(b.cpu.reg(SP) == 0x100);
    }
    {   // INT3, INTO not taken / taken
        Board b;
        Asm a;
        a.db({0xcc});
        b.start(a);
        b.set_vector(3, 0x2000, 0x0030);
        b.cpu.step();
        CHECK(b.cpu.cs() == 0x2000);
        CHECK(b.cpu.ip() == 0x30);
        CHECK(b.r16(0x700fa) == 1);

        auto n = exec({0xce}, {});
        CHECK(n->cpu.ip() == 1);
        CHECK(n->cpu.cs() == 0x1000);

        Board t;
        Asm c;
        c.db({0xce});
        t.start(c);
        t.set_vector(4, 0x2000, 0x0040);
        t.cpu.set_flags(0xf802);
        t.cpu.step();
        CHECK(t.cpu.cs() == 0x2000);
        CHECK(t.cpu.ip() == 0x40);
    }
    {   // undefined opcode 0F -> INT 6
        Board b;
        Asm a;
        a.db({0x0f});
        b.start(a);
        b.set_vector(6, 0x2000, 0x0060);
        b.cpu.step();
        CHECK(b.cpu.cs() == 0x2000);
        CHECK(b.cpu.ip() == 0x60);
    }
    {   // STI delays interrupts by one instruction
        Board b;
        Asm a;
        pcb_unmask_int0(a);
        a.db({0xfb, 0x90, 0x90, 0xf4});  // STI; NOP; NOP; HLT
        b.start(a);
        b.set_vector(0x0c, 0x2000, 0x0000);
        b.load(0x20000, {0xf4});
        for (int i = 0; i < 3; ++i) b.cpu.step();  // PCB write
        b.cpu.set_int0(true);
        b.cpu.step();  // STI
        CHECK(b.cpu.cs() == 0x1000);
        b.cpu.step();  // NOP runs before the interrupt is taken
        CHECK(b.cpu.cs() == 0x1000);
        CHECK(b.cpu.ip() == 9);
        b.cpu.step();  // interrupt entry + first handler instruction (HLT)
        CHECK(b.cpu.cs() == 0x2000);
        CHECK(b.r16(0x700fa) == 9);
    }
}

void test_80186_instructions() {
    {   // PUSHA / POPA
        Board b;
        Asm a;
        a.db({0x60, 0x61});
        b.start(a);
        for (int r = 0; r < 8; ++r)
            if (r != SP) b.cpu.set_reg(r, std::uint16_t(r + 1));
        CHECK(b.cpu.step() == 68);
        CHECK(b.cpu.reg(SP) == 0xf0);
        CHECK(b.r16(0x700fe) == 1);      // AX
        CHECK(b.r16(0x700fc) == 2);      // CX
        CHECK(b.r16(0x700fa) == 3);      // DX
        CHECK(b.r16(0x700f8) == 4);      // BX
        CHECK(b.r16(0x700f6) == 0x100);  // original SP
        CHECK(b.r16(0x700f4) == 6);      // BP
        CHECK(b.r16(0x700f2) == 7);      // SI
        CHECK(b.r16(0x700f0) == 8);      // DI
        for (int r = 0; r < 8; ++r)
            if (r != SP) b.cpu.set_reg(r, 0);
        b.w16(0x700f6, 0x5555);  // ignored by POPA
        CHECK(b.cpu.step() == 83);
        for (int r = 0; r < 8; ++r)
            if (r != SP) CHECK(b.cpu.reg(r) == r + 1);
        CHECK(b.cpu.reg(SP) == 0x100);
    }
    {   // ENTER 8,0 / LEAVE
        Board b;
        Asm a;
        a.db({0xc8, 0x08, 0x00, 0x00, 0xc9});
        b.start(a);
        b.cpu.set_reg(BP, 0x1234);
        CHECK(b.cpu.step() == 15);
        CHECK(b.cpu.reg(BP) == 0xfe);
        CHECK(b.cpu.reg(SP) == 0xf6);
        CHECK(b.r16(0x700fe) == 0x1234);
        CHECK(b.cpu.step() == 8);
        CHECK(b.cpu.reg(BP) == 0x1234);
        CHECK(b.cpu.reg(SP) == 0x100);
    }
    {   // ENTER 4,1 follows MAME (frame pointer copy pushed below the locals)
        Board b;
        Asm a;
        a.db({0xc8, 0x04, 0x00, 0x01});
        b.start(a);
        b.cpu.set_reg(BP, 0x1234);
        CHECK(b.cpu.step() == 25);
        CHECK(b.cpu.reg(BP) == 0xfe);
        CHECK(b.cpu.reg(SP) == 0xf8);
        CHECK(b.r16(0x700f8) == 0xfe);
    }
    {   // BOUND AX,[BX]: in range, then out of range -> INT 5
        Board b;
        Asm a;
        a.db({0x62, 0x07, 0x62, 0x07});
        b.start(a);
        b.set_vector(5, 0x2000, 0x0050);
        b.w16(0x20000, 10);
        b.w16(0x20002, 20);
        b.cpu.set_reg(BX, 0);
        b.cpu.set_reg(AX, 15);
        CHECK(b.cpu.step() == 33);
        CHECK(b.cpu.ip() == 2);
        b.cpu.set_reg(AX, 25);
        b.cpu.step();
        CHECK(b.cpu.cs() == 0x2000);
        CHECK(b.cpu.ip() == 0x50);
        CHECK(b.r16(0x700fa) == 4);
        b.cpu.set_ip(0);
        b.cpu.set_sreg(CS, 0x1000);
        b.cpu.set_reg(AX, 0xfff0);  // -16 < 10
        b.cpu.step();
        CHECK(b.cpu.ip() == 0x50);
    }
    {   // IMUL r16, r/m16, imm8 / imm16
        auto b = exec({0x6b, 0xc3, 0xfd}, {{BX, 7}});
        CHECK(b->cpu.reg(AX) == 0xffeb);
        CHECK((b->cpu.flags() & (F_CF | F_OF)) == 0);
        CHECK(b->cpu.cycles == 22);
        auto c = exec({0x69, 0xc3, 0x00, 0x01}, {{BX, 0x0200}});
        CHECK(c->cpu.reg(AX) == 0x0000);
        CHECK((c->cpu.flags() & (F_CF | F_OF)) == (F_CF | F_OF));
        CHECK(c->cpu.cycles == 25);
    }
    {   // shifts/rotates by immediate
        auto b = exec({0xc1, 0xe0, 0x04}, {{AX, 0x1234}});  // SHL AX,4
        CHECK(b->cpu.reg(AX) == 0x2340);
        CHECK((b->cpu.flags() & F_CF) != 0);
        CHECK(b->cpu.cycles == 5u + 4u);
        auto c = exec({0xc0, 0xf8, 0x02}, {{AX, 0x0084}});  // SAR AL,2
        CHECK((c->cpu.reg(AX) & 0xff) == 0xe1);
        CHECK((c->cpu.flags() & F_CF) == 0);
        auto d = exec({0xc0, 0xc0, 0x03}, {{AX, 0x0081}});  // ROL AL,3
        CHECK((d->cpu.reg(AX) & 0xff) == 0x0c);
        CHECK((d->cpu.flags() & F_CF) == 0);
        auto e = exec({0xc1, 0xe0, 0x21}, {{AX, 0x0001}});  // SHL AX,33 -> count masked to 1
        CHECK(e->cpu.reg(AX) == 0x0002);
        auto f = exec({0xd3, 0xe8}, {{AX, 0x8000}, {CX, 0x0023}});  // SHR AX,CL (CL=35 -> 3)
        CHECK(f->cpu.reg(AX) == 0x1000);
        auto g = exec({0xc1, 0xd0, 0x01}, {{AX, 0x8000}});  // RCL AX,1 with CF=0
        CHECK(g->cpu.reg(AX) == 0x0000);
        CHECK((g->cpu.flags() & F_CF) != 0);
    }
    {   // PUSH imm8 (sign extended) / PUSH imm16
        auto b = exec({0x6a, 0xfe, 0x68, 0x34, 0x12}, {}, 0xf002, 2);
        CHECK(b->r16(0x700fe) == 0xfffe);
        CHECK(b->r16(0x700fc) == 0x1234);
        CHECK(b->cpu.reg(SP) == 0xfc);
    }
    {   // REP OUTSB to an even and an odd port, OUTSW, REP INSW
        Board b;
        Asm a;
        a.db({0xf3, 0x6e});  // REP OUTSB
        a.db({0x6f});        // OUTSW
        a.db({0xf3, 0x6d});  // REP INSW
        b.start(a);
        b.mem[0x20000] = 0x11;
        b.mem[0x20001] = 0x22;
        b.mem[0x20002] = 0x33;
        b.w16(0x20003, 0xa55a);
        b.cpu.set_reg(SI, 0);
        b.cpu.set_reg(CX, 3);
        b.cpu.set_reg(DX, 0x0101);
        b.cpu.step();
        CHECK(b.io_writes.size() == 3);
        if (b.io_writes.size() == 3) {
            CHECK(b.io_writes[0].port == 0x100 && b.io_writes[0].value == 0x1100 && b.io_writes[0].mask == 0xff00);
            CHECK(b.io_writes[2].value == 0x3300);
        }
        CHECK(b.cpu.reg(CX) == 0);
        b.io_writes.clear();
        b.cpu.set_reg(DX, 0x0200);
        b.cpu.step();  // OUTSW at SI=3
        CHECK(b.io_writes.size() == 1 && b.io_writes[0].port == 0x200 && b.io_writes[0].value == 0xa55a &&
              b.io_writes[0].mask == 0xffff);
        b.io_read_value = 0xabcd;
        b.cpu.set_reg(CX, 2);
        b.cpu.set_reg(DI, 0x10);
        b.cpu.step();
        CHECK(b.r16(0x30010) == 0xabcd && b.r16(0x30012) == 0xabcd);
        CHECK(b.io_reads.size() == 2 && b.io_reads[0].port == 0x200 && b.io_reads[0].mask == 0xffff);
        CHECK(b.cpu.reg(DI) == 0x14);
    }
    {   // byte lanes for IN/OUT on odd ports and unaligned words
        Board b;
        Asm a;
        a.db({0xe6, 0x81});  // OUT 81h,AL
        a.db({0xe7, 0x81});  // OUT 81h,AX (unaligned: two byte cycles)
        a.db({0xe4, 0x83});  // IN AL,83h
        b.start(a);
        b.cpu.set_reg(AX, 0x1234);
        b.cpu.step();
        b.cpu.step();
        CHECK(b.io_writes.size() == 3);
        if (b.io_writes.size() == 3) {
            CHECK(b.io_writes[0].port == 0x80 && b.io_writes[0].value == 0x3400 && b.io_writes[0].mask == 0xff00);
            CHECK(b.io_writes[1].port == 0x80 && b.io_writes[1].value == 0x3400 && b.io_writes[1].mask == 0xff00);
            CHECK(b.io_writes[2].port == 0x82 && b.io_writes[2].value == 0x0012 && b.io_writes[2].mask == 0x00ff);
        }
        b.io_read_value = 0xbeef;
        b.cpu.step();
        CHECK((b.cpu.reg(AX) & 0xff) == 0xbe);
        CHECK(b.io_reads.size() == 1 && b.io_reads[0].port == 0x82 && b.io_reads[0].mask == 0xff00);
    }
}

// Writes a PCB register from code: MOV DX,port; MOV AX,value; OUT DX,AX.
Asm& pcb(Asm& a, int port, int value) { return a.outw(port, value); }

void test_timer_tmrout() {
    Board b;
    Asm a;
    a.marker(0x10);              // OUT 10h,AL (9 clocks): marks the time
    pcb(a, 0xff52, 100);         // T0 max count A
    pcb(a, 0xff54, 50);          // T0 max count B
    a.mov(DX, 0xff56);
    a.mov(AX, 0xc003);           // EN | /INH | ALT | CONT
    a.db({0xef});                // OUT DX,AX starts the timer
    a.db({0xf4});                // HLT (IF = 0)
    b.start(a);
    b.run_for(5000);
    CHECK(b.io_writes.size() == 1);
    // Instructions between the marker and the start of the control write:
    // OUT imm8 (9) + 2 * (MOV 4 + MOV 4 + OUT DX,AX 7) + MOV 4 + MOV 4.
    const std::uint64_t t0 = b.io_writes.empty() ? 0 : b.io_writes[0].cycle + 9 + 2 * 15 + 8;
    CHECK(b.tmr.size() >= 10);
    if (b.tmr.size() >= 10) {
        CHECK(b.tmr[0].which == 0 && b.tmr[0].state == 0);
        CHECK(b.tmr[0].cycle == t0 + 400);
        CHECK(b.tmr[1].state == 1 && b.tmr[1].cycle == t0 + 600);
        CHECK(b.tmr[2].state == 0 && b.tmr[2].cycle == t0 + 1000);
        bool ok = true;
        for (std::size_t i = 1; i < b.tmr.size(); ++i) {
            const std::uint64_t d = b.tmr[i].cycle - b.tmr[i - 1].cycle;
            ok = ok && b.tmr[i].state == int(i & 1) && d == ((i & 1) ? 200u : 400u);
        }
        CHECK(ok);
    }

    // Single max-count continuous mode: MAME drives TMROUT high at every expiry.
    Board c;
    Asm p;
    pcb(p, 0xff5a, 25);       // T1 max A
    pcb(p, 0xff5e, 0xc001);   // EN | /INH | CONT
    p.db({0xf4});
    c.start(p);
    c.run_for(2000);
    CHECK(c.tmr.size() >= 18);
    bool ok = true;
    for (std::size_t i = 1; i < c.tmr.size(); ++i)
        ok = ok && c.tmr[i].which == 1 && c.tmr[i].state == 1 && c.tmr[i].cycle - c.tmr[i - 1].cycle == 100;
    CHECK(ok);

    // Timer 0 clocked by the timer 2 prescaler: T2 period 40 clocks, T0 counts 3 -> 120 clocks.
    Board d;
    Asm q;
    pcb(q, 0xff62, 10);       // T2 max A
    pcb(q, 0xff66, 0xc001);   // T2 EN | /INH | CONT
    pcb(q, 0xff52, 3);        // T0 max A
    pcb(q, 0xff56, 0xc009);   // T0 EN | /INH | P | CONT
    q.db({0xf4});
    d.start(q);
    d.run_for(3000);
    CHECK(d.tmr.size() >= 20);
    ok = true;
    for (std::size_t i = 1; i < d.tmr.size(); ++i)
        ok = ok && d.tmr[i].which == 0 && d.tmr[i].cycle - d.tmr[i - 1].cycle == 120;
    CHECK(ok);

    // Expiries that fall inside long instructions are serviced at the next instruction boundary,
    // but the deadline itself (current_cycle) and the re-arm keep the exact period.
    Board f;
    Asm u;
    pcb(u, 0xff5a, 25);
    pcb(u, 0xff5e, 0xc001);
    u.db({0xf7, 0xe1, 0xeb, 0xfc});  // L: MUL CX (35); JMP L (14)
    f.start(u);
    f.run_for(5000);
    CHECK(f.tmr.size() >= 45);
    ok = true;
    bool late_seen = false;
    for (std::size_t i = 0; i < f.tmr.size(); ++i) {
        ok = ok && f.tmr[i].cycle >= f.tmr[i].exact && f.tmr[i].cycle - f.tmr[i].exact < 35;
        if (i) ok = ok && f.tmr[i].exact - f.tmr[i - 1].exact == 100;
        late_seen = late_seen || f.tmr[i].cycle != f.tmr[i].exact;
    }
    CHECK(ok);
    CHECK(late_seen);

    // Count register read-back while running (T0 max 1000, read ~ 2000 clocks after start).
    Board e;
    Asm r;
    pcb(r, 0xff52, 1000);
    pcb(r, 0xff56, 0xc001);
    r.db({0xb9, 0x90, 0x00, 0xe2, 0xfe});  // MOV CX,90h; LOOP $
    r.inw(0xff50);                          // IN AX,DX (timer 0 count)
    r.db({0xf4});
    e.start(r);
    e.run_for(4000);
    CHECK(e.cpu.halted());
    // start of timer -> IN: OUT 7 + MOV 4 + LOOP (143 * 16 + 6) + MOV 4 = 2309 clocks; MAME's
    // read-back is max - floor(remaining / 4) = 1000 - floor(1691 / 4) = 578.
    CHECK(e.cpu.reg(AX) == 578);
}

void test_timer_interrupt() {
    Board b;
    b.set_vector(0x12, 0x0000, 0x0500);  // timer 1
    Asm h;                               // handler at 0000:0500
    h.marker(0x10);
    h.db({0xff, 0x06, 0x00, 0x06});      // INC WORD [0600]
    pcb(h, 0xff22, 0x8000);              // non-specific EOI
    h.db({0xcf});                        // IRET
    b.load(0x500, h);

    Asm a;
    pcb(a, 0xff32, 0x0000);              // timer interrupt control: unmasked, priority 0
    pcb(a, 0xff5a, 250);                 // T1 max A -> 1000 clocks
    a.marker(0x20);
    a.mov(DX, 0xff5e);
    a.mov(AX, 0xe001);                   // EN | /INH | INT | CONT
    a.db({0xef});
    a.db({0xfb});                        // STI
    a.db({0xf4, 0xeb, 0xfd});            // L: HLT; JMP L
    b.start(a);
    b.cpu.set_sreg(DS, 0);
    b.run_for(10500);
    CHECK(!b.io_writes.empty() && b.io_writes[0].port == 0x20);
    const std::uint64_t t0 = b.io_writes.empty() ? 0 : b.io_writes[0].cycle + 9 + 8;
    int entries = 0;
    bool timing = true;
    for (const IoWrite& w : b.io_writes) {
        if (w.port != 0x10) continue;
        ++entries;
        // The handler's first instruction runs at the exact expiry (interrupt entry is free in MAME).
        timing = timing && w.cycle == t0 + 1000u * unsigned(entries);
    }
    CHECK(entries == 10);
    CHECK(timing);
    CHECK(b.r16(0x600) == 10);
    CHECK(b.cpu.intr().in_service == 0);
    CHECK((b.cpu.timer(1).control & 0x0020) != 0);  // MC bit
}

void test_int0() {
    Board b;
    b.set_vector(0x0c, 0x0000, 0x0500);
    Asm h;
    h.db({0xfe, 0x06, 0x00, 0x06});  // INC BYTE [0600]
    pcb(h, 0xff22, 0x000c);          // specific EOI for INT0
    h.db({0xcf});
    b.load(0x500, h);

    Asm a;
    pcb(a, 0xff38, 0x0000);  // I0CON: unmasked, edge, priority 0
    a.db({0xfb, 0xf4, 0xeb, 0xfd});
    b.start(a);
    b.cpu.set_sreg(DS, 0);
    b.run_for(200);
    CHECK(b.cpu.halted());
    CHECK(b.mem[0x600] == 0);
    b.cpu.set_int0(true);
    CHECK(b.cpu.int_line());
    b.run_for(200);
    CHECK(b.mem[0x600] == 1);
    CHECK(b.cpu.intr().in_service == 0);
    CHECK((b.cpu.intr().request & 0x10) == 0);  // edge mode clears the request on acknowledge
    b.cpu.set_int0(true);  // no change of state: no new request
    b.run_for(200);
    CHECK(b.mem[0x600] == 1);
    b.cpu.set_int0(false);
    b.cpu.set_int0(true);
    b.run_for(200);
    CHECK(b.mem[0x600] == 2);

    // STI; HLT with INT0 already pending wakes immediately instead of idling the whole slice.
    Board w;
    w.set_vector(0x0c, 0x0000, 0x0500);
    w.load(0x500, {0xf4});
    Asm a4;
    pcb(a4, 0xff38, 0x0000);
    a4.db({0xfb, 0xf4, 0xf4});
    w.start(a4);
    for (int i = 0; i < 3; ++i) w.cpu.step();
    w.cpu.set_int0(true);
    w.cpu.run_until(w.cpu.cycles + 1'000'000);
    CHECK(w.cpu.cs() == 0x0000 && w.cpu.ip() == 0x501);
    CHECK(w.r16(0x700fa) == 9);  // returns to the second HLT
    // PCB write (15 clocks) before the run; the handler's HLT then idles to the end of the run.
    CHECK(w.cpu.cycles == 15u + 1'000'000u);

    // Masked through the mask register: request stays pending until unmasked.
    Board m;
    m.set_vector(0x0d, 0x0000, 0x0500);
    Asm h2;
    h2.db({0xfe, 0x06, 0x00, 0x06});
    pcb(h2, 0xff22, 0x000d);
    h2.db({0xcf});
    m.load(0x500, h2);
    Asm a2;
    pcb(a2, 0xff3a, 0x0008);  // I1CON masked
    a2.db({0xfb, 0xf4, 0xeb, 0xfd});
    m.start(a2);
    m.cpu.set_sreg(DS, 0);
    m.run_for(200);
    m.cpu.set_int1(true);
    m.run_for(200);
    CHECK(m.mem[0x600] == 0);
    CHECK((m.cpu.intr().request & 0x20) != 0);

    // Level-triggered INT0 keeps interrupting while held.
    Board l;
    l.set_vector(0x0c, 0x0000, 0x0500);
    l.load(0x500, h);
    Asm a3;
    pcb(a3, 0xff38, 0x0010);  // LTM
    a3.db({0xfb, 0xf4, 0xeb, 0xfd});
    l.start(a3);
    l.cpu.set_sreg(DS, 0);
    l.run_for(100);
    l.cpu.set_int0(true);
    l.run_for(1000);
    CHECK(l.mem[0x600] > 3);
    l.cpu.set_int0(false);
    const std::uint8_t n = l.mem[0x600];
    l.run_for(1000);
    CHECK(l.mem[0x600] <= n + 1);
}

void test_dma() {
    Board b;
    b.mem[0x2000] = 0x11;
    b.mem[0x2001] = 0x22;
    b.mem[0x2002] = 0x33;
    b.mem[0x2003] = 0x44;
    Asm a;
    pcb(a, 0xffc0, 0x2000);  // D0 source low
    pcb(a, 0xffc2, 0x0000);  // D0 source high
    pcb(a, 0xffc4, 0x0040);  // D0 destination (I/O 40h)
    pcb(a, 0xffc6, 0x0000);
    pcb(a, 0xffc8, 4);       // count
    // SRC mem | SRC inc | TC | INT | dest-synchronised | CHG | ST, byte transfers
    pcb(a, 0xffca, 0x1000 | 0x0400 | 0x0200 | 0x0100 | 0x0080 | 0x0004 | 0x0002);
    for (int i = 0; i < 10; ++i) a.db({0x90});
    a.db({0xf4});
    b.start(a);
    b.run_to_halt();
    CHECK(b.io_writes.empty());
    CHECK((b.cpu.dma(0).control & 0x0002) != 0);
    b.cpu.set_drq(0, true);
    const std::uint64_t t = b.cpu.cycles;
    b.run_for(100);
    b.cpu.set_drq(0, false);
    CHECK(b.io_writes.size() == 4);
    if (b.io_writes.size() == 4) {
        for (int i = 0; i < 4; ++i) {
            CHECK(b.io_writes[std::size_t(i)].port == 0x40);
            CHECK(b.io_writes[std::size_t(i)].value == 0x11 * (i + 1));
            CHECK(b.io_writes[std::size_t(i)].mask == 0x00ff);
            CHECK(b.io_writes[std::size_t(i)].cycle == t + std::uint64_t(i));  // one clock per transfer
        }
    }
    CHECK(b.cpu.dma(0).count == 0);
    CHECK(b.cpu.dma(0).source == 0x2004);
    CHECK(b.cpu.dma(0).dest == 0x0040);
    CHECK((b.cpu.dma(0).control & 0x0002) == 0);    // terminated
    CHECK((b.cpu.intr().request & 0x04) != 0);      // DMA0 interrupt requested

    // Unsynchronised memory-to-memory word transfer runs to completion inside the write.
    Board m;
    for (int i = 0; i < 8; ++i) m.mem[0x4000 + std::size_t(i)] = std::uint8_t(0xa0 + i);
    Asm p;
    pcb(p, 0xffd0, 0x4000);  // D1 source
    pcb(p, 0xffd2, 0x0000);
    pcb(p, 0xffd4, 0x5000);  // D1 dest
    pcb(p, 0xffd6, 0x0000);
    pcb(p, 0xffd8, 4);
    pcb(p, 0xffda, 0x8000 | 0x2000 | 0x1000 | 0x0400 | 0x0004 | 0x0002 | 0x0001);
    p.db({0xf4});
    m.start(p);
    m.run_to_halt();
    CHECK(std::memcmp(&m.mem[0x5000], &m.mem[0x4000], 8) == 0);
    CHECK(m.cpu.dma(1).count == 0);
    CHECK((m.cpu.dma(1).control & 0x0002) == 0);

    // Timer 2 driven DMA: one transfer per timer 2 expiry.
    Board s;
    Asm q;
    pcb(q, 0xffc0, 0x2000);
    pcb(q, 0xffc2, 0x0000);
    pcb(q, 0xffc4, 0x0050);
    pcb(q, 0xffc6, 0x0000);
    pcb(q, 0xffc8, 3);
    pcb(q, 0xffca, 0x1000 | 0x0400 | 0x0200 | 0x0080 | 0x0010 | 0x0004 | 0x0002);  // + TDRQ
    pcb(q, 0xff62, 25);       // T2: 100 clocks
    pcb(q, 0xff66, 0xc001);
    q.db({0xf4});
    s.start(q);
    s.mem[0x2000] = 7;
    s.mem[0x2001] = 8;
    s.mem[0x2002] = 9;
    s.run_for(1000);
    CHECK(s.io_writes.size() == 3);
    if (s.io_writes.size() == 3) {
        CHECK(s.io_writes[1].cycle - s.io_writes[0].cycle == 100);
        CHECK(s.io_writes[2].value == 9);
    }
}

void test_chip_selects() {
    Board b;
    Asm a;
    pcb(a, 0xffa0, 0xf038);  // UMCS
    pcb(a, 0xffa2, 0x07f8);  // LMCS
    pcb(a, 0xffa4, 0x0000);  // PACS
    pcb(a, 0xffa6, 0x8000);  // MMCS
    pcb(a, 0xffa8, 0x8080);  // MPCS
    a.inw(0xffa0);
    a.db({0x89, 0xc3});      // MOV BX,AX
    a.mov(AX, 0x1234);
    a.mov(DX, 0xffa0);
    a.db({0xee});            // OUT DX,AL: AH and AL both reach the PCB
    a.db({0xf4});
    b.start(a);
    b.run_to_halt();
    CHECK(b.cs.size() == 6);
    if (b.cs.size() == 6) {
        CHECK(b.cs[0].first == 0 && b.cs[0].second == 0xf038);
        CHECK(b.cs[1].first == 1 && b.cs[1].second == 0x07f8);
        CHECK(b.cs[2].first == 2 && b.cs[2].second == 0x0038);
        CHECK(b.cs[3].first == 3 && b.cs[3].second == 0x81f8);
        CHECK(b.cs[4].first == 4 && b.cs[4].second == 0x80b8);
        CHECK(b.cs[5].first == 0 && b.cs[5].second == 0xd23c);  // 1234h | C038h
    }
    CHECK(b.cpu.reg(BX) == 0xf038);
    CHECK(b.io_writes.empty());  // the PCB never reaches the external bus
    CHECK(b.io_reads.empty());
}

void test_relocation() {
    Board b;
    Asm a;
    a.inw(0xfffe);
    a.db({0x89, 0xc3});           // MOV BX,AX (20FF)
    pcb(a, 0xfffe, 0x0080);       // PCB -> I/O 8000h
    a.inw(0x80fe);
    a.db({0x89, 0xc1});           // MOV CX,AX (0080)
    a.inw(0xfffe);                // now external
    a.db({0x89, 0xc6});           // MOV SI,AX
    pcb(a, 0x80fe, 0x1110);       // PCB -> memory 11000h (M/IO = 1, base bits 19-8 = 110h)
    a.db({0xa1, 0xfe, 0x00});     // MOV AX,[00FE] with DS = 1100h
    a.db({0x89, 0xc7});           // MOV DI,AX
    pcb(a, 0x80fe, 0x5555);       // external now
    a.db({0xf4});
    b.start(a);
    b.cpu.set_sreg(DS, 0x1100);
    b.io_read_value = 0x4242;
    b.run_to_halt();
    CHECK(b.cpu.reg(BX) == 0x20ff);
    CHECK(b.cpu.reg(CX) == 0x0080);
    CHECK(b.cpu.reg(SI) == 0x4242);
    CHECK(b.cpu.reg(DI) == 0x1110);
    CHECK(b.cpu.relocation() == 0x1110);
    CHECK(b.io_reads.size() == 1 && b.io_reads[0].port == 0xfffe);
    CHECK(b.io_writes.size() == 1 && b.io_writes[0].port == 0x80fe && b.io_writes[0].value == 0x5555);
    CHECK(b.mem[0x110fe] == 0);  // the memory behind the PCB was not touched
}

void test_wait_nmi_idle() {
    {   // WAIT stalls until TEST is asserted
        Board b;
        Asm a;
        a.db({0x9b, 0xf4});
        b.start(a);
        b.cpu.set_test(false);
        b.run_for(500);
        CHECK(b.cpu.ip() == 0);
        CHECK(!b.cpu.halted());
        CHECK(b.cpu.cycles == 500);
        b.cpu.set_test(true);
        b.run_for(100);
        CHECK(b.cpu.halted());
        CHECK(b.cpu.ip() == 2);
    }
    {   // NMI wakes HLT with IF = 0
        Board b;
        Asm a;
        a.db({0xf4});
        b.start(a);
        b.set_vector(2, 0x2000, 0x0000);
        b.load(0x20000, {0x90, 0xf4});
        b.run_for(100);
        CHECK(b.cpu.halted());
        b.cpu.set_nmi(true);
        b.run_for(100);
        CHECK(b.cpu.cs() == 0x2000);
        CHECK(b.cpu.ip() == 2);
        CHECK(b.r16(0x700fa) == 1);
        b.cpu.set_nmi(false);
    }
    {   // JMP $ idle loop: skipped in whole iterations, so time ends within one JMP of the target
        Board b;
        Asm a;
        a.db({0xeb, 0xfe});
        b.start(a);
        b.run_for(100000);
        CHECK(b.cpu.cycles >= 100000 && b.cpu.cycles < 100014);
        CHECK(b.cpu.cycles % 14 == 0);
        CHECK(b.cpu.ip() == 0);
    }
    {   // basic clock counts
        auto b = exec({0x90, 0xb8, 0x34, 0x12, 0x8b, 0x07, 0x89, 0x07}, {}, 0xf002, 4);
        CHECK(b->cpu.cycles == 2u + 4u + 9u + 12u);
    }
}

void test_memory_callbacks() {
    // A page without a direct pointer goes through mem_r16/mem_w16 with byte lanes.
    struct Dev {
        std::vector<std::pair<std::uint32_t, std::uint16_t>> reads, writes;
        std::vector<std::uint16_t> wvals;
    };
    static Dev dev;
    dev = Dev{};
    Board b;
    b.bus.rd[0x8] = nullptr;
    b.bus.wr[0x8] = nullptr;
    b.bus.mem_r16 = [](void*, std::uint32_t addr, std::uint16_t mask) -> std::uint16_t {
        dev.reads.push_back({addr, mask});
        return 0x1234;
    };
    b.bus.mem_w16 = [](void*, std::uint32_t addr, std::uint16_t v, std::uint16_t mask) {
        dev.writes.push_back({addr, mask});
        dev.wvals.push_back(v);
    };
    Asm a;
    a.db({0xa1, 0x00, 0x00});  // MOV AX,[0000]  (DS=0800h -> 8000h)
    a.db({0xa0, 0x03, 0x00});  // MOV AL,[0003]
    a.db({0x89, 0x1e, 0x05, 0x00});  // MOV [0005],BX (odd: two lane writes)
    b.start(a);
    b.cpu.set_sreg(DS, 0x0800);
    b.cpu.set_reg(BX, 0xabcd);
    b.cpu.step();
    b.cpu.step();
    b.cpu.step();
    CHECK(b.cpu.reg(AX) == 0x1212);
    CHECK(dev.reads.size() == 2);
    if (dev.reads.size() == 2) {
        CHECK(dev.reads[0].first == 0x8000 && dev.reads[0].second == 0xffff);
        CHECK(dev.reads[1].first == 0x8002 && dev.reads[1].second == 0xff00);
    }
    CHECK(dev.writes.size() == 2);
    if (dev.writes.size() == 2) {
        CHECK(dev.writes[0].first == 0x8004 && dev.writes[0].second == 0xff00 && dev.wvals[0] == 0xcd00);
        CHECK(dev.writes[1].first == 0x8006 && dev.writes[1].second == 0x00ff && dev.wvals[1] == 0x00ab);
    }
}

void bench() {
    Board b;
    Asm a;
    // A mix of register, memory and branch instructions.
    a.db({0x8b, 0x04});              // L: MOV AX,[SI]
    a.db({0x01, 0xd8});              // ADD AX,BX
    a.db({0x89, 0x05});              // MOV [DI],AX
    a.db({0x46, 0x46});              // INC SI; INC SI
    a.db({0x81, 0xe6, 0xff, 0x07});  // AND SI,07FFh
    a.db({0xd1, 0xe3});              // SHL BX,1
    a.db({0x43});                    // INC BX
    a.db({0x49});                    // DEC CX
    a.db({0x75, 0x02});              // JNZ +2
    a.db({0xb9, 0x00, 0x01});        // MOV CX,100h
    a.db({0xeb, 0xe9});              // JMP L
    b.start(a);
    const std::uint64_t clocks = 800'000'000;  // 100 s of 8 MHz time
    const auto t0 = std::chrono::steady_clock::now();
    while (b.cpu.cycles < clocks) {
        b.cpu.run_until(b.cpu.cycles + 10000);
    }
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    // Count instructions with a second, step-by-step run of the same length.
    Board c;
    c.start(a);
    std::uint64_t instr = 0;
    while (c.cpu.cycles < 8'000'000) {
        c.cpu.step();
        ++instr;
    }
    const double ipc = double(instr) / 8'000'000.0;
    std::printf("bench: %.0f emulated MHz (%.1fx real time at 8 MHz), ~%.1f M instructions/s\n",
                double(clocks) / s / 1e6, double(clocks) / s / 8e6, double(clocks) * ipc / s / 1e6);
}

} // namespace

int main(int argc, char** argv) {
    test_reset_vector();
    test_alu_flags();
    test_mul_div();
    test_strings();
    test_segment_override();
    test_calls_and_interrupts();
    test_80186_instructions();
    test_timer_tmrout();
    test_timer_interrupt();
    test_int0();
    test_dma();
    test_chip_selects();
    test_relocation();
    test_wait_nmi_idle();
    test_memory_callbacks();
    std::printf("i186_tests: %d checks, %d failures\n", g_checks, g_failures);
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--bench") == 0) bench();
    return g_failures ? 1 : 0;
}
