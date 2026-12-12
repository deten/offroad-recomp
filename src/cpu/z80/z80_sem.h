/* Z80 state and instruction semantics, in C.
 *
 * This header is the single definition of what every Z80 instruction does to state. It is
 * written in the common subset of C99 and C++ so that both users compile the very same code:
 *  - the interpreter (z80.cpp, through the C++ wrappers in z80_ops.h);
 *  - recompiled game code, which the translator emits as C and the embedded C compiler
 *    builds on the player's machine together with this header.
 * Keep it free of anything either side lacks: no namespaces, references, templates or
 * C++ casts; no designated initialisers or compound literals; explicit casts on every
 * narrowing. The flag tables are provided by the interpreter's object file.
 */
#ifndef OFFROAD_Z80_SEM_H
#define OFFROAD_Z80_SEM_H

#ifdef OFFROAD_SEM_NO_STDINT
/* The embedded compiler builds without system headers. */
typedef unsigned char uint8_t;
typedef signed char int8_t;
typedef unsigned short uint16_t;
typedef unsigned int uint32_t;
typedef unsigned long long uint64_t;
#else
#include <stdint.h>
#endif

/* Host data seen from code the embedded compiler builds into memory on Windows has to be
 * declared as imported; functions need nothing. */
#if defined(OFFROAD_SEM_NO_STDINT) && defined(_WIN32)
#define Z80_HOST_DATA __declspec(dllimport)
#else
#define Z80_HOST_DATA
#endif

#ifdef __cplusplus
extern "C" {
#endif

enum { Z80_CF = 0x01, Z80_NF = 0x02, Z80_PF = 0x04, Z80_VF = 0x04, Z80_XF = 0x08, Z80_HF = 0x10, Z80_YF = 0x20,
       Z80_ZF = 0x40, Z80_SF = 0x80 };

/* Memory is a table of 256-byte pages; a null page goes through the callbacks. */
typedef struct z80_bus {
    const uint8_t* rd[256];
    uint8_t* wr[256];
    void* ctx;
    uint8_t (*read)(void* ctx, uint16_t addr);
    void (*write)(void* ctx, uint16_t addr, uint8_t v);
    uint8_t (*in)(void* ctx, uint16_t port);
    void (*out)(void* ctx, uint16_t port, uint8_t v);
    /* Counts events after which the code at an address may be different: writes that went
     * to `write` (they may switch banks) and every change to the page tables. Recompiled
     * code compares it to stop and let the dispatcher look again. */
    uint32_t epoch;
} z80_bus;

/* Laid out widest first so every compiler agrees without padding rules mattering. */
typedef struct z80_regs {
    uint64_t cycles;           /* total T-states executed, including idle and reset time */
    z80_bus* bus;
    uint16_t sp, pc, wz;
    uint16_t af_, bc_, de_, hl_;
    uint8_t a, f, b, c, d, e, h, l;
    uint8_t ixh, ixl, iyh, iyl;
    uint8_t i, r, im, irq_vector;
    uint8_t iff1, iff2, halted, ei_shadow;
    uint8_t irq_level, irq_hold, nmi_line, nmi_pending, reset_line;
} z80_regs;

Z80_HOST_DATA extern const uint8_t z80_sz[256];   /* S, Z, X, Y for a result byte */
Z80_HOST_DATA extern const uint8_t z80_szp[256];  /* ... plus parity */

/* --- bus --------------------------------------------------------------------------- */
static inline uint8_t z80_rd8(z80_regs* c, uint16_t a) {
    const uint8_t* p = c->bus->rd[a >> 8];
    return p ? p[a & 0xff] : c->bus->read(c->bus->ctx, a);
}
static inline void z80_wr8(z80_regs* c, uint16_t a, uint8_t v) {
    uint8_t* p = c->bus->wr[a >> 8];
    if (p) p[a & 0xff] = v;
    else { c->bus->epoch++; c->bus->write(c->bus->ctx, a, v); }
}
static inline uint16_t z80_rd16(z80_regs* c, uint16_t a) {
    const uint8_t lo = z80_rd8(c, a);
    return (uint16_t)(lo | (z80_rd8(c, (uint16_t)(a + 1)) << 8));
}
static inline void z80_wr16(z80_regs* c, uint16_t a, uint16_t v) {
    z80_wr8(c, a, (uint8_t)v);
    z80_wr8(c, (uint16_t)(a + 1), (uint8_t)(v >> 8));
}
static inline uint8_t z80_in8(z80_regs* c, uint16_t port) { return c->bus->in(c->bus->ctx, port); }
static inline void z80_out8(z80_regs* c, uint16_t port, uint8_t v) { c->bus->out(c->bus->ctx, port, v); }

static inline void z80_push16(z80_regs* c, uint16_t v) {
    c->sp = (uint16_t)(c->sp - 1); z80_wr8(c, c->sp, (uint8_t)(v >> 8));
    c->sp = (uint16_t)(c->sp - 1); z80_wr8(c, c->sp, (uint8_t)v);
}
static inline uint16_t z80_pop16(z80_regs* c) {
    uint16_t v = z80_rd8(c, c->sp); c->sp = (uint16_t)(c->sp + 1);
    v = (uint16_t)(v | (z80_rd8(c, c->sp) << 8)); c->sp = (uint16_t)(c->sp + 1);
    return v;
}
/* R counts opcode fetches (M1 cycles) in its low 7 bits. */
static inline void z80_inc_r(z80_regs* c, int n) { c->r = (uint8_t)((c->r & 0x80) | ((c->r + n) & 0x7f)); }

/* --- register pairs ------------------------------------------------------------------ */
static inline uint16_t z80_af(const z80_regs* c) { return (uint16_t)(c->a << 8 | c->f); }
static inline uint16_t z80_bc(const z80_regs* c) { return (uint16_t)(c->b << 8 | c->c); }
static inline uint16_t z80_de(const z80_regs* c) { return (uint16_t)(c->d << 8 | c->e); }
static inline uint16_t z80_hl(const z80_regs* c) { return (uint16_t)(c->h << 8 | c->l); }
static inline uint16_t z80_ix(const z80_regs* c) { return (uint16_t)(c->ixh << 8 | c->ixl); }
static inline uint16_t z80_iy(const z80_regs* c) { return (uint16_t)(c->iyh << 8 | c->iyl); }
static inline void z80_set_af(z80_regs* c, uint16_t v) { c->a = (uint8_t)(v >> 8); c->f = (uint8_t)v; }
static inline void z80_set_bc(z80_regs* c, uint16_t v) { c->b = (uint8_t)(v >> 8); c->c = (uint8_t)v; }
static inline void z80_set_de(z80_regs* c, uint16_t v) { c->d = (uint8_t)(v >> 8); c->e = (uint8_t)v; }
static inline void z80_set_hl(z80_regs* c, uint16_t v) { c->h = (uint8_t)(v >> 8); c->l = (uint8_t)v; }
static inline void z80_set_ix(z80_regs* c, uint16_t v) { c->ixh = (uint8_t)(v >> 8); c->ixl = (uint8_t)v; }
static inline void z80_set_iy(z80_regs* c, uint16_t v) { c->iyh = (uint8_t)(v >> 8); c->iyl = (uint8_t)v; }

/* --- 8-bit arithmetic ------------------------------------------------------------------ */
static inline uint8_t z80_inc8(z80_regs* c, uint8_t v) {
    const uint8_t r = (uint8_t)(v + 1);
    c->f = (uint8_t)((c->f & Z80_CF) | z80_sz[r] | (r == 0x80 ? Z80_VF : 0) | ((r & 0x0f) == 0 ? Z80_HF : 0));
    return r;
}
static inline uint8_t z80_dec8(z80_regs* c, uint8_t v) {
    const uint8_t r = (uint8_t)(v - 1);
    c->f = (uint8_t)((c->f & Z80_CF) | Z80_NF | z80_sz[r] | (v == 0x80 ? Z80_VF : 0) | ((v & 0x0f) == 0 ? Z80_HF : 0));
    return r;
}
static inline void z80_add8(z80_regs* c, uint8_t v, int carry) {
    const int res = c->a + v + carry;
    const uint8_t r = (uint8_t)res;
    c->f = (uint8_t)(z80_sz[r] | ((res >> 8) & Z80_CF) | ((c->a ^ v ^ r) & Z80_HF) |
                     ((((c->a ^ ~v) & (c->a ^ r)) & 0x80) ? Z80_VF : 0));
    c->a = r;
}
static inline void z80_sub8(z80_regs* c, uint8_t v, int carry) {
    const int res = c->a - v - carry;
    const uint8_t r = (uint8_t)res;
    c->f = (uint8_t)(z80_sz[r] | Z80_NF | ((res >> 8) & Z80_CF) | ((c->a ^ v ^ r) & Z80_HF) |
                     ((((c->a ^ v) & (c->a ^ r)) & 0x80) ? Z80_VF : 0));
    c->a = r;
}
static inline void z80_cp8(z80_regs* c, uint8_t v) {
    const int res = c->a - v;
    const uint8_t r = (uint8_t)res;
    c->f = (uint8_t)((z80_sz[r] & ~(Z80_XF | Z80_YF)) | (v & (Z80_XF | Z80_YF)) | Z80_NF | ((res >> 8) & Z80_CF) |
                     ((c->a ^ v ^ r) & Z80_HF) | ((((c->a ^ v) & (c->a ^ r)) & 0x80) ? Z80_VF : 0));
}
static inline void z80_and8(z80_regs* c, uint8_t v) { c->a = (uint8_t)(c->a & v); c->f = (uint8_t)(z80_szp[c->a] | Z80_HF); }
static inline void z80_xor8(z80_regs* c, uint8_t v) { c->a = (uint8_t)(c->a ^ v); c->f = z80_szp[c->a]; }
static inline void z80_or8(z80_regs* c, uint8_t v) { c->a = (uint8_t)(c->a | v); c->f = z80_szp[c->a]; }

/* alu[y]: ADD ADC SUB SBC AND XOR OR CP */
static inline void z80_alu(z80_regs* c, int op, uint8_t v) {
    switch (op) {
        case 0: z80_add8(c, v, 0); break;
        case 1: z80_add8(c, v, c->f & Z80_CF); break;
        case 2: z80_sub8(c, v, 0); break;
        case 3: z80_sub8(c, v, c->f & Z80_CF); break;
        case 4: z80_and8(c, v); break;
        case 5: z80_xor8(c, v); break;
        case 6: z80_or8(c, v); break;
        default: z80_cp8(c, v); break;
    }
}

/* --- 16-bit arithmetic ------------------------------------------------------------------ */
static inline uint16_t z80_add16(z80_regs* c, uint16_t a, uint16_t b) {
    const uint32_t res = (uint32_t)a + b;
    c->wz = (uint16_t)(a + 1);
    c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_VF)) | (((a ^ b ^ res) >> 8) & Z80_HF) | ((res >> 16) & Z80_CF) |
                     ((res >> 8) & (Z80_XF | Z80_YF)));
    return (uint16_t)res;
}
static inline uint16_t z80_adc16(z80_regs* c, uint16_t a, uint16_t b) {
    const uint32_t res = (uint32_t)a + b + (c->f & Z80_CF);
    const uint16_t r = (uint16_t)res;
    c->wz = (uint16_t)(a + 1);
    c->f = (uint8_t)(((r >> 8) & (Z80_SF | Z80_XF | Z80_YF)) | (r == 0 ? Z80_ZF : 0) | (((a ^ b ^ res) >> 8) & Z80_HF) |
                     ((res >> 16) & Z80_CF) | ((((a ^ ~b) & (a ^ res)) & 0x8000) ? Z80_VF : 0));
    return r;
}
static inline uint16_t z80_sbc16(z80_regs* c, uint16_t a, uint16_t b) {
    const uint32_t res = (uint32_t)a - b - (c->f & Z80_CF);
    const uint16_t r = (uint16_t)res;
    c->wz = (uint16_t)(a + 1);
    c->f = (uint8_t)(((r >> 8) & (Z80_SF | Z80_XF | Z80_YF)) | (r == 0 ? Z80_ZF : 0) | (((a ^ b ^ res) >> 8) & Z80_HF) |
                     Z80_NF | ((res >> 16) & Z80_CF) | ((((a ^ b) & (a ^ res)) & 0x8000) ? Z80_VF : 0));
    return r;
}

/* --- accumulator ops ------------------------------------------------------------------ */
static inline void z80_rlca(z80_regs* c) {
    c->a = (uint8_t)((c->a << 1) | (c->a >> 7));
    c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_PF)) | (c->a & (Z80_XF | Z80_YF | Z80_CF)));
}
static inline void z80_rrca(z80_regs* c) {
    const uint8_t carry = (uint8_t)(c->a & 1);
    c->a = (uint8_t)((c->a >> 1) | (c->a << 7));
    c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_PF)) | (c->a & (Z80_XF | Z80_YF)) | carry);
}
static inline void z80_rla(z80_regs* c) {
    const uint8_t r = (uint8_t)((c->a << 1) | (c->f & Z80_CF));
    c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_PF)) | (c->a >> 7) | (r & (Z80_XF | Z80_YF)));
    c->a = r;
}
static inline void z80_rra(z80_regs* c) {
    const uint8_t r = (uint8_t)((c->a >> 1) | ((c->f & Z80_CF) << 7));
    c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_PF)) | (c->a & 1) | (r & (Z80_XF | Z80_YF)));
    c->a = r;
}
static inline void z80_daa(z80_regs* c) {
    uint8_t a = c->a, corr = 0;
    int carry = (c->f & Z80_CF) != 0;
    int half;
    if ((c->f & Z80_HF) || (a & 0x0f) > 9) corr = 0x06;
    if (carry || a > 0x99) { corr = (uint8_t)(corr | 0x60); carry = 1; }
    if (c->f & Z80_NF) { half = (c->f & Z80_HF) && (a & 0x0f) < 6; a = (uint8_t)(a - corr); }
    else { half = (a & 0x0f) > 9; a = (uint8_t)(a + corr); }
    c->f = (uint8_t)(z80_szp[a] | (c->f & Z80_NF) | (carry ? Z80_CF : 0) | (half ? Z80_HF : 0));
    c->a = a;
}
static inline void z80_cpl(z80_regs* c) {
    c->a = (uint8_t)~c->a;
    c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_PF | Z80_CF)) | Z80_HF | Z80_NF | (c->a & (Z80_XF | Z80_YF)));
}
static inline void z80_neg(z80_regs* c) {
    const uint8_t v = c->a;
    c->a = 0;
    z80_sub8(c, v, 0);
}
static inline void z80_scf(z80_regs* c) {
    c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_PF)) | Z80_CF | ((c->f | c->a) & (Z80_XF | Z80_YF)));
}
static inline void z80_ccf(z80_regs* c) {
    c->f = (uint8_t)(((c->f & (Z80_SF | Z80_ZF | Z80_PF | Z80_CF)) | ((c->f & Z80_CF) << 4) |
                      ((c->f | c->a) & (Z80_XF | Z80_YF))) ^ Z80_CF);
}

/* --- CB rotates and shifts: rot[y] RLC RRC RL RR SLA SRA SLL SRL ------------------------ */
static inline uint8_t z80_rot(z80_regs* c, int op, uint8_t v) {
    uint8_t r, carry;
    switch (op) {
        case 0: r = (uint8_t)((v << 1) | (v >> 7)); carry = (uint8_t)(v >> 7); break;
        case 1: r = (uint8_t)((v >> 1) | (v << 7)); carry = (uint8_t)(v & 1); break;
        case 2: r = (uint8_t)((v << 1) | (c->f & Z80_CF)); carry = (uint8_t)(v >> 7); break;
        case 3: r = (uint8_t)((v >> 1) | ((c->f & Z80_CF) << 7)); carry = (uint8_t)(v & 1); break;
        case 4: r = (uint8_t)(v << 1); carry = (uint8_t)(v >> 7); break;
        case 5: r = (uint8_t)((v >> 1) | (v & 0x80)); carry = (uint8_t)(v & 1); break;
        case 6: r = (uint8_t)((v << 1) | 1); carry = (uint8_t)(v >> 7); break;
        default: r = (uint8_t)(v >> 1); carry = (uint8_t)(v & 1); break;
    }
    c->f = (uint8_t)(z80_szp[r] | carry);
    return r;
}
/* BIT: X/Y come from `xy` (the register for BIT n,r; WZ high byte for memory forms) */
static inline void z80_bit(z80_regs* c, int n, uint8_t v, uint8_t xy) {
    const int set = (v >> n) & 1;
    c->f = (uint8_t)((c->f & Z80_CF) | Z80_HF | (xy & (Z80_XF | Z80_YF)) |
                     (set ? (n == 7 ? Z80_SF : 0) : (Z80_ZF | Z80_PF)));
}

/* --- ED group helpers ------------------------------------------------------------------ */
static inline void z80_in_flags(z80_regs* c, uint8_t v) { c->f = (uint8_t)((c->f & Z80_CF) | z80_szp[v]); }
/* INI/IND/OUTI/OUTD flags; k = value + (adjusted C or L) */
static inline void z80_block_io_flags(z80_regs* c, uint8_t v, unsigned k) {
    c->f = (uint8_t)(z80_sz[c->b] | ((v & 0x80) ? Z80_NF : 0) | (k > 0xff ? (Z80_HF | Z80_CF) : 0) |
                     (z80_szp[(uint8_t)((k & 7) ^ c->b)] & Z80_PF));
}
/* LDI/LDD (step +1/-1). Returns nonzero when BC is still nonzero (the repeat condition). */
static inline int z80_ldx(z80_regs* c, int step) {
    const uint8_t v = z80_rd8(c, z80_hl(c));
    uint8_t n;
    z80_wr8(c, z80_de(c), v);
    z80_set_hl(c, (uint16_t)(z80_hl(c) + step));
    z80_set_de(c, (uint16_t)(z80_de(c) + step));
    z80_set_bc(c, (uint16_t)(z80_bc(c) - 1));
    n = (uint8_t)(v + c->a);
    c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_CF)) | (z80_bc(c) ? Z80_PF : 0) | (n & Z80_XF) | ((n << 4) & Z80_YF));
    return z80_bc(c) != 0;
}
/* CPI/CPD. Returns nonzero when the repeat condition (BC nonzero, no match) holds. */
static inline int z80_cpx(z80_regs* c, int step) {
    const uint8_t v = z80_rd8(c, z80_hl(c));
    const uint8_t res = (uint8_t)(c->a - v);
    uint8_t hf, n;
    z80_set_hl(c, (uint16_t)(z80_hl(c) + step));
    z80_set_bc(c, (uint16_t)(z80_bc(c) - 1));
    c->wz = (uint16_t)(c->wz + step);
    hf = (uint8_t)((c->a ^ v ^ res) & Z80_HF);
    n = (uint8_t)(res - (hf ? 1 : 0));
    c->f = (uint8_t)((c->f & Z80_CF) | Z80_NF | (z80_sz[res] & ~(Z80_XF | Z80_YF)) | hf | (z80_bc(c) ? Z80_PF : 0) |
                     (n & Z80_XF) | ((n << 4) & Z80_YF));
    return z80_bc(c) != 0 && res != 0;
}
static inline void z80_rrd(z80_regs* c) {
    const uint8_t v = z80_rd8(c, z80_hl(c));
    z80_wr8(c, z80_hl(c), (uint8_t)((c->a << 4) | (v >> 4)));
    c->a = (uint8_t)((c->a & 0xf0) | (v & 0x0f));
    c->f = (uint8_t)((c->f & Z80_CF) | z80_szp[c->a]);
    c->wz = (uint16_t)(z80_hl(c) + 1);
}
static inline void z80_rld(z80_regs* c) {
    const uint8_t v = z80_rd8(c, z80_hl(c));
    z80_wr8(c, z80_hl(c), (uint8_t)((v << 4) | (c->a & 0x0f)));
    c->a = (uint8_t)((c->a & 0xf0) | (v >> 4));
    c->f = (uint8_t)((c->f & Z80_CF) | z80_szp[c->a]);
    c->wz = (uint16_t)(z80_hl(c) + 1);
}
static inline void z80_ld_a_ir(z80_regs* c, uint8_t v) {
    c->a = v;
    c->f = (uint8_t)((c->f & Z80_CF) | z80_sz[c->a] | (c->iff2 ? Z80_PF : 0));
}
static inline void z80_ex_sp(z80_regs* c, uint16_t* reg) {
    const uint16_t v = z80_rd16(c, c->sp);
    z80_wr16(c, c->sp, *reg);
    *reg = v;
    c->wz = v;
}

/* --- condition codes: NZ Z NC C PO PE P M ------------------------------------------------ */
static inline int z80_cond(const z80_regs* c, int y) {
    switch (y) {
        case 0: return !(c->f & Z80_ZF);
        case 1: return (c->f & Z80_ZF) != 0;
        case 2: return !(c->f & Z80_CF);
        case 3: return (c->f & Z80_CF) != 0;
        case 4: return !(c->f & Z80_PF);
        case 5: return (c->f & Z80_PF) != 0;
        case 6: return !(c->f & Z80_SF);
        default: return (c->f & Z80_SF) != 0;
    }
}

#ifdef __cplusplus
}
#endif

#endif
