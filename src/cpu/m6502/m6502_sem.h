/* MOS 6502 state and instruction semantics, in C, as the NES's 2A03 has it (no decimal mode).
 *
 * Like the Z80's z80_sem.h and the 65816's w65816_sem.h, this header is the one definition of
 * what each instruction does, in the common subset of C99 and C++, so that recompiled game
 * code can later be built against the very same functions the interpreter (m6502.cpp) uses.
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

typedef struct m6502_bus {
    void* ctx;
    uint8_t (*read)(void* ctx, uint16_t addr);
    void (*write)(void* ctx, uint16_t addr, uint8_t v);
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
static inline uint8_t m65_rd(m6502_regs* r, uint16_t a) {
    uint8_t v = r->bus->read(r->bus->ctx, a);
    m65_poll(r);
    return v;
}
static inline void m65_wr(m6502_regs* r, uint16_t a, uint8_t v) {
    r->bus->write(r->bus->ctx, a, v);
    m65_poll(r);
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
