#include "recomp/translate.h"

#include <cstdarg>
#include <cstdio>
#include <map>
#include <vector>

namespace offroad::recomp {

namespace {

std::string fmt(const char* f, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}

// Mirrors Cpu::exec_main / exec_cb / exec_index_cb / exec_ed for one decoded instruction,
// with every operand known. Field and helper names are those of z80_sem.h.
class Emitter {
public:
    Emitter(const CodeUnit& u, std::string& out) : u_(u), out_(out) {
        for (std::size_t i = 0; i < u.insns.size(); ++i) index_[u.insns[i].pc] = int(i);
    }

    // The body of instruction i at label N<i>. Afterwards straight() says whether it
    // always continues into instruction i + 1, taking cycles().
    void insn(const Insn& in, int i) {
        in_ = &in;
        cur_ = i;
        next_ = std::uint16_t(in.pc + in.len);
        writes_ = false;
        straight_ = false;
        cycles_ = 0;
        line("N%d: /* %04x */", i, in.pc);
        if (in.odd) { line("    c->pc = 0x%04x; return 1;", in.pc); return; }
        const bool two = in.pfx || in.op == 0xcb || in.op == 0xed;
        pre_ = in.pfx ? 4 : 0;
        if (in.io) {
            // Only as the first instruction of a call that the scheduler made after syncing
            // the CPUs; otherwise stop in front of it.
            line("    if (!io) { c->pc = 0x%04x; return 2; }", in.pc);
            line("    io = 0;");
            line("    ZR_INC_R(%d);", two ? 2 : 1);
            io_op();
            return;
        }
        line("    ZR_INC_R(%d);", two ? 2 : 1);
        if (in.op == 0xcb) {
            if (in.pfx) index_cb(); else cb();
        } else if (in.op == 0xed) {
            ed();
        } else {
            main_op();
        }
    }

    bool straight() const { return straight_; }
    int cycles() const { return cycles_; }

private:
    template <typename... A> void line(const char* f, A... a) { out_ += fmt(f, a...); out_ += '\n'; }

    // --- operands ------------------------------------------------------------------------
    std::string r8(int idx, int pfx) const {
        static const char* plain[8] = {"c->b", "c->c", "c->d", "c->e", "c->h", "c->l", "?", "c->a"};
        if (idx == 4 && pfx) return pfx == 1 ? "c->ixh" : "c->iyh";
        if (idx == 5 && pfx) return pfx == 1 ? "c->ixl" : "c->iyl";
        return plain[idx];
    }
    std::string hl(int pfx) const { return pfx == 0 ? "ZR_HL" : pfx == 1 ? "ZR_IX" : "ZR_IY"; }
    std::string set_hl(int pfx, const std::string& v) const {
        return std::string(pfx == 0 ? "z80_set_hl" : pfx == 1 ? "z80_set_ix" : "z80_set_iy") + "(c, " + v + ");";
    }
    std::string rp(int p, int pfx) const {
        switch (p) { case 0: return "ZR_BC"; case 1: return "ZR_DE"; case 2: return hl(pfx); default: return "c->sp"; }
    }
    std::string set_rp(int p, int pfx, const std::string& v) const {
        switch (p) {
            case 0: return "z80_set_bc(c, " + v + ");";
            case 1: return "z80_set_de(c, " + v + ");";
            case 2: return set_hl(pfx, v);
            default: return "c->sp = " + v + ";";
        }
    }
    std::string rp2(int p, int pfx) const { return p == 3 ? "ZR_AF" : rp(p, pfx); }
    std::string set_rp2(int p, int pfx, const std::string& v) const {
        return p == 3 ? "z80_set_af(c, " + v + ");" : set_rp(p, pfx, v);
    }
    // Address of (HL) / (IX+d) / (IY+d) into local `ea`; the indexed forms set WZ.
    void mem_operand(int pfx) {
        if (pfx == 0) { line("    { ea = ZR_HL;"); return; }
        line("    { ea = (uint16_t)(%s + %d); c->wz = ea;", hl(pfx).c_str(), int(in_->disp));
    }
    static const char* alu_fn(int y) {
        static const char* f[8] = {"z80_add8", "z80_add8", "z80_sub8", "z80_sub8", "z80_and8", "z80_xor8", "z80_or8", "z80_cp8"};
        return f[y];
    }
    static const char* alu_arg(int y) { return y == 0 || y == 2 ? ", 0" : y == 1 || y == 3 ? ", c->f & Z80_CF" : ""; }
    std::string w(std::uint16_t v) const { return fmt("(uint16_t)0x%04x", v); }

    // --- control flow -----------------------------------------------------------------------
    void go(std::uint16_t pc, int cycles) {
        if (cycles) line("    c->cycles += %d;", cycles);
        if (writes_) line("    if (bus->epoch != hw) { c->pc = 0x%04x; return 0; }", pc);
        auto it = index_.find(pc);
        if (fallthrough_ && it != index_.end() && it->second == cur_ + 1) {
            straight_ = true;  // straight into the next body, no check
            cycles_ = cycles;
            return;
        }
        if (it != index_.end()) line("    goto L%d;", it->second);
        else line("    c->pc = 0x%04x; return 0;", pc);
    }
    void leave(int cycles) {  // c->pc already set
        line("    c->cycles += %d; return 0;", cycles);
    }
    // Continue with the next instruction. Only plain fall-through (not the untaken side
    // of a branch, whose cost differs) may skip the next instruction's check.
    void next(int cycles) {
        fallthrough_ = in_->flow == Flow::Next && !in_->ei && !in_->io;
        go(next_, cycles + pre_);
        fallthrough_ = false;
    }
    void wrote() { writes_ = true; }

    // --- instruction groups --------------------------------------------------------------------
    void main_op() {
        const Insn& in = *in_;
        const int pfx = in.pfx;
        const int op = in.op, x = op >> 6, y = (op >> 3) & 7, z = op & 7, p = y >> 1, q = y & 1;
        const std::uint16_t nn = in.imm;
        switch (x) {
        case 0:
            switch (z) {
            case 0:
                switch (y) {
                case 0: next(4); return;
                case 1: line("    { t = ZR_AF; z80_set_af(c, c->af_); c->af_ = t; }"); next(4); return;
                case 2:
                    line("    c->b = (uint8_t)(c->b - 1);");
                    line("    if (c->b) { c->wz = 0x%04x;", in.target);
                    go(in.target, 13 + pre_);
                    line("    }");
                    next(8);
                    return;
                case 3: line("    c->wz = 0x%04x;", in.target); go(in.target, 12 + pre_); return;
                default:
                    line("    if (z80_cond(c, %d)) { c->wz = 0x%04x;", y - 4, in.target);
                    go(in.target, 12 + pre_);
                    line("    }");
                    next(7);
                    return;
                }
            case 1:
                if (q == 0) { line("    %s", set_rp(p, pfx, w(nn)).c_str()); next(10); return; }
                line("    %s", set_hl(pfx, "z80_add16(c, " + hl(pfx) + ", " + rp(p, pfx) + ")").c_str());
                next(11);
                return;
            case 2:
                switch (y) {
                case 0: line("    ZR_WR8(ZR_BC, c->a); c->wz = (uint16_t)(((ZR_BC + 1) & 0xff) | (c->a << 8));"); wrote(); next(7); return;
                case 1: line("    c->a = ZR_RD8(ZR_BC); c->wz = (uint16_t)(ZR_BC + 1);"); next(7); return;
                case 2: line("    ZR_WR8(ZR_DE, c->a); c->wz = (uint16_t)(((ZR_DE + 1) & 0xff) | (c->a << 8));"); wrote(); next(7); return;
                case 3: line("    c->a = ZR_RD8(ZR_DE); c->wz = (uint16_t)(ZR_DE + 1);"); next(7); return;
                case 4: line("    z80_wr16(c, 0x%04x, %s); c->wz = 0x%04x;", nn, hl(pfx).c_str(), std::uint16_t(nn + 1)); wrote(); next(16); return;
                case 5: line("    %s c->wz = 0x%04x;", set_hl(pfx, fmt("z80_rd16(c, 0x%04x)", nn)).c_str(), std::uint16_t(nn + 1)); next(16); return;
                case 6: line("    ZR_WR8(0x%04x, c->a); c->wz = (uint16_t)(0x%02x | (c->a << 8));", nn, (nn + 1) & 0xff); wrote(); next(13); return;
                default: line("    c->a = ZR_RD8(0x%04x); c->wz = 0x%04x;", nn, std::uint16_t(nn + 1)); next(13); return;
                }
            case 3:
                line("    %s", set_rp(p, pfx, fmt("(uint16_t)(%s %s 1)", rp(p, pfx).c_str(), q ? "-" : "+")).c_str());
                next(6);
                return;
            case 4:
            case 5: {
                const char* fn = z == 4 ? "z80_inc8" : "z80_dec8";
                if (y == 6) {
                    mem_operand(pfx);
                    line("      ZR_WR8(ea, %s(c, ZR_RD8(ea))); }", fn);
                    wrote();
                    next(pfx ? 19 : 11);
                    return;
                }
                const std::string r = r8(y, pfx);
                line("    %s = %s(c, %s);", r.c_str(), fn, r.c_str());
                next(4);
                return;
            }
            case 6:
                if (y == 6) {
                    mem_operand(pfx);
                    line("      ZR_WR8(ea, 0x%02x); }", nn & 0xff);
                    wrote();
                    next(pfx ? 15 : 10);
                    return;
                }
                line("    %s = 0x%02x;", r8(y, pfx).c_str(), nn & 0xff);
                next(7);
                return;
            default: {
                static const char* ops[8] = {"z80_rlca", "z80_rrca", "z80_rla", "z80_rra", "z80_daa", "z80_cpl", "z80_scf", "z80_ccf"};
                line("    %s(c);", ops[y]);
                next(4);
                return;
            }
            }
        case 1:
            if (z == 6 && y == 6) {
                line("    c->halted = 1;");
                line("    c->pc = 0x%04x;", next_);
                leave(4 + pre_);
                return;
            }
            if (y == 6) { mem_operand(pfx); line("      ZR_WR8(ea, %s); }", r8(z, 0).c_str()); wrote(); next(pfx ? 15 : 7); return; }
            if (z == 6) { mem_operand(pfx); line("      %s = ZR_RD8(ea); }", r8(y, 0).c_str()); next(pfx ? 15 : 7); return; }
            line("    %s = %s;", r8(y, pfx).c_str(), r8(z, pfx).c_str());
            next(4);
            return;
        case 2:
            if (z == 6) { mem_operand(pfx); line("      %s(c, ZR_RD8(ea)%s); }", alu_fn(y), alu_arg(y)); next(pfx ? 15 : 7); return; }
            line("    %s(c, %s%s);", alu_fn(y), r8(z, pfx).c_str(), alu_arg(y));
            next(4);
            return;
        default:
            switch (z) {
            case 0:
                line("    if (z80_cond(c, %d)) { c->pc = z80_pop16(c); c->wz = c->pc;", y);
                leave(11 + pre_);
                line("    }");
                next(5);
                return;
            case 1:
                if (q == 0) { line("    %s", set_rp2(p, pfx, "z80_pop16(c)").c_str()); next(10); return; }
                switch (p) {
                case 0: line("    c->pc = z80_pop16(c); c->wz = c->pc;"); leave(10 + pre_); return;
                case 1:
                    line("    { t = ZR_BC; z80_set_bc(c, c->bc_); c->bc_ = t;");
                    line("      t = ZR_DE; z80_set_de(c, c->de_); c->de_ = t;");
                    line("      t = z80_hl(c); z80_set_hl(c, c->hl_); c->hl_ = t; }");
                    next(4);
                    return;
                case 2: line("    c->pc = %s;", hl(pfx).c_str()); leave(4 + pre_); return;
                default: line("    c->sp = %s;", hl(pfx).c_str()); next(6); return;
                }
            case 2:
                line("    c->wz = 0x%04x;", nn);
                line("    if (z80_cond(c, %d)) {", y);
                go(nn, 10 + pre_);
                line("    }");
                next(10);
                return;
            case 3:
                switch (y) {
                case 0: line("    c->wz = 0x%04x;", nn); go(nn, 10 + pre_); return;
                case 4:
                    line("    { t = %s; z80_ex_sp(c, &t); %s }", hl(pfx).c_str(), set_hl(pfx, "t").c_str());
                    wrote();
                    next(19);
                    return;
                case 5: line("    { t = ZR_DE; z80_set_de(c, ZR_HL); z80_set_hl(c, t); }"); next(4); return;
                case 6: line("    c->iff1 = c->iff2 = 0;"); next(4); return;
                case 7:
                    // Interrupts are looked at again after the next instruction: the
                    // dispatcher lets the interpreter run that one.
                    line("    c->iff1 = c->iff2 = 1; c->ei_shadow = 1;");
                    line("    c->pc = 0x%04x;", next_);
                    leave(4 + pre_);
                    return;
                default: next(4); return;  // CB: decoded separately
                }
            case 4:
                line("    c->wz = 0x%04x;", nn);
                line("    if (z80_cond(c, %d)) { z80_push16(c, 0x%04x);", y, next_);
                writes_ = true;
                go(nn, 17 + pre_);
                line("    }");
                next(10);
                return;
            case 5:
                if (q == 0) { line("    z80_push16(c, %s);", rp2(p, pfx).c_str()); wrote(); next(11); return; }
                line("    z80_push16(c, 0x%04x); c->wz = 0x%04x;", next_, nn);
                wrote();
                go(nn, 17 + pre_);
                return;
            case 6: line("    %s(c, 0x%02x%s);", alu_fn(y), nn & 0xff, alu_arg(y)); next(7); return;
            default:
                line("    z80_push16(c, 0x%04x); c->wz = 0x%04x;", next_, y * 8);
                wrote();
                go(std::uint16_t(y * 8), 11 + pre_);
                return;
            }
        }
    }

    // IN/OUT, as the interpreter does them. PC is past the instruction while the handler
    // runs, as there. A handler may remap memory, which the epoch check after it catches.
    void io_op() {
        const Insn& in = *in_;
        line("    c->pc = 0x%04x;", next_);
        writes_ = true;
        if (in.op == 0xdb) {
            line("    za_ = (uint16_t)(0x%02x | (c->a << 8)); c->a = z80_in8(c, za_); c->wz = (uint16_t)(za_ + 1);", in.imm & 0xff);
            next(11);
            return;
        }
        if (in.op == 0xd3) {
            line("    z80_out8(c, (uint16_t)(0x%02x | (c->a << 8)), c->a); c->wz = (uint16_t)(0x%02x | (c->a << 8));",
                 in.imm & 0xff, (in.imm + 1) & 0xff);
            next(11);
            return;
        }
        const int op = in.op2, x = op >> 6, y = (op >> 3) & 7, z = op & 7;
        if (x == 1 && z == 0) {
            line("    za_ = ZR_BC; v = z80_in8(c, za_); c->wz = (uint16_t)(za_ + 1); z80_in_flags(c, v);");
            if (y != 6) line("    %s = v;", r8(y, 0).c_str());
            next(12);
            return;
        }
        if (x == 1 && z == 1) {
            line("    z80_out8(c, ZR_BC, %s); c->wz = (uint16_t)(ZR_BC + 1);", y == 6 ? "0" : r8(y, 0).c_str());
            next(12);
            return;
        }
        // INI IND INIR INDR / OUTI OUTD OTIR OTDR
        const int step = (y & 1) ? -1 : 1;
        if (z == 2) {
            line("    v = z80_in8(c, ZR_BC); c->wz = (uint16_t)(ZR_BC + %d); ZR_WR8(ZR_HL, v);", step);
            line("    c->b = (uint8_t)(c->b - 1); z80_set_hl(c, (uint16_t)(ZR_HL + %d));", step);
            line("    z80_block_io_flags(c, v, (unsigned)v + (uint8_t)(c->c + %d));", step);
        } else {
            line("    v = ZR_RD8(ZR_HL); c->b = (uint8_t)(c->b - 1); c->wz = (uint16_t)(ZR_BC + %d);", step);
            line("    z80_out8(c, ZR_BC, v); z80_set_hl(c, (uint16_t)(ZR_HL + %d));", step);
            line("    z80_block_io_flags(c, v, (unsigned)v + c->l);");
        }
        if (y >= 6) {
            // Repeats: the next round is another I/O access, so stop in front of it.
            line("    if (c->b) { c->pc = 0x%04x; c->cycles += 21; return 2; }", in.pc);
        }
        next(16);
    }

    void cb() {
        const int op = in_->op2, x = op >> 6, y = (op >> 3) & 7, z = op & 7;
        if (z == 6) {
            line("    { ea = ZR_HL; v = ZR_RD8(ea);");
            switch (x) {
            case 0: line("      ZR_WR8(ea, z80_rot(c, %d, v)); }", y); wrote(); next(15); return;
            case 1: line("      z80_bit(c, %d, v, (uint8_t)(c->wz >> 8)); }", y); next(12); return;
            case 2: line("      ZR_WR8(ea, (uint8_t)(v & 0x%02x)); }", ~(1 << y) & 0xff); wrote(); next(15); return;
            default: line("      ZR_WR8(ea, (uint8_t)(v | 0x%02x)); }", 1 << y); wrote(); next(15); return;
            }
        }
        const std::string r = r8(z, 0);
        switch (x) {
        case 0: line("    %s = z80_rot(c, %d, %s);", r.c_str(), y, r.c_str()); break;
        case 1: line("    z80_bit(c, %d, %s, %s);", y, r.c_str(), r.c_str()); break;
        case 2: line("    %s = (uint8_t)(%s & 0x%02x);", r.c_str(), r.c_str(), ~(1 << y) & 0xff); break;
        default: line("    %s = (uint8_t)(%s | 0x%02x);", r.c_str(), r.c_str(), 1 << y); break;
        }
        next(8);
    }

    void index_cb() {
        const int op = in_->op2, x = op >> 6, y = (op >> 3) & 7, z = op & 7;
        line("    { ea = (uint16_t)(%s + %d); c->wz = ea; v = ZR_RD8(ea);",
             hl(in_->pfx).c_str(), int(in_->disp));
        switch (x) {
        case 1: line("      z80_bit(c, %d, v, (uint8_t)(ea >> 8)); (void)r; }", y); next(16); return;
        case 0: line("      r = z80_rot(c, %d, v);", y); break;
        case 2: line("      r = (uint8_t)(v & 0x%02x);", ~(1 << y) & 0xff); break;
        default: line("      r = (uint8_t)(v | 0x%02x);", 1 << y); break;
        }
        line("      ZR_WR8(ea, r);");
        if (z != 6) line("      %s = r;", r8(z, 0).c_str());
        line("    }");
        wrote();
        next(19);
    }

    void ed() {
        const int op = in_->op2, x = op >> 6, y = (op >> 3) & 7, z = op & 7, p = y >> 1, q = y & 1;
        if (x == 1) {
            switch (z) {
            case 2:
                line("    z80_set_hl(c, z80_%s16(c, ZR_HL, %s));", q ? "adc" : "sbc", rp(p, 0).c_str());
                next(15);
                return;
            case 3:
                if (q) line("    %s", set_rp(p, 0, fmt("z80_rd16(c, 0x%04x)", in_->imm)).c_str());
                else { line("    z80_wr16(c, 0x%04x, %s);", in_->imm, rp(p, 0).c_str()); wrote(); }
                line("    c->wz = 0x%04x;", std::uint16_t(in_->imm + 1));
                next(20);
                return;
            case 4: line("    z80_neg(c);"); next(8); return;
            case 5: line("    c->pc = z80_pop16(c); c->wz = c->pc; c->iff1 = c->iff2;"); leave(14); return;
            case 6: {
                static const int modes[8] = {0, 0, 1, 2, 0, 0, 1, 2};
                line("    c->im = %d;", modes[y]);
                next(8);
                return;
            }
            case 7:
                switch (y) {
                case 0: line("    c->i = c->a;"); next(9); return;
                case 1: line("    c->r = c->a;"); next(9); return;
                case 2: line("    z80_ld_a_ir(c, c->i);"); next(9); return;
                case 3: line("    z80_ld_a_ir(c, c->r);"); next(9); return;
                case 4: line("    z80_rrd(c);"); wrote(); next(18); return;
                case 5: line("    z80_rld(c);"); wrote(); next(18); return;
                default: next(8); return;
                }
            default: next(8); return;  // IN/OUT (C) are I/O and never get here
            }
        }
        if (x == 2 && z <= 1 && y >= 4) {
            const int step = (y & 1) ? -1 : 1;
            const bool repeat = y >= 6;
            const char* fn = z == 0 ? "z80_ldx" : "z80_cpx";
            if (z == 0) wrote();
            if (repeat) {
                line("    if (%s(c, %d)) { c->wz = 0x%04x;", fn, step, std::uint16_t(in_->pc + 1));
                go(in_->pc, 21);
                line("    }");
            } else {
                line("    %s(c, %d);", fn, step);
            }
            next(16);
            return;
        }
        next(8);  // undefined ED opcodes are 8 T-state NOPs
    }

    const CodeUnit& u_;
    std::string& out_;
    std::map<std::uint16_t, int> index_;
    const Insn* in_ = nullptr;
    std::uint16_t next_ = 0;
    int pre_ = 0;
    int cur_ = 0;
    bool writes_ = false;
    bool straight_ = false;
    bool fallthrough_ = false;
    int cycles_ = 0;
};

} // namespace

const char* translate_prelude() {
    return R"(
#define ZR_BC ((uint16_t)(c->b << 8 | c->c))
#define ZR_DE ((uint16_t)(c->d << 8 | c->e))
#define ZR_HL ((uint16_t)(c->h << 8 | c->l))
#define ZR_IX ((uint16_t)(c->ixh << 8 | c->ixl))
#define ZR_IY ((uint16_t)(c->iyh << 8 | c->iyl))
#define ZR_AF ((uint16_t)(c->a << 8 | c->f))
#define ZR_INC_R(n) (c->r = (uint8_t)((c->r & 0x80) | ((c->r + (n)) & 0x7f)))
#define ZR_RD8(a) ((zp_ = bus->rd[(uint16_t)(a) >> 8]) != 0 ? zp_[(a) & 0xff] : bus->read(bus->ctx, (uint16_t)(a)))
#define ZR_WR8(a, v) do { za_ = (uint16_t)(a); zv_ = (uint8_t)(v); \
    zw_ = bus->wr[za_ >> 8]; \
    if (zw_) zw_[za_ & 0xff] = zv_; else { bus->epoch++; bus->write(bus->ctx, za_, zv_); } } while (0)
)";
}

std::string translate_unit(const CodeUnit& unit, const std::string& name) {
    const std::size_t n = unit.insns.size();
    std::string body;
    body.reserve(n * 160);
    std::vector<char> straight(n);
    std::vector<int> cycles(n);
    Emitter e(unit, body);
    for (std::size_t i = 0; i < n; ++i) {
        e.insn(unit.insns[i], int(i));
        straight[i] = e.straight();
        cycles[i] = e.cycles();
    }
    // Before a straight run i..j, one check covers it: the interpreter would run each
    // of them while the cycle count before it is below the target, and the count before
    // the last one is the highest.
    std::vector<int> run(n + 1, 0);
    // An I/O instruction ends the run without needing a check: the CPU stops in front of
    // it either way.
    for (std::size_t i = n; i-- > 0;)
        run[i] = !straight[i] ? 0 : (i + 1 < n && unit.insns[i + 1].io) ? 0 : cycles[i] + run[i + 1];

    std::string out;
    out.reserve(body.size() + n * 120);
    out += fmt("int %s(z80_regs* c, uint32_t entry, uint64_t target, int io) {\n", name.c_str());
    // Temporaries live at function scope: TinyCC gives every block its own stack slots,
    // and on Windows a frame over 4 KB would need a stack probe from its runtime library.
    out += "    z80_bus* const bus = c->bus;\n    const uint32_t hw = bus->epoch;\n";
    out += "    const uint8_t* zp_; uint8_t* zw_; uint16_t za_, ea, t; uint8_t zv_, v, r;\n";
    out += "    (void)zp_; (void)zw_; (void)za_; (void)ea; (void)t; (void)zv_; (void)v; (void)r;\n";
    // Entry through a table of label addresses: one indexed jump, where a switch over
    // thousands of cases would be a binary search.
    out += "    static void* const entries[] = {";
    for (std::size_t i = 0; i < n; ++i) out += fmt("%s&&L%zu", i == 0 ? "\n        " : i % 16 ? ", " : ",\n        ", i);
    out += "\n    };\n";
    out += fmt("    if (entry >= %zuu) return 3;\n    goto *entries[entry];\n", n);
    out += body;
    out += "    return 0;\n";
    // Checked entries. When the run does not fit before the target, the interpreter takes
    // its first instruction (or nothing, once the target is reached).
    for (std::size_t i = 0; i < n; ++i) {
        const Insn& in = unit.insns[i];
        if (in.odd || in.io) { out += fmt("L%zu: goto N%zu;\n", i, i); continue; }
        out += fmt("L%zu: if (c->cycles + %d >= target) { c->pc = 0x%04x; return c->cycles >= target ? 0 : 1; } goto N%zu;\n",
                   i, run[i], in.pc, i);
    }
    out += "}\n";
    return out;
}

} // namespace offroad::recomp
