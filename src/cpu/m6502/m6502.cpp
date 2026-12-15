#include "cpu/m6502/m6502.h"

namespace offroad::m6502 {

namespace {

// Addressing modes. The opcode map is regular enough for these to be worked out, but a table
// says it plainly.
using enum Mode;

constexpr Mode kModes[256] = {
    // x0    x1    x2    x3    x4    x5    x6    x7    x8    x9    xA    xB    xC    xD    xE    xF
    kImm, kIzx, kImp, kIzx, kZp,  kZp,  kZp,  kZp,  kImp, kImm, kAcc, kImm, kAbs, kAbs, kAbs, kAbs,  // 0x
    kRel, kIzy, kImp, kIzy, kZpx, kZpx, kZpx, kZpx, kImp, kAby, kImp, kAby, kAbx, kAbx, kAbx, kAbx,  // 1x
    kJsr, kIzx, kImp, kIzx, kZp,  kZp,  kZp,  kZp,  kImp, kImm, kAcc, kImm, kAbs, kAbs, kAbs, kAbs,  // 2x
    kRel, kIzy, kImp, kIzy, kZpx, kZpx, kZpx, kZpx, kImp, kAby, kImp, kAby, kAbx, kAbx, kAbx, kAbx,  // 3x
    kImp, kIzx, kImp, kIzx, kZp,  kZp,  kZp,  kZp,  kImp, kImm, kAcc, kImm, kAbs, kAbs, kAbs, kAbs,  // 4x
    kRel, kIzy, kImp, kIzy, kZpx, kZpx, kZpx, kZpx, kImp, kAby, kImp, kAby, kAbx, kAbx, kAbx, kAbx,  // 5x
    kImp, kIzx, kImp, kIzx, kZp,  kZp,  kZp,  kZp,  kImp, kImm, kAcc, kImm, kInd, kAbs, kAbs, kAbs,  // 6x
    kRel, kIzy, kImp, kIzy, kZpx, kZpx, kZpx, kZpx, kImp, kAby, kImp, kAby, kAbx, kAbx, kAbx, kAbx,  // 7x
    kImm, kIzx, kImm, kIzx, kZp,  kZp,  kZp,  kZp,  kImp, kImm, kImp, kImm, kAbs, kAbs, kAbs, kAbs,  // 8x
    kRel, kIzy, kImp, kIzy, kZpx, kZpx, kZpy, kZpy, kImp, kAby, kImp, kAby, kAbx, kAbx, kAby, kAby,  // 9x
    kImm, kIzx, kImm, kIzx, kZp,  kZp,  kZp,  kZp,  kImp, kImm, kImp, kImm, kAbs, kAbs, kAbs, kAbs,  // Ax
    kRel, kIzy, kImp, kIzy, kZpx, kZpx, kZpy, kZpy, kImp, kAby, kImp, kAby, kAbx, kAbx, kAby, kAby,  // Bx
    kImm, kIzx, kImm, kIzx, kZp,  kZp,  kZp,  kZp,  kImp, kImm, kImp, kImm, kAbs, kAbs, kAbs, kAbs,  // Cx
    kRel, kIzy, kImp, kIzy, kZpx, kZpx, kZpx, kZpx, kImp, kAby, kImp, kAby, kAbx, kAbx, kAbx, kAbx,  // Dx
    kImm, kIzx, kImm, kIzx, kZp,  kZp,  kZp,  kZp,  kImp, kImm, kImp, kImm, kAbs, kAbs, kAbs, kAbs,  // Ex
    kRel, kIzy, kImp, kIzy, kZpx, kZpx, kZpx, kZpx, kImp, kAby, kImp, kAby, kAbx, kAbx, kAbx, kAbx,  // Fx
};

constexpr char kNames[] =
    "BRKORAKILSLONOPORAASLSLOPHPORAASLANCNOPORAASLSLO"
    "BPLORAKILSLONOPORAASLSLOCLCORANOPSLONOPORAASLSLO"
    "JSRANDKILRLABITANDROLRLAPLPANDROLANCBITANDROLRLA"
    "BMIANDKILRLANOPANDROLRLASECANDNOPRLANOPANDROLRLA"
    "RTIEORKILSRENOPEORLSRSREPHAEORLSRALRJMPEORLSRSRE"
    "BVCEORKILSRENOPEORLSRSRECLIEORNOPSRENOPEORLSRSRE"
    "RTSADCKILRRANOPADCRORRRAPLAADCRORARRJMPADCRORRRA"
    "BVSADCKILRRANOPADCRORRRASEIADCNOPRRANOPADCRORRRA"
    "NOPSTANOPSAXSTYSTASTXSAXDEYNOPTXAXAASTYSTASTXSAX"
    "BCCSTAKILSHASTYSTASTXSAXTYASTATXSTASSHYSTASHXSHA"
    "LDYLDALDXLAXLDYLDALDXLAXTAYLDATAXLXALDYLDALDXLAX"
    "BCSLDAKILLAXLDYLDALDXLAXCLVLDATSXLASLDYLDALDXLAX"
    "CPYCMPNOPDCPCPYCMPDECDCPINYCMPDEXSBXCPYCMPDECDCP"
    "BNECMPKILDCPNOPCMPDECDCPCLDCMPNOPDCPNOPCMPDECDCP"
    "CPXSBCNOPISCCPXSBCINCISCINXSBCNOPSBCCPXSBCINCISC"
    "BEQSBCKILISCNOPSBCINCISCSEDSBCNOPISCNOPSBCINCISC";
static_assert(sizeof kNames == 256 * 3 + 1);

} // namespace

Mode addressing_mode(std::uint8_t op) { return kModes[op]; }

int instruction_length(std::uint8_t op) {
    switch (kModes[op]) {
        case kImp: case kAcc: return 1;
        case kAbs: case kAbx: case kAby: case kInd: case kJsr: return 3;
        default: return 2;
    }
}

const char* mnemonic(std::uint8_t op) {
    static thread_local char name[4];
    for (int i = 0; i < 3; ++i) name[i] = kNames[op * 3 + i];
    name[3] = 0;
    return name;
}

void Cpu::reset() {
    m65_idle(this);
    m65_idle(this);
    for (int i = 0; i < 3; ++i) {
        (void)m65_rd(this, std::uint16_t(0x100 | s));
        --s;
    }
    p |= M65_I | M65_U;
    const std::uint8_t lo = m65_rd(this, 0xfffc);
    pc = std::uint16_t(lo | m65_rd(this, 0xfffd) << 8);
    jammed = nmi_pending = poll = poll_before = 0;
}

void Cpu::step() {
    if (jammed) {
        m65_idle(this);
        return;
    }
    if (poll_before) {
        m65_idle(this);
        m65_idle(this);
        m65_interrupt(this, 0);
        return;
    }
    execute(m65_fetch(this));
    ++instructions;
}

void Cpu::execute(std::uint8_t op) {
    const Mode mode = kModes[op];
    // The operand's effective address. `always`: stores and read-modify-writes take the extra
    // cycle of an indexed address whether or not it crosses a page.
    auto address = [&](bool always) -> std::uint16_t {
        switch (mode) {
            case kImm: return pc++;
            case kZp: return m65_fetch(this);
            case kZpx: return m65_ea_zpi(this, m65_fetch(this), x);
            case kZpy: return m65_ea_zpi(this, m65_fetch(this), y);
            case kAbs: return m65_fetch16(this);
            case kAbx: return m65_ea_index(this, m65_fetch16(this), x, always);
            case kAby: return m65_ea_index(this, m65_fetch16(this), y, always);
            case kIzx: return m65_ea_izx(this, m65_fetch(this));
            case kIzy: return m65_ea_izy(this, m65_fetch(this), always);
            default: return 0;
        }
    };
    auto load = [&] { return m65_rd(this, address(false)); };
    auto store = [&](std::uint8_t v) { m65_wr(this, address(true), v); };
    auto modify = [&](std::uint8_t (*f)(m6502_regs*, std::uint8_t)) {
        if (mode == kAcc) {
            m65_idle(this);
            a = f(this, a);
            return;
        }
        m65_modify(this, address(true), f);
    };
    auto branch = [&](bool taken) { m65_branch(this, m65_fetch(this), taken); };

    switch (op) {
    // Loads, stores and transfers
    case 0xa9: case 0xa5: case 0xb5: case 0xad: case 0xbd: case 0xb9: case 0xa1: case 0xb1: m65_lda(this, load()); break;
    case 0xa2: case 0xa6: case 0xb6: case 0xae: case 0xbe: m65_ldx(this, load()); break;
    case 0xa0: case 0xa4: case 0xb4: case 0xac: case 0xbc: m65_ldy(this, load()); break;
    case 0x85: case 0x95: case 0x8d: case 0x9d: case 0x99: case 0x81: case 0x91: store(a); break;
    case 0x86: case 0x96: case 0x8e: store(x); break;
    case 0x84: case 0x94: case 0x8c: store(y); break;
    case 0xaa: m65_idle(this); m65_ldx(this, a); break;
    case 0xa8: m65_idle(this); m65_ldy(this, a); break;
    case 0x8a: m65_idle(this); m65_lda(this, x); break;
    case 0x98: m65_idle(this); m65_lda(this, y); break;
    case 0xba: m65_idle(this); m65_ldx(this, s); break;
    case 0x9a: m65_idle(this); s = x; break;

    // Arithmetic and logic
    case 0x09: case 0x05: case 0x15: case 0x0d: case 0x1d: case 0x19: case 0x01: case 0x11: m65_ora(this, load()); break;
    case 0x29: case 0x25: case 0x35: case 0x2d: case 0x3d: case 0x39: case 0x21: case 0x31: m65_and(this, load()); break;
    case 0x49: case 0x45: case 0x55: case 0x4d: case 0x5d: case 0x59: case 0x41: case 0x51: m65_eor(this, load()); break;
    case 0x69: case 0x65: case 0x75: case 0x6d: case 0x7d: case 0x79: case 0x61: case 0x71: m65_adc(this, load()); break;
    case 0xe9: case 0xe5: case 0xf5: case 0xed: case 0xfd: case 0xf9: case 0xe1: case 0xf1: case 0xeb:
        m65_sbc(this, load());
        break;
    case 0xc9: case 0xc5: case 0xd5: case 0xcd: case 0xdd: case 0xd9: case 0xc1: case 0xd1:
        m65_cmp(this, load());
        break;
    case 0xe0: case 0xe4: case 0xec: m65_cpx(this, load()); break;
    case 0xc0: case 0xc4: case 0xcc: m65_cpy(this, load()); break;
    case 0x24: case 0x2c: m65_bit(this, load()); break;
    case 0xe8: m65_idle(this); x = m65_inc(this, x); break;
    case 0xc8: m65_idle(this); y = m65_inc(this, y); break;
    case 0xca: m65_idle(this); x = m65_dec(this, x); break;
    case 0x88: m65_idle(this); y = m65_dec(this, y); break;

    // Read-modify-write
    case 0x0a: case 0x06: case 0x16: case 0x0e: case 0x1e: modify(m65_asl); break;
    case 0x4a: case 0x46: case 0x56: case 0x4e: case 0x5e: modify(m65_lsr); break;
    case 0x2a: case 0x26: case 0x36: case 0x2e: case 0x3e: modify(m65_rol); break;
    case 0x6a: case 0x66: case 0x76: case 0x6e: case 0x7e: modify(m65_ror); break;
    case 0xe6: case 0xf6: case 0xee: case 0xfe: modify(m65_inc); break;
    case 0xc6: case 0xd6: case 0xce: case 0xde: modify(m65_dec); break;

    // Branches, jumps, the stack and flags
    case 0x10: branch(!(p & M65_N)); break;
    case 0x30: branch(p & M65_N); break;
    case 0x50: branch(!(p & M65_V)); break;
    case 0x70: branch(p & M65_V); break;
    case 0x90: branch(!(p & M65_C)); break;
    case 0xb0: branch(p & M65_C); break;
    case 0xd0: branch(!(p & M65_Z)); break;
    case 0xf0: branch(p & M65_Z); break;
    case 0x4c: pc = m65_fetch16(this); break;
    case 0x6c: m65_jmp_ind(this, m65_fetch16(this)); break;
    case 0x20: m65_jsr(this); break;
    case 0x60: m65_rts(this); break;
    case 0x40: m65_rti(this); break;
    case 0x00: (void)m65_fetch(this); m65_interrupt(this, 1); break;
    case 0x48: m65_idle(this); m65_push(this, a); break;
    case 0x08: m65_idle(this); m65_php(this); break;
    case 0x68: m65_idle(this); m65_pla(this); break;
    case 0x28: m65_idle(this); m65_plp(this); break;
    case 0x18: m65_idle(this); m65_flag(this, M65_C, 0); break;
    case 0x38: m65_idle(this); m65_flag(this, M65_C, 1); break;
    case 0x58: m65_idle(this); m65_flag(this, M65_I, 0); break;
    case 0x78: m65_idle(this); m65_flag(this, M65_I, 1); break;
    case 0xb8: m65_idle(this); m65_flag(this, M65_V, 0); break;
    case 0xd8: m65_idle(this); m65_flag(this, M65_D, 0); break;
    case 0xf8: m65_idle(this); m65_flag(this, M65_D, 1); break;

    // Undocumented: no operations, with the reads of their addressing modes
    case 0xea: case 0x1a: case 0x3a: case 0x5a: case 0x7a: case 0xda: case 0xfa: m65_idle(this); break;
    case 0x80: case 0x82: case 0x89: case 0xc2: case 0xe2: case 0x04: case 0x44: case 0x64: case 0x14: case 0x34:
    case 0x54: case 0x74: case 0xd4: case 0xf4: case 0x0c: case 0x1c: case 0x3c: case 0x5c: case 0x7c: case 0xdc: case 0xfc:
        (void)load();
        break;
    // Undocumented: two instructions in one
    case 0x07: case 0x17: case 0x0f: case 0x1f: case 0x1b: case 0x03: case 0x13: modify(m65_slo); break;
    case 0x27: case 0x37: case 0x2f: case 0x3f: case 0x3b: case 0x23: case 0x33: modify(m65_rla); break;
    case 0x47: case 0x57: case 0x4f: case 0x5f: case 0x5b: case 0x43: case 0x53: modify(m65_sre); break;
    case 0x67: case 0x77: case 0x6f: case 0x7f: case 0x7b: case 0x63: case 0x73: modify(m65_rra); break;
    case 0xc7: case 0xd7: case 0xcf: case 0xdf: case 0xdb: case 0xc3: case 0xd3: modify(m65_dcp); break;
    case 0xe7: case 0xf7: case 0xef: case 0xff: case 0xfb: case 0xe3: case 0xf3: modify(m65_isc); break;
    case 0x87: case 0x97: case 0x8f: case 0x83: store(std::uint8_t(a & x)); break;
    case 0xa7: case 0xb7: case 0xaf: case 0xbf: case 0xa3: case 0xb3: m65_lax(this, load()); break;
    // Undocumented: the rest
    case 0x0b: case 0x2b: m65_anc(this, load()); break;
    case 0x4b: m65_alr(this, load()); break;
    case 0x6b: m65_arr(this, load()); break;
    case 0xcb: m65_sbx(this, load()); break;
    case 0x8b: m65_xaa(this, load()); break;
    case 0xab: m65_lxa(this, load()); break;
    case 0xbb: m65_las(this, load()); break;
    case 0x9f: m65_store_high(this, std::uint8_t(a & x), m65_fetch16(this), y); break;          // SHA
    case 0x93: m65_store_high(this, std::uint8_t(a & x), m65_zp_word(this, m65_fetch(this)), y); break;
    case 0x9e: m65_store_high(this, x, m65_fetch16(this), y); break;                            // SHX
    case 0x9c: m65_store_high(this, y, m65_fetch16(this), x); break;                            // SHY
    case 0x9b: s = a & x; m65_store_high(this, s, m65_fetch16(this), y); break;                 // TAS
    default: jammed = 1; m65_idle(this); break;  // KIL
    }
}

} // namespace offroad::m6502
