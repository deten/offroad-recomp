#include "cpu/w65816/w65816.h"

namespace offroad::w65816 {

namespace {

using R = w65816_regs;

// Vectors in bank 0.
constexpr std::uint16_t kCopNative = 0xffe4, kBrkNative = 0xffe6, kNmiNative = 0xffea, kIrqNative = 0xffee;
constexpr std::uint16_t kCopEmu = 0xfff4, kNmiEmu = 0xfffa, kResetEmu = 0xfffc, kIrqEmu = 0xfffe;

// The eight accumulator operations of the odd-numbered opcodes, by opcode bits 5-7.
void alu(R* r, int group, std::uint16_t v) {
    switch (group) {
        case 0: w65_ora(r, v); break;
        case 1: w65_and(r, v); break;
        case 2: w65_eor(r, v); break;
        case 3: w65_adc(r, v); break;
        case 5: w65_lda(r, v); break;
        case 6: w65_compare(r, r->a, v, !w65_m8(r)); break;
        case 7: w65_sbc(r, v); break;
        default: break;
    }
}

std::uint16_t read_bank0_16(R* r, std::uint16_t at) {
    const std::uint16_t lo = w65_rd(r, at);
    return std::uint16_t(lo | w65_rd(r, std::uint16_t(at + 1u)) << 8);
}

} // namespace

void Cpu::reset() {
    R* r = this;
    e = 1;
    p = std::uint8_t((p | W65_M | W65_X | W65_I) & ~W65_D);
    d = 0;
    db = 0;
    pb = 0;
    s = std::uint16_t(0x0100u | (s & 0xffu));
    x &= 0xffu;
    y &= 0xffu;
    stopped = waiting = nmi_pending = 0;
    pc = read_bank0_16(r, kResetEmu);
}

void Cpu::step() {
    R* r = this;
    if (stopped) {
        w65_io(r);
        return;
    }
    if (nmi_pending) {
        nmi_pending = 0;
        waiting = 0;
        w65_io(r);
        w65_io(r);
        w65_interrupt(r, e ? kNmiEmu : kNmiNative, 0);
        return;
    }
    if (irq_line && !(p & W65_I)) {
        waiting = 0;
        w65_io(r);
        w65_io(r);
        w65_interrupt(r, e ? kIrqEmu : kIrqNative, 0);
        return;
    }
    if (waiting) {
        // WAI ends on an IRQ even while interrupts are disabled: it just carries on.
        if (irq_line) waiting = 0;
        else {
            w65_io(r);
            return;
        }
    }
    execute(w65_fetch(r));
    if (e) s = std::uint16_t(0x0100u | (s & 0xffu));
    ++instructions;
}

void Cpu::execute(std::uint8_t op) {
    R* r = this;
    const int mw = !w65_m8(r), xw = !w65_x8(r);

    // Accumulator group: every odd opcode except column B, plus the (dp) column.
    if (((op & 1) && (op & 0x0f) != 0x0b) || (op & 0x1f) == 0x12) {
        const int group = op >> 5;
        if (op == 0x89) {  // BIT #imm, where STA #imm would be
            w65_bit(r, mw ? w65_fetch16(r) : w65_fetch(r), 1);
            return;
        }
        const int store = group == 4;
        std::uint32_t ea = 0;
        switch (op & 0x1f) {
            case 0x01: ea = w65_am_dpxind(r); break;
            case 0x03: ea = w65_am_sr(r); break;
            case 0x05: ea = w65_am_dp(r); break;
            case 0x07: ea = w65_am_dplong(r); break;
            case 0x09: alu(r, group, mw ? w65_fetch16(r) : w65_fetch(r)); return;
            case 0x0d: ea = w65_am_abs(r); break;
            case 0x0f: ea = w65_am_long(r); break;
            case 0x11: ea = w65_am_dpindy(r, store); break;
            case 0x12: ea = w65_am_dpind(r); break;
            case 0x13: ea = w65_am_sriy(r); break;
            case 0x15: ea = w65_am_dpx(r); break;
            case 0x17: ea = w65_am_dplongy(r); break;
            case 0x19: ea = w65_am_absi(r, r->y, store); break;
            case 0x1d: ea = w65_am_absi(r, r->x, store); break;
            case 0x1f: ea = w65_am_longx(r); break;
            default: return;
        }
        if (store) w65_write_w(r, ea, w65_acc(r), mw);
        else alu(r, group, w65_read_w(r, ea, mw));
        return;
    }

    auto rmw_acc = [&](w65_rmw_fn f) {
        w65_io(r);
        w65_set_acc(r, f(r, w65_acc(r), mw));
    };
    auto load_index = [&](std::uint16_t* reg, std::uint32_t ea) {
        const std::uint16_t v = w65_read_w(r, ea, xw);
        *reg = v;
        w65_nz(r, v, xw);
    };
    auto load_index_imm = [&](std::uint16_t* reg) {
        const std::uint16_t v = xw ? w65_fetch16(r) : w65_fetch(r);
        *reg = v;
        w65_nz(r, v, xw);
    };
    auto transfer_x = [&](std::uint16_t* dst, std::uint16_t v) {  // to an index register
        w65_io(r);
        w65_set_index(r, dst, v);
        w65_nz(r, *dst, xw);
    };
    auto implied = [&]() { w65_io(r); };

    switch (op) {
        // --- read-modify-write -------------------------------------------------------------
        case 0x06: w65_rmw(r, w65_am_dp(r), w65_asl); break;
        case 0x0e: w65_rmw(r, w65_am_abs(r), w65_asl); break;
        case 0x16: w65_rmw(r, w65_am_dpx(r), w65_asl); break;
        case 0x1e: w65_rmw(r, w65_am_absi(r, r->x, 1), w65_asl); break;
        case 0x0a: rmw_acc(w65_asl); break;
        case 0x26: w65_rmw(r, w65_am_dp(r), w65_rol); break;
        case 0x2e: w65_rmw(r, w65_am_abs(r), w65_rol); break;
        case 0x36: w65_rmw(r, w65_am_dpx(r), w65_rol); break;
        case 0x3e: w65_rmw(r, w65_am_absi(r, r->x, 1), w65_rol); break;
        case 0x2a: rmw_acc(w65_rol); break;
        case 0x46: w65_rmw(r, w65_am_dp(r), w65_lsr); break;
        case 0x4e: w65_rmw(r, w65_am_abs(r), w65_lsr); break;
        case 0x56: w65_rmw(r, w65_am_dpx(r), w65_lsr); break;
        case 0x5e: w65_rmw(r, w65_am_absi(r, r->x, 1), w65_lsr); break;
        case 0x4a: rmw_acc(w65_lsr); break;
        case 0x66: w65_rmw(r, w65_am_dp(r), w65_ror); break;
        case 0x6e: w65_rmw(r, w65_am_abs(r), w65_ror); break;
        case 0x76: w65_rmw(r, w65_am_dpx(r), w65_ror); break;
        case 0x7e: w65_rmw(r, w65_am_absi(r, r->x, 1), w65_ror); break;
        case 0x6a: rmw_acc(w65_ror); break;
        case 0xc6: w65_rmw(r, w65_am_dp(r), w65_dec); break;
        case 0xce: w65_rmw(r, w65_am_abs(r), w65_dec); break;
        case 0xd6: w65_rmw(r, w65_am_dpx(r), w65_dec); break;
        case 0xde: w65_rmw(r, w65_am_absi(r, r->x, 1), w65_dec); break;
        case 0x3a: rmw_acc(w65_dec); break;
        case 0xe6: w65_rmw(r, w65_am_dp(r), w65_inc); break;
        case 0xee: w65_rmw(r, w65_am_abs(r), w65_inc); break;
        case 0xf6: w65_rmw(r, w65_am_dpx(r), w65_inc); break;
        case 0xfe: w65_rmw(r, w65_am_absi(r, r->x, 1), w65_inc); break;
        case 0x1a: rmw_acc(w65_inc); break;
        case 0x04: w65_rmw(r, w65_am_dp(r), w65_tsb); break;
        case 0x0c: w65_rmw(r, w65_am_abs(r), w65_tsb); break;
        case 0x14: w65_rmw(r, w65_am_dp(r), w65_trb); break;
        case 0x1c: w65_rmw(r, w65_am_abs(r), w65_trb); break;

        // --- BIT -----------------------------------------------------------------------------
        case 0x24: w65_bit(r, w65_read_w(r, w65_am_dp(r), mw), 0); break;
        case 0x2c: w65_bit(r, w65_read_w(r, w65_am_abs(r), mw), 0); break;
        case 0x34: w65_bit(r, w65_read_w(r, w65_am_dpx(r), mw), 0); break;
        case 0x3c: w65_bit(r, w65_read_w(r, w65_am_absi(r, r->x, 0), mw), 0); break;

        // --- index registers and STZ ---------------------------------------------------------
        case 0xa2: load_index_imm(&r->x); break;
        case 0xa6: load_index(&r->x, w65_am_dp(r)); break;
        case 0xae: load_index(&r->x, w65_am_abs(r)); break;
        case 0xb6: load_index(&r->x, w65_am_dpy(r)); break;
        case 0xbe: load_index(&r->x, w65_am_absi(r, r->y, 0)); break;
        case 0xa0: load_index_imm(&r->y); break;
        case 0xa4: load_index(&r->y, w65_am_dp(r)); break;
        case 0xac: load_index(&r->y, w65_am_abs(r)); break;
        case 0xb4: load_index(&r->y, w65_am_dpx(r)); break;
        case 0xbc: load_index(&r->y, w65_am_absi(r, r->x, 0)); break;
        case 0x86: w65_write_w(r, w65_am_dp(r), r->x, xw); break;
        case 0x8e: w65_write_w(r, w65_am_abs(r), r->x, xw); break;
        case 0x96: w65_write_w(r, w65_am_dpy(r), r->x, xw); break;
        case 0x84: w65_write_w(r, w65_am_dp(r), r->y, xw); break;
        case 0x8c: w65_write_w(r, w65_am_abs(r), r->y, xw); break;
        case 0x94: w65_write_w(r, w65_am_dpx(r), r->y, xw); break;
        case 0x64: w65_write_w(r, w65_am_dp(r), 0, mw); break;
        case 0x74: w65_write_w(r, w65_am_dpx(r), 0, mw); break;
        case 0x9c: w65_write_w(r, w65_am_abs(r), 0, mw); break;
        case 0x9e: w65_write_w(r, w65_am_absi(r, r->x, 1), 0, mw); break;
        case 0xe0: w65_compare(r, r->x, xw ? w65_fetch16(r) : w65_fetch(r), xw); break;
        case 0xe4: w65_compare(r, r->x, w65_read_w(r, w65_am_dp(r), xw), xw); break;
        case 0xec: w65_compare(r, r->x, w65_read_w(r, w65_am_abs(r), xw), xw); break;
        case 0xc0: w65_compare(r, r->y, xw ? w65_fetch16(r) : w65_fetch(r), xw); break;
        case 0xc4: w65_compare(r, r->y, w65_read_w(r, w65_am_dp(r), xw), xw); break;
        case 0xcc: w65_compare(r, r->y, w65_read_w(r, w65_am_abs(r), xw), xw); break;
        case 0xe8: implied(); w65_set_index(r, &r->x, std::uint16_t(r->x + 1u)); w65_nz(r, r->x, xw); break;
        case 0xc8: implied(); w65_set_index(r, &r->y, std::uint16_t(r->y + 1u)); w65_nz(r, r->y, xw); break;
        case 0xca: implied(); w65_set_index(r, &r->x, std::uint16_t(r->x - 1u)); w65_nz(r, r->x, xw); break;
        case 0x88: implied(); w65_set_index(r, &r->y, std::uint16_t(r->y - 1u)); w65_nz(r, r->y, xw); break;

        // --- branches ------------------------------------------------------------------------
        case 0x10: w65_branch(r, !(r->p & W65_N)); break;
        case 0x30: w65_branch(r, (r->p & W65_N) != 0); break;
        case 0x50: w65_branch(r, !(r->p & W65_V)); break;
        case 0x70: w65_branch(r, (r->p & W65_V) != 0); break;
        case 0x90: w65_branch(r, !(r->p & W65_C)); break;
        case 0xb0: w65_branch(r, (r->p & W65_C) != 0); break;
        case 0xd0: w65_branch(r, !(r->p & W65_Z)); break;
        case 0xf0: w65_branch(r, (r->p & W65_Z) != 0); break;
        case 0x80: w65_branch(r, 1); break;
        case 0x82: {  // BRL
            const std::uint16_t rel = w65_fetch16(r);
            w65_io(r);
            r->pc = std::uint16_t(r->pc + rel);
            break;
        }

        // --- jumps and calls -----------------------------------------------------------------
        case 0x4c: r->pc = w65_fetch16(r); break;
        case 0x5c: {  // JML long
            const std::uint16_t target = w65_fetch16(r);
            r->pb = w65_fetch(r);
            r->pc = target;
            break;
        }
        case 0x6c: r->pc = read_bank0_16(r, w65_fetch16(r)); break;  // JMP (abs)
        case 0x7c: {  // JMP (abs,X): pointer in the program bank
            const std::uint16_t at = std::uint16_t(w65_fetch16(r) + r->x);
            w65_io(r);
            const std::uint16_t lo = w65_rd(r, std::uint32_t(r->pb) << 16 | at);
            r->pc = std::uint16_t(lo | w65_rd(r, std::uint32_t(r->pb) << 16 | std::uint16_t(at + 1u)) << 8);
            break;
        }
        case 0xdc: {  // JML [abs]
            const std::uint16_t at = w65_fetch16(r);
            const std::uint16_t target = read_bank0_16(r, at);
            r->pb = w65_rd(r, std::uint16_t(at + 2u));
            r->pc = target;
            break;
        }
        case 0x20: {  // JSR abs
            const std::uint16_t target = w65_fetch16(r);
            w65_io(r);
            w65_push16(r, std::uint16_t(r->pc - 1u));
            r->pc = target;
            break;
        }
        case 0xfc: {  // JSR (abs,X): pushes come between the operand's two bytes
            const std::uint16_t lo_byte = w65_fetch(r);
            w65_push16_long(r, r->pc);  // the address of the operand's last byte
            const std::uint16_t base = std::uint16_t(lo_byte | w65_fetch(r) << 8);
            w65_io(r);
            const std::uint16_t at = std::uint16_t(base + r->x);
            const std::uint16_t lo = w65_rd(r, std::uint32_t(r->pb) << 16 | at);
            r->pc = std::uint16_t(lo | w65_rd(r, std::uint32_t(r->pb) << 16 | std::uint16_t(at + 1u)) << 8);
            break;
        }
        case 0x22: {  // JSL long
            const std::uint16_t target = w65_fetch16(r);
            w65_push_long(r, r->pb);
            w65_io(r);
            const std::uint8_t bank = w65_fetch(r);
            w65_push16_long(r, std::uint16_t(r->pc - 1u));
            r->pb = bank;
            r->pc = target;
            break;
        }
        case 0x60:  // RTS
            w65_io(r);
            w65_io(r);
            r->pc = std::uint16_t(w65_pull16(r) + 1u);
            w65_io(r);
            break;
        case 0x6b:  // RTL
            w65_io(r);
            w65_io(r);
            r->pc = std::uint16_t(w65_pull16_long(r) + 1u);
            r->pb = w65_pull_long(r);
            break;
        case 0x40:  // RTI
            w65_io(r);
            w65_io(r);
            r->p = w65_pull(r);
            w65_fix_mode(r);
            r->pc = w65_pull16(r);
            if (!r->e) r->pb = w65_pull(r);
            break;
        case 0x00:  // BRK
            w65_fetch(r);  // signature byte
            w65_interrupt(r, r->e ? kIrqEmu : kBrkNative, 1);
            break;
        case 0x02:  // COP
            w65_fetch(r);
            w65_interrupt(r, r->e ? kCopEmu : kCopNative, 1);
            break;

        // --- stack ---------------------------------------------------------------------------
        case 0x48: implied(); if (mw) w65_push16(r, r->a); else w65_push(r, std::uint8_t(r->a)); break;
        case 0xda: implied(); if (xw) w65_push16(r, r->x); else w65_push(r, std::uint8_t(r->x)); break;
        case 0x5a: implied(); if (xw) w65_push16(r, r->y); else w65_push(r, std::uint8_t(r->y)); break;
        case 0x08: implied(); w65_push(r, r->e ? std::uint8_t(r->p | W65_X | W65_M) : r->p); break;
        case 0x8b: implied(); w65_push(r, r->db); break;
        case 0x4b: implied(); w65_push(r, r->pb); break;
        case 0x0b: implied(); w65_push16_long(r, r->d); break;
        case 0x68:
            implied(); w65_io(r);
            w65_lda(r, mw ? w65_pull16(r) : w65_pull(r));
            break;
        case 0xfa:
            implied(); w65_io(r);
            r->x = xw ? w65_pull16(r) : w65_pull(r);
            w65_nz(r, r->x, xw);
            break;
        case 0x7a:
            implied(); w65_io(r);
            r->y = xw ? w65_pull16(r) : w65_pull(r);
            w65_nz(r, r->y, xw);
            break;
        case 0x28:
            implied(); w65_io(r);
            r->p = w65_pull(r);
            w65_fix_mode(r);
            break;
        case 0xab:
            implied(); w65_io(r);
            r->db = w65_pull_long(r);
            w65_nz(r, r->db, 0);
            break;
        case 0x2b:
            implied(); w65_io(r);
            r->d = w65_pull16_long(r);
            w65_nz(r, r->d, 1);
            break;
        case 0xf4: w65_push16_long(r, w65_fetch16(r)); break;  // PEA
        case 0xd4: {  // PEI
            const std::uint32_t at = w65_am_dp(r);
            const std::uint16_t lo = w65_rd(r, at);
            w65_push16_long(r, std::uint16_t(lo | w65_rd(r, w65_next(at)) << 8));
            break;
        }
        case 0x62: {  // PER
            const std::uint16_t rel = w65_fetch16(r);
            w65_io(r);
            w65_push16_long(r, std::uint16_t(r->pc + rel));
            break;
        }

        // --- transfers -----------------------------------------------------------------------
        case 0xaa: transfer_x(&r->x, r->a); break;
        case 0xa8: transfer_x(&r->y, r->a); break;
        case 0xba: transfer_x(&r->x, r->s); break;
        case 0x9b: transfer_x(&r->y, r->x); break;
        case 0xbb: transfer_x(&r->x, r->y); break;
        case 0x8a: implied(); w65_lda(r, r->x); break;
        case 0x98: implied(); w65_lda(r, r->y); break;
        case 0x9a: implied(); r->s = r->e ? std::uint16_t(0x0100u | (r->x & 0xffu)) : r->x; break;
        case 0x5b: implied(); r->d = r->a; w65_nz(r, r->d, 1); break;
        case 0x7b: implied(); r->a = r->d; w65_nz(r, r->a, 1); break;
        case 0x1b: implied(); r->s = r->e ? std::uint16_t(0x0100u | (r->a & 0xffu)) : r->a; break;
        case 0x3b: implied(); r->a = r->s; w65_nz(r, r->a, 1); break;
        case 0xeb:  // XBA
            w65_io(r);
            w65_io(r);
            r->a = std::uint16_t(r->a >> 8 | r->a << 8);
            w65_nz(r, r->a, 0);
            break;

        // --- flags and modes -----------------------------------------------------------------
        case 0x18: implied(); r->p &= std::uint8_t(~W65_C); break;
        case 0x38: implied(); r->p |= W65_C; break;
        case 0x58: implied(); r->p &= std::uint8_t(~W65_I); break;
        case 0x78: implied(); r->p |= W65_I; break;
        case 0xb8: implied(); r->p &= std::uint8_t(~W65_V); break;
        case 0xd8: implied(); r->p &= std::uint8_t(~W65_D); break;
        case 0xf8: implied(); r->p |= W65_D; break;
        case 0xc2: {  // REP
            const std::uint8_t v = w65_fetch(r);
            w65_io(r);
            r->p &= std::uint8_t(~v);
            w65_fix_mode(r);
            break;
        }
        case 0xe2: {  // SEP
            const std::uint8_t v = w65_fetch(r);
            w65_io(r);
            r->p |= v;
            w65_fix_mode(r);
            break;
        }
        case 0xfb: {  // XCE: swap carry and emulation
            implied();
            const std::uint8_t c = r->p & W65_C;
            r->p = std::uint8_t((r->p & ~W65_C) | (r->e ? W65_C : 0));
            r->e = c ? 1 : 0;
            w65_fix_mode(r);
            break;
        }

        // --- block moves and the rest --------------------------------------------------------
        case 0x54: w65_block_move(r, 1); break;  // MVN
        case 0x44: w65_block_move(r, 0); break;  // MVP
        case 0xea: implied(); break;             // NOP
        case 0x42: w65_io(r); r->pc = std::uint16_t(r->pc + 1u); break;  // WDM: skips a byte it doesn't read
        case 0xcb: w65_io(r); w65_io(r); r->waiting = 1; break;
        case 0xdb: w65_io(r); w65_io(r); r->stopped = 1; break;
        default: break;
    }
}

namespace {
// Mnemonics by opcode.
const char* const kNames[256] = {
    "BRK","ORA","COP","ORA","TSB","ORA","ASL","ORA","PHP","ORA","ASL","PHD","TSB","ORA","ASL","ORA",
    "BPL","ORA","ORA","ORA","TRB","ORA","ASL","ORA","CLC","ORA","INC","TCS","TRB","ORA","ASL","ORA",
    "JSR","AND","JSL","AND","BIT","AND","ROL","AND","PLP","AND","ROL","PLD","BIT","AND","ROL","AND",
    "BMI","AND","AND","AND","BIT","AND","ROL","AND","SEC","AND","DEC","TSC","BIT","AND","ROL","AND",
    "RTI","EOR","WDM","EOR","MVP","EOR","LSR","EOR","PHA","EOR","LSR","PHK","JMP","EOR","LSR","EOR",
    "BVC","EOR","EOR","EOR","MVN","EOR","LSR","EOR","CLI","EOR","PHY","TCD","JML","EOR","LSR","EOR",
    "RTS","ADC","PER","ADC","STZ","ADC","ROR","ADC","PLA","ADC","ROR","RTL","JMP","ADC","ROR","ADC",
    "BVS","ADC","ADC","ADC","STZ","ADC","ROR","ADC","SEI","ADC","PLY","TDC","JMP","ADC","ROR","ADC",
    "BRA","STA","BRL","STA","STY","STA","STX","STA","DEY","BIT","TXA","PHB","STY","STA","STX","STA",
    "BCC","STA","STA","STA","STY","STA","STX","STA","TYA","STA","TXS","TXY","STZ","STA","STZ","STA",
    "LDY","LDA","LDX","LDA","LDY","LDA","LDX","LDA","TAY","LDA","TAX","PLB","LDY","LDA","LDX","LDA",
    "BCS","LDA","LDA","LDA","LDY","LDA","LDX","LDA","CLV","LDA","TSX","TYX","LDY","LDA","LDX","LDA",
    "CPY","CMP","REP","CMP","CPY","CMP","DEC","CMP","INY","CMP","DEX","WAI","CPY","CMP","DEC","CMP",
    "BNE","CMP","CMP","CMP","PEI","CMP","DEC","CMP","CLD","CMP","PHX","STP","JML","CMP","DEC","CMP",
    "CPX","SBC","SEP","SBC","CPX","SBC","INC","SBC","INX","SBC","NOP","XBA","CPX","SBC","INC","SBC",
    "BEQ","SBC","SBC","SBC","PEA","SBC","INC","SBC","SED","SBC","PLX","XCE","JSR","SBC","INC","SBC",
};
} // namespace

const char* mnemonic(std::uint8_t op) { return kNames[op]; }

int instruction_length(std::uint8_t op, bool m8, bool x8) {
    switch (op) {
        // Immediates whose size follows M.
        case 0x09: case 0x29: case 0x49: case 0x69: case 0x89: case 0xa9: case 0xc9: case 0xe9:
            return m8 ? 2 : 3;
        // ... and X.
        case 0xa0: case 0xa2: case 0xc0: case 0xe0:
            return x8 ? 2 : 3;
        // Two-byte fixed immediates and signatures.
        case 0x00: case 0x02: case 0x42: case 0xc2: case 0xe2:
            return 2;
        default: break;
    }
    // Everything else by addressing mode.
    switch (op) {
        case 0x22: case 0x5c: case 0xdc:  // JSL long, JML long, JML [abs] (3 and 4 below)
            return op == 0xdc ? 3 : 4;
        case 0x20: case 0x4c: case 0x6c: case 0x7c: case 0xfc: case 0x62: case 0x82: case 0xf4:
        case 0x44: case 0x54:
            return 3;
        case 0xd4:
            return 2;
        default: break;
    }
    const int lo = op & 0x1f;
    // Odd opcodes (accumulator group) and the (dp) column.
    if ((op & 1) && (op & 0x0f) != 0x0b) {
        switch (lo) {
            case 0x01: case 0x03: case 0x05: case 0x07: case 0x11: case 0x13: case 0x15: case 0x17: return 2;
            case 0x0d: case 0x19: case 0x1d: return 3;
            case 0x0f: case 0x1f: return 4;
            default: return 2;
        }
    }
    if (lo == 0x12) return 2;
    // Branches.
    if ((op & 0x1f) == 0x10 || op == 0x80) return 2;
    // Column 4, 6 (dp modes) and C, E (absolute).
    switch (op & 0x0f) {
        case 0x04: case 0x06: return 2;
        case 0x0c: case 0x0e: return 3;
        default: break;
    }
    return 1;
}

} // namespace offroad::w65816
