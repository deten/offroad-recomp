#include "cpu/i186/i186.h"

#include <bit>

#include "cpu/i186/i186_internal.h"

// 80186 instruction decoder and dispatcher. Ported from MAME's i86.cpp (common_op),
// i86inline.h and i186.cpp (execute_run). Comments marked "MAME:" document behaviour kept from
// MAME on purpose even where the real chip differs, so that this core and MAME agree.

namespace offroad::i186 {

namespace {

// Cycle table indices (MAME i8086_common_cpu_device enum).
enum Timing : int {
    EXCEPTION, IRET,
    INT3, INT_IMM, INTO_NT, INTO_T,
    OVERRIDE,
    FLAG_OPS, LAHF, SAHF,
    AAA, AAS, AAM, AAD,
    DAA, DAS,
    CBW, CWD,
    HLT, LOAD_PTR, LEA, NOP, WAIT, XLAT,

    JMP_SHORT, JMP_NEAR, JMP_FAR,
    JMP_R16, JMP_M16, JMP_M32,
    CALL_NEAR, CALL_FAR,
    CALL_R16, CALL_M16, CALL_M32,
    RET_NEAR, RET_FAR, RET_NEAR_IMM, RET_FAR_IMM,
    JCC_NT, JCC_T, JCXZ_NT, JCXZ_T,
    LOOP_NT, LOOP_T, LOOPE_NT, LOOPE_T,

    IN_IMM8, IN_IMM16, IN_DX8, IN_DX16,
    OUT_IMM8, OUT_IMM16, OUT_DX8, OUT_DX16,

    MOV_RR8, MOV_RM8, MOV_MR8,
    MOV_RI8, MOV_MI8,
    MOV_RR16, MOV_RM16, MOV_MR16,
    MOV_RI16, MOV_MI16,
    MOV_AM8, MOV_AM16, MOV_MA8, MOV_MA16,
    MOV_SR, MOV_SM, MOV_RS, MOV_MS,
    XCHG_RR8, XCHG_RM8,
    XCHG_RR16, XCHG_RM16, XCHG_AR16,

    PUSH_R16, PUSH_M16, PUSH_SEG, PUSHF,
    POP_R16, POP_M16, POP_SEG, POPF,

    ALU_RR8, ALU_RM8, ALU_MR8,
    ALU_RI8, ALU_MI8, ALU_MI8_RO,
    ALU_RR16, ALU_RM16, ALU_MR16,
    ALU_RI16, ALU_MI16, ALU_MI16_RO,
    ALU_R16I8, ALU_M16I8, ALU_M16I8_RO,
    MUL_R8, MUL_R16, MUL_M8, MUL_M16,
    IMUL_R8, IMUL_R16, IMUL_M8, IMUL_M16,
    DIV_R8, DIV_R16, DIV_M8, DIV_M16,
    IDIV_R8, IDIV_R16, IDIV_M8, IDIV_M16,
    INCDEC_R8, INCDEC_R16, INCDEC_M8, INCDEC_M16,
    NEGNOT_R8, NEGNOT_R16, NEGNOT_M8, NEGNOT_M16,

    ROT_REG_1, ROT_REG_BASE, ROT_REG_BIT,
    ROT_M8_1, ROT_M8_BASE, ROT_M8_BIT,
    ROT_M16_1, ROT_M16_BASE, ROT_M16_BIT,

    CMPS8, REP_CMPS8_BASE, REP_CMPS8_COUNT,
    CMPS16, REP_CMPS16_BASE, REP_CMPS16_COUNT,
    SCAS8, REP_SCAS8_BASE, REP_SCAS8_COUNT,
    SCAS16, REP_SCAS16_BASE, REP_SCAS16_COUNT,
    LODS8, REP_LODS8_BASE, REP_LODS8_COUNT,
    LODS16, REP_LODS16_BASE, REP_LODS16_COUNT,
    STOS8, REP_STOS8_BASE, REP_STOS8_COUNT,
    STOS16, REP_STOS16_BASE, REP_STOS16_COUNT,
    MOVS8, REP_MOVS8_BASE, REP_MOVS8_COUNT,
    MOVS16, REP_MOVS16_BASE, REP_MOVS16_COUNT,

    INS8, REP_INS8_BASE, REP_INS8_COUNT,
    INS16, REP_INS16_BASE, REP_INS16_COUNT,
    OUTS8, REP_OUTS8_BASE, REP_OUTS8_COUNT,
    OUTS16, REP_OUTS16_BASE, REP_OUTS16_COUNT,
    PUSH_IMM, PUSHA, POPA,
    IMUL_RRI8, IMUL_RMI8,
    IMUL_RRI16, IMUL_RMI16,
    ENTER0, ENTER1, ENTER_BASE, ENTER_COUNT, LEAVE,
    BOUND,
    kTimingCount
};

// MAME's 80186 table (from the Intel 80186 datasheet). Effective-address time is included in
// these figures, so there is no separate EA table as on the 8086.
constexpr std::uint8_t kTiming[] = {
    45, 28,             // exception, IRET
    0, 2, 4, 3,         // INTs
    2,                  // segment overrides
    2, 2, 3,            // flag operations
    8, 7, 19, 15,       // arithmetic adjusts
    4, 4,               // decimal adjusts
    2, 4,               // sign extension
    2, 18, 6, 2, 6, 11, // misc

    14, 14, 14,         // direct JMPs
    11, 17, 26,         // indirect JMPs
    15, 23,             // direct CALLs
    13, 19, 38,         // indirect CALLs
    16, 22, 18, 25,     // returns
    4, 13, 5, 15,       // conditional JMPs
    6, 16, 6, 16,       // loops

    10, 10, 8, 8,       // port reads
    9, 9, 7, 7,         // port writes

    2, 9, 12,           // move, 8-bit
    3, 12,              // move, 8-bit immediate
    2, 9, 12,           // move, 16-bit
    4, 13,              // move, 16-bit immediate
    8, 8, 9, 9,         // move, AL/AX memory
    2, 11, 2, 11,       // move, segment registers
    4, 17,              // exchange, 8-bit
    4, 17, 3,           // exchange, 16-bit

    10, 16, 9, 9,       // pushes
    10, 20, 8, 8,       // pops

    3, 10, 10,          // ALU ops, 8-bit
    4, 16, 10,          // ALU ops, 8-bit immediate
    3, 10, 10,          // ALU ops, 16-bit
    4, 16, 10,          // ALU ops, 16-bit immediate
    4, 16, 10,          // ALU ops, 16-bit w/8-bit immediate
    26, 35, 32, 41,     // MUL
    25, 34, 31, 40,     // IMUL
    29, 38, 35, 44,     // DIV
    44, 53, 50, 59,     // IDIV
    3, 3, 15, 15,       // INC/DEC
    3, 3, 10, 10,       // NEG/NOT

    2, 5, 1,            // reg shift/rotate
    15, 17, 1,          // m8 shift/rotate
    15, 17, 1,          // m16 shift/rotate

    22, 5, 22,          // CMPS 8-bit
    22, 5, 22,          // CMPS 16-bit
    15, 5, 15,          // SCAS 8-bit
    15, 5, 15,          // SCAS 16-bit
    12, 6, 11,          // LODS 8-bit
    12, 6, 11,          // LODS 16-bit
    10, 6, 9,           // STOS 8-bit
    10, 6, 9,           // STOS 16-bit
    14, 8, 8,           // MOVS 8-bit
    14, 8, 8,           // MOVS 16-bit

    14, 8, 8,           // INS 8-bit
    14, 8, 8,           // INS 16-bit
    14, 8, 8,           // OUTS 8-bit
    14, 8, 8,           // OUTS 16-bit
    14, 68, 83,         // PUSH immediate, PUSHA/POPA
    22, 29,             // IMUL immediate 8-bit
    25, 32,             // IMUL immediate 16-bit
    15, 25, 4, 16, 8,   // ENTER/LEAVE
    33,                 // BOUND
};
static_assert(sizeof(kTiming) == kTimingCount, "80186 cycle table does not match the timing enum");

constexpr std::uint16_t kDmaStStop = 0x0002;
constexpr std::uint16_t kDmaChannelPriority = 0x0020;

struct ParityTable {
    std::uint8_t v[256];
    constexpr ParityTable() : v{} {
        for (int i = 0; i < 256; ++i) {
            int bits = 0;
            for (int b = 0; b < 8; ++b) bits += (i >> b) & 1;
            v[i] = std::uint8_t((bits & 1) ? 0 : 1);
        }
    }
};
constexpr ParityTable kParity{};

// Byte registers as offsets into the w_[] array (AL CL DL BL AH CH DH BH order of the ModRM
// encoding), independent of host byte order.
constexpr bool kLittle = std::endian::native == std::endian::little;
constexpr int AL = kLittle ? 0 : 1, AH = kLittle ? 1 : 0;
constexpr int CL = AL + 2, CH = AH + 2;
constexpr int DL = AL + 4, DH = AH + 4;
constexpr int BL = AL + 6, BH = AH + 6;
constexpr int kByteReg[8] = {AL, CL, DL, BL, AH, CH, DH, BH};

constexpr std::uint64_t kNoLimit = ~std::uint64_t(0);
constexpr std::uint64_t kMaxBudget = 1u << 30;

} // namespace

void Bus::map_read(std::uint32_t start, std::uint32_t len, const std::uint8_t* mem) {
    for (std::uint32_t off = 0; off < len; off += 0x1000) rd[((start + off) >> 12) & 0xff] = mem ? mem + off : nullptr;
}
void Bus::map_write(std::uint32_t start, std::uint32_t len, std::uint8_t* mem) {
    for (std::uint32_t off = 0; off < len; off += 0x1000) wr[((start + off) >> 12) & 0xff] = mem ? mem + off : nullptr;
}

Cpu::Cpu() { reset(); }

// MAME i8086_common_cpu_device::device_reset + i80186_cpu_device::device_reset.
// General registers keep their contents, as in MAME.
void Cpu::reset() {
    zero_val_ = 1;
    parity_val_ = 1;
    sregs_[ES] = 0;
    sregs_[CS] = 0xffff;
    sregs_[SS] = 0;
    sregs_[DS] = 0;
    ip_ = 0;
    prev_ip_ = 0;
    sign_val_ = 0;
    aux_val_ = 0;
    over_val_ = 0;
    carry_val_ = 0;
    tf_ = 0;
    if_ = 0;
    df_ = 0;
    iopl_ = 3;  // 8086 IOPL always 3
    nt_ = 1;    // 8086 NT always 1
    mf_ = 1;    // 8086 MF always 1
    // MAME keeps the INT line (m_pending_irq &= INT_IRQ). On the 80186 that line is driven only
    // by the internal interrupt controller, which is reset below, so it is dropped here.
    pending_irq_ = 0;
    no_interrupt_ = 0;
    fire_trap_ = 0;
    prefix_seg_ = 0;
    seg_prefix_ = false;
    seg_prefix_next_ = false;
    ea_ = 0;
    eo_ = 0;
    modrm_ = 0;
    dst_ = 0;
    src_ = 0;
    halt_ = false;
    periph_reset();
}

void Cpu::set_reset(bool asserted) {
    if (asserted && !reset_line_) reset();
    reset_line_ = asserted;
}

void Cpu::set_nmi(bool asserted) {
    // Don't accept an NMI edge at exactly the same time RESET is cleared.
    if (!nmi_state_ && asserted && cycles != 0 && !reset_line_) {
        pending_irq_ |= kNmiIrq;
        break_step_ = true;
    }
    nmi_state_ = asserted;
}

void Cpu::set_int_line(bool state) {
    if (state) {
        if (!(pending_irq_ & kIntIrq)) break_step_ = true;
        pending_irq_ |= kIntIrq;
    } else {
        pending_irq_ &= ~kIntIrq;
    }
}

std::uint16_t Cpu::compress_flags() const {
    return std::uint16_t((cf() ? 1 : 0) | (1 << 1) | (pf() ? 4 : 0) | (af() ? 0x10 : 0) | (zf() ? 0x40 : 0) |
                         (sf() ? 0x80 : 0) | (tf_ << 8) | (if_ << 9) | (df_ << 10) | (of() ? 0x800 : 0) |
                         (iopl_ << 12) | (nt_ << 14) | (mf_ << 15));
}

void Cpu::expand_flags(std::uint16_t f) {
    carry_val_ = f & 1;
    parity_val_ = (f & 4) ? 0 : 1;
    aux_val_ = f & 16;
    zero_val_ = (f & 64) ? 0 : 1;
    sign_val_ = (f & 128) ? -1 : 0;
    tf_ = (f & 256) ? 1 : 0;
    if_ = (f & 512) ? 1 : 0;
    df_ = (f & 1024) ? 1 : 0;
    over_val_ = f & 2048;
    iopl_ = std::uint8_t((f >> 12) & 3);
    nt_ = (f & 0x4000) ? 1 : 0;
    mf_ = (f & 0x8000) ? 1 : 0;
}

bool Cpu::pf() const { return kParity.v[parity_val_ & 0xff] != 0; }

// --- stepping ------------------------------------------------------------------------------

int Cpu::step() {
    if (next_event_ <= cycles) process_timers();

    // The budget plays the role of MAME's icount: it ends at the next timer event or at the
    // run_until target, so REP loops and idle states stop exactly there.
    in_run_ = run_target_ > cycles;
    std::uint64_t limit = in_run_ ? run_target_ : kNoLimit;
    if (next_event_ < limit) limit = next_event_;
    std::uint64_t span = limit - cycles;
    if (span > kMaxBudget) span = kMaxBudget;
    step_limit_ = limit;
    budget_ = icount_ = int(span);
    break_step_ = false;

    if (reset_line_) idle();
    else execute();

    int clocks = budget_ - icount_;
    if (clocks < 1) clocks = 1;
    cycles += std::uint64_t(clocks);
    budget_ = icount_ = 0;
    return clocks;
}

// HLT / WAIT / reset: inside run_until the rest of the budget is idled away in one step (MAME
// sets icount to 0); a bare step() idles one clock so callers driving step() themselves never
// overshoot their own target.
void Cpu::idle() {
    if (in_run_) {
        if (icount_ > 0) icount_ = 0;
    } else {
        icount_ -= 1;
    }
}

void Cpu::interrupt(int int_num) {
    push(compress_flags());
    tf_ = if_ = 0;
    if (int_num == -1) int_num = inta_callback();
    const std::uint16_t dest_off = cpu_rd16(std::uint32_t(int_num) * 4 + 0);
    const std::uint16_t dest_seg = cpu_rd16(std::uint32_t(int_num) * 4 + 2);
    push(sregs_[CS]);
    push(ip_);
    prev_ip_ = ip_ = dest_off;
    sregs_[CS] = dest_seg;
}

// --- bus access (CPU side: checks the memory/I/O mapped PCB) ---------------------------------

std::uint8_t Cpu::cpu_rd8(std::uint32_t a) {
    if (pcb_mem(a)) {
        const std::uint16_t r = internal_port_r(int((a >> 1) & 0x7f), lane_mask(a));
        return std::uint8_t((a & 1) ? r >> 8 : r);
    }
    return bus_rd8(a);
}

std::uint16_t Cpu::cpu_rd16(std::uint32_t a) {
    if (pcb_mem(a)) {
        // Unaligned reads from the internal bus are swapped rather than split.
        const std::uint16_t r = internal_port_r(int((a >> 1) & 0x7f));
        return (a & 1) ? swap16(r) : r;
    }
    return bus_rd16(a);
}

void Cpu::cpu_wr8(std::uint32_t a, std::uint8_t v) {
    if (pcb_mem(a)) internal_port_w(int((a >> 1) & 0x7f), std::uint16_t((a & 1) ? v << 8 : v));
    else bus_wr8(a, v);
}

void Cpu::cpu_wr16(std::uint32_t a, std::uint16_t v) {
    if (pcb_mem(a)) internal_port_w(int((a >> 1) & 0x7f), (a & 1) ? swap16(v) : v);
    else bus_wr16(a, v);
}

std::uint8_t Cpu::io_rd8(std::uint16_t port) {
    if (pcb_io(port)) {
        const std::uint16_t r = internal_port_r((port >> 1) & 0x7f, lane_mask(port));
        return std::uint8_t((port & 1) ? r >> 8 : r);
    }
    return ext_io_rd8(port);
}

std::uint16_t Cpu::io_rd16(std::uint16_t port) {
    if (pcb_io(port)) {
        const std::uint16_t r = internal_port_r((port >> 1) & 0x7f);
        return (port & 1) ? swap16(r) : r;
    }
    return ext_io_rd16(port);
}

void Cpu::io_wr8(std::uint16_t port, std::uint8_t v) {
    if (pcb_io(port)) internal_port_w((port >> 1) & 0x7f, std::uint16_t((port & 1) ? v << 8 : v));
    else ext_io_wr8(port, v);
}

// OUT port,AL: both AH and AL are driven onto the internal bus.
void Cpu::io_wr8_al(std::uint16_t port) {
    if (pcb_io(port)) internal_port_w((port >> 1) & 0x7f, (port & 1) ? swap16(w_[AX]) : w_[AX]);
    else ext_io_wr8(port, rb(AL));
}

void Cpu::io_wr16(std::uint16_t port, std::uint16_t v) {
    if (pcb_io(port)) internal_port_w((port >> 1) & 0x7f, (port & 1) ? swap16(v) : v);
    else ext_io_wr16(port, v);
}

// --- decode helpers (i86inline.h) ---------------------------------------------------------

inline void Cpu::clk(int t) { icount_ -= kTiming[t]; }
inline void Cpu::clkm(int t_reg, int t_mem) { icount_ -= modrm_ >= 0xc0 ? kTiming[t_reg] : kTiming[t_mem]; }

inline std::uint8_t Cpu::fetch() {
    const std::uint8_t v = bus_rd8((std::uint32_t(sregs_[CS]) << 4) + ip_);
    ip_ = std::uint16_t(ip_ + 1);
    return v;
}

inline std::uint16_t Cpu::fetch_word() {
    const std::uint16_t lo = fetch();
    return std::uint16_t(lo | (fetch() << 8));
}

inline std::uint8_t Cpu::repx_op() {
    std::uint8_t next = fetch();
    bool seg_prefix = false;
    int seg = 0;
    switch (next) {
        case 0x26: seg_prefix = true; seg = ES; break;
        case 0x2e: seg_prefix = true; seg = CS; break;
        case 0x36: seg_prefix = true; seg = SS; break;
        case 0x3e: seg_prefix = true; seg = DS; break;
        default: break;
    }
    if (seg_prefix) {
        seg_prefix_ = true;
        seg_prefix_next_ = true;
        prefix_seg_ = seg;
        next = fetch();
        clk(OVERRIDE);
    }
    return next;
}

inline std::uint32_t Cpu::calc_addr(int seg, std::uint16_t offset, bool allow_override) const {
    if (seg_prefix_ && (seg == DS || seg == SS) && allow_override) return (std::uint32_t(sregs_[prefix_seg_]) << 4) + offset;
    return (std::uint32_t(sregs_[seg]) << 4) + offset;
}

inline std::uint32_t Cpu::get_ea() {
    auto disp8 = [this] { return std::uint16_t(std::int16_t(std::int8_t(fetch()))); };
    switch (modrm_ & 0xc7) {
        case 0x00: eo_ = std::uint16_t(w_[BX] + w_[SI]); ea_ = calc_addr(DS, eo_); break;
        case 0x01: eo_ = std::uint16_t(w_[BX] + w_[DI]); ea_ = calc_addr(DS, eo_); break;
        case 0x02: eo_ = std::uint16_t(w_[BP] + w_[SI]); ea_ = calc_addr(SS, eo_); break;
        case 0x03: eo_ = std::uint16_t(w_[BP] + w_[DI]); ea_ = calc_addr(SS, eo_); break;
        case 0x04: eo_ = w_[SI]; ea_ = calc_addr(DS, eo_); break;
        case 0x05: eo_ = w_[DI]; ea_ = calc_addr(DS, eo_); break;
        case 0x06: eo_ = fetch_word(); ea_ = calc_addr(DS, eo_); break;
        case 0x07: eo_ = w_[BX]; ea_ = calc_addr(DS, eo_); break;

        case 0x40: eo_ = std::uint16_t(w_[BX] + w_[SI] + disp8()); ea_ = calc_addr(DS, eo_); break;
        case 0x41: eo_ = std::uint16_t(w_[BX] + w_[DI] + disp8()); ea_ = calc_addr(DS, eo_); break;
        case 0x42: eo_ = std::uint16_t(w_[BP] + w_[SI] + disp8()); ea_ = calc_addr(SS, eo_); break;
        case 0x43: eo_ = std::uint16_t(w_[BP] + w_[DI] + disp8()); ea_ = calc_addr(SS, eo_); break;
        case 0x44: eo_ = std::uint16_t(w_[SI] + disp8()); ea_ = calc_addr(DS, eo_); break;
        case 0x45: eo_ = std::uint16_t(w_[DI] + disp8()); ea_ = calc_addr(DS, eo_); break;
        case 0x46: eo_ = std::uint16_t(w_[BP] + disp8()); ea_ = calc_addr(SS, eo_); break;
        case 0x47: eo_ = std::uint16_t(w_[BX] + disp8()); ea_ = calc_addr(DS, eo_); break;

        case 0x80: eo_ = std::uint16_t(w_[BX] + w_[SI] + fetch_word()); ea_ = calc_addr(DS, eo_); break;
        case 0x81: eo_ = std::uint16_t(w_[BX] + w_[DI] + fetch_word()); ea_ = calc_addr(DS, eo_); break;
        case 0x82: eo_ = std::uint16_t(w_[BP] + w_[SI] + fetch_word()); ea_ = calc_addr(SS, eo_); break;
        case 0x83: eo_ = std::uint16_t(w_[BP] + w_[DI] + fetch_word()); ea_ = calc_addr(SS, eo_); break;
        case 0x84: eo_ = std::uint16_t(w_[SI] + fetch_word()); ea_ = calc_addr(DS, eo_); break;
        case 0x85: eo_ = std::uint16_t(w_[DI] + fetch_word()); ea_ = calc_addr(DS, eo_); break;
        case 0x86: eo_ = std::uint16_t(w_[BP] + fetch_word()); ea_ = calc_addr(SS, eo_); break;
        case 0x87: eo_ = std::uint16_t(w_[BX] + fetch_word()); ea_ = calc_addr(DS, eo_); break;
        default: break;  // register operand: ea/eo keep their previous values (as in MAME)
    }
    return ea_;
}

inline std::uint8_t Cpu::reg_byte() { return rb(kByteReg[(modrm_ >> 3) & 7]); }
inline void Cpu::set_reg_byte(std::uint8_t v) { rb(kByteReg[(modrm_ >> 3) & 7]) = v; }

inline std::uint8_t Cpu::get_rm_byte() {
    if (modrm_ >= 0xc0) return rb(kByteReg[modrm_ & 7]);
    return cpu_rd8(get_ea());
}
inline std::uint16_t Cpu::get_rm_word() {
    if (modrm_ >= 0xc0) return w_[modrm_ & 7];
    return cpu_rd16(get_ea());
}
inline std::uint16_t Cpu::getnext_rm_word() {
    return cpu_rd16((ea_ - eo_) + ((eo_ + 2u) & 0xffff));
}
inline void Cpu::putback_rm_byte(std::uint8_t v) {
    if (modrm_ >= 0xc0) rb(kByteReg[modrm_ & 7]) = v;
    else cpu_wr8(ea_, v);
}
inline void Cpu::putback_rm_word(std::uint16_t v) {
    if (modrm_ >= 0xc0) w_[modrm_ & 7] = v;
    else cpu_wr16(ea_, v);
}
inline void Cpu::put_rm_byte(std::uint8_t v) {
    if (modrm_ >= 0xc0) rb(kByteReg[modrm_ & 7]) = v;
    else cpu_wr8(get_ea(), v);
}
inline void Cpu::put_rm_word(std::uint16_t v) {
    if (modrm_ >= 0xc0) w_[modrm_ & 7] = v;
    else cpu_wr16(get_ea(), v);
}
inline void Cpu::put_imm_rm_byte() {
    if (modrm_ >= 0xc0) {
        rb(kByteReg[modrm_ & 7]) = fetch();
    } else {
        const std::uint32_t addr = get_ea();
        cpu_wr8(addr, fetch());
    }
}
inline void Cpu::put_imm_rm_word() {
    if (modrm_ >= 0xc0) {
        w_[modrm_ & 7] = fetch_word();
    } else {
        const std::uint32_t addr = get_ea();
        cpu_wr16(addr, fetch_word());
    }
}

inline void Cpu::def_br8() { modrm_ = fetch(); src_ = reg_byte(); dst_ = get_rm_byte(); }
inline void Cpu::def_wr16() { modrm_ = fetch(); src_ = reg_word(); dst_ = get_rm_word(); }
inline void Cpu::def_r8b() { modrm_ = fetch(); dst_ = reg_byte(); src_ = get_rm_byte(); }
inline void Cpu::def_r16w() { modrm_ = fetch(); dst_ = reg_word(); src_ = get_rm_word(); }
inline void Cpu::def_ald8() { src_ = fetch(); dst_ = rb(AL); }
inline void Cpu::def_axd16() { src_ = fetch_word(); dst_ = w_[AX]; }

inline void Cpu::push(std::uint16_t v) {
    cpu_wr16(calc_addr(SS, std::uint16_t(w_[SP] - 2), false), v);
    w_[SP] = std::uint16_t(w_[SP] - 2);
}
inline std::uint16_t Cpu::pop() {
    const std::uint16_t v = cpu_rd16(calc_addr(SS, w_[SP], false));
    w_[SP] = std::uint16_t(w_[SP] + 2);
    return v;
}

// --- flags and ALU ---------------------------------------------------------------------------

inline void Cpu::set_szpf_b(std::uint32_t x) {
    sign_val_ = std::int8_t(x);
    zero_val_ = parity_val_ = std::uint32_t(std::int32_t(std::int8_t(x)));
}
inline void Cpu::set_szpf_w(std::uint32_t x) {
    sign_val_ = std::int16_t(x);
    zero_val_ = parity_val_ = std::uint32_t(std::int32_t(std::int16_t(x)));
}

inline std::uint32_t Cpu::addb(std::uint32_t c) {
    const std::uint32_t res = dst_ + src_ + c;
    over_val_ = (res ^ src_) & (res ^ dst_) & 0x80;
    set_af(res, src_, dst_);
    set_szpf_b(res);
    dst_ = res & 0xff;
    return res;
}
inline std::uint32_t Cpu::addx(std::uint32_t c) {
    const std::uint32_t res = dst_ + src_ + c;
    over_val_ = (res ^ src_) & (res ^ dst_) & 0x8000;
    set_af(res, src_, dst_);
    set_szpf_w(res);
    dst_ = res & 0xffff;
    return res;
}
inline std::uint32_t Cpu::subb(std::uint32_t b) {
    const std::uint32_t res = dst_ - src_ - b;
    over_val_ = (dst_ ^ src_) & (dst_ ^ res) & 0x80;
    set_af(res, src_, dst_);
    set_szpf_b(res);
    dst_ = res & 0xff;
    return res;
}
inline std::uint32_t Cpu::subx(std::uint32_t b) {
    const std::uint32_t res = dst_ - src_ - b;
    over_val_ = (dst_ ^ src_) & (dst_ ^ res) & 0x8000;
    set_af(res, src_, dst_);
    set_szpf_w(res);
    dst_ = res & 0xffff;
    return res;
}
inline void Cpu::orb() { dst_ |= src_; carry_val_ = over_val_ = aux_val_ = 0; set_szpf_b(dst_); }
inline void Cpu::orw() { dst_ |= src_; carry_val_ = over_val_ = aux_val_ = 0; set_szpf_w(dst_); }
inline void Cpu::andb() { dst_ &= src_; carry_val_ = over_val_ = aux_val_ = 0; set_szpf_b(dst_); }
inline void Cpu::andx() { dst_ &= src_; carry_val_ = over_val_ = aux_val_ = 0; set_szpf_w(dst_); }
inline void Cpu::xorb() { dst_ ^= src_; carry_val_ = over_val_ = aux_val_ = 0; set_szpf_b(dst_); }
inline void Cpu::xorw() { dst_ ^= src_; carry_val_ = over_val_ = aux_val_ = 0; set_szpf_w(dst_); }

inline void Cpu::rol_byte() { carry_val_ = dst_ & 0x80; dst_ = (dst_ << 1) | (cf() ? 1u : 0u); }
inline void Cpu::rol_word() { carry_val_ = dst_ & 0x8000; dst_ = (dst_ << 1) | (cf() ? 1u : 0u); }
inline void Cpu::ror_byte() { carry_val_ = dst_ & 0x1; dst_ = (dst_ >> 1) | (cf() ? 0x80u : 0u); }
inline void Cpu::ror_word() { carry_val_ = dst_ & 0x1; dst_ = (dst_ >> 1) + (cf() ? 0x8000u : 0u); }
inline void Cpu::rolc_byte() { dst_ = (dst_ << 1) | (cf() ? 1u : 0u); set_cfb(dst_); }
inline void Cpu::rolc_word() { dst_ = (dst_ << 1) | (cf() ? 1u : 0u); set_cfw(dst_); }
inline void Cpu::rorc_byte() { dst_ |= (cf() ? 0x100u : 0u); carry_val_ = dst_ & 0x01; dst_ >>= 1; }
inline void Cpu::rorc_word() { dst_ |= (cf() ? 0x10000u : 0u); carry_val_ = dst_ & 0x01; dst_ >>= 1; }

// MAME: multi-bit shifts leave OF and AF untouched, and SHL by more than 8/16 leaves CF = 0.
inline void Cpu::shl_byte(int c) {
    while (c--) dst_ <<= 1;
    set_cfb(dst_);
    set_szpf_b(dst_);
    putback_rm_byte(std::uint8_t(dst_));
}
inline void Cpu::shl_word(int c) {
    while (c--) dst_ <<= 1;
    set_cfw(dst_);
    set_szpf_w(dst_);
    putback_rm_word(std::uint16_t(dst_));
}
inline void Cpu::shr_byte(int c) {
    while (c--) { carry_val_ = dst_ & 0x01; dst_ >>= 1; }
    set_szpf_b(dst_);
    putback_rm_byte(std::uint8_t(dst_));
}
inline void Cpu::shr_word(int c) {
    while (c--) { carry_val_ = dst_ & 0x01; dst_ >>= 1; }
    set_szpf_w(dst_);
    putback_rm_word(std::uint16_t(dst_));
}
inline void Cpu::shra_byte(int c) {
    while (c--) { carry_val_ = dst_ & 0x01; dst_ = std::uint32_t(std::int32_t(std::int8_t(dst_)) >> 1); }
    set_szpf_b(dst_);
    putback_rm_byte(std::uint8_t(dst_));
}
inline void Cpu::shra_word(int c) {
    while (c--) { carry_val_ = dst_ & 0x01; dst_ = std::uint32_t(std::int32_t(std::int16_t(dst_)) >> 1); }
    set_szpf_w(dst_);
    putback_rm_word(std::uint16_t(dst_));
}

// Shift/rotate group with a count (C0, D2); count already masked to 5 bits and nonzero.
inline void Cpu::rotshift_byte(int c) {
    switch (modrm_ & 0x38) {
        case 0x00: do { rol_byte(); c--; } while (c > 0); putback_rm_byte(std::uint8_t(dst_)); break;
        case 0x08: do { ror_byte(); c--; } while (c > 0); putback_rm_byte(std::uint8_t(dst_)); break;
        case 0x10: do { rolc_byte(); c--; } while (c > 0); putback_rm_byte(std::uint8_t(dst_)); break;
        case 0x18: do { rorc_byte(); c--; } while (c > 0); putback_rm_byte(std::uint8_t(dst_)); break;
        case 0x30:
        case 0x20: shl_byte(c); break;
        case 0x28: shr_byte(c); break;
        default: shra_byte(c); break;
    }
}
inline void Cpu::rotshift_word(int c) {
    switch (modrm_ & 0x38) {
        case 0x00: do { rol_word(); c--; } while (c > 0); putback_rm_word(std::uint16_t(dst_)); break;
        case 0x08: do { ror_word(); c--; } while (c > 0); putback_rm_word(std::uint16_t(dst_)); break;
        case 0x10: do { rolc_word(); c--; } while (c > 0); putback_rm_word(std::uint16_t(dst_)); break;
        case 0x18: do { rorc_word(); c--; } while (c > 0); putback_rm_word(std::uint16_t(dst_)); break;
        case 0x30:
        case 0x20: shl_word(c); break;
        case 0x28: shr_word(c); break;
        default: shra_word(c); break;
    }
}

inline void Cpu::inc_word_reg(int r) {
    const std::uint32_t tmp = w_[r];
    const std::uint32_t tmp1 = tmp + 1;
    over_val_ = (tmp == 0x7fff);
    set_af(tmp1, tmp, 1);
    set_szpf_w(tmp1);
    w_[r] = std::uint16_t(tmp1);
}
inline void Cpu::dec_word_reg(int r) {
    const std::uint32_t tmp = w_[r];
    const std::uint32_t tmp1 = tmp - 1;
    over_val_ = (tmp == 0x8000);
    set_af(tmp1, tmp, 1);
    set_szpf_w(tmp1);
    w_[r] = std::uint16_t(tmp1);
}

inline void Cpu::jmp_cond(bool cond) {
    const int rel = std::int8_t(fetch());
    if (cond) {
        ip_ = std::uint16_t(ip_ + rel);
        clk(JCC_T);
    } else {
        clk(JCC_NT);
    }
}

inline void Cpu::adj4(int param1, int param2) {
    if (af() || ((rb(AL) & 0xf) > 9)) {
        const std::uint16_t tmp = std::uint16_t(rb(AL) + param1);
        rb(AL) = std::uint8_t(tmp);
        aux_val_ = 1;
        carry_val_ |= tmp & 0x100;
    }
    if (cf() || (rb(AL) > 0x9f)) {
        rb(AL) = std::uint8_t(rb(AL) + param2);
        carry_val_ = 1;
    }
    set_szpf_b(rb(AL));
}

inline void Cpu::adjb(int param1, int param2) {
    if (af() || ((rb(AL) & 0xf) > 9)) {
        rb(AL) = std::uint8_t(rb(AL) + param1);
        rb(AH) = std::uint8_t(rb(AH) + param2);
        aux_val_ = 1;
        carry_val_ = 1;
    } else {
        aux_val_ = 0;
        carry_val_ = 0;
    }
    rb(AL) &= 0x0f;
}

// --- string instructions ---------------------------------------------------------------------

inline void Cpu::i_insb() {
    const std::uint32_t ea = calc_addr(ES, w_[DI]);
    const std::uint8_t data = io_rd8(w_[DX]);
    cpu_wr8(ea, data);
    w_[DI] = std::uint16_t(w_[DI] + str_step(1));
    clk(IN_IMM8);
}
inline void Cpu::i_insw() {
    const std::uint32_t ea = calc_addr(ES, w_[DI]);
    const std::uint16_t data = io_rd16(w_[DX]);
    cpu_wr16(ea, data);
    w_[DI] = std::uint16_t(w_[DI] + str_step(2));
    clk(IN_IMM16);
}
inline void Cpu::i_outsb() {
    io_wr8(w_[DX], get_mem_b(DS, w_[SI]));
    w_[SI] = std::uint16_t(w_[SI] + str_step(1));
    clk(OUT_IMM8);
}
inline void Cpu::i_outsw() {
    io_wr16(w_[DX], get_mem_w(DS, w_[SI]));
    w_[SI] = std::uint16_t(w_[SI] + str_step(2));
    clk(OUT_IMM16);
}
inline void Cpu::i_movsb() {
    const std::uint8_t tmp = get_mem_b(DS, w_[SI]);
    put_mem_b(ES, w_[DI], tmp);
    w_[DI] = std::uint16_t(w_[DI] + str_step(1));
    w_[SI] = std::uint16_t(w_[SI] + str_step(1));
    clk(MOVS8);
}
inline void Cpu::i_movsw() {
    const std::uint16_t tmp = get_mem_w(DS, w_[SI]);
    put_mem_w(ES, w_[DI], tmp);
    w_[DI] = std::uint16_t(w_[DI] + str_step(2));
    w_[SI] = std::uint16_t(w_[SI] + str_step(2));
    clk(MOVS16);
}
inline void Cpu::i_cmpsb() {
    src_ = get_mem_b(ES, w_[DI]);
    dst_ = get_mem_b(DS, w_[SI]);
    set_cfb(subb(0));
    w_[DI] = std::uint16_t(w_[DI] + str_step(1));
    w_[SI] = std::uint16_t(w_[SI] + str_step(1));
    clk(CMPS8);
}
inline void Cpu::i_cmpsw() {
    src_ = get_mem_w(ES, w_[DI]);
    dst_ = get_mem_w(DS, w_[SI]);
    set_cfw(subx(0));
    w_[DI] = std::uint16_t(w_[DI] + str_step(2));
    w_[SI] = std::uint16_t(w_[SI] + str_step(2));
    clk(CMPS16);
}
inline void Cpu::i_stosb() {
    put_mem_b(ES, w_[DI], rb(AL));
    w_[DI] = std::uint16_t(w_[DI] + str_step(1));
    clk(STOS8);
}
inline void Cpu::i_stosw() {
    put_mem_w(ES, w_[DI], w_[AX]);
    w_[DI] = std::uint16_t(w_[DI] + str_step(2));
    clk(STOS16);
}
inline void Cpu::i_lodsb() {
    rb(AL) = get_mem_b(DS, w_[SI]);
    w_[SI] = std::uint16_t(w_[SI] + str_step(1));
    clk(LODS8);
}
inline void Cpu::i_lodsw() {
    w_[AX] = get_mem_w(DS, w_[SI]);
    w_[SI] = std::uint16_t(w_[SI] + str_step(2));
    clk(LODS16);
}
inline void Cpu::i_scasb() {
    src_ = get_mem_b(ES, w_[DI]);
    dst_ = rb(AL);
    set_cfb(subb(0));
    w_[DI] = std::uint16_t(w_[DI] + str_step(1));
    clk(SCAS8);
}
inline void Cpu::i_scasw() {
    src_ = get_mem_w(ES, w_[DI]);
    dst_ = w_[AX];
    set_cfw(subx(0));
    w_[DI] = std::uint16_t(w_[DI] + str_step(2));
    clk(SCAS16);
}
inline void Cpu::i_popf() {
    const std::uint16_t tmp = pop();
    expand_flags(std::uint16_t(tmp | 0xf000));
    clk(POPF);
    if (tf_) fire_trap_ = 1;
}

// --- main loop body (i80186_cpu_device::execute_run, one iteration) ---------------------------

void Cpu::execute() {
    const bool dma0 = dma_[0].drq_state && (dma_[0].control & kDmaStStop);
    const bool dma1 = dma_[1].drq_state && (dma_[1].control & kDmaStStop);
    if (dma0 || dma1) {
        // A real '186 has some latency after writing to the DMA registers before a transfer
        // will fire (MAME models it as 8 instructions).
        if (!dma_latency_) {
            int channel = last_dma_ ? 0 : 1;
            last_dma_ = !last_dma_;
            if (!dma1) channel = 0;
            else if (!dma0) channel = 1;
            else if ((dma_[0].control & kDmaChannelPriority) && !(dma_[1].control & kDmaChannelPriority)) channel = 0;
            else if ((dma_[1].control & kDmaChannelPriority) && !(dma_[0].control & kDmaChannelPriority)) channel = 1;
            icount_--;
            drq_callback(channel);
            return;
        }
    }
    if (dma_latency_ > 0) dma_latency_--;

    if (seg_prefix_next_) {
        seg_prefix_ = true;
        seg_prefix_next_ = false;
    } else {
        prev_ip_ = ip_;
        seg_prefix_ = false;

        if (pending_irq_ && no_interrupt_ == 0) {
            if (pending_irq_ & kNmiIrq) {
                interrupt(2);
                pending_irq_ &= ~kNmiIrq;
                halt_ = false;
            } else if (if_) {
                // the actual vector is retrieved after pushing flags and clearing IF
                interrupt(-1);
                halt_ = false;
            }
        }

        if (halt_) {
            idle();
            return;
        }

        // No interrupt allowed between last instruction and this one.
        if (no_interrupt_) no_interrupt_--;

        // Trap should allow one instruction to be executed.
        if (fire_trap_) {
            if (fire_trap_ >= 2) {
                interrupt(1);
                fire_trap_ = 0;
            } else {
                fire_trap_++;
            }
        }
    }

    const std::uint8_t op = fetch();
    switch (op) {
        // --- ALU r/m forms -------------------------------------------------------------------
        case 0x00: def_br8(); set_cfb(addb(0)); putback_rm_byte(std::uint8_t(dst_)); clkm(ALU_RR8, ALU_MR8); break;
        case 0x01: def_wr16(); set_cfw(addx(0)); putback_rm_word(std::uint16_t(dst_)); clkm(ALU_RR16, ALU_MR16); break;
        case 0x02: def_r8b(); set_cfb(addb(0)); set_reg_byte(std::uint8_t(dst_)); clkm(ALU_RR8, ALU_RM8); break;
        case 0x03: def_r16w(); set_cfw(addx(0)); set_reg_word(std::uint16_t(dst_)); clkm(ALU_RR16, ALU_RM16); break;
        case 0x04: def_ald8(); set_cfb(addb(0)); rb(AL) = std::uint8_t(dst_); clk(ALU_RI8); break;
        case 0x05: def_axd16(); set_cfw(addx(0)); w_[AX] = std::uint16_t(dst_); clk(ALU_RI16); break;
        case 0x06: push(sregs_[ES]); clk(PUSH_SEG); break;
        case 0x07: sregs_[ES] = pop(); clk(POP_SEG); break;

        case 0x08: def_br8(); orb(); putback_rm_byte(std::uint8_t(dst_)); clkm(ALU_RR8, ALU_MR8); break;
        case 0x09: def_wr16(); orw(); putback_rm_word(std::uint16_t(dst_)); clkm(ALU_RR16, ALU_MR16); break;
        case 0x0a: def_r8b(); orb(); set_reg_byte(std::uint8_t(dst_)); clkm(ALU_RR8, ALU_RM8); break;
        case 0x0b: def_r16w(); orw(); set_reg_word(std::uint16_t(dst_)); clkm(ALU_RR16, ALU_RM16); break;
        case 0x0c: def_ald8(); orb(); rb(AL) = std::uint8_t(dst_); clk(ALU_RI8); break;
        case 0x0d: def_axd16(); orw(); w_[AX] = std::uint16_t(dst_); clk(ALU_RI16); break;
        case 0x0e: push(sregs_[CS]); clk(PUSH_SEG); break;

        case 0x10: { def_br8(); const std::uint32_t t = addb(cf() ? 1 : 0); putback_rm_byte(std::uint8_t(dst_)); set_cfb(t); clkm(ALU_RR8, ALU_MR8); break; }
        case 0x11: { def_wr16(); const std::uint32_t t = addx(cf() ? 1 : 0); putback_rm_word(std::uint16_t(dst_)); set_cfw(t); clkm(ALU_RR16, ALU_MR16); break; }
        case 0x12: def_r8b(); set_cfb(addb(cf() ? 1 : 0)); set_reg_byte(std::uint8_t(dst_)); clkm(ALU_RR8, ALU_RM8); break;
        case 0x13: def_r16w(); set_cfw(addx(cf() ? 1 : 0)); set_reg_word(std::uint16_t(dst_)); clkm(ALU_RR16, ALU_RM16); break;
        case 0x14: def_ald8(); set_cfb(addb(cf() ? 1 : 0)); rb(AL) = std::uint8_t(dst_); clk(ALU_RI8); break;
        case 0x15: def_axd16(); set_cfw(addx(cf() ? 1 : 0)); w_[AX] = std::uint16_t(dst_); clk(ALU_RI16); break;
        case 0x16: push(sregs_[SS]); clk(PUSH_SEG); break;
        case 0x17: sregs_[SS] = pop(); clk(POP_SEG); no_interrupt_ = 1; break;

        case 0x18: { def_br8(); const std::uint32_t t = subb(cf() ? 1 : 0); putback_rm_byte(std::uint8_t(dst_)); set_cfb(t); clkm(ALU_RR8, ALU_MR8); break; }
        case 0x19: { def_wr16(); const std::uint32_t t = subx(cf() ? 1 : 0); putback_rm_word(std::uint16_t(dst_)); set_cfw(t); clkm(ALU_RR16, ALU_MR16); break; }
        case 0x1a: def_r8b(); set_cfb(subb(cf() ? 1 : 0)); set_reg_byte(std::uint8_t(dst_)); clkm(ALU_RR8, ALU_RM8); break;
        case 0x1b: def_r16w(); set_cfw(subx(cf() ? 1 : 0)); set_reg_word(std::uint16_t(dst_)); clkm(ALU_RR16, ALU_RM16); break;
        case 0x1c: def_ald8(); set_cfb(subb(cf() ? 1 : 0)); rb(AL) = std::uint8_t(dst_); clk(ALU_RI8); break;
        case 0x1d: def_axd16(); set_cfw(subx(cf() ? 1 : 0)); w_[AX] = std::uint16_t(dst_); clk(ALU_RI16); break;
        case 0x1e: push(sregs_[DS]); clk(PUSH_SEG); break;
        case 0x1f: sregs_[DS] = pop(); clk(POP_SEG); break;

        case 0x20: def_br8(); andb(); putback_rm_byte(std::uint8_t(dst_)); clkm(ALU_RR8, ALU_MR8); break;
        case 0x21: def_wr16(); andx(); putback_rm_word(std::uint16_t(dst_)); clkm(ALU_RR16, ALU_MR16); break;
        case 0x22: def_r8b(); andb(); set_reg_byte(std::uint8_t(dst_)); clkm(ALU_RR8, ALU_RM8); break;
        case 0x23: def_r16w(); andx(); set_reg_word(std::uint16_t(dst_)); clkm(ALU_RR16, ALU_RM16); break;
        case 0x24: def_ald8(); andb(); rb(AL) = std::uint8_t(dst_); clk(ALU_RI8); break;
        case 0x25: def_axd16(); andx(); w_[AX] = std::uint16_t(dst_); clk(ALU_RI16); break;
        case 0x26: seg_prefix_next_ = true; prefix_seg_ = ES; clk(OVERRIDE); break;
        case 0x27: adj4(6, 0x60); clk(DAA); break;

        case 0x28: def_br8(); set_cfb(subb(0)); putback_rm_byte(std::uint8_t(dst_)); clkm(ALU_RR8, ALU_MR8); break;
        case 0x29: def_wr16(); set_cfw(subx(0)); putback_rm_word(std::uint16_t(dst_)); clkm(ALU_RR16, ALU_MR16); break;
        case 0x2a: def_r8b(); set_cfb(subb(0)); set_reg_byte(std::uint8_t(dst_)); clkm(ALU_RR8, ALU_RM8); break;
        case 0x2b: def_r16w(); set_cfw(subx(0)); set_reg_word(std::uint16_t(dst_)); clkm(ALU_RR16, ALU_RM16); break;
        case 0x2c: def_ald8(); set_cfb(subb(0)); rb(AL) = std::uint8_t(dst_); clk(ALU_RI8); break;
        case 0x2d: def_axd16(); set_cfw(subx(0)); w_[AX] = std::uint16_t(dst_); clk(ALU_RI16); break;
        case 0x2e: seg_prefix_next_ = true; prefix_seg_ = CS; clk(OVERRIDE); break;
        case 0x2f: adj4(-6, -0x60); clk(DAS); break;

        case 0x30: def_br8(); xorb(); putback_rm_byte(std::uint8_t(dst_)); clkm(ALU_RR8, ALU_MR8); break;
        case 0x31: def_wr16(); xorw(); putback_rm_word(std::uint16_t(dst_)); clkm(ALU_RR16, ALU_RM16); break;  // MAME: RM timing
        case 0x32: def_r8b(); xorb(); set_reg_byte(std::uint8_t(dst_)); clkm(ALU_RR8, ALU_RM8); break;
        case 0x33: def_r16w(); xorw(); set_reg_word(std::uint16_t(dst_)); clkm(ALU_RR16, ALU_RM16); break;
        case 0x34: def_ald8(); xorb(); rb(AL) = std::uint8_t(dst_); clk(ALU_RI8); break;
        case 0x35: def_axd16(); xorw(); w_[AX] = std::uint16_t(dst_); clk(ALU_RI16); break;
        case 0x36: seg_prefix_next_ = true; prefix_seg_ = SS; clk(OVERRIDE); break;
        case 0x37: adjb(6, (rb(AL) > 0xf9) ? 2 : 1); clk(AAA); break;

        case 0x38: def_br8(); set_cfb(subb(0)); clkm(ALU_RR8, ALU_RM8); break;
        case 0x39: def_wr16(); set_cfw(subx(0)); clkm(ALU_RR16, ALU_RM16); break;
        case 0x3a: def_r8b(); set_cfb(subb(0)); clkm(ALU_RR8, ALU_RM8); break;
        case 0x3b: def_r16w(); set_cfw(subx(0)); clkm(ALU_RR16, ALU_RM16); break;
        case 0x3c: def_ald8(); set_cfb(subb(0)); clk(ALU_RI8); break;
        case 0x3d: def_axd16(); set_cfw(subx(0)); clk(ALU_RI16); break;
        case 0x3e: seg_prefix_next_ = true; prefix_seg_ = DS; clk(OVERRIDE); break;
        case 0x3f: adjb(-6, (rb(AL) < 6) ? -2 : -1); clk(AAS); break;

        case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
            inc_word_reg(op & 7); clk(INCDEC_R16); break;
        case 0x48: case 0x49: case 0x4a: case 0x4b: case 0x4c: case 0x4d: case 0x4e: case 0x4f:
            dec_word_reg(op & 7); clk(INCDEC_R16); break;
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x55: case 0x56: case 0x57:
            push(w_[op & 7]); clk(PUSH_R16); break;
        case 0x54: push(std::uint16_t(w_[SP] - 2)); clk(PUSH_R16); break;  // pushes the decremented SP
        case 0x58: case 0x59: case 0x5a: case 0x5b: case 0x5c: case 0x5d: case 0x5e: case 0x5f:
            w_[op & 7] = pop(); clk(POP_R16); break;

        // --- 80186 additions -----------------------------------------------------------------
        case 0x60: {  // PUSHA
            const std::uint16_t tmp = w_[SP];
            push(w_[AX]); push(w_[CX]); push(w_[DX]); push(w_[BX]);
            push(tmp); push(w_[BP]); push(w_[SI]); push(w_[DI]);
            clk(PUSHA);
            break;
        }
        case 0x61:  // POPA
            w_[DI] = pop(); w_[SI] = pop(); w_[BP] = pop(); pop();
            w_[BX] = pop(); w_[DX] = pop(); w_[CX] = pop(); w_[AX] = pop();
            clk(POPA);
            break;
        case 0x62: {  // BOUND (MAME: the pushed return address is the next instruction)
            modrm_ = fetch();
            const std::int16_t low = std::int16_t(get_rm_word());
            const std::int16_t high = std::int16_t(getnext_rm_word());
            const std::int16_t idx = std::int16_t(reg_word());
            if (idx < low || idx > high) interrupt(5);
            clk(BOUND);
            break;
        }
        // MAME: 63-67 are not intercepted by the 80186 decoder and run as the 8086 aliases of
        // 73-77 (Jcc) instead of raising #UD.
        case 0x63: jmp_cond(!cf()); break;
        case 0x64: jmp_cond(zf()); break;
        case 0x65: jmp_cond(!zf()); break;
        case 0x66: jmp_cond(cf() || zf()); break;
        case 0x67: jmp_cond(!(cf() || zf())); break;
        case 0x68: push(fetch_word()); clk(PUSH_IMM); break;
        case 0x69: {  // IMUL r16, r/m16, imm16
            def_r16w();
            const std::uint32_t tmp = fetch_word();
            dst_ = std::uint32_t(std::int32_t(std::int16_t(src_)) * std::int32_t(std::int16_t(tmp)));
            carry_val_ = over_val_ = ((std::int32_t(dst_) >> 15) != 0) && ((std::int32_t(dst_) >> 15) != -1);
            set_reg_word(std::uint16_t(dst_));
            clkm(IMUL_RRI16, IMUL_RMI16);
            break;
        }
        case 0x6a: push(std::uint16_t(std::int16_t(std::int8_t(fetch())))); clk(PUSH_IMM); break;
        case 0x6b: {  // IMUL r16, r/m16, imm8
            def_r16w();
            const std::uint32_t src2 = std::uint16_t(std::int16_t(std::int8_t(fetch())));
            dst_ = std::uint32_t(std::int32_t(std::int16_t(src_)) * std::int32_t(std::int16_t(src2)));
            carry_val_ = over_val_ = ((std::int32_t(dst_) >> 15) != 0) && ((std::int32_t(dst_) >> 15) != -1);
            set_reg_word(std::uint16_t(dst_));
            clkm(IMUL_RRI8, IMUL_RMI8);
            break;
        }
        case 0x6c: i_insb(); break;
        case 0x6d: i_insw(); break;
        case 0x6e: i_outsb(); break;
        case 0x6f: i_outsw(); break;

        case 0x70: jmp_cond(of()); break;
        case 0x71: jmp_cond(!of()); break;
        case 0x72: jmp_cond(cf()); break;
        case 0x73: jmp_cond(!cf()); break;
        case 0x74: jmp_cond(zf()); break;
        case 0x75: jmp_cond(!zf()); break;
        case 0x76: jmp_cond(cf() || zf()); break;
        case 0x77: jmp_cond(!(cf() || zf())); break;
        case 0x78: jmp_cond(sf()); break;
        case 0x79: jmp_cond(!sf()); break;
        case 0x7a: jmp_cond(pf()); break;
        case 0x7b: jmp_cond(!pf()); break;
        case 0x7c: jmp_cond(sf() != of()); break;
        case 0x7d: jmp_cond(sf() == of()); break;
        case 0x7e: jmp_cond(zf() || (sf() != of())); break;
        case 0x7f: jmp_cond((sf() == of()) && !zf()); break;

        // --- immediate group ---------------------------------------------------------------
        case 0x80:
        case 0x82: {
            modrm_ = fetch();
            dst_ = get_rm_byte();
            // MAME: opcode 82 sign-extends the immediate to 32 bits, which makes ADD/ADC set CF
            // for negative immediates; opcode 80 zero-extends.
            src_ = op == 0x80 ? std::uint32_t(fetch()) : std::uint32_t(std::int32_t(std::int8_t(fetch())));
            if (modrm_ >= 0xc0) clk(ALU_RI8);
            else if ((modrm_ & 0x38) == 0x38) clk(ALU_MI8_RO);
            else clk(ALU_MI8);
            std::uint32_t t;
            switch (modrm_ & 0x38) {
                case 0x00: set_cfb(addb(0)); putback_rm_byte(std::uint8_t(dst_)); break;
                case 0x08: orb(); putback_rm_byte(std::uint8_t(dst_)); break;
                case 0x10: t = addb(cf() ? 1 : 0); putback_rm_byte(std::uint8_t(dst_)); set_cfb(t); break;
                case 0x18: t = subb(cf() ? 1 : 0); putback_rm_byte(std::uint8_t(dst_)); set_cfb(t); break;
                case 0x20: andb(); putback_rm_byte(std::uint8_t(dst_)); break;
                case 0x28: set_cfb(subb(0)); putback_rm_byte(std::uint8_t(dst_)); break;
                case 0x30: xorb(); putback_rm_byte(std::uint8_t(dst_)); break;
                default: set_cfb(subb(0)); break;  // CMP
            }
            break;
        }
        case 0x81:
        case 0x83: {
            modrm_ = fetch();
            dst_ = get_rm_word();
            if (op == 0x81) {
                src_ = fetch_word();
                if (modrm_ >= 0xc0) clk(ALU_RI16);
                else if ((modrm_ & 0x38) == 0x38) clk(ALU_MI16_RO);
                else clk(ALU_MI16);
            } else {
                src_ = std::uint16_t(std::int16_t(std::int8_t(fetch())));
                if (modrm_ >= 0xc0) clk(ALU_R16I8);
                else if ((modrm_ & 0x38) == 0x38) clk(ALU_M16I8_RO);
                else clk(ALU_M16I8);
            }
            std::uint32_t t;
            switch (modrm_ & 0x38) {
                case 0x00: set_cfw(addx(0)); putback_rm_word(std::uint16_t(dst_)); break;
                case 0x08: orw(); putback_rm_word(std::uint16_t(dst_)); break;
                case 0x10: t = addx(cf() ? 1 : 0); putback_rm_word(std::uint16_t(dst_)); set_cfw(t); break;
                case 0x18: t = subx(cf() ? 1 : 0); putback_rm_word(std::uint16_t(dst_)); set_cfw(t); break;
                case 0x20: andx(); putback_rm_word(std::uint16_t(dst_)); break;
                case 0x28: set_cfw(subx(0)); putback_rm_word(std::uint16_t(dst_)); break;
                case 0x30: xorw(); putback_rm_word(std::uint16_t(dst_)); break;
                default: set_cfw(subx(0)); break;  // CMP
            }
            break;
        }

        case 0x84: def_br8(); andb(); clkm(ALU_RR8, ALU_RM8); break;
        case 0x85: def_wr16(); andx(); clkm(ALU_RR16, ALU_RM16); break;
        case 0x86: def_br8(); set_reg_byte(std::uint8_t(dst_)); putback_rm_byte(std::uint8_t(src_)); clkm(XCHG_RR8, XCHG_RM8); break;
        case 0x87: def_wr16(); set_reg_word(std::uint16_t(dst_)); putback_rm_word(std::uint16_t(src_)); clkm(XCHG_RR16, XCHG_RM16); break;
        case 0x88: modrm_ = fetch(); src_ = reg_byte(); put_rm_byte(std::uint8_t(src_)); clkm(MOV_RR8, MOV_MR8); break;
        case 0x89: modrm_ = fetch(); src_ = reg_word(); put_rm_word(std::uint16_t(src_)); clkm(MOV_RR16, MOV_MR16); break;
        case 0x8a: modrm_ = fetch(); src_ = get_rm_byte(); set_reg_byte(std::uint8_t(src_)); clkm(MOV_RR8, MOV_RM8); break;
        case 0x8b: modrm_ = fetch(); src_ = get_rm_word(); set_reg_word(std::uint16_t(src_)); clkm(MOV_RR16, MOV_RM16); break;
        case 0x8c: modrm_ = fetch(); put_rm_word(sregs_[(modrm_ & 0x18) >> 3]); clkm(MOV_RS, MOV_MS); break;
        case 0x8d: modrm_ = fetch(); get_ea(); set_reg_word(eo_); clk(LEA); break;
        case 0x8e:  // MOV sreg, r/m16 (80186: CS or reg >= 4 raises #UD)
            modrm_ = fetch();
            src_ = get_rm_word();
            clkm(MOV_SR, MOV_SM);
            switch (modrm_ & 0x38) {
                case 0x00: sregs_[ES] = std::uint16_t(src_); break;
                case 0x10: sregs_[SS] = std::uint16_t(src_); no_interrupt_ = 1; break;
                case 0x18: sregs_[DS] = std::uint16_t(src_); break;
                default: interrupt(6); break;
            }
            break;
        case 0x8f: { modrm_ = fetch(); const std::uint16_t v = pop(); put_rm_word(v); clkm(POP_R16, POP_M16); break; }

        case 0x90: clk(NOP); break;
        case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: {
            const std::uint16_t tmp = w_[op & 7];
            w_[op & 7] = w_[AX];
            w_[AX] = tmp;
            clk(XCHG_AR16);
            break;
        }
        case 0x98: rb(AH) = (rb(AL) & 0x80) ? 0xff : 0; clk(CBW); break;
        case 0x99: w_[DX] = (rb(AH) & 0x80) ? 0xffff : 0; clk(CWD); break;
        case 0x9a: {  // CALL far
            const std::uint16_t tmp = fetch_word();
            const std::uint16_t tmp2 = fetch_word();
            push(sregs_[CS]);
            push(ip_);
            ip_ = tmp;
            sregs_[CS] = tmp2;
            clk(CALL_FAR);
            break;
        }
        case 0x9b:  // WAIT: stall until TEST is asserted
            if (!test_state_) {
                ip_ = std::uint16_t(ip_ - 1);
                idle();
            } else {
                clk(WAIT);
            }
            break;
        case 0x9c: push(compress_flags()); clk(PUSHF); break;
        case 0x9d: i_popf(); break;
        case 0x9e: expand_flags(std::uint16_t((compress_flags() & 0xff00) | (rb(AH) & 0xd5))); clk(SAHF); break;
        case 0x9f: rb(AH) = std::uint8_t(compress_flags()); clk(LAHF); break;

        case 0xa0: { const std::uint16_t addr = fetch_word(); rb(AL) = get_mem_b(DS, addr); clk(MOV_AM8); break; }
        case 0xa1: { const std::uint16_t addr = fetch_word(); w_[AX] = get_mem_w(DS, addr); clk(MOV_AM16); break; }
        case 0xa2: { const std::uint16_t addr = fetch_word(); put_mem_b(DS, addr, rb(AL)); clk(MOV_MA8); break; }
        case 0xa3: { const std::uint16_t addr = fetch_word(); put_mem_w(DS, addr, w_[AX]); clk(MOV_MA16); break; }
        case 0xa4: i_movsb(); break;
        case 0xa5: i_movsw(); break;
        case 0xa6: i_cmpsb(); break;
        case 0xa7: i_cmpsw(); break;
        case 0xa8: def_ald8(); andb(); clk(ALU_RI8); break;
        case 0xa9: def_axd16(); andx(); clk(ALU_RI16); break;
        case 0xaa: i_stosb(); break;
        case 0xab: i_stosw(); break;
        case 0xac: i_lodsb(); break;
        case 0xad: i_lodsw(); break;
        case 0xae: i_scasb(); break;
        case 0xaf: i_scasw(); break;

        case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
            rb(kByteReg[op & 7]) = fetch(); clk(MOV_RI8); break;
        case 0xb8: case 0xb9: case 0xba: case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf:
            w_[op & 7] = fetch_word(); clk(MOV_RI16); break;

        case 0xc0: {  // shift/rotate r/m8, imm8
            modrm_ = fetch();
            src_ = get_rm_byte();
            dst_ = src_;
            const int c = fetch() & 0x1f;
            clkm(ROT_REG_BASE, ROT_M8_BASE);
            icount_ -= kTiming[ROT_REG_BIT] * c;
            if (c) rotshift_byte(c);
            break;
        }
        case 0xc1: {  // shift/rotate r/m16, imm8
            modrm_ = fetch();
            src_ = get_rm_word();
            dst_ = src_;
            const int c = fetch() & 0x1f;
            clkm(ROT_REG_BASE, ROT_M16_BASE);
            icount_ -= kTiming[ROT_REG_BIT] * c;
            if (c) rotshift_word(c);
            break;
        }
        case 0xc2: { const std::uint16_t count = fetch_word(); ip_ = pop(); w_[SP] = std::uint16_t(w_[SP] + count); clk(RET_NEAR_IMM); break; }
        case 0xc3: ip_ = pop(); clk(RET_NEAR); break;
        case 0xc4: modrm_ = fetch(); set_reg_word(get_rm_word()); sregs_[ES] = getnext_rm_word(); clk(LOAD_PTR); break;
        case 0xc5: modrm_ = fetch(); set_reg_word(get_rm_word()); sregs_[DS] = getnext_rm_word(); clk(LOAD_PTR); break;
        case 0xc6: modrm_ = fetch(); put_imm_rm_byte(); clkm(MOV_RI8, MOV_MI8); break;
        case 0xc7: modrm_ = fetch(); put_imm_rm_word(); clkm(MOV_RI16, MOV_MI16); break;
        case 0xc8: {  // ENTER
            // MAME: SP is lowered by the frame size before the display entries are pushed, and
            // the entries are read relative to the new BP; correct for level 0, differs from
            // the chip for nesting levels >= 1. The level is not masked to 5 bits.
            std::uint16_t nb = fetch();
            nb = std::uint16_t(nb | (fetch() << 8));
            const int level = fetch();
            clk(!level ? ENTER0 : (level == 1) ? ENTER1 : ENTER_BASE);
            if (level > 1) icount_ -= level * kTiming[ENTER_COUNT];
            push(w_[BP]);
            w_[BP] = w_[SP];
            w_[SP] = std::uint16_t(w_[SP] - nb);
            for (int i = 1; i < level; i++) push(get_mem_w(SS, std::uint16_t(w_[BP] - i * 2)));
            if (level) push(w_[BP]);
            break;
        }
        case 0xc9: w_[SP] = w_[BP]; w_[BP] = pop(); clk(LEAVE); break;  // LEAVE
        case 0xca: {
            const std::uint16_t count = fetch_word();
            ip_ = pop();
            sregs_[CS] = pop();
            w_[SP] = std::uint16_t(w_[SP] + count);
            clk(RET_FAR_IMM);
            break;
        }
        case 0xcb: ip_ = pop(); sregs_[CS] = pop(); clk(RET_FAR); break;
        case 0xcc: interrupt(3); clk(INT3); break;
        case 0xcd: { const std::uint8_t n = fetch(); interrupt(n); clk(INT_IMM); break; }
        case 0xce:
            if (of()) { interrupt(4); clk(INTO_T); }
            else clk(INTO_NT);
            break;
        case 0xcf: ip_ = pop(); sregs_[CS] = pop(); i_popf(); clk(IRET); break;

        case 0xd0:  // shift/rotate r/m8, 1
            modrm_ = fetch();
            src_ = get_rm_byte();
            dst_ = src_;
            clkm(ROT_REG_1, ROT_M8_1);
            switch (modrm_ & 0x38) {
                case 0x00: rol_byte(); putback_rm_byte(std::uint8_t(dst_)); over_val_ = (src_ ^ dst_) & 0x80; break;
                case 0x08: ror_byte(); putback_rm_byte(std::uint8_t(dst_)); over_val_ = (src_ ^ dst_) & 0x80; break;
                case 0x10: rolc_byte(); putback_rm_byte(std::uint8_t(dst_)); over_val_ = (src_ ^ dst_) & 0x80; break;
                case 0x18: rorc_byte(); putback_rm_byte(std::uint8_t(dst_)); over_val_ = (src_ ^ dst_) & 0x80; break;
                case 0x30:
                case 0x20: shl_byte(1); over_val_ = (src_ ^ dst_) & 0x80; break;
                case 0x28: shr_byte(1); over_val_ = (src_ ^ dst_) & 0x80; break;
                default: shra_byte(1); over_val_ = 0; break;
            }
            break;
        case 0xd1:  // shift/rotate r/m16, 1
            modrm_ = fetch();
            src_ = get_rm_word();
            dst_ = src_;
            clkm(ROT_REG_1, ROT_M8_1);
            switch (modrm_ & 0x38) {
                case 0x00: rol_word(); putback_rm_word(std::uint16_t(dst_)); over_val_ = (src_ ^ dst_) & 0x8000; break;
                case 0x08: ror_word(); putback_rm_word(std::uint16_t(dst_)); over_val_ = (src_ ^ dst_) & 0x8000; break;
                case 0x10: rolc_word(); putback_rm_word(std::uint16_t(dst_)); over_val_ = (src_ ^ dst_) & 0x8000; break;
                case 0x18: rorc_word(); putback_rm_word(std::uint16_t(dst_)); over_val_ = (src_ ^ dst_) & 0x8000; break;
                case 0x30:
                case 0x20: shl_word(1); over_val_ = (src_ ^ dst_) & 0x8000; break;
                case 0x28: shr_word(1); over_val_ = (src_ ^ dst_) & 0x8000; break;
                default: shra_word(1); over_val_ = 0; break;
            }
            break;
        case 0xd2: {  // shift/rotate r/m8, CL (count masked to 5 bits on the 80186)
            modrm_ = fetch();
            src_ = get_rm_byte();
            dst_ = src_;
            const int c = rb(CL) & 0x1f;
            clkm(ROT_REG_BASE, ROT_M16_BASE);
            icount_ -= kTiming[ROT_REG_BIT] * c;
            if (c) rotshift_byte(c);
            break;
        }
        case 0xd3: {  // shift/rotate r/m16, CL
            modrm_ = fetch();
            src_ = get_rm_word();
            dst_ = src_;
            const int c = rb(CL) & 0x1f;
            clkm(ROT_REG_BASE, ROT_M16_BASE);
            icount_ -= kTiming[ROT_REG_BIT] * c;
            if (c) rotshift_word(c);
            break;
        }
        case 0xd4: {  // AAM
            const std::uint8_t base = fetch();
            if (!base) {
                interrupt(0);
                break;
            }
            rb(AH) = std::uint8_t(rb(AL) / base);
            rb(AL) = std::uint8_t(rb(AL) % base);
            set_szpf_w(w_[AX]);  // MAME: flags from the whole of AX
            clk(AAM);
            break;
        }
        case 0xd5: {  // AAD
            const std::uint8_t base = fetch();
            rb(AL) = std::uint8_t(rb(AH) * base + rb(AL));
            rb(AH) = 0;
            set_szpf_b(rb(AL));
            clk(AAD);
            break;
        }
        case 0xd6: rb(AL) = cf() ? 0xff : 0; clk(ALU_RR8); break;  // SALC
        case 0xd7: rb(AL) = get_mem_b(DS, std::uint16_t(w_[BX] + rb(AL))); clk(XLAT); break;
        case 0xd8: case 0xd9: case 0xda: case 0xdb: case 0xdc: case 0xdd: case 0xde: case 0xdf:  // ESC
            if (reloc_ & 0x8000) {  // escape trap enabled
                ip_ = prev_ip_;
                interrupt(7);
                break;
            }
            modrm_ = fetch();
            get_rm_byte();
            clk(NOP);
            if (modrm_ == 0xe0 && op == 0xdf) w_[AX] = 0xffff;  // FSTSW AX: no FPU present
            break;

        case 0xe0: {  // LOOPNE
            const int disp = std::int8_t(fetch());
            w_[CX] = std::uint16_t(w_[CX] - 1);
            if (!zf() && w_[CX]) { ip_ = std::uint16_t(ip_ + disp); clk(LOOP_T); }
            else clk(LOOP_NT);
            break;
        }
        case 0xe1: {  // LOOPE
            const int disp = std::int8_t(fetch());
            w_[CX] = std::uint16_t(w_[CX] - 1);
            if (zf() && w_[CX]) { ip_ = std::uint16_t(ip_ + disp); clk(LOOPE_T); }
            else clk(LOOPE_NT);
            break;
        }
        case 0xe2: {  // LOOP
            const int disp = std::int8_t(fetch());
            w_[CX] = std::uint16_t(w_[CX] - 1);
            if (w_[CX]) { ip_ = std::uint16_t(ip_ + disp); clk(LOOP_T); }
            else clk(LOOP_NT);
            break;
        }
        case 0xe3: {  // JCXZ
            const int disp = std::int8_t(fetch());
            if (w_[CX] == 0) { ip_ = std::uint16_t(ip_ + disp); clk(JCXZ_T); }
            else clk(JCXZ_NT);
            break;
        }
        case 0xe4: { const std::uint8_t port = fetch(); rb(AL) = io_rd8(port); clk(IN_IMM8); break; }
        case 0xe5: { const std::uint8_t port = fetch(); w_[AX] = io_rd16(port); clk(IN_IMM16); break; }
        case 0xe6: { const std::uint8_t port = fetch(); io_wr8_al(port); clk(OUT_IMM8); break; }
        case 0xe7: { const std::uint8_t port = fetch(); io_wr16(port, w_[AX]); clk(OUT_IMM16); break; }
        case 0xe8: {
            const std::int16_t tmp = std::int16_t(fetch_word());
            push(ip_);
            ip_ = std::uint16_t(ip_ + tmp);
            clk(CALL_NEAR);
            break;
        }
        case 0xe9: { const std::int16_t offset = std::int16_t(fetch_word()); ip_ = std::uint16_t(ip_ + offset); clk(JMP_NEAR); break; }
        case 0xea: {
            const std::uint16_t tmp = fetch_word();
            const std::uint16_t tmp1 = fetch_word();
            sregs_[CS] = tmp1;
            ip_ = tmp;
            clk(JMP_FAR);
            break;
        }
        case 0xeb: {
            const int tmp = std::int8_t(fetch());
            clk(JMP_SHORT);
            // Idle-loop skip for "JMP $". MAME burns the timeslice with icount %= 12; here the
            // loop is advanced by a whole number of iterations up to the end of the budget, which
            // is observably identical to executing it.
            if (tmp == -2 && no_interrupt_ == 0 && pending_irq_ == 0 && icount_ > 0 && in_run_ && !fire_trap_ &&
                dma_latency_ == 0 && !(dma_[0].drq_state && (dma_[0].control & kDmaStStop)) &&
                !(dma_[1].drq_state && (dma_[1].control & kDmaStStop))) {
                const int t = kTiming[JMP_SHORT];
                icount_ -= (icount_ / t) * t;
            }
            ip_ = std::uint16_t(ip_ + tmp);
            break;
        }
        case 0xec: rb(AL) = io_rd8(w_[DX]); clk(IN_DX8); break;
        case 0xed: w_[AX] = io_rd16(w_[DX]); clk(IN_DX16); break;
        case 0xee: io_wr8_al(w_[DX]); clk(OUT_DX8); break;
        case 0xef: io_wr16(w_[DX], w_[AX]); clk(OUT_DX16); break;

        case 0xf0:
        case 0xf1:  // LOCK (F1 is an alias)
            no_interrupt_ = 1;
            clk(NOP);
            break;
        case 0xf2:
        case 0xf3: {  // REP prefixes: the 80186 decoder handles INS/OUTS, the rest falls through
            const std::uint8_t next = repx_op();
            std::uint16_t c = w_[CX];
            bool handled = true;
            switch (next) {
                case 0x6c: clk(OVERRIDE); if (c) do { i_insb(); c--; } while (c > 0 && rep_continue()); break;
                case 0x6d: clk(OVERRIDE); if (c) do { i_insw(); c--; } while (c > 0 && rep_continue()); break;
                case 0x6e: clk(OVERRIDE); if (c) do { i_outsb(); c--; } while (c > 0 && rep_continue()); break;
                case 0x6f: clk(OVERRIDE); if (c) do { i_outsw(); c--; } while (c > 0 && rep_continue()); break;
                default:
                    // Back up and let the common decoder see the prefix again. MAME: a segment
                    // override after the REP prefix is charged twice on this path.
                    ip_ = std::uint16_t(ip_ - (1 + (seg_prefix_next_ ? 1 : 0)));
                    handled = false;
                    break;
            }
            if (handled) {
                w_[CX] = c;
                seg_prefix_ = false;
                seg_prefix_next_ = false;
                if (c) ip_ = prev_ip_;
                break;
            }
            rep_common(op);
            break;
        }
        case 0xf4:  // HLT
            halt_ = true;
            // With an interrupt already deliverable (e.g. STI; HLT) the CPU wakes at once; MAME
            // only loses the rest of its timeslice there, here that would be the whole budget.
            if ((pending_irq_ & kNmiIrq) || ((pending_irq_ & kIntIrq) && if_)) clk(HLT);
            else idle();
            break;
        case 0xf5: carry_val_ = !carry_val_; clk(FLAG_OPS); break;
        case 0xf6: {
            modrm_ = fetch();
            std::uint32_t tmp = get_rm_byte();
            switch (modrm_ & 0x38) {
                case 0x00:
                case 0x08:  // TEST (08 is an alias)
                    tmp &= fetch();
                    carry_val_ = over_val_ = 0;
                    set_szpf_b(tmp);
                    clkm(ALU_RI8, ALU_MI8_RO);
                    break;
                case 0x10:  // NOT
                    putback_rm_byte(std::uint8_t(~tmp));
                    clkm(NEGNOT_R8, NEGNOT_M8);
                    break;
                case 0x18:  // NEG
                    dst_ = 0;
                    src_ = tmp;
                    set_cfb(subb(0));
                    putback_rm_byte(std::uint8_t(dst_));
                    clkm(NEGNOT_R8, NEGNOT_M8);
                    break;
                case 0x20: {  // MUL
                    const std::uint32_t uresult = rb(AL) * tmp;
                    w_[AX] = std::uint16_t(uresult);
                    carry_val_ = over_val_ = (rb(AH) != 0) ? 1 : 0;
                    zero_val_ = w_[AX];
                    clkm(MUL_R8, MUL_M8);
                    break;
                }
                case 0x28: {  // IMUL (MAME: CF/OF set whenever AH != 0, even for a sign extension)
                    const int result = std::int16_t(std::int8_t(rb(AL))) * std::int16_t(std::int8_t(tmp));
                    w_[AX] = std::uint16_t(result);
                    carry_val_ = over_val_ = (rb(AH) != 0) ? 1 : 0;
                    zero_val_ = w_[AX];
                    clkm(IMUL_R8, IMUL_M8);
                    break;
                }
                case 0x30:  // DIV
                    if (tmp) {
                        std::uint32_t uresult = w_[AX];
                        const std::uint32_t uresult2 = uresult % tmp;
                        uresult /= tmp;
                        if (uresult > 0xff) {
                            interrupt(0);
                        } else {
                            rb(AL) = std::uint8_t(uresult);
                            rb(AH) = std::uint8_t(uresult2);
                            zero_val_ = rb(AL);
                        }
                    } else {
                        interrupt(0);
                    }
                    clkm(DIV_R8, DIV_M8);
                    break;
                default:  // IDIV (MAME: MF is always 1, so the lowest quotient is -127)
                    if (tmp) {
                        const std::int32_t dividend = std::int16_t(w_[AX]);
                        const std::int32_t divisor = std::int8_t(tmp);
                        const std::int32_t result = dividend / divisor;
                        const std::int32_t result2 = dividend % divisor;
                        const std::int32_t lower_bound = mf_ ? -0x7f : -0x80;
                        if (result > 0x7f || result < lower_bound) {
                            interrupt(0);
                        } else {
                            rb(AL) = std::uint8_t(result);
                            rb(AH) = std::uint8_t(result2);
                            zero_val_ = rb(AL);
                        }
                    } else {
                        interrupt(0);
                    }
                    clkm(IDIV_R8, IDIV_M8);
                    break;
            }
            break;
        }
        case 0xf7: {
            modrm_ = fetch();
            std::uint32_t tmp = get_rm_word();
            switch (modrm_ & 0x38) {
                case 0x00:
                case 0x08:  // TEST
                    tmp &= fetch_word();
                    carry_val_ = over_val_ = 0;
                    set_szpf_w(tmp);
                    clkm(ALU_RI16, ALU_MI16_RO);
                    break;
                case 0x10:  // NOT
                    putback_rm_word(std::uint16_t(~tmp));
                    clkm(NEGNOT_R16, NEGNOT_M16);
                    break;
                case 0x18:  // NEG
                    dst_ = 0;
                    src_ = tmp;
                    set_cfw(subx(0));
                    putback_rm_word(std::uint16_t(dst_));
                    clkm(NEGNOT_R16, NEGNOT_M16);
                    break;
                case 0x20: {  // MUL
                    const std::uint32_t uresult = w_[AX] * tmp;
                    w_[AX] = std::uint16_t(uresult);
                    w_[DX] = std::uint16_t(uresult >> 16);
                    carry_val_ = over_val_ = (w_[DX] != 0) ? 1 : 0;
                    zero_val_ = std::uint32_t(w_[AX] | w_[DX]);
                    clkm(MUL_R16, MUL_M16);
                    break;
                }
                case 0x28: {  // IMUL (MAME: CF/OF set whenever DX != 0)
                    const std::int32_t result = std::int32_t(std::int16_t(w_[AX])) * std::int32_t(std::int16_t(tmp));
                    w_[AX] = std::uint16_t(result);
                    w_[DX] = std::uint16_t(std::uint32_t(result) >> 16);
                    carry_val_ = over_val_ = (w_[DX] != 0) ? 1 : 0;
                    zero_val_ = std::uint32_t(w_[AX] | w_[DX]);
                    clkm(IMUL_R16, IMUL_M16);
                    break;
                }
                case 0x30:  // DIV
                    if (tmp) {
                        std::uint32_t uresult = (std::uint32_t(w_[DX]) << 16) | w_[AX];
                        const std::uint32_t uresult2 = uresult % tmp;
                        uresult /= tmp;
                        if (uresult > 0xffff) {
                            interrupt(0);
                        } else {
                            w_[AX] = std::uint16_t(uresult);
                            w_[DX] = std::uint16_t(uresult2);
                            zero_val_ = w_[AX];
                        }
                    } else {
                        interrupt(0);
                    }
                    clkm(DIV_R16, DIV_M16);
                    break;
                default:  // IDIV (lowest quotient -32767, see above)
                    if (tmp) {
                        const std::int32_t dividend = std::int32_t((std::uint32_t(w_[DX]) << 16) | w_[AX]);
                        const std::int32_t divisor = std::int16_t(tmp);
                        if (dividend == INT32_MIN && divisor == -1) {
                            interrupt(0);  // quotient overflow (and undefined in C++)
                        } else {
                            const std::int32_t result = dividend / divisor;
                            const std::int32_t result2 = dividend % divisor;
                            const std::int32_t lower_bound = mf_ ? -0x7fff : -0x8000;
                            if (result > 0x7fff || result < lower_bound) {
                                interrupt(0);
                            } else {
                                w_[AX] = std::uint16_t(result);
                                w_[DX] = std::uint16_t(result2);
                                zero_val_ = w_[AX];
                            }
                        }
                    } else {
                        interrupt(0);
                    }
                    clkm(IDIV_R16, IDIV_M16);
                    break;
            }
            break;
        }
        case 0xf8: carry_val_ = 0; clk(FLAG_OPS); break;
        case 0xf9: carry_val_ = 1; clk(FLAG_OPS); break;
        case 0xfa: if_ = 0; clk(FLAG_OPS); break;
        case 0xfb: if_ = 1; no_interrupt_ = 1; clk(FLAG_OPS); break;
        case 0xfc: df_ = 0; clk(FLAG_OPS); break;
        case 0xfd: df_ = 1; clk(FLAG_OPS); break;
        case 0xfe: {
            modrm_ = fetch();
            const std::uint32_t tmp = get_rm_byte();
            std::uint32_t tmp1;
            switch (modrm_ & 0x38) {
                case 0x00:  // INC
                    tmp1 = tmp + 1;
                    over_val_ = (tmp == 0x7f);
                    set_af(tmp1, tmp, 1);
                    set_szpf_b(tmp1);
                    putback_rm_byte(std::uint8_t(tmp1));
                    clkm(INCDEC_R8, INCDEC_M8);
                    break;
                case 0x08:  // DEC
                    tmp1 = tmp - 1;
                    over_val_ = (tmp == 0x80);
                    set_af(tmp1, tmp, 1);
                    set_szpf_b(tmp1);
                    putback_rm_byte(std::uint8_t(tmp1));
                    clkm(INCDEC_R8, INCDEC_M8);
                    break;
                default: break;  // MAME: unimplemented forms do nothing and take no time
            }
            break;
        }
        case 0xff: {
            modrm_ = fetch();
            const std::uint32_t tmp = get_rm_word();
            std::uint32_t tmp1;
            switch (modrm_ & 0x38) {
                case 0x00:  // INC
                    tmp1 = tmp + 1;
                    over_val_ = (tmp == 0x7fff);
                    set_af(tmp1, tmp, 1);
                    set_szpf_w(tmp1);
                    putback_rm_word(std::uint16_t(tmp1));
                    clkm(INCDEC_R16, INCDEC_M16);
                    break;
                case 0x08:  // DEC
                    tmp1 = tmp - 1;
                    over_val_ = (tmp == 0x8000);
                    set_af(tmp1, tmp, 1);
                    set_szpf_w(tmp1);
                    putback_rm_word(std::uint16_t(tmp1));
                    clkm(INCDEC_R16, INCDEC_M16);
                    break;
                case 0x10:  // CALL r/m16
                    push(ip_);
                    ip_ = std::uint16_t(tmp);
                    clkm(CALL_R16, CALL_M16);
                    break;
                case 0x18:  // CALL FAR m16:16
                    tmp1 = sregs_[CS];
                    sregs_[CS] = getnext_rm_word();
                    push(std::uint16_t(tmp1));
                    push(ip_);
                    ip_ = std::uint16_t(tmp);
                    clk(CALL_M32);
                    break;
                case 0x20:  // JMP r/m16
                    ip_ = std::uint16_t(tmp);
                    clkm(JMP_R16, JMP_M16);
                    break;
                case 0x28:  // JMP FAR m16:16
                    ip_ = std::uint16_t(tmp);
                    sregs_[CS] = getnext_rm_word();
                    clk(JMP_M32);
                    break;
                case 0x30:  // PUSH r/m16
                    push(std::uint16_t(tmp));
                    clkm(PUSH_R16, PUSH_M16);
                    break;
                default:
                    icount_ -= 10;
                    break;
            }
            break;
        }

        default:  // 0F: invalid opcode on the 80186 (#UD)
            icount_ -= 10;
            interrupt(6);
            break;
    }
}

// Common REP/REPNE handling (i86.cpp F2/F3), reached after the 80186 decoder passed the prefix on.
void Cpu::rep_common(std::uint8_t op) {
    bool invalid = false;
    const std::uint8_t next = repx_op();
    std::uint16_t c = w_[CX];
    const bool repe = op == 0xf3;
    // CMPS/SCAS stop when ZF differs from the prefix condition.
    auto keep = [&] { return repe ? zf() : !zf(); };

    switch (next) {
        case 0xa4: clk(OVERRIDE); if (c) do { i_movsb(); c--; } while (c > 0 && rep_continue()); break;
        case 0xa5: clk(OVERRIDE); if (c) do { i_movsw(); c--; } while (c > 0 && rep_continue()); break;
        case 0xa6: clk(OVERRIDE); if (c) do { i_cmpsb(); c--; } while (c > 0 && keep() && rep_continue()); break;
        case 0xa7: clk(OVERRIDE); if (c) do { i_cmpsw(); c--; } while (c > 0 && keep() && rep_continue()); break;
        case 0xaa: clk(OVERRIDE); if (c) do { i_stosb(); c--; } while (c > 0 && rep_continue()); break;
        case 0xab: clk(OVERRIDE); if (c) do { i_stosw(); c--; } while (c > 0 && rep_continue()); break;
        case 0xac: clk(OVERRIDE); if (c) do { i_lodsb(); c--; } while (c > 0 && rep_continue()); break;
        case 0xad: clk(OVERRIDE); if (c) do { i_lodsw(); c--; } while (c > 0 && rep_continue()); break;
        case 0xae: clk(OVERRIDE); if (c) do { i_scasb(); c--; } while (c > 0 && keep() && rep_continue()); break;
        case 0xaf: clk(OVERRIDE); if (c) do { i_scasw(); c--; } while (c > 0 && keep() && rep_continue()); break;
        default:
            // Not a string instruction: back up so it executes normally next.
            ip_ = std::uint16_t(ip_ - 1);
            invalid = true;
            break;
    }
    if (invalid) return;
    w_[CX] = c;
    seg_prefix_ = false;
    seg_prefix_next_ = false;
    // Restart the instruction if the count did not run out (unless CMPS/SCAS terminated).
    if (c && !(!keep() && (next & 6) == 6)) ip_ = prev_ip_;
}

} // namespace offroad::i186
