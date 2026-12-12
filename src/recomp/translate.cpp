#include "recomp/translate.h"

#include <cstdarg>
#include <cstdio>
#include <map>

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

    void insn(const Insn& in, int i) {
        in_ = &in;
        next_ = std::uint16_t(in.pc + in.len);
        writes_ = false;
        line("L%d: /* %04x */", i, in.pc);
        if (in.odd) { line("    c->pc = 0x%04x; return 1;", in.pc); return; }
        if (in.io) { line("    c->pc = 0x%04x; return 2;", in.pc); return; }
        line("    if (c->cycles >= target) { c->pc = 0x%04x; return 0; }", in.pc);
        const bool two = in.pfx || in.op == 0xcb || in.op == 0xed;
        line("    z80_inc_r(c, %d);", two ? 2 : 1);
        pre_ = in.pfx ? 4 : 0;
        if (in.op == 0xcb) {
            if (in.pfx) index_cb(); else cb();
        } else if (in.op == 0xed) {
            ed();
        } else {
            main_op();
        }
    }

private:
    template <typename... A> void line(const char* f, A... a) { out_ += fmt(f, a...); out_ += '\n'; }

    // --- operands ------------------------------------------------------------------------
    std::string r8(int idx, int pfx) const {
        static const char* plain[8] = {"c->b", "c->c", "c->d", "c->e", "c->h", "c->l", "?", "c->a"};
        if (idx == 4 && pfx) return pfx == 1 ? "c->ixh" : "c->iyh";
        if (idx == 5 && pfx) return pfx == 1 ? "c->ixl" : "c->iyl";
        return plain[idx];
    }
    std::string hl(int pfx) const { return pfx == 0 ? "z80_hl(c)" : pfx == 1 ? "z80_ix(c)" : "z80_iy(c)"; }
    std::string set_hl(int pfx, const std::string& v) const {
        return std::string(pfx == 0 ? "z80_set_hl" : pfx == 1 ? "z80_set_ix" : "z80_set_iy") + "(c, " + v + ");";
    }
    std::string rp(int p, int pfx) const {
        switch (p) { case 0: return "z80_bc(c)"; case 1: return "z80_de(c)"; case 2: return hl(pfx); default: return "c->sp"; }
    }
    std::string set_rp(int p, int pfx, const std::string& v) const {
        switch (p) {
            case 0: return "z80_set_bc(c, " + v + ");";
            case 1: return "z80_set_de(c, " + v + ");";
            case 2: return set_hl(pfx, v);
            default: return "c->sp = " + v + ";";
        }
    }
    std::string rp2(int p, int pfx) const { return p == 3 ? "z80_af(c)" : rp(p, pfx); }
    std::string set_rp2(int p, int pfx, const std::string& v) const {
        return p == 3 ? "z80_set_af(c, " + v + ");" : set_rp(p, pfx, v);
    }
    // Address of (HL) / (IX+d) / (IY+d) into local `ea`; the indexed forms set WZ.
    void mem_operand(int pfx) {
        if (pfx == 0) { line("    { const uint16_t ea = z80_hl(c);"); return; }
        line("    { const uint16_t ea = (uint16_t)(%s + %d); c->wz = ea;", hl(pfx).c_str(), int(in_->disp));
    }
    std::string w(std::uint16_t v) const { return fmt("(uint16_t)0x%04x", v); }

    // --- control flow -----------------------------------------------------------------------
    void go(std::uint16_t pc, int cycles) {
        if (cycles) line("    c->cycles += %d;", cycles);
        if (writes_) line("    if (c->bus->handler_writes != hw) { c->pc = 0x%04x; return 0; }", pc);
        auto it = index_.find(pc);
        if (it != index_.end()) line("    goto L%d;", it->second);
        else line("    c->pc = 0x%04x; return 0;", pc);
    }
    void leave(int cycles) {  // c->pc already set
        line("    c->cycles += %d; return 0;", cycles);
    }
    void next(int cycles) { go(next_, cycles + pre_); }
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
                case 1: line("    { const uint16_t t = z80_af(c); z80_set_af(c, c->af_); c->af_ = t; }"); next(4); return;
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
                case 0: line("    z80_wr8(c, z80_bc(c), c->a); c->wz = (uint16_t)(((z80_bc(c) + 1) & 0xff) | (c->a << 8));"); wrote(); next(7); return;
                case 1: line("    c->a = z80_rd8(c, z80_bc(c)); c->wz = (uint16_t)(z80_bc(c) + 1);"); next(7); return;
                case 2: line("    z80_wr8(c, z80_de(c), c->a); c->wz = (uint16_t)(((z80_de(c) + 1) & 0xff) | (c->a << 8));"); wrote(); next(7); return;
                case 3: line("    c->a = z80_rd8(c, z80_de(c)); c->wz = (uint16_t)(z80_de(c) + 1);"); next(7); return;
                case 4: line("    z80_wr16(c, 0x%04x, %s); c->wz = 0x%04x;", nn, hl(pfx).c_str(), std::uint16_t(nn + 1)); wrote(); next(16); return;
                case 5: line("    %s c->wz = 0x%04x;", set_hl(pfx, fmt("z80_rd16(c, 0x%04x)", nn)).c_str(), std::uint16_t(nn + 1)); next(16); return;
                case 6: line("    z80_wr8(c, 0x%04x, c->a); c->wz = (uint16_t)(0x%02x | (c->a << 8));", nn, (nn + 1) & 0xff); wrote(); next(13); return;
                default: line("    c->a = z80_rd8(c, 0x%04x); c->wz = 0x%04x;", nn, std::uint16_t(nn + 1)); next(13); return;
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
                    line("      z80_wr8(c, ea, %s(c, z80_rd8(c, ea))); }", fn);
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
                    line("      z80_wr8(c, ea, 0x%02x); }", nn & 0xff);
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
            if (y == 6) { mem_operand(pfx); line("      z80_wr8(c, ea, %s); }", r8(z, 0).c_str()); wrote(); next(pfx ? 15 : 7); return; }
            if (z == 6) { mem_operand(pfx); line("      %s = z80_rd8(c, ea); }", r8(y, 0).c_str()); next(pfx ? 15 : 7); return; }
            line("    %s = %s;", r8(y, pfx).c_str(), r8(z, pfx).c_str());
            next(4);
            return;
        case 2:
            if (z == 6) { mem_operand(pfx); line("      z80_alu(c, %d, z80_rd8(c, ea)); }", y); next(pfx ? 15 : 7); return; }
            line("    z80_alu(c, %d, %s);", y, r8(z, pfx).c_str());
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
                    line("    { uint16_t t = z80_bc(c); z80_set_bc(c, c->bc_); c->bc_ = t;");
                    line("      t = z80_de(c); z80_set_de(c, c->de_); c->de_ = t;");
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
                    line("    { uint16_t v = %s; z80_ex_sp(c, &v); %s }", hl(pfx).c_str(), set_hl(pfx, "v").c_str());
                    wrote();
                    next(19);
                    return;
                case 5: line("    { const uint16_t t = z80_de(c); z80_set_de(c, z80_hl(c)); z80_set_hl(c, t); }"); next(4); return;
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
            case 6: line("    z80_alu(c, %d, 0x%02x);", y, nn & 0xff); next(7); return;
            default:
                line("    z80_push16(c, 0x%04x); c->wz = 0x%04x;", next_, y * 8);
                wrote();
                go(std::uint16_t(y * 8), 11 + pre_);
                return;
            }
        }
    }

    void cb() {
        const int op = in_->op2, x = op >> 6, y = (op >> 3) & 7, z = op & 7;
        if (z == 6) {
            line("    { const uint16_t ea = z80_hl(c); const uint8_t v = z80_rd8(c, ea);");
            switch (x) {
            case 0: line("      z80_wr8(c, ea, z80_rot(c, %d, v)); }", y); wrote(); next(15); return;
            case 1: line("      z80_bit(c, %d, v, (uint8_t)(c->wz >> 8)); }", y); next(12); return;
            case 2: line("      z80_wr8(c, ea, (uint8_t)(v & 0x%02x)); }", ~(1 << y) & 0xff); wrote(); next(15); return;
            default: line("      z80_wr8(c, ea, (uint8_t)(v | 0x%02x)); }", 1 << y); wrote(); next(15); return;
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
        line("    { const uint16_t ea = (uint16_t)(%s + %d); const uint8_t v = z80_rd8(c, (c->wz = ea, ea)); uint8_t r;",
             hl(in_->pfx).c_str(), int(in_->disp));
        switch (x) {
        case 1: line("      z80_bit(c, %d, v, (uint8_t)(ea >> 8)); (void)r; }", y); next(16); return;
        case 0: line("      r = z80_rot(c, %d, v);", y); break;
        case 2: line("      r = (uint8_t)(v & 0x%02x);", ~(1 << y) & 0xff); break;
        default: line("      r = (uint8_t)(v | 0x%02x);", 1 << y); break;
        }
        line("      z80_wr8(c, ea, r);");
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
                line("    z80_set_hl(c, z80_%s16(c, z80_hl(c), %s));", q ? "adc" : "sbc", rp(p, 0).c_str());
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
    bool writes_ = false;
};

} // namespace

std::string translate_unit(const CodeUnit& unit, const std::string& name) {
    std::string out;
    out.reserve(unit.insns.size() * 160);
    out += fmt("int %s(z80_regs* c, uint32_t entry, uint64_t target) {\n", name.c_str());
    out += "    const uint32_t hw = c->bus->handler_writes;\n";
    out += "    switch (entry) {\n";
    for (std::size_t i = 0; i < unit.insns.size(); ++i)
        out += fmt("    case 0x%05x: goto L%zu;\n", unsigned(unit.offset_of(unit.insns[i].pc)), i);
    out += "    default: return 3;\n    }\n";
    Emitter e(unit, out);
    for (std::size_t i = 0; i < unit.insns.size(); ++i) e.insn(unit.insns[i], int(i));
    out += "}\n";
    return out;
}

} // namespace offroad::recomp
