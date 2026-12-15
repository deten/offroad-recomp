/* MOS 6502 state and instruction semantics, in C, as the NES's 2A03 has it (no decimal mode).
 *
 * Like the Z80's z80_sem.h and the 65816's w65816_sem.h, this header is the one definition of
 * what each instruction does, in the common subset of C99 and C++, so that recompiled game
 * code is built against the very same functions the interpreter (m6502.cpp) uses.
 *
 * Every cycle of a 6502 is a bus access, so every cycle goes through the bus: the dummy reads
 * and the double write of read-modify-write instructions are made where the chip makes them.
 * The machine's clocks run in those callbacks, and the CPU itself counts only instructions.
 */
#ifndef OFFROAD_M6502_SEM_H
#define OFFROAD_M6502_SEM_H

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
    M65_C = 0x01, M65_Z = 0x02, M65_I = 0x04, M65_D = 0x08,
    M65_B = 0x10, /* only in the copy PHP and BRK push */
    M65_U = 0x20, /* always reads as 1 */
    M65_V = 0x40, M65_N = 0x80
};

/* The machine's side of the plainest accesses, which the CPU makes without a call: reads of
 * RAM and ROM and writes to RAM. The rest of the machine runs behind by `owed` cycles; while
 * `busy` is 0 and fewer than `due` are owed, nothing but the access itself happens in one. */
typedef struct m6502_quick {
    uint8_t* ram;        /* 2 KB, repeated below $2000 */
    const uint8_t* rom;  /* the 32 KB now at $8000 */
    uint32_t owed, due;
    uint8_t busy;
    uint8_t data;        /* the last byte on the data bus */
} m6502_quick;

struct m6502_regs;
typedef struct m6502_bus {
    void* ctx;
    uint8_t (*read)(void* ctx, uint16_t addr);
    void (*write)(void* ctx, uint16_t addr, uint8_t v);
    /* Recompiled code's reads of its own instructions, whose bytes it knows: the same as `n`
     * reads from `addr` up, with m65_poll(r) after each. The interpreter doesn't use it. */
    void (*fetch)(void* ctx, struct m6502_regs* r, uint16_t addr, uint32_t n);
    m6502_quick* quick;  /* or null: every access is a call */
} m6502_bus;

typedef struct m6502_regs {
    uint64_t instructions;  /* instructions completed */
    m6502_bus* bus;
    uint16_t pc;
    uint8_t a, x, y, s, p;
    uint8_t jammed;         /* a KIL opcode: only reset leaves it */
    uint8_t nmi_pending;    /* NMI is edge-triggered: set by the machine when the line falls */
    uint8_t irq_line;       /* IRQ is level-triggered */
    /* The chip looks at its interrupt lines at the end of every cycle, and an instruction is
     * followed by an interrupt when the look before its last cycle saw one. */
    uint8_t poll, poll_before;
} m6502_regs;

/* --- bus -------------------------------------------------------------------------------- */

static inline void m65_poll(m6502_regs* r) {
    r->poll_before = r->poll;
    r->poll = (uint8_t)(r->nmi_pending || (r->irq_line && !(r->p & M65_I)));
}
static inline int m65_quick(const m6502_quick* q, uint32_t n) { return q && !q->busy && q->owed + n < q->due; }
static inline uint8_t m65_rd(m6502_regs* r, uint16_t a) {
    m6502_quick* q = r->bus->quick;
    uint8_t v;
    if ((a < 0x2000u || a >= 0x8000u) && m65_quick(q, 1)) {
        v = q->data = a < 0x2000u ? q->ram[a & 0x7ffu] : q->rom[a & 0x7fffu];
        q->owed++;
    } else {
        v = r->bus->read(r->bus->ctx, a);
    }
    m65_poll(r);
    return v;
}
static inline void m65_wr(m6502_regs* r, uint16_t a, uint8_t v) {
    m6502_quick* q = r->bus->quick;
    if (a < 0x2000u && m65_quick(q, 1)) {
        q->ram[a & 0x7ffu] = q->data = v;
        q->owed++;
    } else {
        r->bus->write(r->bus->ctx, a, v);
    }
    m65_poll(r);
}
/* Recompiled code's reads of its own instruction: `n` bytes from `a` up, the last of them
 * `last`. */
static inline void m65_fetch_known(m6502_regs* r, uint16_t a, uint32_t n, uint8_t last) {
    m6502_quick* q = r->bus->quick;
    if (m65_quick(q, n)) {
        q->data = last;
        q->owed += n;
        m65_poll(r);
        if (n > 1) r->poll_before = r->poll;
    } else {
        r->bus->fetch(r->bus->ctx, r, a, n);
    }
}
static inline uint8_t m65_fetch(m6502_regs* r) {
    uint8_t v = m65_rd(r, r->pc);
    r->pc = (uint16_t)(r->pc + 1u);
    return v;
}
static inline uint16_t m65_fetch16(m6502_regs* r) {
    uint16_t lo = m65_fetch(r);
    return (uint16_t)(lo | (uint16_t)(m65_fetch(r) << 8));
}
static inline void m65_idle(m6502_regs* r) { (void)m65_rd(r, r->pc); } /* a read of the next byte, unused */

static inline void m65_push(m6502_regs* r, uint8_t v) {
    m65_wr(r, (uint16_t)(0x100u | r->s), v);
    r->s = (uint8_t)(r->s - 1u);
}
static inline uint8_t m65_pull(m6502_regs* r) {
    r->s = (uint8_t)(r->s + 1u);
    return m65_rd(r, (uint16_t)(0x100u | r->s));
}

/* --- effective addresses ---------------------------------------------------------------- */
/* Each takes the operand already fetched and makes the accesses that follow it. */

static inline uint16_t m65_zp_word(m6502_regs* r, uint8_t z) {
    uint16_t lo = m65_rd(r, z);
    return (uint16_t)(lo | (uint16_t)(m65_rd(r, (uint8_t)(z + 1u)) << 8));
}
static inline uint16_t m65_ea_zpi(m6502_regs* r, uint8_t z, uint8_t index) { /* zp,X and zp,Y */
    (void)m65_rd(r, z);
    return (uint8_t)(z + index);
}
/* base + index: the high byte is corrected in a cycle of its own, which reads can skip when
 * there was no carry into it. */
static inline uint16_t m65_ea_index(m6502_regs* r, uint16_t base, uint8_t index, int always) {
    uint16_t ea = (uint16_t)(base + index);
    if (always || ((ea ^ base) & 0xff00u)) (void)m65_rd(r, (uint16_t)((base & 0xff00u) | (ea & 0xffu)));
    return ea;
}
static inline uint16_t m65_ea_izx(m6502_regs* r, uint8_t z) {
    (void)m65_rd(r, z);
    return m65_zp_word(r, (uint8_t)(z + r->x));
}
static inline uint16_t m65_ea_izy(m6502_regs* r, uint8_t z, int always) {
    return m65_ea_index(r, m65_zp_word(r, z), r->y, always);
}

/* --- flags and arithmetic ---------------------------------------------------------------- */

static inline void m65_nz(m6502_regs* r, uint8_t v) {
    r->p = (uint8_t)((r->p & ~(M65_N | M65_Z)) | (v & M65_N) | (v ? 0 : M65_Z));
}
static inline void m65_flag(m6502_regs* r, uint8_t f, int on) {
    r->p = (uint8_t)(on ? (r->p | f) : (r->p & ~f));
}
static inline void m65_lda(m6502_regs* r, uint8_t v) { r->a = v; m65_nz(r, v); }
static inline void m65_ldx(m6502_regs* r, uint8_t v) { r->x = v; m65_nz(r, v); }
static inline void m65_ldy(m6502_regs* r, uint8_t v) { r->y = v; m65_nz(r, v); }
static inline void m65_ora(m6502_regs* r, uint8_t v) { m65_lda(r, (uint8_t)(r->a | v)); }
static inline void m65_and(m6502_regs* r, uint8_t v) { m65_lda(r, (uint8_t)(r->a & v)); }
static inline void m65_eor(m6502_regs* r, uint8_t v) { m65_lda(r, (uint8_t)(r->a ^ v)); }
static inline void m65_adc(m6502_regs* r, uint8_t v) {
    uint16_t sum = (uint16_t)(r->a + v + (r->p & M65_C));
    m65_flag(r, M65_V, (~(r->a ^ v) & (r->a ^ sum) & 0x80) != 0);
    m65_flag(r, M65_C, sum > 0xff);
    m65_lda(r, (uint8_t)sum);
}
static inline void m65_sbc(m6502_regs* r, uint8_t v) { m65_adc(r, (uint8_t)~v); }
static inline void m65_compare(m6502_regs* r, uint8_t reg, uint8_t v) {
    m65_flag(r, M65_C, reg >= v);
    m65_nz(r, (uint8_t)(reg - v));
}
static inline void m65_bit(m6502_regs* r, uint8_t v) {
    r->p = (uint8_t)((r->p & ~(M65_N | M65_V | M65_Z)) | (v & (M65_N | M65_V)) | ((v & r->a) ? 0 : M65_Z));
}
static inline uint8_t m65_asl(m6502_regs* r, uint8_t v) {
    m65_flag(r, M65_C, v & 0x80);
    v = (uint8_t)(v << 1);
    m65_nz(r, v);
    return v;
}
static inline uint8_t m65_lsr(m6502_regs* r, uint8_t v) {
    m65_flag(r, M65_C, v & 1);
    v = (uint8_t)(v >> 1);
    m65_nz(r, v);
    return v;
}
static inline uint8_t m65_rol(m6502_regs* r, uint8_t v) {
    uint8_t in = (uint8_t)(r->p & M65_C);
    m65_flag(r, M65_C, v & 0x80);
    v = (uint8_t)((v << 1) | in);
    m65_nz(r, v);
    return v;
}
static inline uint8_t m65_ror(m6502_regs* r, uint8_t v) {
    uint8_t in = (uint8_t)((r->p & M65_C) << 7);
    m65_flag(r, M65_C, v & 1);
    v = (uint8_t)((v >> 1) | in);
    m65_nz(r, v);
    return v;
}
static inline uint8_t m65_inc(m6502_regs* r, uint8_t v) { v = (uint8_t)(v + 1u); m65_nz(r, v); return v; }
static inline uint8_t m65_dec(m6502_regs* r, uint8_t v) { v = (uint8_t)(v - 1u); m65_nz(r, v); return v; }

/* The undocumented instructions that do two documented ones at once. */
static inline uint8_t m65_slo(m6502_regs* r, uint8_t v) { v = m65_asl(r, v); m65_ora(r, v); return v; }
static inline uint8_t m65_rla(m6502_regs* r, uint8_t v) { v = m65_rol(r, v); m65_and(r, v); return v; }
static inline uint8_t m65_sre(m6502_regs* r, uint8_t v) { v = m65_lsr(r, v); m65_eor(r, v); return v; }
static inline uint8_t m65_rra(m6502_regs* r, uint8_t v) { v = m65_ror(r, v); m65_adc(r, v); return v; }
static inline uint8_t m65_dcp(m6502_regs* r, uint8_t v) { v = (uint8_t)(v - 1u); m65_compare(r, r->a, v); return v; }
static inline uint8_t m65_isc(m6502_regs* r, uint8_t v) { v = (uint8_t)(v + 1u); m65_sbc(r, v); return v; }

/* Compares by register, and the undocumented instructions whose operand is only read. */
static inline void m65_cmp(m6502_regs* r, uint8_t v) { m65_compare(r, r->a, v); }
static inline void m65_cpx(m6502_regs* r, uint8_t v) { m65_compare(r, r->x, v); }
static inline void m65_cpy(m6502_regs* r, uint8_t v) { m65_compare(r, r->y, v); }
static inline void m65_lax(m6502_regs* r, uint8_t v) { m65_lda(r, v); r->x = v; }
static inline void m65_anc(m6502_regs* r, uint8_t v) { m65_and(r, v); m65_flag(r, M65_C, r->a & 0x80); }
static inline void m65_alr(m6502_regs* r, uint8_t v) { m65_and(r, v); r->a = m65_lsr(r, r->a); }
static inline void m65_arr(m6502_regs* r, uint8_t v) {
    m65_and(r, v);
    m65_lda(r, (uint8_t)(r->a >> 1 | (r->p & M65_C) << 7));
    m65_flag(r, M65_C, r->a & 0x40);
    m65_flag(r, M65_V, ((r->a >> 6) ^ (r->a >> 5)) & 1);
}
static inline void m65_sbx(m6502_regs* r, uint8_t v) {
    uint8_t ax = (uint8_t)(r->a & r->x);
    m65_compare(r, ax, v);
    r->x = (uint8_t)(ax - v);
}
/* What the analog mix of XAA and LXA leaves of A varies by chip; this is a common value. */
#define M65_MAGIC 0xeeu
static inline void m65_xaa(m6502_regs* r, uint8_t v) { m65_lda(r, (uint8_t)((r->a | M65_MAGIC) & r->x & v)); }
static inline void m65_lxa(m6502_regs* r, uint8_t v) { m65_lda(r, (uint8_t)((r->a | M65_MAGIC) & v)); r->x = r->a; }
static inline void m65_las(m6502_regs* r, uint8_t v) { m65_lda(r, (uint8_t)(r->s & v)); r->x = r->s = r->a; }

/* --- writing ------------------------------------------------------------------------------ */

static inline void m65_modify(m6502_regs* r, uint16_t ea, uint8_t (*f)(m6502_regs*, uint8_t)) {
    uint8_t v = m65_rd(r, ea);
    m65_wr(r, ea, v); /* the chip writes the old value back while it works */
    m65_wr(r, ea, f(r, v));
}
/* SHA, SHX, SHY and TAS store a value ANDed with the address's high byte plus one, which also
 * replaces the high byte when the index carries into it. */
static inline void m65_store_high(m6502_regs* r, uint8_t v, uint16_t base, uint8_t index) {
    uint16_t ea = m65_ea_index(r, base, index, 1);
    v = (uint8_t)(v & ((base >> 8) + 1u));
    if ((ea ^ base) & 0xff00u) ea = (uint16_t)(v << 8 | (ea & 0xffu));
    m65_wr(r, ea, v);
}
/* The stack instructions, after the reads of the opcode and the byte after it. */
static inline void m65_php(m6502_regs* r) { m65_push(r, (uint8_t)(r->p | M65_B | M65_U)); }
static inline void m65_pla(m6502_regs* r) {
    (void)m65_rd(r, (uint16_t)(0x100u | r->s));
    m65_lda(r, m65_pull(r));
}
static inline void m65_plp(m6502_regs* r) {
    (void)m65_rd(r, (uint16_t)(0x100u | r->s));
    r->p = (uint8_t)((m65_pull(r) & ~M65_B) | M65_U);
}

/* --- control ------------------------------------------------------------------------------ */

static inline void m65_branch(m6502_regs* r, uint8_t offset, int taken) {
    uint16_t to;
    if (!taken) return;
    to = (uint16_t)(r->pc + (int8_t)offset);
    /* The look at the interrupt lines is made before the branch's own cycles: one that comes
     * up just now waits for the next instruction, unless the branch crosses a page. */
    if (r->poll && !r->poll_before) r->poll = 0;
    m65_idle(r);
    if ((to ^ r->pc) & 0xff00u) (void)m65_rd(r, (uint16_t)((r->pc & 0xff00u) | (to & 0xffu)));
    r->pc = to;
}
static inline void m65_jsr(m6502_regs* r) {
    uint16_t lo = m65_fetch(r);
    (void)m65_rd(r, (uint16_t)(0x100u | r->s));
    m65_push(r, (uint8_t)(r->pc >> 8));
    m65_push(r, (uint8_t)r->pc);
    r->pc = (uint16_t)(lo | (uint16_t)(m65_rd(r, r->pc) << 8));
}
static inline void m65_rts(m6502_regs* r) {
    uint16_t lo;
    m65_idle(r);
    (void)m65_rd(r, (uint16_t)(0x100u | r->s));
    lo = m65_pull(r);
    r->pc = (uint16_t)(lo | (uint16_t)(m65_pull(r) << 8));
    (void)m65_fetch(r);
}
static inline void m65_rti(m6502_regs* r) {
    uint16_t lo;
    m65_idle(r);
    (void)m65_rd(r, (uint16_t)(0x100u | r->s));
    r->p = (uint8_t)((m65_pull(r) & ~M65_B) | M65_U);
    lo = m65_pull(r);
    r->pc = (uint16_t)(lo | (uint16_t)(m65_pull(r) << 8));
}
static inline void m65_jmp_ind(m6502_regs* r, uint16_t at) { /* the high byte comes from the same page */
    uint16_t lo = m65_rd(r, at);
    r->pc = (uint16_t)(lo | (uint16_t)(m65_rd(r, (uint16_t)((at & 0xff00u) | ((at + 1u) & 0xffu))) << 8));
}
/* The last five cycles of BRK, IRQ and NMI. An NMI that has come up by the time the flags are
 * pushed takes over the vector. */
static inline void m65_interrupt(m6502_regs* r, int brk) {
    uint16_t vector = 0xfffe, lo;
    m65_push(r, (uint8_t)(r->pc >> 8));
    m65_push(r, (uint8_t)r->pc);
    if (r->nmi_pending) {
        r->nmi_pending = 0;
        vector = 0xfffa;
    }
    m65_push(r, (uint8_t)(r->p | M65_U | (brk ? M65_B : 0)));
    r->p |= M65_I;
    lo = m65_rd(r, vector);
    r->pc = (uint16_t)(lo | (uint16_t)(m65_rd(r, (uint16_t)(vector + 1u)) << 8));
    r->poll = r->poll_before = 0; /* the handler's first instruction always runs */
}

#ifdef __cplusplus
}
#endif

#endif /* OFFROAD_M6502_SEM_H */
