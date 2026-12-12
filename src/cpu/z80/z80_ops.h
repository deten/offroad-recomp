#pragma once
// Z80 instruction semantics, shared by the interpreter and recompiled code.
// Every function here is the single definition of what an instruction does to state.
#include "cpu/z80/z80.h"

namespace offroad::z80 {

extern const std::uint8_t kSZ[256];    // S, Z, X, Y for a result byte
extern const std::uint8_t kSZP[256];   // ... plus parity

// --- bus ------------------------------------------------------------------------
inline std::uint8_t rd8(Cpu& c, std::uint16_t a) {
    const std::uint8_t* p = c.bus->rd[a >> 8];
    return p ? p[a & 0xff] : c.bus->read(c.bus->ctx, a);
}
inline void wr8(Cpu& c, std::uint16_t a, std::uint8_t v) {
    std::uint8_t* p = c.bus->wr[a >> 8];
    if (p) p[a & 0xff] = v;
    else c.bus->write(c.bus->ctx, a, v);
}
inline std::uint16_t rd16(Cpu& c, std::uint16_t a) {
    return std::uint16_t(rd8(c, a) | (rd8(c, std::uint16_t(a + 1)) << 8));
}
inline void wr16(Cpu& c, std::uint16_t a, std::uint16_t v) {
    wr8(c, a, std::uint8_t(v));
    wr8(c, std::uint16_t(a + 1), std::uint8_t(v >> 8));
}
inline std::uint8_t in8(Cpu& c, std::uint16_t port) { return c.bus->in(c.bus->ctx, port); }
inline void out8(Cpu& c, std::uint16_t port, std::uint8_t v) { c.bus->out(c.bus->ctx, port, v); }

inline void push16(Cpu& c, std::uint16_t v) {
    c.sp = std::uint16_t(c.sp - 1); wr8(c, c.sp, std::uint8_t(v >> 8));
    c.sp = std::uint16_t(c.sp - 1); wr8(c, c.sp, std::uint8_t(v));
}
inline std::uint16_t pop16(Cpu& c) {
    std::uint16_t v = rd8(c, c.sp); c.sp = std::uint16_t(c.sp + 1);
    v = std::uint16_t(v | (rd8(c, c.sp) << 8)); c.sp = std::uint16_t(c.sp + 1);
    return v;
}
inline void inc_r(Cpu& c) { c.r = std::uint8_t((c.r & 0x80) | ((c.r + 1) & 0x7f)); }

// --- 8-bit arithmetic -------------------------------------------------------------
inline std::uint8_t inc8(Cpu& c, std::uint8_t v) {
    const std::uint8_t r = std::uint8_t(v + 1);
    c.f = std::uint8_t((c.f & CF) | kSZ[r] | (r == 0x80 ? VF : 0) | ((r & 0x0f) == 0 ? HF : 0));
    return r;
}
inline std::uint8_t dec8(Cpu& c, std::uint8_t v) {
    const std::uint8_t r = std::uint8_t(v - 1);
    c.f = std::uint8_t((c.f & CF) | NF | kSZ[r] | (v == 0x80 ? VF : 0) | ((v & 0x0f) == 0 ? HF : 0));
    return r;
}
inline void add8(Cpu& c, std::uint8_t v, int carry) {
    const int res = c.a + v + carry;
    const std::uint8_t r = std::uint8_t(res);
    c.f = std::uint8_t(kSZ[r] | ((res >> 8) & CF) | ((c.a ^ v ^ r) & HF) |
                       ((((c.a ^ ~v) & (c.a ^ r)) & 0x80) ? VF : 0));
    c.a = r;
}
inline void sub8(Cpu& c, std::uint8_t v, int carry) {
    const int res = c.a - v - carry;
    const std::uint8_t r = std::uint8_t(res);
    c.f = std::uint8_t(kSZ[r] | NF | ((res >> 8) & CF) | ((c.a ^ v ^ r) & HF) |
                       ((((c.a ^ v) & (c.a ^ r)) & 0x80) ? VF : 0));
    c.a = r;
}
inline void cp8(Cpu& c, std::uint8_t v) {
    const int res = c.a - v;
    const std::uint8_t r = std::uint8_t(res);
    c.f = std::uint8_t((kSZ[r] & ~(XF | YF)) | (v & (XF | YF)) | NF | ((res >> 8) & CF) | ((c.a ^ v ^ r) & HF) |
                       ((((c.a ^ v) & (c.a ^ r)) & 0x80) ? VF : 0));
}
inline void and8(Cpu& c, std::uint8_t v) { c.a &= v; c.f = std::uint8_t(kSZP[c.a] | HF); }
inline void xor8(Cpu& c, std::uint8_t v) { c.a ^= v; c.f = kSZP[c.a]; }
inline void or8(Cpu& c, std::uint8_t v) { c.a |= v; c.f = kSZP[c.a]; }

// alu[y]: ADD ADC SUB SBC AND XOR OR CP
inline void alu(Cpu& c, int op, std::uint8_t v) {
    switch (op) {
        case 0: add8(c, v, 0); break;
        case 1: add8(c, v, c.f & CF); break;
        case 2: sub8(c, v, 0); break;
        case 3: sub8(c, v, c.f & CF); break;
        case 4: and8(c, v); break;
        case 5: xor8(c, v); break;
        case 6: or8(c, v); break;
        default: cp8(c, v); break;
    }
}

// --- 16-bit arithmetic ------------------------------------------------------------
inline std::uint16_t add16(Cpu& c, std::uint16_t a, std::uint16_t b) {
    const std::uint32_t res = std::uint32_t(a) + b;
    c.wz = std::uint16_t(a + 1);
    c.f = std::uint8_t((c.f & (SF | ZF | VF)) | (((a ^ b ^ res) >> 8) & HF) | ((res >> 16) & CF) |
                       ((res >> 8) & (XF | YF)));
    return std::uint16_t(res);
}
inline std::uint16_t adc16(Cpu& c, std::uint16_t a, std::uint16_t b) {
    const std::uint32_t res = std::uint32_t(a) + b + (c.f & CF);
    const std::uint16_t r = std::uint16_t(res);
    c.wz = std::uint16_t(a + 1);
    c.f = std::uint8_t(((r >> 8) & (SF | XF | YF)) | (r == 0 ? ZF : 0) | (((a ^ b ^ res) >> 8) & HF) |
                       ((res >> 16) & CF) | ((((a ^ ~b) & (a ^ res)) & 0x8000) ? VF : 0));
    return r;
}
inline std::uint16_t sbc16(Cpu& c, std::uint16_t a, std::uint16_t b) {
    const std::uint32_t res = std::uint32_t(a) - b - (c.f & CF);
    const std::uint16_t r = std::uint16_t(res);
    c.wz = std::uint16_t(a + 1);
    c.f = std::uint8_t(((r >> 8) & (SF | XF | YF)) | (r == 0 ? ZF : 0) | (((a ^ b ^ res) >> 8) & HF) | NF |
                       ((res >> 16) & CF) | ((((a ^ b) & (a ^ res)) & 0x8000) ? VF : 0));
    return r;
}

// --- accumulator ops --------------------------------------------------------------
inline void rlca(Cpu& c) {
    c.a = std::uint8_t((c.a << 1) | (c.a >> 7));
    c.f = std::uint8_t((c.f & (SF | ZF | PF)) | (c.a & (XF | YF | CF)));
}
inline void rrca(Cpu& c) {
    const std::uint8_t carry = c.a & 1;
    c.a = std::uint8_t((c.a >> 1) | (c.a << 7));
    c.f = std::uint8_t((c.f & (SF | ZF | PF)) | (c.a & (XF | YF)) | carry);
}
inline void rla(Cpu& c) {
    const std::uint8_t r = std::uint8_t((c.a << 1) | (c.f & CF));
    c.f = std::uint8_t((c.f & (SF | ZF | PF)) | (c.a >> 7) | (r & (XF | YF)));
    c.a = r;
}
inline void rra(Cpu& c) {
    const std::uint8_t r = std::uint8_t((c.a >> 1) | ((c.f & CF) << 7));
    c.f = std::uint8_t((c.f & (SF | ZF | PF)) | (c.a & 1) | (r & (XF | YF)));
    c.a = r;
}
inline void daa(Cpu& c) {
    std::uint8_t a = c.a, corr = 0;
    bool carry = (c.f & CF) != 0;
    bool half;
    if ((c.f & HF) || (a & 0x0f) > 9) corr = 0x06;
    if (carry || a > 0x99) { corr |= 0x60; carry = true; }
    if (c.f & NF) { half = (c.f & HF) && (a & 0x0f) < 6; a = std::uint8_t(a - corr); }
    else { half = (a & 0x0f) > 9; a = std::uint8_t(a + corr); }
    c.f = std::uint8_t(kSZP[a] | (c.f & NF) | (carry ? CF : 0) | (half ? HF : 0));
    c.a = a;
}
inline void cpl(Cpu& c) {
    c.a = std::uint8_t(~c.a);
    c.f = std::uint8_t((c.f & (SF | ZF | PF | CF)) | HF | NF | (c.a & (XF | YF)));
}
inline void neg(Cpu& c) {
    const std::uint8_t v = c.a;
    c.a = 0;
    sub8(c, v, 0);
}
inline void scf(Cpu& c) { c.f = std::uint8_t((c.f & (SF | ZF | PF)) | CF | ((c.f | c.a) & (XF | YF))); }
inline void ccf(Cpu& c) {
    c.f = std::uint8_t(((c.f & (SF | ZF | PF | CF)) | ((c.f & CF) << 4) | ((c.f | c.a) & (XF | YF))) ^ CF);
}

// --- CB rotates/shifts: rot[y] RLC RRC RL RR SLA SRA SLL SRL ------------------------
inline std::uint8_t rot(Cpu& c, int op, std::uint8_t v) {
    std::uint8_t r, carry;
    switch (op) {
        case 0: r = std::uint8_t((v << 1) | (v >> 7)); carry = v >> 7; break;
        case 1: r = std::uint8_t((v >> 1) | (v << 7)); carry = v & 1; break;
        case 2: r = std::uint8_t((v << 1) | (c.f & CF)); carry = v >> 7; break;
        case 3: r = std::uint8_t((v >> 1) | ((c.f & CF) << 7)); carry = v & 1; break;
        case 4: r = std::uint8_t(v << 1); carry = v >> 7; break;
        case 5: r = std::uint8_t((v >> 1) | (v & 0x80)); carry = v & 1; break;
        case 6: r = std::uint8_t((v << 1) | 1); carry = v >> 7; break;
        default: r = std::uint8_t(v >> 1); carry = v & 1; break;
    }
    c.f = std::uint8_t(kSZP[r] | carry);
    return r;
}
// BIT: X/Y come from `xy` (the register for BIT n,r; WZ high byte for memory forms)
inline void bit(Cpu& c, int n, std::uint8_t v, std::uint8_t xy) {
    const bool set = (v >> n) & 1;
    c.f = std::uint8_t((c.f & CF) | HF | (xy & (XF | YF)) | (set ? (n == 7 ? SF : 0) : (ZF | PF)));
}

// --- I/O flag helpers ---------------------------------------------------------------
inline void in_flags(Cpu& c, std::uint8_t v) { c.f = std::uint8_t((c.f & CF) | kSZP[v]); }
// INI/IND/OUTI/OUTD flags; k = value + (adjusted C or L)
inline void block_io_flags(Cpu& c, std::uint8_t v, unsigned k) {
    c.f = std::uint8_t(kSZ[c.b] | ((v & 0x80) ? NF : 0) | (k > 0xff ? (HF | CF) : 0) |
                       (kSZP[std::uint8_t((k & 7) ^ c.b)] & PF));
}

// --- condition codes: NZ Z NC C PO PE P M ---------------------------------------------
inline bool cond(const Cpu& c, int y) {
    switch (y) {
        case 0: return !(c.f & ZF);
        case 1: return (c.f & ZF) != 0;
        case 2: return !(c.f & CF);
        case 3: return (c.f & CF) != 0;
        case 4: return !(c.f & PF);
        case 5: return (c.f & PF) != 0;
        case 6: return !(c.f & SF);
        default: return (c.f & SF) != 0;
    }
}

} // namespace offroad::z80
