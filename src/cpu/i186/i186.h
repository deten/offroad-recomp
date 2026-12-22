#pragma once
#include <cstdint>

#include "core/state_io.h"

// Intel 80186 CPU core with its integrated peripherals (interrupt controller, three timers,
// two DMA channels, chip-select unit, relocatable peripheral control block).
//
// Based on MAME's i86/i186 cores (BSD-3-Clause; CPU core by Carl and earlier contributors,
// peripheral code by Phill Harvey-Smith, Aaron Giles and Paul Leaman). Instruction semantics,
// the 80186 cycle table and the peripheral register behaviour follow MAME, including its known
// quirks (marked "MAME:" in the source). The scheduler-driven parts of MAME (timer expiry,
// input-line synchronisation) are replaced by a cycle-driven model: timer events are kept as
// absolute CPU-cycle deadlines and are serviced before every instruction.
//
// Layout:
//  - i186.cpp        decoder/dispatcher, instruction semantics, interrupt entry, stepping.
//  - i186_periph.cpp interrupt controller, timers, DMA, peripheral control block.
//  - i186_internal.h bus access helpers shared by both.
namespace offroad::i186 {

struct Bus {
    void* ctx = nullptr;
    // Fast path: 4 KB pages over the 1 MB space; nullptr = use the callbacks.
    const std::uint8_t* rd[256] = {};
    std::uint8_t* wr[256] = {};
    std::uint8_t (*mem_r8)(void* ctx, std::uint32_t addr) = nullptr;
    void (*mem_w8)(void* ctx, std::uint32_t addr, std::uint8_t v) = nullptr;
    // External I/O (the PCB is handled inside the CPU and never reaches these).
    // 16-bit accesses arrive as one call with mask 0xffff; 8-bit accesses use mask 0x00ff
    // (even port, data in bits 0-7) or 0xff00 (odd port, data in bits 8-15), port word-aligned.
    std::uint16_t (*io_r16)(void* ctx, std::uint16_t port, std::uint16_t mask) = nullptr;
    void (*io_w16)(void* ctx, std::uint16_t port, std::uint16_t v, std::uint16_t mask) = nullptr;
    // Same lane convention for memory-mapped peripherals: used for a page whose rd/wr entry is
    // nullptr; if these are null, accesses fall back to mem_r8/mem_w8 (one call per byte).
    std::uint16_t (*mem_r16)(void* ctx, std::uint32_t addr, std::uint16_t mask) = nullptr;
    void (*mem_w16)(void* ctx, std::uint32_t addr, std::uint16_t v, std::uint16_t mask) = nullptr;
    void (*chip_select)(void* ctx, int offset, std::uint16_t data) = nullptr;
    void (*tmrout)(void* ctx, int which, int state) = nullptr;  // which = 0 or 1

    // Map [start, start+len) to memory (both multiples of 4 KB). nullptr unmaps.
    void map_read(std::uint32_t start, std::uint32_t len, const std::uint8_t* mem);
    void map_write(std::uint32_t start, std::uint32_t len, std::uint8_t* mem);
};

class Cpu {
public:
    enum Reg { AX = 0, CX, DX, BX, SP, BP, SI, DI };
    enum Sreg { ES = 0, CS, SS, DS };

    struct TimerState {
        std::uint16_t control = 0, maxA = 0, maxB = 0, count = 0;
        bool active = false;          // expiry event scheduled (MAME: emu_timer enabled)
        std::uint64_t expire = 0;     // absolute CPU cycle of the scheduled expiry
    };
    struct DmaState {
        bool drq_state = false;
        std::uint32_t source = 0, dest = 0;
        std::uint16_t count = 0, control = 0;
    };
    struct IntrState {
        std::uint8_t vector = 0, pending = 0;
        std::uint16_t ack_mask = 0, priority_mask = 0, in_service = 0, request = 0, status = 0, poll_status = 0;
        std::uint16_t timer[3] = {}, dma[2] = {}, ext[4] = {};
        std::uint8_t ext_state = 0;
    };
    struct MemState {
        std::uint16_t lower = 0, upper = 0, middle = 0, middle_size = 0, peripheral = 0;
    };

    Bus* bus = nullptr;
    std::uint64_t cycles = 0;  // CPU clocks (8 MHz), including halted/reset time

    Cpu();
    void reset();
    // Everything but the bus. Saved between steps, so the per-step budget fields are
    // idle then; they are kept anyway so a state is a complete copy.
    void serialize(StateIO& s) {
        s.io(cycles, w_, sregs_, ip_, prev_ip_, sign_val_, aux_val_, over_val_, zero_val_, carry_val_, parity_val_,
             tf_, if_, df_, iopl_, nt_, mf_, pending_irq_, nmi_state_, no_interrupt_, fire_trap_, test_state_, halt_,
             reset_line_, prefix_seg_, seg_prefix_, seg_prefix_next_, ea_, eo_, modrm_, dst_, src_, icount_, budget_,
             in_run_, break_step_, run_target_, step_limit_, next_event_, in_timer_cb_, timer_cb_time_);
        for (auto& t : timer_) s.io(t.control, t.maxA, t.maxB, t.count, t.active, t.expire);
        for (auto& d : dma_) s.io(d.drq_state, d.source, d.dest, d.count, d.control);
        s.io(intr_.vector, intr_.pending, intr_.ack_mask, intr_.priority_mask, intr_.in_service, intr_.request,
             intr_.status, intr_.poll_status, intr_.timer, intr_.dma, intr_.ext, intr_.ext_state);
        s.io(mem_.lower, mem_.upper, mem_.middle, mem_.middle_size, mem_.peripheral, last_dma_, dma_latency_, reloc_);
        s.check(prefix_seg_ >= 0 && prefix_seg_ < 4 && icount_ == 0 && budget_ == 0 && !in_timer_cb_ &&
                intr_.priority_mask <= 7 && dma_latency_ >= 0 && dma_latency_ <= 8 && cycles < kStateMaxClock);
        // A timer long overdue would run all it missed at once.
        for (const auto& t : timer_) s.check(!t.active || t.expire + 100'000 >= cycles || t.expire > cycles);
        if (s.loading() && s.ok()) update_next_event();
    }
    // One instruction (or DMA transfer, or interrupt entry plus the first handler instruction as
    // MAME does, or idle while halted/waiting/held in reset). Returns clocks.
    int step();
    // Runs until cycles >= target. The target also bounds idle periods (HLT, WAIT, reset) and
    // long REP sequences, so prefer this to calling step() in a loop.
    void run_until(std::uint64_t target) {
        run_target_ = target;
        while (cycles < target) step();
    }

    // Input lines, with MAME semantics.
    void set_reset(bool asserted);         // held in reset while asserted; release restarts at FFFF:0000
    void set_int0(bool state) { external_int(0, state); }
    void set_int1(bool state) { external_int(1, state); }
    void set_int2(bool state) { external_int(2, state); }
    void set_int3(bool state) { external_int(3, state); }
    void set_test(bool asserted) { test_state_ = asserted; }  // WAIT stalls while not asserted
    void set_nmi(bool asserted);
    void set_drq(int which, bool state) { dma_[which & 1].drq_state = state; }  // level; serviced before each instruction
    void set_tmrin(int which, bool state) { external_tmrin(which & 1, state); }
    // Performs one DMA transfer immediately (MAME dma_sync_req).
    void dma_request(int which) { drq_callback(which & 1); }

    // Precise time for bus/peripheral callbacks: inside a timer expiry (TMROUT, timer DMA,
    // timer interrupt) this is the exact deadline; during an instruction it is the instruction
    // start plus the clocks charged so far; between steps it equals `cycles`.
    std::uint64_t current_cycle() const { return now(); }

    // --- accessors for tests/debug ----------------------------------------------------
    std::uint16_t reg(int r) const { return w_[r & 7]; }
    void set_reg(int r, std::uint16_t v) { w_[r & 7] = v; }
    std::uint16_t sreg(int s) const { return sregs_[s & 3]; }
    void set_sreg(int s, std::uint16_t v) { sregs_[s & 3] = v; }
    std::uint16_t ip() const { return ip_; }
    void set_ip(std::uint16_t v) { ip_ = prev_ip_ = v; }
    std::uint16_t cs() const { return sregs_[CS]; }
    std::uint32_t pc() const { return ((std::uint32_t(sregs_[CS]) << 4) + ip_) & 0xfffff; }
    std::uint16_t flags() const { return compress_flags(); }
    void set_flags(std::uint16_t f) { expand_flags(f); }
    bool halted() const { return halt_; }
    bool in_reset() const { return reset_line_; }
    bool int_line() const { return (pending_irq_ & kIntIrq) != 0; }
    std::uint16_t relocation() const { return reloc_; }
    const TimerState& timer(int i) const { return timer_[i]; }
    const DmaState& dma(int i) const { return dma_[i]; }
    const IntrState& intr() const { return intr_; }
    const MemState& chip_selects() const { return mem_; }

private:
    static constexpr std::uint32_t kIntIrq = 0x01;
    static constexpr std::uint32_t kNmiIrq = 0x02;

    // --- registers (MAME representation: lazily evaluated flags) -----------------------
    std::uint16_t w_[8] = {};
    std::uint16_t sregs_[4] = {};
    std::uint16_t ip_ = 0, prev_ip_ = 0;
    std::int32_t sign_val_ = 0;
    std::uint32_t aux_val_ = 0, over_val_ = 0, zero_val_ = 1, carry_val_ = 0, parity_val_ = 1;
    std::uint8_t tf_ = 0, if_ = 0, df_ = 0, iopl_ = 3, nt_ = 1, mf_ = 1;
    std::uint32_t pending_irq_ = 0;
    bool nmi_state_ = false;
    std::uint8_t no_interrupt_ = 0, fire_trap_ = 0;
    bool test_state_ = true;
    bool halt_ = false;
    bool reset_line_ = false;
    int prefix_seg_ = 0;
    bool seg_prefix_ = false, seg_prefix_next_ = false;

    // decode temporaries
    std::uint32_t ea_ = 0;
    std::uint16_t eo_ = 0;
    std::uint8_t modrm_ = 0;
    std::uint32_t dst_ = 0, src_ = 0;

    // --- execution budget for the current step ----------------------------------------
    int icount_ = 0, budget_ = 0;
    bool in_run_ = false;          // inside run_until: idle may consume the whole budget
    bool break_step_ = false;      // an event appeared mid-step: stop REP iterations
    std::uint64_t run_target_ = 0;
    std::uint64_t step_limit_ = 0;
    std::uint64_t next_event_ = ~std::uint64_t(0);
    bool in_timer_cb_ = false;
    std::uint64_t timer_cb_time_ = 0;

    // --- integrated peripherals --------------------------------------------------------
    TimerState timer_[3];
    DmaState dma_[2];
    IntrState intr_;
    MemState mem_;
    bool last_dma_ = false;
    int dma_latency_ = 0;
    std::uint16_t reloc_ = 0;

    // core (i186.cpp)
    void execute();
    void rep_common(std::uint8_t op);
    void interrupt(int int_num);
    void idle();
    void set_int_line(bool state);
    std::uint16_t compress_flags() const;
    void expand_flags(std::uint16_t f);

    // instruction helpers (i186.cpp); names follow MAME's i86inline.h
    void clk(int t);
    void clkm(int t_reg, int t_mem);
    bool rep_continue() const { return icount_ > 0 && !break_step_; }
    std::uint8_t& rb(int byte_index) { return reinterpret_cast<std::uint8_t*>(w_)[byte_index]; }
    std::uint8_t fetch();
    std::uint16_t fetch_word();
    std::uint8_t repx_op();
    std::uint32_t calc_addr(int seg, std::uint16_t offset, bool allow_override = true) const;
    std::uint32_t get_ea();
    bool pcb_mem(std::uint32_t a) const { return (reloc_ & 0x1000) && ((a >> 8) & 0xfff) == (reloc_ & 0xfffu); }
    bool pcb_io(std::uint16_t port) const { return !(reloc_ & 0x1000) && unsigned(port >> 8) == (reloc_ & 0xffu); }
    std::uint8_t cpu_rd8(std::uint32_t a);
    std::uint16_t cpu_rd16(std::uint32_t a);
    void cpu_wr8(std::uint32_t a, std::uint8_t v);
    void cpu_wr16(std::uint32_t a, std::uint16_t v);
    std::uint8_t io_rd8(std::uint16_t port);
    std::uint16_t io_rd16(std::uint16_t port);
    void io_wr8(std::uint16_t port, std::uint8_t v);
    void io_wr8_al(std::uint16_t port);
    void io_wr16(std::uint16_t port, std::uint16_t v);
    std::uint8_t get_rm_byte();
    std::uint16_t get_rm_word();
    std::uint16_t getnext_rm_word();
    void putback_rm_byte(std::uint8_t v);
    void putback_rm_word(std::uint16_t v);
    void put_rm_byte(std::uint8_t v);
    void put_rm_word(std::uint16_t v);
    void put_imm_rm_byte();
    void put_imm_rm_word();
    std::uint8_t reg_byte();
    std::uint16_t reg_word() const { return w_[(modrm_ >> 3) & 7]; }
    void set_reg_byte(std::uint8_t v);
    void set_reg_word(std::uint16_t v) { w_[(modrm_ >> 3) & 7] = v; }
    void def_br8();
    void def_wr16();
    void def_r8b();
    void def_r16w();
    void def_ald8();
    void def_axd16();
    std::uint8_t get_mem_b(int seg, std::uint16_t off) { return cpu_rd8(calc_addr(seg, off)); }
    std::uint16_t get_mem_w(int seg, std::uint16_t off) { return cpu_rd16(calc_addr(seg, off)); }
    void put_mem_b(int seg, std::uint16_t off, std::uint8_t v) { cpu_wr8(calc_addr(seg, off), v); }
    void put_mem_w(int seg, std::uint16_t off, std::uint16_t v) { cpu_wr16(calc_addr(seg, off), v); }
    void push(std::uint16_t v);
    std::uint16_t pop();

    bool cf() const { return carry_val_ != 0; }
    bool sf() const { return sign_val_ < 0; }
    bool zf() const { return zero_val_ == 0; }
    bool pf() const;
    bool af() const { return aux_val_ != 0; }
    bool of() const { return over_val_ != 0; }
    void set_cfb(std::uint32_t x) { carry_val_ = x & 0x100; }
    void set_cfw(std::uint32_t x) { carry_val_ = x & 0x10000; }
    void set_af(std::uint32_t x, std::uint32_t y, std::uint32_t z) { aux_val_ = (x ^ (y ^ z)) & 0x10; }
    void set_szpf_b(std::uint32_t x);
    void set_szpf_w(std::uint32_t x);
    std::uint32_t addb(std::uint32_t c);
    std::uint32_t addx(std::uint32_t c);
    std::uint32_t subb(std::uint32_t b);
    std::uint32_t subx(std::uint32_t b);
    void orb();
    void orw();
    void andb();
    void andx();
    void xorb();
    void xorw();
    void rol_byte();
    void rol_word();
    void ror_byte();
    void ror_word();
    void rolc_byte();
    void rolc_word();
    void rorc_byte();
    void rorc_word();
    void shl_byte(int c);
    void shl_word(int c);
    void shr_byte(int c);
    void shr_word(int c);
    void shra_byte(int c);
    void shra_word(int c);
    void rotshift_byte(int c);
    void rotshift_word(int c);
    void inc_word_reg(int r);
    void dec_word_reg(int r);
    void jmp_cond(bool cond);
    void adj4(int param1, int param2);
    void adjb(int param1, int param2);
    void i_insb();
    void i_insw();
    void i_outsb();
    void i_outsw();
    void i_movsb();
    void i_movsw();
    void i_cmpsb();
    void i_cmpsw();
    void i_stosb();
    void i_stosw();
    void i_lodsb();
    void i_lodsw();
    void i_scasb();
    void i_scasw();
    void i_popf();
    std::uint16_t str_step(int size) const { return std::uint16_t(df_ ? -size : size); }

    // bus helpers (i186_internal.h)
    std::uint8_t bus_rd8(std::uint32_t a) const;
    std::uint16_t bus_rd16(std::uint32_t a) const;
    void bus_wr8(std::uint32_t a, std::uint8_t v);
    void bus_wr16(std::uint32_t a, std::uint16_t v);
    std::uint8_t ext_io_rd8(std::uint32_t port) const;
    std::uint16_t ext_io_rd16(std::uint32_t port) const;
    void ext_io_wr8(std::uint32_t port, std::uint8_t v);
    void ext_io_wr16(std::uint32_t port, std::uint16_t v);

    // peripherals (i186_periph.cpp)
    std::uint64_t now() const;
    void timer_adjust(int which, std::uint64_t delay);
    void timer_stop(int which);
    void update_next_event();
    void process_timers();
    void periph_reset();
    std::uint8_t inta_callback();
    std::uint8_t int_callback();
    void update_interrupt_state();
    void handle_eoi(int data);
    void external_int(int int_num, bool state);
    void timer_elapsed(int which);
    void restart_timer(int which);
    void internal_timer_sync(int which);
    void internal_timer_update(int which, int new_count, int new_maxA, int new_maxB, int new_control);
    void external_tmrin(int which, bool state);
    void inc_timer(int which);
    void update_dma_control(int which, int new_control);
    void drq_callback(int which);
    std::uint16_t internal_port_r(int offset, std::uint16_t mem_mask = 0xffff);
    void internal_port_w(int offset, std::uint16_t data);
    void chip_select_out(int offset, std::uint16_t data);
    void tmrout_out(int which, int state);
};

} // namespace offroad::i186
