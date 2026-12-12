#include "recomp/z80_decode.h"

namespace offroad::recomp {

namespace {
std::uint16_t rel(std::uint16_t next, std::uint8_t d) { return std::uint16_t(next + std::int8_t(d)); }
std::uint16_t word(const std::uint8_t* p) { return std::uint16_t(p[0] | (p[1] << 8)); }
} // namespace

Insn decode(const std::uint8_t* p, std::uint16_t pc) {
    Insn in;
    in.pc = pc;
    int n = 0;
    if (p[0] == 0xdd || p[0] == 0xfd) {
        in.pfx = p[0] == 0xdd ? 1 : 2;
        n = 1;
        // A second prefix, or a prefix before ED, is legal but unusual; the interpreter
        // handles those.
        if (p[1] == 0xdd || p[1] == 0xfd || p[1] == 0xed) {
            in.odd = true;
            in.len = 1;
            return in;
        }
    }
    const std::uint8_t op = p[n];
    in.op = op;
    const std::uint8_t* a = p + n + 1;  // first byte after the opcode
    const int x = op >> 6, y = (op >> 3) & 7, z = op & 7, q = y & 1, pp = y >> 1;
    int len = n + 1;

    if (op == 0xcb) {
        if (in.pfx) {
            in.disp = std::int8_t(a[0]);
            in.op2 = a[1];
            in.len = std::uint8_t(n + 3);
        } else {
            in.op2 = a[0];
            in.len = 2;
        }
        return in;
    }
    if (op == 0xed) {
        const std::uint8_t e = a[0];
        in.op2 = e;
        const int ex = e >> 6, ey = (e >> 3) & 7, ez = e & 7;
        in.len = 2;
        if (ex == 1) {
            if (ez == 0 || ez == 1) in.io = true;
            if (ez == 3) { in.imm = word(a + 1); in.len = 4; }
            if (ez == 5) in.flow = Flow::Ret;
        } else if (ex == 2 && ez <= 3 && ey >= 4) {
            if (ez >= 2) in.io = true;
            if (ey >= 6) { in.flow = Flow::Repeat; in.target = pc; }
        }
        return in;
    }

    const bool idx_mem = in.pfx != 0;  // (IX+d) forms take a displacement byte
    switch (x) {
    case 0:
        switch (z) {
        case 0:
            if (y == 2) { in.flow = Flow::CondJump; len += 1; in.target = rel(std::uint16_t(pc + len), a[0]); }
            else if (y == 3) { in.flow = Flow::Jump; len += 1; in.target = rel(std::uint16_t(pc + len), a[0]); }
            else if (y >= 4) { in.flow = Flow::CondJump; len += 1; in.target = rel(std::uint16_t(pc + len), a[0]); }
            break;
        case 1:
            if (q == 0) { in.imm = word(a); len += 2; }
            break;
        case 2:
            if (y >= 4) { in.imm = word(a); len += 2; }
            break;
        case 4:
        case 5:
            if (y == 6 && idx_mem) { in.disp = std::int8_t(a[0]); len += 1; }
            break;
        case 6:
            if (y == 6 && idx_mem) { in.disp = std::int8_t(a[0]); in.imm = a[1]; len += 2; }
            else { in.imm = a[0]; len += 1; }
            break;
        default: break;
        }
        break;
    case 1:
        if (y == 6 && z == 6) in.flow = Flow::Halt;
        else if ((y == 6 || z == 6) && idx_mem) { in.disp = std::int8_t(a[0]); len += 1; }
        break;
    case 2:
        if (z == 6 && idx_mem) { in.disp = std::int8_t(a[0]); len += 1; }
        break;
    default:
        switch (z) {
        case 0: in.flow = Flow::CondRet; break;
        case 1:
            if (q == 1 && pp == 0) in.flow = Flow::Ret;
            else if (q == 1 && pp == 2) in.flow = Flow::Indirect;
            break;
        case 2: in.flow = Flow::CondJump; in.target = in.imm = word(a); len += 2; break;
        case 3:
            if (y == 0) { in.flow = Flow::Jump; in.target = in.imm = word(a); len += 2; }
            else if (y == 2 || y == 3) { in.io = true; in.imm = a[0]; len += 1; }
            else if (y == 7) in.ei = true;
            break;
        case 4: in.flow = Flow::CondCall; in.target = in.imm = word(a); len += 2; break;
        case 5:
            if (q == 1 && pp == 0) { in.flow = Flow::Call; in.target = in.imm = word(a); len += 2; }
            break;
        case 6: in.imm = a[0]; len += 1; break;
        default: in.flow = Flow::Call; in.target = std::uint16_t(y * 8); break;
        }
        break;
    }
    in.len = std::uint8_t(len);
    return in;
}

} // namespace offroad::recomp
