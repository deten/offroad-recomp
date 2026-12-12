#pragma once
// C++ spellings of the shared instruction semantics in z80_sem.h, for the interpreter.
// They only forward: z80_sem.h stays the single definition of every instruction.
#include "cpu/z80/z80.h"

namespace offroad::z80 {

inline const std::uint8_t (&kSZ)[256] = z80_sz;
inline const std::uint8_t (&kSZP)[256] = z80_szp;

inline std::uint8_t rd8(Cpu& c, std::uint16_t a) { return z80_rd8(&c, a); }
inline void wr8(Cpu& c, std::uint16_t a, std::uint8_t v) { z80_wr8(&c, a, v); }
inline std::uint16_t rd16(Cpu& c, std::uint16_t a) { return z80_rd16(&c, a); }
inline void wr16(Cpu& c, std::uint16_t a, std::uint16_t v) { z80_wr16(&c, a, v); }
inline std::uint8_t in8(Cpu& c, std::uint16_t port) { return z80_in8(&c, port); }
inline void out8(Cpu& c, std::uint16_t port, std::uint8_t v) { z80_out8(&c, port, v); }
inline void push16(Cpu& c, std::uint16_t v) { z80_push16(&c, v); }
inline std::uint16_t pop16(Cpu& c) { return z80_pop16(&c); }
inline void inc_r(Cpu& c) { z80_inc_r(&c, 1); }

inline std::uint8_t inc8(Cpu& c, std::uint8_t v) { return z80_inc8(&c, v); }
inline std::uint8_t dec8(Cpu& c, std::uint8_t v) { return z80_dec8(&c, v); }
inline void alu(Cpu& c, int op, std::uint8_t v) { z80_alu(&c, op, v); }
inline void sub8(Cpu& c, std::uint8_t v, int carry) { z80_sub8(&c, v, carry); }
inline std::uint16_t add16(Cpu& c, std::uint16_t a, std::uint16_t b) { return z80_add16(&c, a, b); }
inline std::uint16_t adc16(Cpu& c, std::uint16_t a, std::uint16_t b) { return z80_adc16(&c, a, b); }
inline std::uint16_t sbc16(Cpu& c, std::uint16_t a, std::uint16_t b) { return z80_sbc16(&c, a, b); }
inline void rlca(Cpu& c) { z80_rlca(&c); }
inline void rrca(Cpu& c) { z80_rrca(&c); }
inline void rla(Cpu& c) { z80_rla(&c); }
inline void rra(Cpu& c) { z80_rra(&c); }
inline void daa(Cpu& c) { z80_daa(&c); }
inline void cpl(Cpu& c) { z80_cpl(&c); }
inline void neg(Cpu& c) { z80_neg(&c); }
inline void scf(Cpu& c) { z80_scf(&c); }
inline void ccf(Cpu& c) { z80_ccf(&c); }
inline std::uint8_t rot(Cpu& c, int op, std::uint8_t v) { return z80_rot(&c, op, v); }
inline void bit(Cpu& c, int n, std::uint8_t v, std::uint8_t xy) { z80_bit(&c, n, v, xy); }
inline void in_flags(Cpu& c, std::uint8_t v) { z80_in_flags(&c, v); }
inline void block_io_flags(Cpu& c, std::uint8_t v, unsigned k) { z80_block_io_flags(&c, v, k); }
inline bool cond(const Cpu& c, int y) { return z80_cond(&c, y) != 0; }

} // namespace offroad::z80
