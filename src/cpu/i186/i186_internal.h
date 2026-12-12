#pragma once
// Bus access helpers shared by the 80186 core and its peripherals.
// "bus_*" access the 1 MB program space directly (instruction fetch and DMA use these, so they
// never see a memory-mapped PCB, as in MAME). "ext_io_*" access external I/O (DMA uses these
// directly; CPU I/O instructions check the PCB first).
#include "cpu/i186/i186.h"

namespace offroad::i186 {

// Lane masks for a byte at an even/odd address on the 16-bit bus.
inline std::uint16_t lane_mask(std::uint32_t a) { return (a & 1) ? std::uint16_t(0xff00) : std::uint16_t(0x00ff); }

inline std::uint8_t Cpu::bus_rd8(std::uint32_t a) const {
    a &= 0xfffff;
    if (const std::uint8_t* p = bus->rd[a >> 12]) return p[a & 0xfff];
    if (bus->mem_r16) {
        const std::uint16_t v = bus->mem_r16(bus->ctx, a & ~1u, lane_mask(a));
        return std::uint8_t((a & 1) ? v >> 8 : v);
    }
    if (bus->mem_r8) return bus->mem_r8(bus->ctx, a);
    return 0;
}

inline std::uint16_t Cpu::bus_rd16(std::uint32_t a) const {
    a &= 0xfffff;
    if ((a & 0xfff) != 0xfff) {
        if (const std::uint8_t* p = bus->rd[a >> 12]) {
            const std::uint32_t o = a & 0xfff;
            return std::uint16_t(p[o] | (p[o + 1] << 8));
        }
        if (!(a & 1) && bus->mem_r16) return bus->mem_r16(bus->ctx, a, 0xffff);
    }
    // Unaligned (or page-straddling) words are two byte accesses, like MAME's read_word_unaligned.
    return std::uint16_t(bus_rd8(a) | (bus_rd8((a + 1) & 0xfffff) << 8));
}

inline void Cpu::bus_wr8(std::uint32_t a, std::uint8_t v) {
    a &= 0xfffff;
    if (std::uint8_t* p = bus->wr[a >> 12]) {
        p[a & 0xfff] = v;
    } else if (bus->mem_w16) {
        bus->mem_w16(bus->ctx, a & ~1u, std::uint16_t((a & 1) ? v << 8 : v), lane_mask(a));
    } else if (bus->mem_w8) {
        bus->mem_w8(bus->ctx, a, v);
    }
}

inline void Cpu::bus_wr16(std::uint32_t a, std::uint16_t v) {
    a &= 0xfffff;
    if ((a & 0xfff) != 0xfff) {
        if (std::uint8_t* p = bus->wr[a >> 12]) {
            const std::uint32_t o = a & 0xfff;
            p[o] = std::uint8_t(v);
            p[o + 1] = std::uint8_t(v >> 8);
            return;
        }
        if (!(a & 1) && bus->mem_w16) {
            bus->mem_w16(bus->ctx, a, v, 0xffff);
            return;
        }
    }
    bus_wr8(a, std::uint8_t(v));
    bus_wr8((a + 1) & 0xfffff, std::uint8_t(v >> 8));
}

inline std::uint8_t Cpu::ext_io_rd8(std::uint32_t port) const {
    port &= 0xffff;
    if (!bus->io_r16) return 0;
    const std::uint16_t v = bus->io_r16(bus->ctx, std::uint16_t(port & ~1u), lane_mask(port));
    return std::uint8_t((port & 1) ? v >> 8 : v);
}

inline std::uint16_t Cpu::ext_io_rd16(std::uint32_t port) const {
    port &= 0xffff;
    if (!(port & 1)) return bus->io_r16 ? bus->io_r16(bus->ctx, std::uint16_t(port), 0xffff) : std::uint16_t(0);
    return std::uint16_t(ext_io_rd8(port) | (ext_io_rd8((port + 1) & 0xffff) << 8));
}

inline void Cpu::ext_io_wr8(std::uint32_t port, std::uint8_t v) {
    port &= 0xffff;
    if (bus->io_w16)
        bus->io_w16(bus->ctx, std::uint16_t(port & ~1u), std::uint16_t((port & 1) ? v << 8 : v), lane_mask(port));
}

inline void Cpu::ext_io_wr16(std::uint32_t port, std::uint16_t v) {
    port &= 0xffff;
    if (!(port & 1)) {
        if (bus->io_w16) bus->io_w16(bus->ctx, std::uint16_t(port), v, 0xffff);
        return;
    }
    ext_io_wr8(port, std::uint8_t(v));
    ext_io_wr8((port + 1) & 0xffff, std::uint8_t(v >> 8));
}

inline std::uint16_t swap16(std::uint16_t v) { return std::uint16_t((v >> 8) | (v << 8)); }

} // namespace offroad::i186
