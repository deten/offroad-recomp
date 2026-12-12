#include "cpu/z80/z80.h"

#include "cpu/z80/z80_ops.h"

// Member functions alias *this as `c` so the code reads like the shared ops (c.a, c.f);
// that shadows the C register member, which is intended.
#ifdef _MSC_VER
#pragma warning(disable : 4458)
#endif

namespace offroad::z80 {

namespace {
struct FlagTables {
    std::uint8_t sz[256];
    std::uint8_t szp[256];
    constexpr FlagTables() : sz{}, szp{} {
        for (int i = 0; i < 256; ++i) {
            std::uint8_t f = std::uint8_t(i & (SF | XF | YF));
            if (i == 0) f |= ZF;
            sz[i] = f;
            int bits = 0;
            for (int b = 0; b < 8; ++b) bits += (i >> b) & 1;
            szp[i] = std::uint8_t(f | ((bits & 1) ? 0 : PF));
        }
    }
};
constexpr FlagTables kTables{};
} // namespace

const std::uint8_t kSZ[256] = {
#define R(i) kTables.sz[i]
#define R16(i) R(i), R(i + 1), R(i + 2), R(i + 3), R(i + 4), R(i + 5), R(i + 6), R(i + 7), R(i + 8), R(i + 9), R(i + 10), R(i + 11), R(i + 12), R(i + 13), R(i + 14), R(i + 15)
    R16(0), R16(16), R16(32), R16(48), R16(64), R16(80), R16(96), R16(112),
    R16(128), R16(144), R16(160), R16(176), R16(192), R16(208), R16(224), R16(240)
#undef R
};
const std::uint8_t kSZP[256] = {
#define R(i) kTables.szp[i]
    R16(0), R16(16), R16(32), R16(48), R16(64), R16(80), R16(96), R16(112),
    R16(128), R16(144), R16(160), R16(176), R16(192), R16(208), R16(224), R16(240)
#undef R
#undef R16
};

void Bus::map_read(std::uint32_t start, std::uint32_t len, const std::uint8_t* mem) {
    for (std::uint32_t off = 0; off < len; off += 256) rd[(start + off) >> 8 & 0xff] = mem ? mem + off : nullptr;
}
void Bus::map_write(std::uint32_t start, std::uint32_t len, std::uint8_t* mem) {
    for (std::uint32_t off = 0; off < len; off += 256) wr[(start + off) >> 8 & 0xff] = mem ? mem + off : nullptr;
}

void Cpu::reset() {
    pc = 0;
    i = 0;
    r = 0;
    iff1 = iff2 = false;
    im = 0;
    halted = false;
    ei_shadow = false;
    nmi_pending = false;
    irq_hold = false;
    wz = 0;
    // A, F, SP and the rest keep their power-on garbage on real hardware; MAME sets
    // AF = SP = 0xffff, IX = IY = 0xffff. Match MAME for comparison runs.
    set_af(0xffff);
    sp = 0xffff;
    set_ix(0xffff);
    set_iy(0xffff);
}

namespace {

inline std::uint8_t fetch8(Cpu& c) { const std::uint8_t v = rd8(c, c.pc); c.pc = std::uint16_t(c.pc + 1); return v; }
inline std::uint16_t fetch16(Cpu& c) { const std::uint16_t v = rd16(c, c.pc); c.pc = std::uint16_t(c.pc + 2); return v; }

// "HL" under the current prefix: 0 = HL, 1 = IX, 2 = IY
inline std::uint16_t get_hl(const Cpu& c, int pfx) { return pfx == 0 ? c.hl() : pfx == 1 ? c.ix() : c.iy(); }
inline void set_hlx(Cpu& c, int pfx, std::uint16_t v) {
    if (pfx == 0) c.set_hl(v);
    else if (pfx == 1) c.set_ix(v);
    else c.set_iy(v);
}

// r[idx] with IXH/IXL/IYH/IYL substitution for H/L when prefixed (idx != 6)
inline std::uint8_t get_r(const Cpu& c, int idx, int pfx) {
    switch (idx) {
        case 0: return c.b;
        case 1: return c.c;
        case 2: return c.d;
        case 3: return c.e;
        case 4: return pfx == 0 ? c.h : pfx == 1 ? c.ixh : c.iyh;
        case 5: return pfx == 0 ? c.l : pfx == 1 ? c.ixl : c.iyl;
        default: return c.a;
    }
}
inline void set_r(Cpu& c, int idx, int pfx, std::uint8_t v) {
    switch (idx) {
        case 0: c.b = v; break;
        case 1: c.c = v; break;
        case 2: c.d = v; break;
        case 3: c.e = v; break;
        case 4: (pfx == 0 ? c.h : pfx == 1 ? c.ixh : c.iyh) = v; break;
        case 5: (pfx == 0 ? c.l : pfx == 1 ? c.ixl : c.iyl) = v; break;
        default: c.a = v; break;
    }
}

// rp[p]: BC DE HL SP      rp2[p]: BC DE HL AF
inline std::uint16_t get_rp(const Cpu& c, int p, int pfx) {
    switch (p) {
        case 0: return c.bc();
        case 1: return c.de();
        case 2: return get_hl(c, pfx);
        default: return c.sp;
    }
}
inline void set_rp(Cpu& c, int p, int pfx, std::uint16_t v) {
    switch (p) {
        case 0: c.set_bc(v); break;
        case 1: c.set_de(v); break;
        case 2: set_hlx(c, pfx, v); break;
        default: c.sp = v; break;
    }
}
inline std::uint16_t get_rp2(const Cpu& c, int p, int pfx) { return p == 3 ? c.af() : get_rp(c, p, pfx); }
inline void set_rp2(Cpu& c, int p, int pfx, std::uint16_t v) {
    if (p == 3) c.set_af(v);
    else set_rp(c, p, pfx, v);
}

// Address of the (HL) / (IX+d) / (IY+d) operand. Fetches d when prefixed.
inline std::uint16_t mem_operand(Cpu& c, int pfx) {
    if (pfx == 0) return c.hl();
    const std::uint16_t addr = std::uint16_t(get_hl(c, pfx) + std::int8_t(fetch8(c)));
    c.wz = addr;
    return addr;
}

} // namespace

int Cpu::take_interrupt() {
    halted = false;
    inc_r(*this);
    if (nmi_pending) {
        nmi_pending = false;
        iff1 = false;
        push16(*this, pc);
        pc = 0x0066;
        wz = pc;
        return 11;
    }
    irq_hold = false;  // HOLD_LINE: released on acknowledge
    iff1 = iff2 = false;
    switch (im) {
        case 2: {
            push16(*this, pc);
            pc = rd16(*this, std::uint16_t((i << 8) | irq_vector));
            wz = pc;
            return 19;
        }
        default:  // IM 0 with an RST on the bus, or IM 1
            push16(*this, pc);
            pc = im == 1 ? 0x0038 : std::uint16_t(irq_vector & 0x38);
            wz = pc;
            return 13;
    }
}

bool Cpu::next_is_io() const {
    if (reset_line || halted) return false;
    bool known = true;
    auto peek = [&](std::uint16_t a) -> std::uint8_t {
        const std::uint8_t* p = bus->rd[a >> 8];
        if (!p) { known = false; return 0; }
        return p[a & 0xff];
    };
    std::uint16_t a = pc;
    std::uint8_t op = peek(a);
    for (int n = 0; known && (op == 0xdd || op == 0xfd) && n < 8; ++n) op = peek(++a);
    if (!known) return true;
    if (op == 0xdb || op == 0xd3) return true;             // IN A,(n) / OUT (n),A
    if (op != 0xed) return false;
    const std::uint8_t op2 = peek(std::uint16_t(a + 1));
    if (!known) return true;
    return (op2 & 0xc6) == 0x40                            // IN r,(C) / OUT (C),r
        || (op2 & 0xe6) == 0xa2;                           // INI OUTI IND OUTD and repeats
}

int Cpu::step() {
    int t;
    if (reset_line) {
        t = 4;
    } else if (nmi_pending || ((irq_level || irq_hold) && iff1 && !ei_shadow)) {
        t = take_interrupt();
    } else {
        ei_shadow = false;
        if (halted) {
            inc_r(*this);
            t = 4;
        } else {
            int pfx = 0;
            t = 0;
            std::uint8_t op;
            for (;;) {
                op = fetch8(*this);
                inc_r(*this);
                if (op == 0xdd) { pfx = 1; t += 4; continue; }
                if (op == 0xfd) { pfx = 2; t += 4; continue; }
                break;
            }
            if (op == 0xcb) {
                if (pfx) t += exec_index_cb(pfx);
                else { const std::uint8_t op2 = fetch8(*this); inc_r(*this); t += exec_cb(op2); }
            } else if (op == 0xed) {
                const std::uint8_t op2 = fetch8(*this);
                inc_r(*this);
                t += exec_ed(op2);
            } else {
                t += exec_main(op, pfx);
            }
        }
    }
    cycles += std::uint64_t(t);
    return t;
}

int Cpu::exec_main(std::uint8_t op, int pfx) {
    Cpu& c = *this;
    const int x = op >> 6, y = (op >> 3) & 7, z = op & 7, p = y >> 1, q = y & 1;

    switch (x) {
    case 0:
        switch (z) {
        case 0:
            switch (y) {
            case 0: return 4;  // NOP
            case 1: { const std::uint16_t t = c.af(); c.set_af(c.af_); c.af_ = t; return 4; }
            case 2: {  // DJNZ d
                const std::int8_t d = std::int8_t(fetch8(c));
                c.b = std::uint8_t(c.b - 1);
                if (c.b) { c.pc = std::uint16_t(c.pc + d); c.wz = c.pc; return 13; }
                return 8;
            }
            case 3: { const std::int8_t d = std::int8_t(fetch8(c)); c.pc = std::uint16_t(c.pc + d); c.wz = c.pc; return 12; }
            default: {
                const std::int8_t d = std::int8_t(fetch8(c));
                if (cond(c, y - 4)) { c.pc = std::uint16_t(c.pc + d); c.wz = c.pc; return 12; }
                return 7;
            }
            }
        case 1:
            if (q == 0) { set_rp(c, p, pfx, fetch16(c)); return 10; }
            set_hlx(c, pfx, add16(c, get_hl(c, pfx), get_rp(c, p, pfx)));
            return 11;
        case 2:
            switch (y) {
            case 0: wr8(c, c.bc(), c.a); c.wz = std::uint16_t(((c.bc() + 1) & 0xff) | (c.a << 8)); return 7;
            case 1: c.a = rd8(c, c.bc()); c.wz = std::uint16_t(c.bc() + 1); return 7;
            case 2: wr8(c, c.de(), c.a); c.wz = std::uint16_t(((c.de() + 1) & 0xff) | (c.a << 8)); return 7;
            case 3: c.a = rd8(c, c.de()); c.wz = std::uint16_t(c.de() + 1); return 7;
            case 4: { const std::uint16_t nn = fetch16(c); wr16(c, nn, get_hl(c, pfx)); c.wz = std::uint16_t(nn + 1); return 16; }
            case 5: { const std::uint16_t nn = fetch16(c); set_hlx(c, pfx, rd16(c, nn)); c.wz = std::uint16_t(nn + 1); return 16; }
            case 6: { const std::uint16_t nn = fetch16(c); wr8(c, nn, c.a); c.wz = std::uint16_t(((nn + 1) & 0xff) | (c.a << 8)); return 13; }
            default: { const std::uint16_t nn = fetch16(c); c.a = rd8(c, nn); c.wz = std::uint16_t(nn + 1); return 13; }
            }
        case 3:
            set_rp(c, p, pfx, std::uint16_t(get_rp(c, p, pfx) + (q ? -1 : 1)));
            return 6;
        case 4:
            if (y == 6) { const std::uint16_t a = mem_operand(c, pfx); wr8(c, a, inc8(c, rd8(c, a))); return pfx ? 19 : 11; }
            set_r(c, y, pfx, inc8(c, get_r(c, y, pfx)));
            return 4;
        case 5:
            if (y == 6) { const std::uint16_t a = mem_operand(c, pfx); wr8(c, a, dec8(c, rd8(c, a))); return pfx ? 19 : 11; }
            set_r(c, y, pfx, dec8(c, get_r(c, y, pfx)));
            return 4;
        case 6:
            if (y == 6) { const std::uint16_t a = mem_operand(c, pfx); wr8(c, a, fetch8(c)); return pfx ? 15 : 10; }
            set_r(c, y, pfx, fetch8(c));
            return 7;
        default:
            switch (y) {
            case 0: rlca(c); break;
            case 1: rrca(c); break;
            case 2: rla(c); break;
            case 3: rra(c); break;
            case 4: daa(c); break;
            case 5: cpl(c); break;
            case 6: scf(c); break;
            default: ccf(c); break;
            }
            return 4;
        }

    case 1:
        if (z == 6 && y == 6) { c.halted = true; return 4; }
        if (y == 6) { const std::uint16_t a = mem_operand(c, pfx); wr8(c, a, get_r(c, z, 0)); return pfx ? 15 : 7; }
        if (z == 6) { const std::uint16_t a = mem_operand(c, pfx); set_r(c, y, 0, rd8(c, a)); return pfx ? 15 : 7; }
        set_r(c, y, pfx, get_r(c, z, pfx));
        return 4;

    case 2:
        if (z == 6) { const std::uint16_t a = mem_operand(c, pfx); alu(c, y, rd8(c, a)); return pfx ? 15 : 7; }
        alu(c, y, get_r(c, z, pfx));
        return 4;

    default:
        switch (z) {
        case 0:
            if (cond(c, y)) { c.pc = pop16(c); c.wz = c.pc; return 11; }
            return 5;
        case 1:
            if (q == 0) { set_rp2(c, p, pfx, pop16(c)); return 10; }
            switch (p) {
            case 0: c.pc = pop16(c); c.wz = c.pc; return 10;
            case 1: {
                std::uint16_t t = c.bc(); c.set_bc(c.bc_); c.bc_ = t;
                t = c.de(); c.set_de(c.de_); c.de_ = t;
                t = c.hl(); c.set_hl(c.hl_); c.hl_ = t;
                return 4;
            }
            case 2: c.pc = get_hl(c, pfx); return 4;
            default: c.sp = get_hl(c, pfx); return 6;
            }
        case 2: {
            const std::uint16_t nn = fetch16(c);
            c.wz = nn;
            if (cond(c, y)) c.pc = nn;
            return 10;
        }
        case 3:
            switch (y) {
            case 0: c.pc = fetch16(c); c.wz = c.pc; return 10;
            case 2: {
                const std::uint8_t n = fetch8(c);
                out8(c, std::uint16_t(n | (c.a << 8)), c.a);
                c.wz = std::uint16_t(((n + 1) & 0xff) | (c.a << 8));
                return 11;
            }
            case 3: {
                const std::uint8_t n = fetch8(c);
                const std::uint16_t port = std::uint16_t(n | (c.a << 8));
                c.a = in8(c, port);
                c.wz = std::uint16_t(port + 1);
                return 11;
            }
            case 4: {
                const std::uint16_t v = rd16(c, c.sp);
                wr16(c, c.sp, get_hl(c, pfx));
                set_hlx(c, pfx, v);
                c.wz = v;
                return 19;
            }
            case 5: { const std::uint16_t t = c.de(); c.set_de(c.hl()); c.set_hl(t); return 4; }
            case 6: c.iff1 = c.iff2 = false; return 4;
            case 7: c.iff1 = c.iff2 = true; c.ei_shadow = true; return 4;
            default: return 4;  // 0xCB handled by step()
            }
        case 4: {
            const std::uint16_t nn = fetch16(c);
            c.wz = nn;
            if (cond(c, y)) { push16(c, c.pc); c.pc = nn; return 17; }
            return 10;
        }
        case 5:
            if (q == 0) { push16(c, get_rp2(c, p, pfx)); return 11; }
            if (p == 0) { const std::uint16_t nn = fetch16(c); push16(c, c.pc); c.pc = nn; c.wz = nn; return 17; }
            return 4;  // DD/ED/FD handled by step()
        case 6:
            alu(c, y, fetch8(c));
            return 7;
        default:
            push16(c, c.pc);
            c.pc = std::uint16_t(y * 8);
            c.wz = c.pc;
            return 11;
        }
    }
}

int Cpu::exec_cb(std::uint8_t op) {
    Cpu& c = *this;
    const int x = op >> 6, y = (op >> 3) & 7, z = op & 7;
    if (z == 6) {
        const std::uint16_t a = c.hl();
        const std::uint8_t v = rd8(c, a);
        switch (x) {
        case 0: wr8(c, a, rot(c, y, v)); return 15;
        case 1: bit(c, y, v, std::uint8_t(c.wz >> 8)); return 12;
        case 2: wr8(c, a, std::uint8_t(v & ~(1 << y))); return 15;
        default: wr8(c, a, std::uint8_t(v | (1 << y))); return 15;
        }
    }
    const std::uint8_t v = get_r(c, z, 0);
    switch (x) {
    case 0: set_r(c, z, 0, rot(c, y, v)); break;
    case 1: bit(c, y, v, v); break;
    case 2: set_r(c, z, 0, std::uint8_t(v & ~(1 << y))); break;
    default: set_r(c, z, 0, std::uint8_t(v | (1 << y))); break;
    }
    return 8;
}

int Cpu::exec_index_cb(int pfx) {
    Cpu& c = *this;
    const std::uint16_t a = std::uint16_t(get_hl(c, pfx) + std::int8_t(fetch8(c)));
    c.wz = a;
    const std::uint8_t op = fetch8(c);  // not an M1 cycle: R does not count it
    const int x = op >> 6, y = (op >> 3) & 7, z = op & 7;
    const std::uint8_t v = rd8(c, a);
    std::uint8_t r;
    switch (x) {
    case 1: bit(c, y, v, std::uint8_t(a >> 8)); return 16;
    case 0: r = rot(c, y, v); break;
    case 2: r = std::uint8_t(v & ~(1 << y)); break;
    default: r = std::uint8_t(v | (1 << y)); break;
    }
    wr8(c, a, r);
    if (z != 6) set_r(c, z, 0, r);  // undocumented: result also lands in a register
    return 19;
}

int Cpu::exec_ed(std::uint8_t op) {
    Cpu& c = *this;
    const int x = op >> 6, y = (op >> 3) & 7, z = op & 7, p = y >> 1, q = y & 1;

    if (x == 1) {
        switch (z) {
        case 0: {
            const std::uint8_t v = in8(c, c.bc());
            c.wz = std::uint16_t(c.bc() + 1);
            in_flags(c, v);
            if (y != 6) set_r(c, y, 0, v);
            return 12;
        }
        case 1:
            out8(c, c.bc(), y == 6 ? 0 : get_r(c, y, 0));
            c.wz = std::uint16_t(c.bc() + 1);
            return 12;
        case 2:
            c.set_hl(q ? adc16(c, c.hl(), get_rp(c, p, 0)) : sbc16(c, c.hl(), get_rp(c, p, 0)));
            return 15;
        case 3: {
            const std::uint16_t nn = fetch16(c);
            if (q) set_rp(c, p, 0, rd16(c, nn));
            else wr16(c, nn, get_rp(c, p, 0));
            c.wz = std::uint16_t(nn + 1);
            return 20;
        }
        case 4: neg(c); return 8;
        case 5: c.pc = pop16(c); c.wz = c.pc; c.iff1 = c.iff2; return 14;  // RETN / RETI
        case 6: { static const std::uint8_t modes[8] = {0, 0, 1, 2, 0, 0, 1, 2}; c.im = modes[y]; return 8; }
        default:
            switch (y) {
            case 0: c.i = c.a; return 9;
            case 1: c.r = c.a; return 9;
            case 2: c.a = c.i; c.f = std::uint8_t((c.f & CF) | kSZ[c.a] | (c.iff2 ? PF : 0)); return 9;
            case 3: c.a = c.r; c.f = std::uint8_t((c.f & CF) | kSZ[c.a] | (c.iff2 ? PF : 0)); return 9;
            case 4: {  // RRD
                const std::uint8_t v = rd8(c, c.hl());
                wr8(c, c.hl(), std::uint8_t((c.a << 4) | (v >> 4)));
                c.a = std::uint8_t((c.a & 0xf0) | (v & 0x0f));
                c.f = std::uint8_t((c.f & CF) | kSZP[c.a]);
                c.wz = std::uint16_t(c.hl() + 1);
                return 18;
            }
            case 5: {  // RLD
                const std::uint8_t v = rd8(c, c.hl());
                wr8(c, c.hl(), std::uint8_t((v << 4) | (c.a & 0x0f)));
                c.a = std::uint8_t((c.a & 0xf0) | (v >> 4));
                c.f = std::uint8_t((c.f & CF) | kSZP[c.a]);
                c.wz = std::uint16_t(c.hl() + 1);
                return 18;
            }
            default: return 8;
            }
        }
    }

    if (x == 2 && z <= 3 && y >= 4) {
        const bool dec = (y & 1) != 0;
        const bool repeat = y >= 6;
        const int step = dec ? -1 : 1;
        switch (z) {
        case 0: {  // LDI LDD LDIR LDDR
            const std::uint8_t v = rd8(c, c.hl());
            wr8(c, c.de(), v);
            c.set_hl(std::uint16_t(c.hl() + step));
            c.set_de(std::uint16_t(c.de() + step));
            c.set_bc(std::uint16_t(c.bc() - 1));
            const std::uint8_t n = std::uint8_t(v + c.a);
            c.f = std::uint8_t((c.f & (SF | ZF | CF)) | (c.bc() ? PF : 0) | (n & XF) | ((n << 4) & YF));
            if (repeat && c.bc()) { c.pc = std::uint16_t(c.pc - 2); c.wz = std::uint16_t(c.pc + 1); return 21; }
            return 16;
        }
        case 1: {  // CPI CPD CPIR CPDR
            const std::uint8_t v = rd8(c, c.hl());
            const std::uint8_t res = std::uint8_t(c.a - v);
            c.set_hl(std::uint16_t(c.hl() + step));
            c.set_bc(std::uint16_t(c.bc() - 1));
            c.wz = std::uint16_t(c.wz + step);
            const std::uint8_t hf = (c.a ^ v ^ res) & HF;
            const std::uint8_t n = std::uint8_t(res - (hf ? 1 : 0));
            c.f = std::uint8_t((c.f & CF) | NF | (kSZ[res] & ~(XF | YF)) | hf | (c.bc() ? PF : 0) | (n & XF) |
                               ((n << 4) & YF));
            if (repeat && c.bc() && res != 0) { c.pc = std::uint16_t(c.pc - 2); c.wz = std::uint16_t(c.pc + 1); return 21; }
            return 16;
        }
        case 2: {  // INI IND INIR INDR
            const std::uint8_t v = in8(c, c.bc());
            c.wz = std::uint16_t(c.bc() + step);
            wr8(c, c.hl(), v);
            c.b = std::uint8_t(c.b - 1);
            c.set_hl(std::uint16_t(c.hl() + step));
            block_io_flags(c, v, unsigned(v) + std::uint8_t(c.c + step));
            if (repeat && c.b) { c.pc = std::uint16_t(c.pc - 2); return 21; }
            return 16;
        }
        default: {  // OUTI OUTD OTIR OTDR
            const std::uint8_t v = rd8(c, c.hl());
            c.b = std::uint8_t(c.b - 1);
            c.wz = std::uint16_t(c.bc() + step);
            out8(c, c.bc(), v);
            c.set_hl(std::uint16_t(c.hl() + step));
            block_io_flags(c, v, unsigned(v) + c.l);
            if (repeat && c.b) { c.pc = std::uint16_t(c.pc - 2); return 21; }
            return 16;
        }
        }
    }
    return 8;  // undefined ED opcodes act as 8 T-state NOPs
}

} // namespace offroad::z80
