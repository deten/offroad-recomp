#include "recomp/w65816_translate.h"

#include <cstdarg>
#include <cstdio>
#include <map>

#include "cpu/w65816/w65816.h"

namespace offroad::recomp::w65 {

namespace {

std::string fmt(const char* f, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}

// Mirrors Cpu::execute() in w65816.cpp, case by case, with mw and xw (16-bit accumulator,
// 16-bit index registers) known and the operand bytes known: the code fetches become one
// W65R_FETCH (their time and the open bus), and the operands constants. Byte i of the
// instruction is a literal from `bytes`, or k[i] read at run time when `bytes` is null.
// The function-scope temporaries are ea, t, u, lo and b.
class Body {
public:
    Body(std::uint8_t op, Mode mode, const std::uint8_t* bytes)
        : op_(op), mode_(mode), mw_(!m8(mode)), xw_(!x8(mode)), bytes_(bytes) {}

    std::string text() {
        const int len = w65816_length(op_, mode_);
        // Code fetches: all at the start, but for the two whose pushes come between them
        // and WDM, which skips its second byte without reading it.
        if (op_ == 0xfc) fetch(2, 1);
        else if (op_ == 0x22) fetch(3, 2);
        else if (op_ == 0x42) fetch(1, 0);
        else fetch(len, len - 1);
        if (!accumulator_group()) other();
        return out_;
    }

private:
    static int w65816_length(std::uint8_t op, Mode m);
    template <typename... A> void line(const char* f, A... a) { out_ += "    " + fmt(f, a...) + "\n"; }

    // Operand bytes and words as C expressions.
    std::string kb(int i) const {
        if (i == 0) return fmt("0x%02x", op_);
        return bytes_ ? fmt("0x%02x", bytes_[i]) : fmt("k[%d]", i);
    }
    std::string kw(int i) const {
        return bytes_ ? fmt("0x%04x", bytes_[i] | bytes_[i + 1] << 8) : fmt("(uint16_t)(k[%d] | k[%d] << 8)", i, i + 1);
    }
    std::string kl(int i) const {
        return bytes_ ? fmt("0x%06xu", bytes_[i] | bytes_[i + 1] << 8 | bytes_[i + 2] << 16)
                      : fmt("((uint32_t)k[%d] | (uint32_t)k[%d] << 8 | (uint32_t)k[%d] << 16)", i, i + 1, i + 2);
    }
    std::string imm_m() const { return mw_ ? kw(1) : kb(1); }
    std::string imm_x() const { return xw_ ? kw(1) : kb(1); }
    void fetch(int n, int last) { line("W65R_FETCH(%d, %s);", n, kb(last).c_str()); }

    // Addressing modes, as w65_am_* without their fetches.
    std::string dp() const { return "w65r_dp(r, " + kb(1) + ")"; }
    std::string dpx() const { return "w65r_dpx(r, " + kb(1) + ")"; }
    std::string dpy() const { return "w65r_dpy(r, " + kb(1) + ")"; }
    std::string abs_() const { return "((uint32_t)r->db << 16 | " + kw(1) + ")"; }
    std::string absi(const char* index, int write) const {
        return fmt("w65r_absi(r, %s, r->%s, %d)", kw(1).c_str(), index, write || xw_ ? 1 : 0);
    }

    int mw() const { return mw_ ? 1 : 0; }
    int xw() const { return xw_ ? 1 : 0; }

    void alu(int group, const std::string& v) {
        switch (group) {
            case 0: line("w65_ora(r, %s);", v.c_str()); break;
            case 1: line("w65_and(r, %s);", v.c_str()); break;
            case 2: line("w65_eor(r, %s);", v.c_str()); break;
            case 3: line("w65_adc(r, %s);", v.c_str()); break;
            case 5: line("w65_lda(r, %s);", v.c_str()); break;
            case 6: line("w65_compare(r, r->a, %s, %d);", v.c_str(), mw()); break;
            case 7: line("w65_sbc(r, %s);", v.c_str()); break;
            default: break;
        }
    }

    bool accumulator_group() {
        const int op = op_;
        if (!(((op & 1) && (op & 0x0f) != 0x0b) || (op & 0x1f) == 0x12)) return false;
        const int group = op >> 5;
        if (op == 0x89) {
            line("w65_bit(r, %s, 1);", imm_m().c_str());
            return true;
        }
        const int store = group == 4;
        std::string ea;
        switch (op & 0x1f) {
            case 0x01: ea = "w65r_dpxind(r, " + kb(1) + ")"; break;
            case 0x03: ea = "w65r_sr(r, " + kb(1) + ")"; break;
            case 0x05: ea = dp(); break;
            case 0x07: ea = "w65r_dplong(r, " + kb(1) + ")"; break;
            case 0x09: alu(group, imm_m()); return true;
            case 0x0d: ea = abs_(); break;
            case 0x0f: ea = kl(1); break;
            case 0x11: ea = fmt("w65r_dpindy(r, %s, %d)", kb(1).c_str(), store || xw_ ? 1 : 0); break;
            case 0x12: ea = "w65r_dpind(r, " + kb(1) + ")"; break;
            case 0x13: ea = "w65r_sriy(r, " + kb(1) + ")"; break;
            case 0x15: ea = dpx(); break;
            case 0x17: ea = "((w65r_dplong(r, " + kb(1) + ") + r->y) & 0xffffffu)"; break;
            case 0x19: ea = absi("y", store); break;
            case 0x1d: ea = absi("x", store); break;
            case 0x1f: ea = "((" + kl(1) + " + r->x) & 0xffffffu)"; break;
            default: return true;
        }
        line("ea = %s;", ea.c_str());
        if (store) line("w65_write_w(r, ea, w65_acc(r), %d);", mw());
        else alu(group, fmt("w65_read_w(r, ea, %d)", mw()));
        return true;
    }

    void rmw(const std::string& am, const char* fn) { line("w65_rmw(r, %s, %s);", am.c_str(), fn); }
    void rmw_acc(const char* fn) {
        line("w65_io(r);");
        line("w65_set_acc(r, %s(r, w65_acc(r), %d));", fn, mw());
    }
    void load_index(const char* reg, const std::string& am) {
        line("t = w65_read_w(r, %s, %d);", am.c_str(), xw());
        line("r->%s = t;", reg);
        line("w65_nz(r, t, %d);", xw());
    }
    void load_index_imm(const char* reg) {
        line("t = %s;", imm_x().c_str());
        line("r->%s = t;", reg);
        line("w65_nz(r, t, %d);", xw());
    }
    void transfer_x(const char* dst, const char* v) {
        line("w65_io(r);");
        line("w65_set_index(r, &r->%s, %s);", dst, v);
        line("w65_nz(r, r->%s, %d);", dst, xw());
    }
    void implied() { line("w65_io(r);"); }
    void step_index(const char* reg, const char* sign) {
        implied();
        line("w65_set_index(r, &r->%s, (uint16_t)(r->%s %s 1u));", reg, reg, sign);
        line("w65_nz(r, r->%s, %d);", reg, xw());
    }
    // w65_branch after its fetch: the extra cycle for crossing a page is emulation mode's.
    void branch(const char* cond) {
        line("if (%s) {", cond);
        line("    t = (uint16_t)(r->pc + (int8_t)%s);", kb(1).c_str());
        line("    w65_io(r);");
        if (mode_ == kEmulation) line("    if ((t ^ r->pc) & 0xff00u) w65_io(r);");
        line("    r->pc = t;");
        line("}");
    }
    void read_w(const char* fn_and_reg, const std::string& am, int wide) {
        line(fn_and_reg, am.c_str(), wide, wide);
    }

    void other() {
        switch (op_) {
            // --- read-modify-write -------------------------------------------------------
            case 0x06: rmw(dp(), "w65_asl"); break;
            case 0x0e: rmw(abs_(), "w65_asl"); break;
            case 0x16: rmw(dpx(), "w65_asl"); break;
            case 0x1e: rmw(absi("x", 1), "w65_asl"); break;
            case 0x0a: rmw_acc("w65_asl"); break;
            case 0x26: rmw(dp(), "w65_rol"); break;
            case 0x2e: rmw(abs_(), "w65_rol"); break;
            case 0x36: rmw(dpx(), "w65_rol"); break;
            case 0x3e: rmw(absi("x", 1), "w65_rol"); break;
            case 0x2a: rmw_acc("w65_rol"); break;
            case 0x46: rmw(dp(), "w65_lsr"); break;
            case 0x4e: rmw(abs_(), "w65_lsr"); break;
            case 0x56: rmw(dpx(), "w65_lsr"); break;
            case 0x5e: rmw(absi("x", 1), "w65_lsr"); break;
            case 0x4a: rmw_acc("w65_lsr"); break;
            case 0x66: rmw(dp(), "w65_ror"); break;
            case 0x6e: rmw(abs_(), "w65_ror"); break;
            case 0x76: rmw(dpx(), "w65_ror"); break;
            case 0x7e: rmw(absi("x", 1), "w65_ror"); break;
            case 0x6a: rmw_acc("w65_ror"); break;
            case 0xc6: rmw(dp(), "w65_dec"); break;
            case 0xce: rmw(abs_(), "w65_dec"); break;
            case 0xd6: rmw(dpx(), "w65_dec"); break;
            case 0xde: rmw(absi("x", 1), "w65_dec"); break;
            case 0x3a: rmw_acc("w65_dec"); break;
            case 0xe6: rmw(dp(), "w65_inc"); break;
            case 0xee: rmw(abs_(), "w65_inc"); break;
            case 0xf6: rmw(dpx(), "w65_inc"); break;
            case 0xfe: rmw(absi("x", 1), "w65_inc"); break;
            case 0x1a: rmw_acc("w65_inc"); break;
            case 0x04: rmw(dp(), "w65_tsb"); break;
            case 0x0c: rmw(abs_(), "w65_tsb"); break;
            case 0x14: rmw(dp(), "w65_trb"); break;
            case 0x1c: rmw(abs_(), "w65_trb"); break;

            // --- BIT ---------------------------------------------------------------------
            case 0x24: line("w65_bit(r, w65_read_w(r, %s, %d), 0);", dp().c_str(), mw()); break;
            case 0x2c: line("w65_bit(r, w65_read_w(r, %s, %d), 0);", abs_().c_str(), mw()); break;
            case 0x34: line("w65_bit(r, w65_read_w(r, %s, %d), 0);", dpx().c_str(), mw()); break;
            case 0x3c: line("w65_bit(r, w65_read_w(r, %s, %d), 0);", absi("x", 0).c_str(), mw()); break;

            // --- index registers and STZ -------------------------------------------------
            case 0xa2: load_index_imm("x"); break;
            case 0xa6: load_index("x", dp()); break;
            case 0xae: load_index("x", abs_()); break;
            case 0xb6: load_index("x", dpy()); break;
            case 0xbe: load_index("x", absi("y", 0)); break;
            case 0xa0: load_index_imm("y"); break;
            case 0xa4: load_index("y", dp()); break;
            case 0xac: load_index("y", abs_()); break;
            case 0xb4: load_index("y", dpx()); break;
            case 0xbc: load_index("y", absi("x", 0)); break;
            case 0x86: line("w65_write_w(r, %s, r->x, %d);", dp().c_str(), xw()); break;
            case 0x8e: line("w65_write_w(r, %s, r->x, %d);", abs_().c_str(), xw()); break;
            case 0x96: line("w65_write_w(r, %s, r->x, %d);", dpy().c_str(), xw()); break;
            case 0x84: line("w65_write_w(r, %s, r->y, %d);", dp().c_str(), xw()); break;
            case 0x8c: line("w65_write_w(r, %s, r->y, %d);", abs_().c_str(), xw()); break;
            case 0x94: line("w65_write_w(r, %s, r->y, %d);", dpx().c_str(), xw()); break;
            case 0x64: line("w65_write_w(r, %s, 0, %d);", dp().c_str(), mw()); break;
            case 0x74: line("w65_write_w(r, %s, 0, %d);", dpx().c_str(), mw()); break;
            case 0x9c: line("w65_write_w(r, %s, 0, %d);", abs_().c_str(), mw()); break;
            case 0x9e: line("w65_write_w(r, %s, 0, %d);", absi("x", 1).c_str(), mw()); break;
            case 0xe0: line("w65_compare(r, r->x, %s, %d);", imm_x().c_str(), xw()); break;
            case 0xe4: read_w("w65_compare(r, r->x, w65_read_w(r, %s, %d), %d);", dp(), xw()); break;
            case 0xec: read_w("w65_compare(r, r->x, w65_read_w(r, %s, %d), %d);", abs_(), xw()); break;
            case 0xc0: line("w65_compare(r, r->y, %s, %d);", imm_x().c_str(), xw()); break;
            case 0xc4: read_w("w65_compare(r, r->y, w65_read_w(r, %s, %d), %d);", dp(), xw()); break;
            case 0xcc: read_w("w65_compare(r, r->y, w65_read_w(r, %s, %d), %d);", abs_(), xw()); break;
            case 0xe8: step_index("x", "+"); break;
            case 0xc8: step_index("y", "+"); break;
            case 0xca: step_index("x", "-"); break;
            case 0x88: step_index("y", "-"); break;

            // --- branches ----------------------------------------------------------------
            case 0x10: branch("!(r->p & W65_N)"); break;
            case 0x30: branch("(r->p & W65_N) != 0"); break;
            case 0x50: branch("!(r->p & W65_V)"); break;
            case 0x70: branch("(r->p & W65_V) != 0"); break;
            case 0x90: branch("!(r->p & W65_C)"); break;
            case 0xb0: branch("(r->p & W65_C) != 0"); break;
            case 0xd0: branch("!(r->p & W65_Z)"); break;
            case 0xf0: branch("(r->p & W65_Z) != 0"); break;
            case 0x80: branch("1"); break;
            case 0x82:  // BRL
                line("w65_io(r);");
                line("r->pc = (uint16_t)(r->pc + %s);", kw(1).c_str());
                break;

            // --- jumps and calls ---------------------------------------------------------
            case 0x4c: line("r->pc = %s;", kw(1).c_str()); break;
            case 0x5c:  // JML long
                line("r->pb = %s;", kb(3).c_str());
                line("r->pc = %s;", kw(1).c_str());
                break;
            case 0x6c: line("r->pc = w65r_rd16_b0(r, %s);", kw(1).c_str()); break;  // JMP (abs)
            case 0x7c:  // JMP (abs,X): pointer in the program bank
                line("t = (uint16_t)(%s + r->x);", kw(1).c_str());
                line("w65_io(r);");
                line("lo = w65_rd(r, (uint32_t)r->pb << 16 | t);");
                line("r->pc = (uint16_t)(lo | (uint16_t)(w65_rd(r, (uint32_t)r->pb << 16 | (uint16_t)(t + 1u)) << 8));");
                break;
            case 0xdc:  // JML [abs]
                line("u = w65r_rd16_b0(r, %s);", kw(1).c_str());
                line("r->pb = w65_rd(r, (uint16_t)(%s + 2u));", kw(1).c_str());
                line("r->pc = u;");
                break;
            case 0x20:  // JSR abs
                line("w65_io(r);");
                line("w65_push16(r, (uint16_t)(r->pc - 1u));");
                line("r->pc = %s;", kw(1).c_str());
                break;
            case 0xfc:  // JSR (abs,X): pushes come between the operand's two bytes
                line("w65_push16_long(r, r->pc);");
                fetch(1, 2);
                line("w65_io(r);");
                line("t = (uint16_t)(%s + r->x);", kw(1).c_str());
                line("u = w65_rd(r, (uint32_t)r->pb << 16 | t);");
                line("r->pc = (uint16_t)(u | (uint16_t)(w65_rd(r, (uint32_t)r->pb << 16 | (uint16_t)(t + 1u)) << 8));");
                break;
            case 0x22:  // JSL long
                line("w65_push_long(r, r->pb);");
                line("w65_io(r);");
                fetch(1, 3);
                line("w65_push16_long(r, (uint16_t)(r->pc - 1u));");
                line("r->pb = %s;", kb(3).c_str());
                line("r->pc = %s;", kw(1).c_str());
                break;
            case 0x60:  // RTS
                line("w65_io(r);");
                line("w65_io(r);");
                line("r->pc = (uint16_t)(w65_pull16(r) + 1u);");
                line("w65_io(r);");
                break;
            case 0x6b:  // RTL
                line("w65_io(r);");
                line("w65_io(r);");
                line("r->pc = (uint16_t)(w65_pull16_long(r) + 1u);");
                line("r->pb = w65_pull_long(r);");
                break;
            case 0x40:  // RTI
                line("w65_io(r);");
                line("w65_io(r);");
                line("r->p = w65_pull(r);");
                line("w65_fix_mode(r);");
                line("r->pc = w65_pull16(r);");
                line("if (!r->e) r->pb = w65_pull(r);");
                break;
            case 0x00: line("w65_interrupt(r, r->e ? 0xfffe : 0xffe6, 1);"); break;  // BRK
            case 0x02: line("w65_interrupt(r, r->e ? 0xfff4 : 0xffe4, 1);"); break;  // COP

            // --- stack -------------------------------------------------------------------
            case 0x48: implied(); line(mw_ ? "w65_push16(r, r->a);" : "w65_push(r, (uint8_t)r->a);"); break;
            case 0xda: implied(); line(xw_ ? "w65_push16(r, r->x);" : "w65_push(r, (uint8_t)r->x);"); break;
            case 0x5a: implied(); line(xw_ ? "w65_push16(r, r->y);" : "w65_push(r, (uint8_t)r->y);"); break;
            case 0x08: implied(); line("w65_push(r, r->e ? (uint8_t)(r->p | W65_X | W65_M) : r->p);"); break;
            case 0x8b: implied(); line("w65_push(r, r->db);"); break;
            case 0x4b: implied(); line("w65_push(r, r->pb);"); break;
            case 0x0b: implied(); line("w65_push16_long(r, r->d);"); break;
            case 0x68:
                implied();
                line("w65_io(r);");
                line(mw_ ? "w65_lda(r, w65_pull16(r));" : "w65_lda(r, w65_pull(r));");
                break;
            case 0xfa:
                implied();
                line("w65_io(r);");
                line(xw_ ? "r->x = w65_pull16(r);" : "r->x = w65_pull(r);");
                line("w65_nz(r, r->x, %d);", xw());
                break;
            case 0x7a:
                implied();
                line("w65_io(r);");
                line(xw_ ? "r->y = w65_pull16(r);" : "r->y = w65_pull(r);");
                line("w65_nz(r, r->y, %d);", xw());
                break;
            case 0x28:
                implied();
                line("w65_io(r);");
                line("r->p = w65_pull(r);");
                line("w65_fix_mode(r);");
                break;
            case 0xab:
                implied();
                line("w65_io(r);");
                line("r->db = w65_pull_long(r);");
                line("w65_nz(r, r->db, 0);");
                break;
            case 0x2b:
                implied();
                line("w65_io(r);");
                line("r->d = w65_pull16_long(r);");
                line("w65_nz(r, r->d, 1);");
                break;
            case 0xf4: line("w65_push16_long(r, %s);", kw(1).c_str()); break;  // PEA
            case 0xd4:  // PEI
                line("ea = %s;", dp().c_str());
                line("lo = w65_rd(r, ea);");
                line("t = (uint16_t)(lo | (uint16_t)(w65_rd(r, w65_next(ea)) << 8));");
                line("w65_push16_long(r, t);");
                break;
            case 0x62:  // PER
                line("w65_io(r);");
                line("w65_push16_long(r, (uint16_t)(r->pc + %s));", kw(1).c_str());
                break;

            // --- transfers ---------------------------------------------------------------
            case 0xaa: transfer_x("x", "r->a"); break;
            case 0xa8: transfer_x("y", "r->a"); break;
            case 0xba: transfer_x("x", "r->s"); break;
            case 0x9b: transfer_x("y", "r->x"); break;
            case 0xbb: transfer_x("x", "r->y"); break;
            case 0x8a: implied(); line("w65_lda(r, r->x);"); break;
            case 0x98: implied(); line("w65_lda(r, r->y);"); break;
            case 0x9a: implied(); line("r->s = r->e ? (uint16_t)(0x0100u | (r->x & 0xffu)) : r->x;"); break;
            case 0x5b: implied(); line("r->d = r->a;"); line("w65_nz(r, r->d, 1);"); break;
            case 0x7b: implied(); line("r->a = r->d;"); line("w65_nz(r, r->a, 1);"); break;
            case 0x1b: implied(); line("r->s = r->e ? (uint16_t)(0x0100u | (r->a & 0xffu)) : r->a;"); break;
            case 0x3b: implied(); line("r->a = r->s;"); line("w65_nz(r, r->a, 1);"); break;
            case 0xeb:  // XBA
                line("w65_io(r);");
                line("w65_io(r);");
                line("r->a = (uint16_t)(r->a >> 8 | r->a << 8);");
                line("w65_nz(r, r->a, 0);");
                break;

            // --- flags and modes ---------------------------------------------------------
            case 0x18: implied(); line("r->p &= (uint8_t)~W65_C;"); break;
            case 0x38: implied(); line("r->p |= W65_C;"); break;
            case 0x58: implied(); line("r->p &= (uint8_t)~W65_I;"); break;
            case 0x78: implied(); line("r->p |= W65_I;"); break;
            case 0xb8: implied(); line("r->p &= (uint8_t)~W65_V;"); break;
            case 0xd8: implied(); line("r->p &= (uint8_t)~W65_D;"); break;
            case 0xf8: implied(); line("r->p |= W65_D;"); break;
            case 0xc2:  // REP
                line("w65_io(r);");
                line("r->p &= (uint8_t)~%s;", kb(1).c_str());
                line("w65_fix_mode(r);");
                break;
            case 0xe2:  // SEP
                line("w65_io(r);");
                line("r->p |= %s;", kb(1).c_str());
                line("w65_fix_mode(r);");
                break;
            case 0xfb:  // XCE
                implied();
                line("b = (uint8_t)(r->p & W65_C);");
                line("r->p = (uint8_t)((r->p & ~W65_C) | (r->e ? W65_C : 0));");
                line("r->e = b ? 1 : 0;");
                line("w65_fix_mode(r);");
                break;

            // --- block moves and the rest ------------------------------------------------
            case 0x54: line("w65r_block_move(r, %s, %s, 1);", kb(1).c_str(), kb(2).c_str()); break;
            case 0x44: line("w65r_block_move(r, %s, %s, 0);", kb(1).c_str(), kb(2).c_str()); break;
            case 0xea: implied(); break;
            case 0x42: line("w65_io(r);"); line("r->pc = (uint16_t)(r->pc + 1u);"); break;
            case 0xcb: line("w65_io(r);"); line("w65_io(r);"); line("r->waiting = 1;"); break;
            case 0xdb: line("w65_io(r);"); line("w65_io(r);"); line("r->stopped = 1;"); break;
            default: break;
        }
    }

    std::uint8_t op_;
    Mode mode_;
    bool mw_, xw_;
    const std::uint8_t* bytes_;
    std::string out_;
};

int Body::w65816_length(std::uint8_t op, Mode m) { return w65816::instruction_length(op, m8(m), x8(m)); }

} // namespace

const char* translate_prelude() {
    return R"(
static uint16_t w65r_rd16_b0(w65816_regs* r, uint16_t at) {
    uint16_t lo = w65_rd(r, at);
    return (uint16_t)(lo | (uint16_t)(w65_rd(r, (uint16_t)(at + 1u)) << 8));
}
/* The code fetches of an instruction: their time and the open bus, and PC past them. */
#define W65R_FETCH(n, last) do { \
    r->bus->fetch(r->bus->ctx, (uint32_t)r->pb << 16 | r->pc, (n), (uint8_t)(last)); \
    r->pc = (uint16_t)(r->pc + (n)); } while (0)
/* The addressing modes of w65816_sem.h, with the operand already known. */
static uint32_t w65r_dp(w65816_regs* r, uint8_t o) { w65_dp_penalty(r); return w65_dp_addr(r, o); }
static uint32_t w65r_dpx(w65816_regs* r, uint8_t o) {
    w65_dp_penalty(r);
    w65_io(r);
    return w65_dp_addr(r, (uint16_t)(o + r->x));
}
static uint32_t w65r_dpy(w65816_regs* r, uint8_t o) {
    w65_dp_penalty(r);
    w65_io(r);
    return w65_dp_addr(r, (uint16_t)(o + r->y));
}
static uint32_t w65r_dpind(w65816_regs* r, uint8_t o) {
    uint32_t at = w65r_dp(r, o);
    return ((uint32_t)r->db << 16) + w65_dp_ptr(r, at);
}
static uint32_t w65r_dpxind(w65816_regs* r, uint8_t o) {
    uint32_t at = w65r_dpx(r, o);
    return ((uint32_t)r->db << 16) + w65_dp_ptr(r, at);
}
/* always_io: a store, or 16-bit index registers; otherwise only a page crossing costs. */
static uint32_t w65r_dpindy(w65816_regs* r, uint8_t o, int always_io) {
    uint32_t at = w65r_dp(r, o);
    uint32_t base = ((uint32_t)r->db << 16) + w65_dp_ptr(r, at);
    uint32_t ea = (base + r->y) & 0xffffffu;
    if (always_io || ((base ^ ea) & 0xff00u)) w65_io(r);
    return ea;
}
static uint32_t w65r_dplong(w65816_regs* r, uint8_t o) {
    w65_dp_penalty(r);
    return w65_dp_long_ptr(r, W65_WRAP | (uint32_t)((r->d + o) & 0xffffu));
}
static uint32_t w65r_absi(w65816_regs* r, uint16_t a, uint16_t index, int always_io) {
    uint32_t base = ((uint32_t)r->db << 16) | a;
    uint32_t ea = (base + index) & 0xffffffu;
    if (always_io || ((base ^ ea) & 0xff00u)) w65_io(r);
    return ea;
}
static uint32_t w65r_sr(w65816_regs* r, uint8_t o) {
    w65_io(r);
    return W65_WRAP | (uint32_t)((r->s + o) & 0xffffu);
}
static uint32_t w65r_sriy(w65816_regs* r, uint8_t o) {
    uint32_t at = w65r_sr(r, o);
    uint16_t lo = w65_rd(r, at);
    uint16_t ptr = (uint16_t)(lo | (uint16_t)(w65_rd(r, w65_next(at)) << 8));
    w65_io(r);
    return ((((uint32_t)r->db << 16) | ptr) + r->y) & 0xffffffu;
}
/* w65_block_move after its fetches. */
static void w65r_block_move(w65816_regs* r, uint8_t dst, uint8_t src, int increment) {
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
/* Where the interpreter's loop would stop running instructions back to back: the frame is
 * over, an interrupt is due, or the CPU waits or stops. */
#define W65R_CHECK if (*stop | r->nmi_pending | (r->irq_line & !(r->p & W65_I)) | r->waiting | r->stopped) return 0
)";
}

std::string instruction_body(std::uint8_t op, Mode mode, const std::uint8_t* bytes) {
    return Body(op, mode, bytes).text();
}

std::string translate_unit(const Unit& unit, const std::uint8_t* rom, const std::string& name) {
    const std::size_t n = unit.insns.size();
    std::map<std::uint32_t, std::size_t> index;  // pc << 3 | mode
    for (std::size_t i = 0; i < n; ++i) index[std::uint32_t(unit.insns[i].pc) << 3 | unit.insns[i].mode] = i;
    auto find = [&](std::uint16_t pc, Mode m) -> long {
        auto it = index.find(std::uint32_t(pc) << 3 | m);
        return it == index.end() ? -1 : long(it->second);
    };

    std::string out;
    out.reserve(n * 200);
    out += fmt("int %s(w65816_regs* r, uint32_t entry, const uint8_t* stop) {\n", name.c_str());
    // Temporaries at function scope: TinyCC gives every block its own stack slots.
    out += "    uint32_t ea; uint16_t t, u, lo; uint8_t b;\n    (void)ea; (void)t; (void)u; (void)lo; (void)b;\n";
    out += "    static void* const entries[] = {";
    for (std::size_t i = 0; i < n; ++i) out += fmt("%s&&L%zu", i == 0 ? "\n        " : i % 16 ? ", " : ",\n        ", i);
    out += "\n    };\n";
    out += fmt("    if (entry >= %zuu) return 1;\n    goto *entries[entry];\n", n);

    for (std::size_t i = 0; i < n; ++i) {
        const Insn& in = unit.insns[i];
        out += fmt("L%zu: /* %04x m%u %02x */\n", i, in.pc, unsigned(in.mode), in.op);
        out += instruction_body(in.op, in.mode, rom + in.offset);
        // The interpreter's step() after execute(): emulation mode keeps S in page 1.
        if (in.mode == kEmulation || in.op == 0xfb) out += "    if (r->e) r->s = (uint16_t)(0x0100u | (r->s & 0xffu));\n";
        out += "    r->instructions++;\n    W65R_CHECK;\n";
        // Where control goes next. Every instruction has set PC itself (its fetches move
        // it), so a target in this unit is taken only when PC is there.
        auto go = [&](std::uint16_t pc, Mode m, bool checked) {
            const long k = find(pc, m);
            if (k < 0) return;
            if (checked) out += fmt("    if (r->pc == 0x%04x) goto L%ld;\n", pc, k);
            else if (std::size_t(k) != i + 1) out += fmt("    goto L%ld;\n", k);
            else out += "    /* falls through */\n";
        };
        const std::uint16_t next = std::uint16_t(in.pc + in.len);
        const bool next_in_bank = std::uint32_t(in.pc) + in.len <= 0xffffu;
        switch (in.flow) {
            case Flow::Next:
                if (next_in_bank && find(next, in.mode_after) >= 0) {
                    go(next, in.mode_after, false);
                    if (std::size_t(find(next, in.mode_after)) == i + 1) continue;
                }
                break;
            case Flow::Branch:
                if (in.target >= 0x8000) go(in.target, in.mode, true);
                if (next_in_bank) go(next, in.mode, true);
                break;
            case Flow::Jump:
            case Flow::Call:
                go(in.target, in.mode, true);
                break;
            case Flow::Repeat:
                go(in.pc, in.mode, true);
                if (next_in_bank) go(next, in.mode, true);
                break;
            case Flow::Leave:
                break;
        }
        out += "    return 0;\n";
    }
    out += "}\n";
    return out;
}

} // namespace offroad::recomp::w65
