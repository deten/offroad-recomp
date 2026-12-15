#include "recomp/m6502_translate.h"

#include <cstdarg>
#include <cstdio>
#include <vector>

#include "cpu/m6502/m6502.h"

namespace offroad::recomp::m65 {

using m6502::Mode;

namespace {

std::string fmt(const char* f, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}

// What an instruction does with its operand, by mnemonic: the functions of m6502_sem.h that
// Cpu::execute() in m6502.cpp calls for it.
struct Named {
    const char* name;
    const char* text;
};
constexpr Named kReads[] = {  // given the value read
    {"LDA", "m65_lda"}, {"LDX", "m65_ldx"}, {"LDY", "m65_ldy"}, {"ORA", "m65_ora"}, {"AND", "m65_and"},
    {"EOR", "m65_eor"}, {"ADC", "m65_adc"}, {"SBC", "m65_sbc"}, {"CMP", "m65_cmp"}, {"CPX", "m65_cpx"},
    {"CPY", "m65_cpy"}, {"BIT", "m65_bit"}, {"LAX", "m65_lax"}, {"ANC", "m65_anc"}, {"ALR", "m65_alr"},
    {"ARR", "m65_arr"}, {"SBX", "m65_sbx"}, {"XAA", "m65_xaa"}, {"LXA", "m65_lxa"}, {"LAS", "m65_las"},
    {"NOP", "(void)"}};
constexpr Named kModifies[] = {  // the value read to the value written
    {"ASL", "m65_asl"}, {"LSR", "m65_lsr"}, {"ROL", "m65_rol"}, {"ROR", "m65_ror"}, {"INC", "m65_inc"},
    {"DEC", "m65_dec"}, {"SLO", "m65_slo"}, {"RLA", "m65_rla"}, {"SRE", "m65_sre"}, {"RRA", "m65_rra"},
    {"DCP", "m65_dcp"}, {"ISC", "m65_isc"}};
constexpr Named kStores[] = {  // the value written
    {"STA", "r->a"}, {"STX", "r->x"}, {"STY", "r->y"}, {"SAX", "(uint8_t)(r->a & r->x)"}};
constexpr Named kHighStores[] = {
    {"SHA", "(uint8_t)(r->a & r->x)"}, {"SHX", "r->x"}, {"SHY", "r->y"}, {"TAS", "r->s"}};
constexpr Named kBranches[] = {
    {"BPL", "!(r->p & M65_N)"}, {"BMI", "r->p & M65_N"}, {"BVC", "!(r->p & M65_V)"}, {"BVS", "r->p & M65_V"},
    {"BCC", "!(r->p & M65_C)"}, {"BCS", "r->p & M65_C"}, {"BNE", "!(r->p & M65_Z)"}, {"BEQ", "r->p & M65_Z"}};
constexpr Named kImplied[] = {
    {"TAX", "m65_ldx(r, r->a);"}, {"TAY", "m65_ldy(r, r->a);"}, {"TXA", "m65_lda(r, r->x);"}, {"TYA", "m65_lda(r, r->y);"},
    {"TSX", "m65_ldx(r, r->s);"}, {"TXS", "r->s = r->x;"}, {"INX", "r->x = m65_inc(r, r->x);"},
    {"INY", "r->y = m65_inc(r, r->y);"}, {"DEX", "r->x = m65_dec(r, r->x);"}, {"DEY", "r->y = m65_dec(r, r->y);"},
    {"CLC", "m65_flag(r, M65_C, 0);"}, {"SEC", "m65_flag(r, M65_C, 1);"}, {"CLI", "m65_flag(r, M65_I, 0);"},
    {"SEI", "m65_flag(r, M65_I, 1);"}, {"CLV", "m65_flag(r, M65_V, 0);"}, {"CLD", "m65_flag(r, M65_D, 0);"},
    {"SED", "m65_flag(r, M65_D, 1);"}, {"PHA", "m65_push(r, r->a);"}, {"PHP", "m65_php(r);"}, {"PLA", "m65_pla(r);"},
    {"PLP", "m65_plp(r);"}, {"NOP", ""}, {"KIL", "r->jammed = 1;"}};

template <std::size_t N> const char* look(const Named (&table)[N], const std::string& name) {
    for (const Named& n : table)
        if (name == n.name) return n.text;
    return nullptr;
}

class Body {
public:
    Body(std::uint8_t op, std::uint16_t pc, const std::uint8_t* bytes)
        : op_(op), pc_(pc), mode_(m6502::addressing_mode(op)), bytes_(bytes) {}

    std::string text() {
        const std::string name = m6502::mnemonic(op_);
        const unsigned next = unsigned(pc_) + unsigned(m6502::instruction_length(op_));
        if (mode_ == Mode::kRel) {
            fetch(2);
            line("r->pc = 0x%04x;", next);
            line("m65_branch(r, %s, %s);", byte().c_str(), look(kBranches, name));
        } else if (op_ == 0x20 || op_ == 0x60 || op_ == 0x40) {  // JSR, RTS, RTI
            fetch(1);
            line("r->pc = 0x%04x;", unsigned(pc_) + 1);
            line(op_ == 0x20 ? "m65_jsr(r);" : op_ == 0x60 ? "m65_rts(r);" : "m65_rti(r);");
        } else if (op_ == 0x00) {
            fetch(2);
            line("r->pc = 0x%04x;", next);
            line("m65_interrupt(r, 1);");
        } else if (op_ == 0x4c) {
            fetch(3);
            line("r->pc = %s;", word().c_str());
        } else if (mode_ == Mode::kInd) {
            fetch(3);
            line("m65_jmp_ind(r, %s);", word().c_str());
        } else if (mode_ == Mode::kImp) {  // these read the byte after them, too
            fetch(2);
            if (name == "KIL") line("r->pc = 0x%04x;", unsigned(pc_) + 1);
            line("%s", look(kImplied, name));
        } else if (mode_ == Mode::kAcc) {
            fetch(2);
            line("r->a = %s(r, r->a);", look(kModifies, name));
        } else if (const char* v = look(kHighStores, name)) {
            fetch(m6502::instruction_length(op_));
            if (name == "TAS") line("r->s = (uint8_t)(r->a & r->x);");
            const std::string base = mode_ == Mode::kIzy ? "m65_zp_word(r, " + byte() + ")" : word();
            line("m65_store_high(r, %s, %s, %s);", v, base.c_str(), mode_ == Mode::kAbx ? "r->x" : "r->y");
        } else {
            fetch(m6502::instruction_length(op_));
            if (const char* store = look(kStores, name)) {
                line("m65_wr(r, %s, %s);", address(1).c_str(), store);
            } else if (const char* f = look(kModifies, name)) {
                line("m65_modify(r, %s, %s);", address(1).c_str(), f);
            } else {
                const char* use = look(kReads, name);
                const std::string value = mode_ == Mode::kImm ? byte() : "m65_rd(r, " + address(0) + ")";
                if (use[0] == '(') line("(void)%s;", value.c_str());
                else line("%s(r, %s);", use, value.c_str());
            }
        }
        return out_;
    }

private:
    template <typename... A> void line(const char* f, A... a) { out_ += "    " + fmt(f, a...) + "\n"; }
    void fetch(int n) {
        line(bytes_ ? "m65_fetch_known(r, 0x%04x, %d, 0x%02x);" : "m65_fetch_known(r, 0x%04x, %d, k[%d]);", unsigned(pc_), n,
             bytes_ ? int(bytes_[n - 1]) : n - 1);
    }

    std::string byte() const { return bytes_ ? fmt("0x%02x", bytes_[1]) : "k[1]"; }
    std::string word() const { return bytes_ ? fmt("0x%04x", bytes_[1] | bytes_[2] << 8) : "(uint16_t)(k[1] | k[2] << 8)"; }
    std::string address(int always) const {
        switch (mode_) {
            case Mode::kZp: return byte();
            case Mode::kZpx: return "m65_ea_zpi(r, " + byte() + ", r->x)";
            case Mode::kZpy: return "m65_ea_zpi(r, " + byte() + ", r->y)";
            case Mode::kAbs: return word();
            case Mode::kAbx: return "m65_ea_index(r, " + word() + ", r->x, " + (always ? "1)" : "0)");
            case Mode::kAby: return "m65_ea_index(r, " + word() + ", r->y, " + (always ? "1)" : "0)");
            case Mode::kIzx: return "m65_ea_izx(r, " + byte() + ")";
            case Mode::kIzy: return "m65_ea_izy(r, " + byte() + (always ? ", 1)" : ", 0)");
            default: return "0";
        }
    }

    std::uint8_t op_;
    std::uint16_t pc_;
    Mode mode_;
    const std::uint8_t* bytes_;
    std::string out_;
};

} // namespace

bool sets_pc(std::uint8_t op) { return transfers(op) || m6502::mnemonic(op)[0] == 'K'; }

bool may_switch_bank(const std::uint8_t* bytes) {
    const std::string name = m6502::mnemonic(bytes[0]);
    if (!look(kStores, name) && !look(kModifies, name) && !look(kHighStores, name)) return false;
    const unsigned word = m6502::instruction_length(bytes[0]) > 2 ? unsigned(bytes[1] | bytes[2] << 8) : 0;
    switch (m6502::addressing_mode(bytes[0])) {
        case Mode::kAcc: case Mode::kZp: case Mode::kZpx: case Mode::kZpy: return false;
        case Mode::kAbs: return word >= 0x8000;
        case Mode::kAbx: case Mode::kAby:
            return look(kHighStores, name) != nullptr || word + 0xff >= 0x8000;
        default: return true;
    }
}

std::string instruction_body(std::uint8_t op, std::uint16_t pc, const std::uint8_t* bytes) {
    return Body(op, pc, bytes).text();
}

std::string translate_unit(const Unit& unit, const std::uint8_t* rom, const std::string& name) {
    const std::size_t n = unit.insns.size();
    std::vector<int> index(kBankSize, -1);
    for (std::size_t i = 0; i < n; ++i) index[unit.insns[i].pc & (kBankSize - 1)] = int(i);
    auto find = [&](unsigned pc) { return pc >= 0x8000 && pc <= 0xffff ? index[pc & (kBankSize - 1)] : -1; };

    std::string out;
    out.reserve(n * 200);
    out += fmt("int %s(m6502_regs* r, uint32_t entry, const uint8_t* stop, const uint32_t* bank) {\n", name.c_str());
    out += "    static void* const entries[] = {";
    for (std::size_t i = 0; i < n; ++i) out += fmt("%s&&L%zu", i == 0 ? "\n        " : i % 16 ? ", " : ",\n        ", i);
    out += "\n    };\n";
    out += fmt("    if (entry >= %zuu) return 1;\n    goto *entries[entry];\n", n);

    for (std::size_t i = 0; i < n; ++i) {
        const Insn& in = unit.insns[i];
        const std::uint8_t* bytes = rom + in.offset;
        const unsigned next = unsigned(in.pc) + in.len;
        out += fmt("L%zu: /* %04x %s */\n", i, in.pc, m6502::mnemonic(in.op));
        out += instruction_body(in.op, in.pc, bytes);
        out += "    r->instructions++;\n";
        // Where the interpreter's loop would not simply run the next instruction from here.
        std::string leave = "*stop | r->poll_before";
        if (may_switch_bank(bytes)) leave += fmt(" | (*bank != 0x%xu)", unit.base);
        if (in.flow == Flow::Next) {
            const int k = find(next);
            if (k < 0) {
                out += fmt("    r->pc = 0x%04x;\n    return 0;\n", next);
            } else {
                out += fmt("    if (%s) { r->pc = 0x%04x; return 0; }\n", leave.c_str(), next);
                if (std::size_t(k) != i + 1) out += fmt("    goto L%d;\n", k);
            }
            continue;
        }
        if (in.flow != Flow::Leave) {
            // Every one of these has set PC itself.
            out += fmt("    if (%s) return 0;\n", leave.c_str());
            const int to = find(in.target), on = find(next);
            if (in.flow == Flow::Branch) {
                if (to >= 0) out += fmt("    if (r->pc == 0x%04x) goto L%d;\n", in.target, to);
                if (on >= 0) out += fmt("    if (r->pc == 0x%04x) goto L%d;\n", next, on);
            } else if (to >= 0) {
                out += fmt("    goto L%d;\n", to);
                continue;
            }
        }
        out += "    return 0;\n";
    }
    out += "}\n";
    return out;
}

} // namespace offroad::recomp::m65
