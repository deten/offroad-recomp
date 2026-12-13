/* WDC 65C816 state and instruction semantics, in C.
 *
 * The SNES's 5A22 CPU is a 65C816. Like the Z80's z80_sem.h, this header is meant to be the
 * one definition of what each instruction does, in the common subset of C99 and C++, so that
 * recompiled game code can later be built against the very same functions the interpreter
 * (w65816.cpp) uses.
 *
 * Every bus cycle goes through the bus: `read` and `write` for memory, `io` for an internal
 * cycle. The SNES bus charges each its own number of master clocks (memory speed depends on
 * the address), so the CPU itself counts nothing but instructions. The cycle sequence of each
 * instruction follows the WDC datasheet's table of cycles by addressing mode.
 */
#ifndef OFFROAD_W65816_SEM_H
#define OFFROAD_W65816_SEM_H

#ifdef OFFROAD_SEM_NO_STDINT
typedef unsigned char uint8_t;
typedef signed char int8_t;
typedef unsigned short uint16_t;
typedef unsigned int uint32_t;
typedef unsigned long long uint64_t;
#else
#include <stdint.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

enum {
    W65_C = 0x01, W65_Z = 0x02, W65_I = 0x04, W65_D = 0x08,
    W65_X = 0x10, /* native: 8-bit index registers; emulation: the B (break) bit when pushed */
    W65_M = 0x20, /* native: 8-bit accumulator and memory */
    W65_V = 0x40, W65_N = 0x80
};

typedef struct w65816_bus {
    void* ctx;
    uint8_t (*read)(void* ctx, uint32_t addr);   /* 24-bit address */
    void (*write)(void* ctx, uint32_t addr, uint8_t v);
    void (*io)(void* ctx);                       /* one internal operation cycle */
    /* Recompiled code only: `count` bytes of code read from `addr` on (the address wraps in
     * its bank), whose values the code already knows; the last is `last`. The bus charges
     * their time and leaves `last` on the data bus, as `count` reads would. */
    void (*fetch)(void* ctx, uint32_t addr, uint32_t count, uint8_t last);
} w65816_bus;

typedef struct w65816_regs {
    uint64_t instructions;  /* instructions completed */
    w65816_bus* bus;
    uint16_t a, x, y, s, d, pc;
    uint8_t pb, db, p;
    uint8_t e;              /* emulation mode */
    uint8_t stopped;        /* STP: only reset leaves it */
    uint8_t waiting;        /* WAI: until an interrupt line is asserted */
    uint8_t nmi_pending;    /* NMI is edge-triggered: set by the machine, taken at the next boundary */
    uint8_t irq_line;       /* IRQ is level-triggered */
} w65816_regs;

/* --- bus -------------------------------------------------------------------------------- */

/* Effective addresses are 24 bits. Bit 24 marks an address whose following bytes wrap
 * within bank 0 (direct page and stack), instead of carrying into the next bank. */
#define W65_WRAP 0x1000000u

static inline uint8_t w65_rd(w65816_regs* r, uint32_t a) { return r->bus->read(r->bus->ctx, a & 0xffffffu); }
static inline void w65_wr(w65816_regs* r, uint32_t a, uint8_t v) { r->bus->write(r->bus->ctx, a & 0xffffffu, v); }
static inline void w65_io(w65816_regs* r) { r->bus->io(r->bus->ctx); }
static inline uint32_t w65_next(uint32_t ea) {
    if (ea & W65_WRAP) return W65_WRAP | (ea & 0xff0000u) | ((ea + 1u) & 0xffffu);
    return (ea + 1u) & 0xffffffu;
}

static inline int w65_m8(const w65816_regs* r) { return r->e || (r->p & W65_M); }
static inline int w65_x8(const w65816_regs* r) { return r->e || (r->p & W65_X); }

static inline uint8_t w65_fetch(w65816_regs* r) {
    uint8_t v = w65_rd(r, ((uint32_t)r->pb << 16) | r->pc);
    r->pc = (uint16_t)(r->pc + 1u);
    return v;
}
static inline uint16_t w65_fetch16(w65816_regs* r) {
    uint16_t lo = w65_fetch(r);
    return (uint16_t)(lo | (uint16_t)(w65_fetch(r) << 8));
}

/* Data of the current width: 8 or 16 bits. */
static inline uint16_t w65_read_w(w65816_regs* r, uint32_t ea, int wide) {
    uint16_t lo = w65_rd(r, ea);
    if (!wide) return lo;
    return (uint16_t)(lo | (uint16_t)(w65_rd(r, w65_next(ea)) << 8));
}
static inline void w65_write_w(w65816_regs* r, uint32_t ea, uint16_t v, int wide) {
    w65_wr(r, ea, (uint8_t)v);
    if (wide) w65_wr(r, w65_next(ea), (uint8_t)(v >> 8));
}
/* Read-modify-write writes the high byte first. */
static inline void w65_write_rmw(w65816_regs* r, uint32_t ea, uint16_t v, int wide) {
    if (wide) w65_wr(r, w65_next(ea), (uint8_t)(v >> 8));
    w65_wr(r, ea, (uint8_t)v);
}

/* --- stack ------------------------------------------------------------------------------ */

static inline void w65_push(w65816_regs* r, uint8_t v) {
    w65_wr(r, r->s, v);
    r->s = r->e ? (uint16_t)(0x0100u | ((r->s - 1u) & 0xffu)) : (uint16_t)(r->s - 1u);
}
static inline uint8_t w65_pull(w65816_regs* r) {
    r->s = r->e ? (uint16_t)(0x0100u | ((r->s + 1u) & 0xffu)) : (uint16_t)(r->s + 1u);
    return w65_rd(r, r->s);
}
/* The 65816's own stack instructions (PEA, PEI, PER, PHD, PLD, PLB, JSL, RTL, JSR (a,x))
 * move S across the whole of bank 0 even in emulation mode; S is put back in page 1 once
 * the instruction is done (w65_fix_mode). */
static inline void w65_push_long(w65816_regs* r, uint8_t v) {
    w65_wr(r, r->s, v);
    r->s = (uint16_t)(r->s - 1u);
}
static inline uint8_t w65_pull_long(w65816_regs* r) {
    r->s = (uint16_t)(r->s + 1u);
    return w65_rd(r, r->s);
}
static inline void w65_push16_long(w65816_regs* r, uint16_t v) {
    w65_push_long(r, (uint8_t)(v >> 8));
    w65_push_long(r, (uint8_t)v);
}
static inline uint16_t w65_pull16_long(w65816_regs* r) {
    uint16_t lo = w65_pull_long(r);
    return (uint16_t)(lo | (uint16_t)(w65_pull_long(r) << 8));
}
static inline void w65_push16(w65816_regs* r, uint16_t v) {
    w65_push(r, (uint8_t)(v >> 8));
    w65_push(r, (uint8_t)v);
}
static inline uint16_t w65_pull16(w65816_regs* r) {
    uint16_t lo = w65_pull(r);
    return (uint16_t)(lo | (uint16_t)(w65_pull(r) << 8));
}

/* --- flags and register widths ---------------------------------------------------------- */

static inline void w65_nz(w65816_regs* r, uint16_t v, int wide) {
    uint8_t p = (uint8_t)(r->p & ~(W65_N | W65_Z));
    if (wide) {
        if (v == 0) p |= W65_Z;
        if (v & 0x8000u) p |= W65_N;
    } else {
        if ((v & 0xffu) == 0) p |= W65_Z;
        if (v & 0x80u) p |= W65_N;
    }
    r->p = p;
}

/* After P or E changes: 8-bit index registers lose their high bytes; emulation mode forces
 * M and X on and the stack into page 1. */
static inline void w65_fix_mode(w65816_regs* r) {
    if (r->e) {
        r->p |= (uint8_t)(W65_M | W65_X);
        r->s = (uint16_t)(0x0100u | (r->s & 0xffu));
    }
    if (r->p & W65_X) {
        r->x &= 0xffu;
        r->y &= 0xffu;
    }
}

/* The accumulator as seen at the current width, and storing into it. */
static inline uint16_t w65_acc(const w65816_regs* r) { return w65_m8(r) ? (uint16_t)(r->a & 0xffu) : r->a; }
static inline void w65_set_acc(w65816_regs* r, uint16_t v) {
    if (w65_m8(r)) r->a = (uint16_t)((r->a & 0xff00u) | (v & 0xffu));
    else r->a = v;
}
static inline void w65_set_index(w65816_regs* r, uint16_t* reg, uint16_t v) {
    *reg = w65_x8(r) ? (uint16_t)(v & 0xffu) : v;
}

/* --- addressing modes ------------------------------------------------------------------- */
/* Each returns the effective address and performs the cycles up to the data access.
 * `write` is set for stores and read-modify-write, which always take the indexing cycle. */

static inline void w65_dp_penalty(w65816_regs* r) { if (r->d & 0xffu) w65_io(r); }

/* Direct page address of offset `o` (already including any index). Emulation mode with the
 * direct page on a page boundary keeps the 6502's wrap inside that page. */
static inline uint32_t w65_dp_addr(const w65816_regs* r, uint16_t o) {
    if (r->e && (r->d & 0xffu) == 0) return W65_WRAP | (uint32_t)((r->d & 0xff00u) | (o & 0xffu));
    return W65_WRAP | (uint32_t)((r->d + o) & 0xffffu);
}

static inline uint32_t w65_am_dp(w65816_regs* r) {
    uint8_t o = w65_fetch(r);
    w65_dp_penalty(r);
    return w65_dp_addr(r, o);
}
static inline uint32_t w65_am_dpx(w65816_regs* r) {
    uint8_t o = w65_fetch(r);
    w65_dp_penalty(r);
    w65_io(r);
    return w65_dp_addr(r, (uint16_t)(o + r->x));
}
static inline uint32_t w65_am_dpy(w65816_regs* r) {
    uint8_t o = w65_fetch(r);
    w65_dp_penalty(r);
    w65_io(r);
    return w65_dp_addr(r, (uint16_t)(o + r->y));
}
/* A 16-bit pointer in the direct page (the 6502 page wrap applies to the pointer too). */
static inline uint16_t w65_dp_ptr(w65816_regs* r, uint32_t at) {
    uint16_t lo = w65_rd(r, at);
    uint32_t hi_at = (r->e && (r->d & 0xffu) == 0) ? ((at & ~0xffu) | ((at + 1u) & 0xffu)) : w65_next(at);
    return (uint16_t)(lo | (uint16_t)(w65_rd(r, hi_at) << 8));
}
static inline uint32_t w65_am_dpind(w65816_regs* r) { /* (dp) */
    uint32_t at = w65_am_dp(r);
    return ((uint32_t)r->db << 16) + w65_dp_ptr(r, at);
}
static inline uint32_t w65_am_dpxind(w65816_regs* r) { /* (dp,X) */
    uint32_t at = w65_am_dpx(r);
    return ((uint32_t)r->db << 16) + w65_dp_ptr(r, at);
}
static inline uint32_t w65_am_dpindy(w65816_regs* r, int write) { /* (dp),Y */
    uint32_t at = w65_am_dp(r);
    uint32_t base = ((uint32_t)r->db << 16) + w65_dp_ptr(r, at);
    uint32_t ea = (base + r->y) & 0xffffffu;
    if (write || !w65_x8(r) || ((base ^ ea) & 0xff00u)) w65_io(r);
    return ea;
}
static inline uint32_t w65_dp_long_ptr(w65816_regs* r, uint32_t at) {
    uint32_t lo = w65_rd(r, at);
    at = w65_next(at);
    uint32_t mid = w65_rd(r, at);
    at = w65_next(at);
    return lo | (mid << 8) | ((uint32_t)w65_rd(r, at) << 16);
}
static inline uint32_t w65_am_dplong(w65816_regs* r) { /* [dp] */
    uint8_t o = w65_fetch(r);
    w65_dp_penalty(r);
    return w65_dp_long_ptr(r, W65_WRAP | (uint32_t)((r->d + o) & 0xffffu));
}
static inline uint32_t w65_am_dplongy(w65816_regs* r) { /* [dp],Y */
    return (w65_am_dplong(r) + r->y) & 0xffffffu;
}
static inline uint32_t w65_am_abs(w65816_regs* r) {
    uint16_t a = w65_fetch16(r);
    return ((uint32_t)r->db << 16) | a;
}
static inline uint32_t w65_am_absi(w65816_regs* r, uint16_t index, int write) { /* abs,X / abs,Y */
    uint32_t base = w65_am_abs(r);
    uint32_t ea = (base + index) & 0xffffffu;
    if (write || !w65_x8(r) || ((base ^ ea) & 0xff00u)) w65_io(r);
    return ea;
}
static inline uint32_t w65_am_long(w65816_regs* r) {
    uint32_t lo = w65_fetch16(r);
    return lo | ((uint32_t)w65_fetch(r) << 16);
}
static inline uint32_t w65_am_longx(w65816_regs* r) { return (w65_am_long(r) + r->x) & 0xffffffu; }
static inline uint32_t w65_am_sr(w65816_regs* r) { /* sr,S */
    uint8_t o = w65_fetch(r);
    w65_io(r);
    return W65_WRAP | (uint32_t)((r->s + o) & 0xffffu);
}
static inline uint32_t w65_am_sriy(w65816_regs* r) { /* (sr,S),Y */
    uint32_t at = w65_am_sr(r);
    uint16_t lo = w65_rd(r, at);
    uint16_t ptr = (uint16_t)(lo | (uint16_t)(w65_rd(r, w65_next(at)) << 8));
    w65_io(r);
    return ((((uint32_t)r->db << 16) | ptr) + r->y) & 0xffffffu;
}

/* --- operations ------------------------------------------------------------------------- */

static inline void w65_ora(w65816_regs* r, uint16_t v) {
    uint16_t res = (uint16_t)(w65_acc(r) | v);
    w65_set_acc(r, res);
    w65_nz(r, res, !w65_m8(r));
}
static inline void w65_and(w65816_regs* r, uint16_t v) {
    uint16_t res = (uint16_t)(w65_acc(r) & v);
    w65_set_acc(r, res);
    w65_nz(r, res, !w65_m8(r));
}
static inline void w65_eor(w65816_regs* r, uint16_t v) {
    uint16_t res = (uint16_t)(w65_acc(r) ^ v);
    w65_set_acc(r, res);
    w65_nz(r, res, !w65_m8(r));
}
static inline void w65_lda(w65816_regs* r, uint16_t v) {
    w65_set_acc(r, v);
    w65_nz(r, v, !w65_m8(r));
}

/* ADC and SBC, binary and decimal. Decimal mode adjusts each nibble as it goes; V is taken
 * before the top nibble's adjustment, as the 65C816 does. */
static inline void w65_adc(w65816_regs* r, uint16_t data) {
    int wide = !w65_m8(r);
    uint32_t a = w65_acc(r), d = data, c = r->p & W65_C, res;
    uint32_t top = wide ? 0x8000u : 0x80u, mask = wide ? 0xffffu : 0xffu;
    if (!(r->p & W65_D)) {
        res = a + d + c;
    } else {
        int nibbles = wide ? 4 : 2, i;
        res = 0;
        for (i = 0; i < nibbles; ++i) {
            uint32_t sh = (uint32_t)i * 4u;
            uint32_t n = ((a >> sh) & 0xfu) + ((d >> sh) & 0xfu) + c;
            if (i == nibbles - 1) {
                /* overflow from the binary-looking sum of the top nibble, before its fix-up */
                uint32_t pre = res | (n << sh);
                r->p = (uint8_t)((r->p & ~W65_V) | ((~(a ^ d) & (a ^ pre) & top) ? W65_V : 0));
            }
            if (n > 9) n += 6;
            c = n > 0xfu;
            res |= (n & 0xfu) << sh;
        }
        res |= c << (nibbles * 4);
        r->p = (uint8_t)((r->p & ~W65_C) | (c ? W65_C : 0));
        w65_set_acc(r, (uint16_t)(res & mask));
        w65_nz(r, (uint16_t)(res & mask), wide);
        return;
    }
    r->p = (uint8_t)((r->p & ~(W65_C | W65_V)) | (res > mask ? W65_C : 0) |
                     ((~(a ^ d) & (a ^ res) & top) ? W65_V : 0));
    w65_set_acc(r, (uint16_t)(res & mask));
    w65_nz(r, (uint16_t)(res & mask), wide);
}
static inline void w65_sbc(w65816_regs* r, uint16_t data) {
    int wide = !w65_m8(r);
    uint32_t mask = wide ? 0xffffu : 0xffu, top = wide ? 0x8000u : 0x80u;
    uint32_t a = w65_acc(r), d = (uint32_t)(~data) & mask, c = r->p & W65_C, res;
    if (!(r->p & W65_D)) {
        res = a + d + c;
    } else {
        int nibbles = wide ? 4 : 2, i;
        res = 0;
        for (i = 0; i < nibbles; ++i) {
            uint32_t sh = (uint32_t)i * 4u;
            uint32_t n = ((a >> sh) & 0xfu) + ((d >> sh) & 0xfu) + c;
            if (i == nibbles - 1) {
                uint32_t pre = res | (n << sh);
                r->p = (uint8_t)((r->p & ~W65_V) | ((~(a ^ d) & (a ^ pre) & top) ? W65_V : 0));
            }
            c = n > 0xfu;
            if (!c) n -= 6;
            res |= (n & 0xfu) << sh;
        }
        r->p = (uint8_t)((r->p & ~W65_C) | (c ? W65_C : 0));
        w65_set_acc(r, (uint16_t)(res & mask));
        w65_nz(r, (uint16_t)(res & mask), wide);
        return;
    }
    r->p = (uint8_t)((r->p & ~(W65_C | W65_V)) | (res > mask ? W65_C : 0) |
                     ((~(a ^ d) & (a ^ res) & top) ? W65_V : 0));
    w65_set_acc(r, (uint16_t)(res & mask));
    w65_nz(r, (uint16_t)(res & mask), wide);
}

static inline void w65_compare(w65816_regs* r, uint16_t reg, uint16_t v, int wide) {
    uint32_t mask = wide ? 0xffffu : 0xffu;
    uint32_t res = ((uint32_t)reg & mask) - ((uint32_t)v & mask);
    r->p = (uint8_t)((r->p & ~W65_C) | ((((uint32_t)reg & mask) >= ((uint32_t)v & mask)) ? W65_C : 0));
    w65_nz(r, (uint16_t)(res & mask), wide);
}

static inline void w65_bit(w65816_regs* r, uint16_t v, int immediate) {
    int wide = !w65_m8(r);
    uint16_t res = (uint16_t)(w65_acc(r) & v);
    r->p = (uint8_t)((r->p & ~W65_Z) | ((wide ? res : (res & 0xffu)) == 0 ? W65_Z : 0));
    if (!immediate) {
        uint16_t n = wide ? 0x8000u : 0x80u, vb = wide ? 0x4000u : 0x40u;
        r->p = (uint8_t)((r->p & ~(W65_N | W65_V)) | ((v & n) ? W65_N : 0) | ((v & vb) ? W65_V : 0));
    }
}

/* Shifts and rotates on a value of the given width; they set C, N and Z. */
static inline uint16_t w65_asl(w65816_regs* r, uint16_t v, int wide) {
    uint16_t top = wide ? 0x8000u : 0x80u;
    r->p = (uint8_t)((r->p & ~W65_C) | ((v & top) ? W65_C : 0));
    v = (uint16_t)(v << 1);
    if (!wide) v &= 0xffu;
    w65_nz(r, v, wide);
    return v;
}
static inline uint16_t w65_lsr(w65816_regs* r, uint16_t v, int wide) {
    r->p = (uint8_t)((r->p & ~W65_C) | ((v & 1u) ? W65_C : 0));
    v = (uint16_t)(v >> 1);
    w65_nz(r, v, wide);
    return v;
}
static inline uint16_t w65_rol(w65816_regs* r, uint16_t v, int wide) {
    uint16_t top = wide ? 0x8000u : 0x80u, c = (uint16_t)(r->p & W65_C);
    r->p = (uint8_t)((r->p & ~W65_C) | ((v & top) ? W65_C : 0));
    v = (uint16_t)((v << 1) | c);
    if (!wide) v &= 0xffu;
    w65_nz(r, v, wide);
    return v;
}
static inline uint16_t w65_ror(w65816_regs* r, uint16_t v, int wide) {
    uint16_t top = wide ? 0x8000u : 0x80u, c = (uint16_t)(r->p & W65_C);
    r->p = (uint8_t)((r->p & ~W65_C) | ((v & 1u) ? W65_C : 0));
    v = (uint16_t)((v >> 1) | (c ? top : 0));
    w65_nz(r, v, wide);
    return v;
}
static inline uint16_t w65_inc(w65816_regs* r, uint16_t v, int wide) {
    v = (uint16_t)(v + 1u);
    if (!wide) v &= 0xffu;
    w65_nz(r, v, wide);
    return v;
}
static inline uint16_t w65_dec(w65816_regs* r, uint16_t v, int wide) {
    v = (uint16_t)(v - 1u);
    if (!wide) v &= 0xffu;
    w65_nz(r, v, wide);
    return v;
}
/* TSB and TRB: Z from A AND memory, then set or clear A's bits in memory. */
static inline uint16_t w65_tsb(w65816_regs* r, uint16_t v, int wide) {
    uint16_t a = w65_acc(r);
    r->p = (uint8_t)((r->p & ~W65_Z) | (((a & v) & (wide ? 0xffffu : 0xffu)) == 0 ? W65_Z : 0));
    return (uint16_t)(v | a);
}
static inline uint16_t w65_trb(w65816_regs* r, uint16_t v, int wide) {
    uint16_t a = w65_acc(r);
    r->p = (uint8_t)((r->p & ~W65_Z) | (((a & v) & (wide ? 0xffffu : 0xffu)) == 0 ? W65_Z : 0));
    return (uint16_t)(v & ~a);
}

/* Read-modify-write on memory at the current accumulator width. */
typedef uint16_t (*w65_rmw_fn)(w65816_regs*, uint16_t, int);
static inline void w65_rmw(w65816_regs* r, uint32_t ea, w65_rmw_fn f) {
    int wide = !w65_m8(r);
    uint16_t v = w65_read_w(r, ea, wide);
    w65_io(r);
    w65_write_rmw(r, ea, f(r, v, wide), wide);
}

/* --- control flow ----------------------------------------------------------------------- */

static inline void w65_branch(w65816_regs* r, int taken) {
    int8_t rel = (int8_t)w65_fetch(r);
    if (!taken) return;
    {
        uint16_t target = (uint16_t)(r->pc + rel);
        w65_io(r);
        if (r->e && ((target ^ r->pc) & 0xff00u)) w65_io(r);
        r->pc = target;
    }
}

/* Taking an interrupt or BRK/COP: push the return state and jump through the vector. In
 * emulation mode the pushed P has bit 4 (B) set for BRK and COP and clear for interrupts.
 * Vectors are in bank 0: native at $FFE4.., emulation at $FFF4... */
static inline void w65_interrupt(w65816_regs* r, uint16_t vector, int brk) {
    if (!r->e) w65_push(r, r->pb);
    w65_push16(r, r->pc);
    w65_push(r, (uint8_t)(r->e ? ((r->p & ~W65_X) | (brk ? W65_X : 0) | W65_M) : r->p));
    r->p = (uint8_t)((r->p | W65_I) & ~W65_D);
    r->pb = 0;
    {
        uint16_t lo = w65_rd(r, vector);
        r->pc = (uint16_t)(lo | (uint16_t)(w65_rd(r, (uint32_t)vector + 1u) << 8));
    }
}

/* Block moves: one byte per execution; the instruction repeats itself (PC goes back three
 * bytes) until the count in A runs out, so interrupts can come between bytes. */
static inline void w65_block_move(w65816_regs* r, int increment) {
    uint8_t dst = w65_fetch(r), src = w65_fetch(r);
    uint8_t v;
    r->db = dst;
    v = w65_rd(r, ((uint32_t)src << 16) | r->x);
    w65_wr(r, ((uint32_t)dst << 16) | r->y, v);
    w65_io(r);
    w65_io(r);
    if (increment) {
        w65_set_index(r, &r->x, (uint16_t)(r->x + 1u));
        w65_set_index(r, &r->y, (uint16_t)(r->y + 1u));
    } else {
        w65_set_index(r, &r->x, (uint16_t)(r->x - 1u));
        w65_set_index(r, &r->y, (uint16_t)(r->y - 1u));
    }
    r->a = (uint16_t)(r->a - 1u);
    if (r->a != 0xffffu) r->pc = (uint16_t)(r->pc - 3u);
}

#ifdef __cplusplus
}
#endif

#endif
