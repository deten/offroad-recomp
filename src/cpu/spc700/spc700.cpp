#include "cpu/spc700/spc700.h"

namespace offroad::spc700 {

std::uint8_t Cpu::adc(std::uint8_t l, std::uint8_t r) {
    const int sum = l + r + (psw & C);
    set(C, sum > 0xff);
    set(H, ((l ^ r ^ sum) & 0x10) != 0);
    set(V, (~(l ^ r) & (l ^ sum) & 0x80) != 0);
    nz(std::uint8_t(sum));
    return std::uint8_t(sum);
}

void Cpu::cmp(std::uint8_t l, std::uint8_t r) {
    set(C, l >= r);
    nz(std::uint8_t(l - r));
}

// The six arithmetic rows: 0 OR, 1 AND, 2 EOR, 3 CMP (result unused), 4 ADC, 5 SBC.
std::uint8_t Cpu::alu(int op, std::uint8_t l, std::uint8_t r) {
    switch (op) {
        case 0: l = std::uint8_t(l | r); nz(l); return l;
        case 1: l = std::uint8_t(l & r); nz(l); return l;
        case 2: l = std::uint8_t(l ^ r); nz(l); return l;
        case 3: cmp(l, r); return l;
        case 4: return adc(l, r);
        default: return sbc(l, r);
    }
}

int Cpu::branch(bool taken) {
    const auto rel = std::int8_t(fetch());
    if (!taken) return 0;
    pc = std::uint16_t(pc + rel);
    return 2;
}

int Cpu::step() {
    if (halted) return 2;
    const std::uint8_t op = fetch();
    const int lo = op & 0x0f, row = op >> 4;

    // Arithmetic: rows 0-B, columns 4-9.
    if (row < 0x0c && lo >= 4 && lo <= 9) {
        const int group = op >> 5;
        const bool odd = row & 1;
        switch (op & 0x1f) {
            case 0x04: { const std::uint8_t d = fetch(); a = alu(group, a, rd(dp(d))); return 3; }
            case 0x05: { const std::uint16_t ad = fetch16(); a = alu(group, a, rd(ad)); return 4; }
            case 0x06: a = alu(group, a, rd(dp(x))); return 3;
            case 0x07: { const std::uint8_t d = fetch(); a = alu(group, a, rd(rd16_dp(std::uint8_t(d + x)))); return 6; }
            case 0x08: a = alu(group, a, fetch()); return 2;
            case 0x09: {  // dd, ds
                const std::uint8_t s = fetch(), d = fetch();
                const std::uint8_t r = rd(dp(s));
                const std::uint8_t v = alu(group, rd(dp(d)), r);
                if (group != 3) wr(dp(d), v);
                return 6;
            }
            case 0x14: { const std::uint8_t d = fetch(); a = alu(group, a, rd(dp(std::uint8_t(d + x)))); return 4; }
            case 0x15: { const std::uint16_t ad = fetch16(); a = alu(group, a, rd(std::uint16_t(ad + x))); return 5; }
            case 0x16: { const std::uint16_t ad = fetch16(); a = alu(group, a, rd(std::uint16_t(ad + y))); return 5; }
            case 0x17: { const std::uint8_t d = fetch(); a = alu(group, a, rd(std::uint16_t(rd16_dp(d) + y))); return 6; }
            case 0x18: {  // d, #i
                const std::uint8_t imm = fetch(), d = fetch();
                const std::uint8_t v = alu(group, rd(dp(d)), imm);
                if (group != 3) wr(dp(d), v);
                return 5;
            }
            case 0x19: {  // (X), (Y)
                const std::uint8_t r = rd(dp(y));
                const std::uint8_t v = alu(group, rd(dp(x)), r);
                if (group != 3) wr(dp(x), v);
                return 5;
            }
            default: (void)odd; break;
        }
    }

    // Columns 1-3: TCALL, SET1/CLR1, BBS/BBC.
    if (lo == 1) {
        const std::uint16_t vec = std::uint16_t(0xffde - row * 2);
        push(std::uint8_t(pc >> 8));
        push(std::uint8_t(pc));
        pc = std::uint16_t(rd(vec) | rd(std::uint16_t(vec + 1)) << 8);
        return 8;
    }
    if (lo == 2) {
        const std::uint8_t d = fetch();
        const std::uint8_t bit = std::uint8_t(1 << (op >> 5));
        const std::uint8_t v = rd(dp(d));
        wr(dp(d), (row & 1) ? std::uint8_t(v & ~bit) : std::uint8_t(v | bit));
        return 4;
    }
    if (lo == 3) {
        const std::uint8_t d = fetch();
        const bool bit = (rd(dp(d)) >> (op >> 5)) & 1;
        return 5 + branch((row & 1) ? !bit : bit);
    }

    auto shift = [&](int kind, std::uint8_t v) -> std::uint8_t {  // 0 ASL, 1 ROL, 2 LSR, 3 ROR
        const std::uint8_t c = psw & C;
        std::uint8_t r;
        if (kind < 2) {
            set(C, (v & 0x80) != 0);
            r = std::uint8_t(v << 1 | (kind == 1 ? c : 0));
        } else {
            set(C, (v & 0x01) != 0);
            r = std::uint8_t(v >> 1 | (kind == 3 ? c << 7 : 0));
        }
        nz(r);
        return r;
    };
    auto inc = [&](std::uint8_t v) { v = std::uint8_t(v + 1); nz(v); return v; };
    auto dec = [&](std::uint8_t v) { v = std::uint8_t(v - 1); nz(v); return v; };
    // m.b operands: a 13-bit address and a bit number.
    auto membit = [&](std::uint16_t& addr) {
        const std::uint16_t w = fetch16();
        addr = w & 0x1fff;
        return w >> 13;
    };

    switch (op) {
        // --- shifts and increments on memory and registers ---------------------------------
        case 0x0b: case 0x2b: case 0x4b: case 0x6b: { const std::uint8_t d = fetch(); wr(dp(d), shift(op >> 5, rd(dp(d)))); return 4; }
        case 0x0c: case 0x2c: case 0x4c: case 0x6c: { const std::uint16_t ad = fetch16(); wr(ad, shift(op >> 5, rd(ad))); return 5; }
        case 0x1b: case 0x3b: case 0x5b: case 0x7b: { const std::uint16_t ad = dp(std::uint8_t(fetch() + x)); wr(ad, shift(op >> 5, rd(ad))); return 5; }
        case 0x1c: case 0x3c: case 0x5c: case 0x7c: a = shift(op >> 5, a); return 2;
        case 0xab: { const std::uint8_t d = fetch(); wr(dp(d), inc(rd(dp(d)))); return 4; }
        case 0xac: { const std::uint16_t ad = fetch16(); wr(ad, inc(rd(ad))); return 5; }
        case 0xbb: { const std::uint16_t ad = dp(std::uint8_t(fetch() + x)); wr(ad, inc(rd(ad))); return 5; }
        case 0xbc: a = inc(a); return 2;
        case 0x8b: { const std::uint8_t d = fetch(); wr(dp(d), dec(rd(dp(d)))); return 4; }
        case 0x8c: { const std::uint16_t ad = fetch16(); wr(ad, dec(rd(ad))); return 5; }
        case 0x9b: { const std::uint16_t ad = dp(std::uint8_t(fetch() + x)); wr(ad, dec(rd(ad))); return 5; }
        case 0x9c: a = dec(a); return 2;
        case 0x3d: x = inc(x); return 2;
        case 0x1d: x = dec(x); return 2;
        case 0xfc: y = inc(y); return 2;
        case 0xdc: y = dec(y); return 2;

        // --- 16-bit ------------------------------------------------------------------------
        case 0x1a: case 0x3a: {  // DECW, INCW: low byte read and written, then the high one
            const std::uint8_t d = fetch();
            const std::uint8_t lo_byte = rd(dp(d));
            const int delta = op == 0x3a ? 1 : -1;
            wr(dp(d), std::uint8_t(lo_byte + delta));
            const std::uint8_t hi_byte = rd(dp(std::uint8_t(d + 1)));
            const std::uint16_t w = std::uint16_t((hi_byte << 8 | lo_byte) + delta);
            wr(dp(std::uint8_t(d + 1)), std::uint8_t(w >> 8));
            nz16(w);
            return 6;
        }
        case 0x5a: {  // CMPW YA, d
            const std::uint8_t d = fetch();
            const std::uint16_t m = rd16_dp(d), ya = std::uint16_t(y << 8 | a);
            set(C, ya >= m);
            nz16(std::uint16_t(ya - m));
            return 4;
        }
        case 0x7a: case 0x9a: {  // ADDW, SUBW YA, d
            const std::uint8_t d = fetch();
            std::uint16_t m = rd16_dp(d);
            const std::uint16_t ya = std::uint16_t(y << 8 | a);
            if (op == 0x9a) m = std::uint16_t(~m + 1u);
            const std::uint32_t sum = std::uint32_t(ya) + m;
            const std::uint16_t r = std::uint16_t(sum);
            if (op == 0x7a) {
                set(C, sum > 0xffff);
                set(H, ((ya ^ m ^ r) & 0x1000) != 0);
                set(V, (~(ya ^ m) & (ya ^ r) & 0x8000) != 0);
            } else {
                const std::uint16_t sub = rd16_dp(d);
                set(C, ya >= sub);
                set(H, ((ya ^ sub ^ r) & 0x1000) == 0);
                set(V, ((ya ^ sub) & (ya ^ r) & 0x8000) != 0);
            }
            y = std::uint8_t(r >> 8);
            a = std::uint8_t(r);
            nz16(r);
            return 5;
        }
        case 0xba: {  // MOVW YA, d
            const std::uint8_t d = fetch();
            const std::uint16_t w = rd16_dp(d);
            a = std::uint8_t(w);
            y = std::uint8_t(w >> 8);
            nz16(w);
            return 5;
        }
        case 0xda: {  // MOVW d, YA (reads the low byte first)
            const std::uint8_t d = fetch();
            rd(dp(d));
            wr(dp(d), a);
            wr(dp(std::uint8_t(d + 1)), y);
            return 5;
        }
        case 0xcf: {  // MUL YA
            const std::uint16_t r = std::uint16_t(y * a);
            a = std::uint8_t(r);
            y = std::uint8_t(r >> 8);
            nz(y);
            return 9;
        }
        case 0x9e: {  // DIV YA, X
            const std::uint16_t ya = std::uint16_t(y << 8 | a);
            set(V, y >= x);
            set(H, (y & 15) >= (x & 15));
            if (y < (x << 1)) {
                a = std::uint8_t(ya / x);
                y = std::uint8_t(ya % x);
            } else {
                a = std::uint8_t(255 - (ya - (x << 9)) / (256 - x));
                y = std::uint8_t(x + (ya - (x << 9)) % (256 - x));
            }
            nz(a);
            return 12;
        }
        case 0xdf:  // DAA
            if ((psw & C) || a > 0x99) {
                a = std::uint8_t(a + 0x60);
                set(C, true);
            }
            if ((psw & H) || (a & 15) > 9) a = std::uint8_t(a + 6);
            nz(a);
            return 3;
        case 0xbe:  // DAS
            if (!(psw & C) || a > 0x99) {
                a = std::uint8_t(a - 0x60);
                set(C, false);
            }
            if (!(psw & H) || (a & 15) > 9) a = std::uint8_t(a - 6);
            nz(a);
            return 3;
        case 0x9f: a = std::uint8_t(a >> 4 | a << 4); nz(a); return 5;  // XCN

        // --- compares with X and Y ------------------------------------------------------------
        case 0xc8: cmp(x, fetch()); return 2;
        case 0x3e: cmp(x, rd(dp(fetch()))); return 3;
        case 0x1e: cmp(x, rd(fetch16())); return 4;
        case 0xad: cmp(y, fetch()); return 2;
        case 0x7e: cmp(y, rd(dp(fetch()))); return 3;
        case 0x5e: cmp(y, rd(fetch16())); return 4;

        // --- moves into registers ----------------------------------------------------------
        case 0xe8: a = fetch(); nz(a); return 2;
        case 0xe6: a = rd(dp(x)); nz(a); return 3;
        case 0xbf: a = rd(dp(x)); x = std::uint8_t(x + 1); nz(a); return 4;
        case 0xe4: a = rd(dp(fetch())); nz(a); return 3;
        case 0xf4: a = rd(dp(std::uint8_t(fetch() + x))); nz(a); return 4;
        case 0xe5: a = rd(fetch16()); nz(a); return 4;
        case 0xf5: a = rd(std::uint16_t(fetch16() + x)); nz(a); return 5;
        case 0xf6: a = rd(std::uint16_t(fetch16() + y)); nz(a); return 5;
        case 0xe7: a = rd(rd16_dp(std::uint8_t(fetch() + x))); nz(a); return 6;
        case 0xf7: a = rd(std::uint16_t(rd16_dp(fetch()) + y)); nz(a); return 6;
        case 0xcd: x = fetch(); nz(x); return 2;
        case 0xf8: x = rd(dp(fetch())); nz(x); return 3;
        case 0xf9: x = rd(dp(std::uint8_t(fetch() + y))); nz(x); return 4;
        case 0xe9: x = rd(fetch16()); nz(x); return 4;
        case 0x8d: y = fetch(); nz(y); return 2;
        case 0xeb: y = rd(dp(fetch())); nz(y); return 3;
        case 0xfb: y = rd(dp(std::uint8_t(fetch() + x))); nz(y); return 4;
        case 0xec: y = rd(fetch16()); nz(y); return 4;
        case 0x7d: a = x; nz(a); return 2;
        case 0xdd: a = y; nz(a); return 2;
        case 0x5d: x = a; nz(x); return 2;
        case 0xfd: y = a; nz(y); return 2;
        case 0x9d: x = sp; nz(x); return 2;
        case 0xbd: sp = x; return 2;

        // --- moves into memory (most read the target first) ----------------------------------
        case 0xc6: rd(dp(x)); wr(dp(x), a); return 4;
        case 0xaf: wr(dp(x), a); x = std::uint8_t(x + 1); return 4;
        case 0xc4: { const std::uint16_t ad = dp(fetch()); rd(ad); wr(ad, a); return 4; }
        case 0xd4: { const std::uint16_t ad = dp(std::uint8_t(fetch() + x)); rd(ad); wr(ad, a); return 5; }
        case 0xc5: { const std::uint16_t ad = fetch16(); rd(ad); wr(ad, a); return 5; }
        case 0xd5: { const std::uint16_t ad = std::uint16_t(fetch16() + x); rd(ad); wr(ad, a); return 6; }
        case 0xd6: { const std::uint16_t ad = std::uint16_t(fetch16() + y); rd(ad); wr(ad, a); return 6; }
        case 0xc7: { const std::uint16_t ad = rd16_dp(std::uint8_t(fetch() + x)); rd(ad); wr(ad, a); return 7; }
        case 0xd7: { const std::uint16_t ad = std::uint16_t(rd16_dp(fetch()) + y); rd(ad); wr(ad, a); return 7; }
        case 0xd8: { const std::uint16_t ad = dp(fetch()); rd(ad); wr(ad, x); return 4; }
        case 0xd9: { const std::uint16_t ad = dp(std::uint8_t(fetch() + y)); rd(ad); wr(ad, x); return 5; }
        case 0xc9: { const std::uint16_t ad = fetch16(); rd(ad); wr(ad, x); return 5; }
        case 0xcb: { const std::uint16_t ad = dp(fetch()); rd(ad); wr(ad, y); return 4; }
        case 0xdb: { const std::uint16_t ad = dp(std::uint8_t(fetch() + x)); rd(ad); wr(ad, y); return 5; }
        case 0xcc: { const std::uint16_t ad = fetch16(); rd(ad); wr(ad, y); return 5; }
        case 0x8f: {  // MOV d, #i
            const std::uint8_t imm = fetch();
            const std::uint16_t ad = dp(fetch());
            rd(ad);
            wr(ad, imm);
            return 5;
        }
        case 0xfa: {  // MOV dd, ds
            const std::uint8_t v = rd(dp(fetch()));
            wr(dp(fetch()), v);
            return 5;
        }

        // --- bit operations ------------------------------------------------------------------
        case 0x0e: case 0x4e: {  // TSET1, TCLR1 !a
            const std::uint16_t ad = fetch16();
            const std::uint8_t v = rd(ad);
            nz(std::uint8_t(a - v));
            wr(ad, op == 0x0e ? std::uint8_t(v | a) : std::uint8_t(v & ~a));
            return 6;
        }
        case 0x0a: case 0x2a: {  // OR1 C, (/)m.b
            std::uint16_t ad;
            const int b = membit(ad);
            bool bit = (rd(ad) >> b) & 1;
            if (op == 0x2a) bit = !bit;
            set(C, (psw & C) || bit);
            return 5;
        }
        case 0x4a: case 0x6a: {  // AND1 C, (/)m.b
            std::uint16_t ad;
            const int b = membit(ad);
            bool bit = (rd(ad) >> b) & 1;
            if (op == 0x6a) bit = !bit;
            set(C, (psw & C) && bit);
            return 4;
        }
        case 0x8a: {  // EOR1
            std::uint16_t ad;
            const int b = membit(ad);
            set(C, ((psw & C) != 0) != (((rd(ad) >> b) & 1) != 0));
            return 5;
        }
        case 0xaa: {  // MOV1 C, m.b
            std::uint16_t ad;
            const int b = membit(ad);
            set(C, ((rd(ad) >> b) & 1) != 0);
            return 4;
        }
        case 0xca: {  // MOV1 m.b, C
            std::uint16_t ad;
            const int b = membit(ad);
            const std::uint8_t v = rd(ad);
            wr(ad, (psw & C) ? std::uint8_t(v | 1 << b) : std::uint8_t(v & ~(1 << b)));
            return 6;
        }
        case 0xea: {  // NOT1 m.b
            std::uint16_t ad;
            const int b = membit(ad);
            wr(ad, std::uint8_t(rd(ad) ^ (1 << b)));
            return 5;
        }

        // --- flags ---------------------------------------------------------------------------
        case 0x00: return 2;  // NOP
        case 0x20: set(P, false); return 2;
        case 0x40: set(P, true); return 2;
        case 0x60: set(C, false); return 2;
        case 0x80: set(C, true); return 2;
        case 0xa0: set(I, true); return 3;
        case 0xc0: set(I, false); return 3;
        case 0xe0: psw = std::uint8_t(psw & ~(V | H)); return 2;
        case 0xed: psw ^= C; return 3;

        // --- branches, jumps, calls ----------------------------------------------------------
        case 0x10: return 2 + branch(!(psw & N));
        case 0x30: return 2 + branch((psw & N) != 0);
        case 0x50: return 2 + branch(!(psw & V));
        case 0x70: return 2 + branch((psw & V) != 0);
        case 0x90: return 2 + branch(!(psw & C));
        case 0xb0: return 2 + branch((psw & C) != 0);
        case 0xd0: return 2 + branch(!(psw & Z));
        case 0xf0: return 2 + branch((psw & Z) != 0);
        case 0x2f: return 2 + branch(true);
        case 0x2e: {  // CBNE d, r
            const std::uint8_t v = rd(dp(fetch()));
            return 5 + branch(a != v);
        }
        case 0xde: {  // CBNE d+X, r
            const std::uint8_t v = rd(dp(std::uint8_t(fetch() + x)));
            return 6 + branch(a != v);
        }
        case 0x6e: {  // DBNZ d, r
            const std::uint16_t ad = dp(fetch());
            const std::uint8_t v = std::uint8_t(rd(ad) - 1);
            wr(ad, v);
            return 5 + branch(v != 0);
        }
        case 0xfe: y = std::uint8_t(y - 1); return 4 + branch(y != 0);  // DBNZ Y, r
        case 0x5f: pc = fetch16(); return 3;
        case 0x1f: {  // JMP [!a+X]
            const std::uint16_t ad = std::uint16_t(fetch16() + x);
            pc = std::uint16_t(rd(ad) | rd(std::uint16_t(ad + 1)) << 8);
            return 6;
        }
        case 0x3f: {  // CALL !a
            const std::uint16_t target = fetch16();
            push(std::uint8_t(pc >> 8));
            push(std::uint8_t(pc));
            pc = target;
            return 8;
        }
        case 0x4f: {  // PCALL u
            const std::uint8_t u = fetch();
            push(std::uint8_t(pc >> 8));
            push(std::uint8_t(pc));
            pc = std::uint16_t(0xff00 | u);
            return 6;
        }
        case 0x6f: {  // RET
            const std::uint8_t l = pull();
            pc = std::uint16_t(l | pull() << 8);
            return 5;
        }
        case 0x7f: {  // RETI
            psw = pull();
            const std::uint8_t l = pull();
            pc = std::uint16_t(l | pull() << 8);
            return 6;
        }
        case 0x0f: {  // BRK
            push(std::uint8_t(pc >> 8));
            push(std::uint8_t(pc));
            push(psw);
            psw = std::uint8_t((psw | B) & ~I);
            pc = std::uint16_t(rd(0xffde) | rd(0xffdf) << 8);
            return 8;
        }

        // --- stack ---------------------------------------------------------------------------
        case 0x0d: push(psw); return 4;
        case 0x2d: push(a); return 4;
        case 0x4d: push(x); return 4;
        case 0x6d: push(y); return 4;
        case 0x8e: psw = pull(); return 4;
        case 0xae: a = pull(); return 4;
        case 0xce: x = pull(); return 4;
        case 0xee: y = pull(); return 4;

        case 0xef: case 0xff: halted = true; return 3;  // SLEEP, STOP
        default: return 2;
    }
}

int instruction_length(std::uint8_t op) {
    const int lo = op & 0x0f, odd = (op >> 4) & 1;
    switch (lo) {
        case 0x0: return odd ? 2 : 1;
        case 0x1: return 1;
        case 0x2: return 2;
        case 0x3: return 3;
        case 0x4: return 2;
        case 0x5: return 3;
        case 0x6: return odd ? 3 : 1;
        case 0x7: return 2;
        case 0x8:
            if (op == 0xd8 || op == 0xf8) return 2;
            return odd ? 3 : 2;
        case 0x9:
            if (op == 0xd9 || op == 0xf9) return 2;
            return odd ? 1 : 3;
        case 0xa: return odd ? (op == 0xfa ? 3 : 2) : 3;
        case 0xb: return 2;
        case 0xc: return odd ? 1 : 3;
        case 0xd: return (op == 0x8d || op == 0xad || op == 0xcd) ? 2 : 1;
        case 0xe:
            switch (op) {
                case 0x0e: case 0x1e: case 0x2e: case 0x4e: case 0x5e: case 0x6e: case 0xde: return 3;
                case 0x3e: case 0x7e: case 0xfe: return 2;
                default: return 1;
            }
        default:
            switch (op) {
                case 0x1f: case 0x3f: case 0x5f: case 0x8f: return 3;
                case 0x2f: case 0x4f: return 2;
                default: return 1;
            }
    }
}

} // namespace offroad::spc700
