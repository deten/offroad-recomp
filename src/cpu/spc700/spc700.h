#pragma once
// Sony SPC700 CPU core: the processor of the SNES sound unit (S-SMP). It runs the sound
// program the game uploads, at 1.024 MHz, against 64 KB of RAM and the unit's registers.
//
// Every documented instruction, with the cycle count of each (branches taken cost two
// more). Memory goes through the bus one access at a time, including the dummy reads some
// stores make, because reading a timer counter ($FD-$FF) clears it.
#include <cstdint>

#include "core/state_io.h"

namespace offroad::spc700 {

enum Flag : std::uint8_t { C = 0x01, Z = 0x02, I = 0x04, H = 0x08, B = 0x10, P = 0x20, V = 0x40, N = 0x80 };

struct Bus {
    void* ctx = nullptr;
    std::uint8_t (*read)(void* ctx, std::uint16_t addr) = nullptr;
    void (*write)(void* ctx, std::uint16_t addr, std::uint8_t v) = nullptr;
};

class Cpu {
public:
    Bus* bus = nullptr;
    std::uint8_t a = 0, x = 0, y = 0, sp = 0xef, psw = 0x02;
    std::uint16_t pc = 0;
    bool halted = false;  // SLEEP or STOP: nothing but a reset brings it back

    // Runs one instruction; returns its cycles.
    int step();

    void serialize(StateIO& st) { st.io(a, x, y, sp, psw, pc, halted); }

private:
    std::uint8_t rd(std::uint16_t a_) { return bus->read(bus->ctx, a_); }
    void wr(std::uint16_t a_, std::uint8_t v) { bus->write(bus->ctx, a_, v); }
    std::uint8_t fetch() { return rd(pc++); }
    std::uint16_t fetch16() {
        const std::uint8_t lo = fetch();
        return std::uint16_t(lo | fetch() << 8);
    }
    std::uint16_t dp(std::uint8_t o) const { return std::uint16_t(((psw & P) ? 0x100 : 0) | o); }
    std::uint16_t rd16_dp(std::uint8_t o) {  // a word in the direct page; the high byte wraps in the page
        const std::uint8_t lo = rd(dp(o));
        return std::uint16_t(lo | rd(dp(std::uint8_t(o + 1))) << 8);
    }
    void push(std::uint8_t v) { wr(std::uint16_t(0x100 | sp--), v); }
    std::uint8_t pull() { return rd(std::uint16_t(0x100 | ++sp)); }
    void nz(std::uint8_t v) { psw = std::uint8_t((psw & ~(N | Z)) | (v & 0x80) | (v ? 0 : Z)); }
    void nz16(std::uint16_t v) { psw = std::uint8_t((psw & ~(N | Z)) | ((v >> 8) & 0x80) | (v ? 0 : Z)); }
    void set(Flag f, bool on) { psw = std::uint8_t(on ? (psw | f) : (psw & ~f)); }

    std::uint8_t adc(std::uint8_t l, std::uint8_t r);
    std::uint8_t sbc(std::uint8_t l, std::uint8_t r) { return adc(l, std::uint8_t(~r)); }
    void cmp(std::uint8_t l, std::uint8_t r);
    std::uint8_t alu(int op, std::uint8_t l, std::uint8_t r);  // OR AND EOR CMP ADC SBC by opcode row
    int branch(bool taken);
};

// Instruction length in bytes, for tests and disassembly.
int instruction_length(std::uint8_t op);

} // namespace offroad::spc700
