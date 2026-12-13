#include "recomp/w65816_map.h"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <map>
#include <sstream>

#include "cpu/w65816/w65816.h"
#include "machine/snes/cart.h"

namespace offroad::recomp::w65 {

namespace {

std::uint16_t pc_of(std::uint32_t offset) { return std::uint16_t(0x8000u | (offset & (kBankSize - 1))); }

} // namespace

bool transfers(std::uint8_t op) {
    switch (op) {
        case 0x10: case 0x30: case 0x50: case 0x70: case 0x90: case 0xb0: case 0xd0: case 0xf0:
        case 0x80: case 0x82: case 0x4c: case 0x5c: case 0x6c: case 0x7c: case 0xdc:
        case 0x20: case 0x22: case 0xfc: case 0x60: case 0x6b: case 0x40: case 0x00: case 0x02:
        case 0x28: case 0xfb: case 0xcb: case 0xdb: case 0x44: case 0x54:
            return true;
        default:
            return false;
    }
}

Insn decode(const std::uint8_t* rom, std::size_t size, std::uint32_t offset, Mode mode) {
    Insn in;
    in.offset = offset;
    in.pc = pc_of(offset);
    in.mode = in.mode_after = mode;
    if (offset >= size) return in;
    in.op = rom[offset];
    const int len = w65816::instruction_length(in.op, m8(mode), x8(mode));
    // An instruction must lie inside its bank: the next byte past $FFFF isn't the bank's.
    if ((offset & (kBankSize - 1)) + std::uint32_t(len) > kBankSize || offset + std::uint32_t(len) > size) return in;
    in.len = std::uint8_t(len);
    auto byte = [&](int i) { return rom[offset + std::uint32_t(i)]; };
    auto word = [&](int i) { return std::uint16_t(byte(i) | byte(i + 1) << 8); };
    const std::uint16_t next = std::uint16_t(in.pc + len);
    switch (in.op) {
        case 0x10: case 0x30: case 0x50: case 0x70: case 0x90: case 0xb0: case 0xd0: case 0xf0:
            in.flow = Flow::Branch;
            in.target = std::uint16_t(next + std::int8_t(byte(1)));
            break;
        case 0x80:
            in.flow = Flow::Jump;
            in.target = std::uint16_t(next + std::int8_t(byte(1)));
            break;
        case 0x82:
            in.flow = Flow::Jump;
            in.target = std::uint16_t(next + word(1));
            break;
        case 0x4c:
            in.flow = Flow::Jump;
            in.target = word(1);
            break;
        case 0x20:
            in.flow = Flow::Call;
            in.target = word(1);
            break;
        case 0x44: case 0x54:
            in.flow = Flow::Repeat;
            break;
        case 0xc2: case 0xe2:  // REP, SEP
            if (mode != kEmulation) {
                std::uint8_t p = std::uint8_t((mode & 3) << 4);
                p = in.op == 0xc2 ? std::uint8_t(p & ~byte(1)) : std::uint8_t(p | byte(1));
                in.mode_after = Mode((p >> 4) & 3);
            }
            break;
        default:
            if (transfers(in.op)) in.flow = Flow::Leave;
            break;
    }
    // Jumps out of the ROM's half of the bank (into RAM or registers) leave the unit. A
    // branch there stays a branch: its taken side goes back through the dispatcher.
    if ((in.flow == Flow::Jump || in.flow == Flow::Call) && in.target < 0x8000) in.flow = Flow::Leave;
    return in;
}

std::int64_t CodeMap::offset_of(std::uint32_t address) const { return snes::lorom_offset(address, size_); }

void CodeMap::add_vectors() {
    // Reset, in emulation mode. The interrupt handlers run in whatever mode the game was
    // in when the interrupt came, so they are found at run time.
    if (size_ >= kBankSize) {
        const std::int64_t at = offset_of(0xfffc);
        if (at >= 0 && std::size_t(at) + 1 < size_) {
            const std::int64_t to = offset_of(std::uint32_t(rom_[at] | rom_[at + 1] << 8));
            if (to >= 0) add_entry({std::uint32_t(to), kEmulation});
        }
    }
}

void CodeMap::discover() {
    known_.clear();
    units_.clear();
    std::map<std::uint32_t, std::vector<Insn>> banks;
    std::deque<Key> work(entries_.begin(), entries_.end());
    auto add = [&](Key k) {
        if (k.offset < size_ && !known_.count(k)) work.push_back(k);
    };
    auto in_bank = [&](const Insn& in, std::uint16_t pc) {
        return Key{(in.offset & ~(kBankSize - 1)) | (pc & (kBankSize - 1)), in.mode_after};
    };
    auto long_target = [&](std::uint32_t address, Mode m) {
        const std::int64_t to = offset_of(address);
        if (to >= 0) add({std::uint32_t(to), m});
    };
    while (!work.empty()) {
        const Key k = work.front();
        work.pop_front();
        if (known_.count(k)) continue;
        const Insn in = decode(rom_, size_, k.offset, k.mode);
        if (in.len == 0) continue;
        known_.insert(k);
        banks[k.offset / kBankSize].push_back(in);
        const Key next = in_bank(in, std::uint16_t(in.pc + in.len));
        const bool at_end = (in.offset & (kBankSize - 1)) + in.len >= kBankSize;
        switch (in.flow) {
            case Flow::Next:
                if (!at_end) add(next);
                break;
            case Flow::Branch:
                if (!at_end) add(next);
                if (in.target >= 0x8000) add(in_bank(in, in.target));
                break;
            case Flow::Jump:
            case Flow::Call:
                add(in_bank(in, in.target));
                if (in.flow == Flow::Call && !at_end) {
                    entries_.insert(next);  // where the subroutine's RTS comes back to
                    add(next);
                }
                break;
            case Flow::Repeat:
                if (!at_end) add(next);
                break;
            case Flow::Leave: {
                const std::uint8_t* b = rom_ + in.offset;
                Mode after = in.mode;
                bool resume = false;  // the next instruction is likely run too
                switch (in.op) {
                    case 0x22:  // JSL long: there, and back here
                    case 0x5c:  // JML long
                        // The bank byte is absolute; the ROM's mirrors all map to one offset.
                        long_target(std::uint32_t(b[1] | b[2] << 8 | b[3] << 16), in.mode);
                        resume = in.op == 0x22;
                        break;
                    case 0x20: case 0xfc:  // JSR to RAM, JSR (abs,X)
                    case 0x00: case 0x02:  // BRK, COP: RTI comes back past the signature byte
                    case 0xcb:             // WAI: carries on after the interrupt
                        resume = true;
                        break;
                    case 0x28:  // PLP: most often puts back the widths of a PHP's routine
                        resume = true;
                        break;
                    case 0xfb:  // XCE: CLC; XCE leaves emulation mode with 8-bit registers
                        after = in.mode == kEmulation ? Mode(3) : kEmulation;
                        resume = true;
                        break;
                    default:
                        break;
                }
                if (resume && !at_end) {
                    const Key k2{next.offset, after};
                    entries_.insert(k2);
                    add(k2);
                }
                break;
            }
        }
    }
    for (auto& [bank, insns] : banks) {
        std::sort(insns.begin(), insns.end(), [](const Insn& a, const Insn& b) {
            return a.pc != b.pc ? a.pc < b.pc : a.mode < b.mode;
        });
        units_.push_back(Unit{bank, std::move(insns)});
    }
}

std::size_t CodeMap::instruction_count() const { return known_.size(); }

std::string CodeMap::save_entries() const {
    std::string out;
    char line[32];
    for (const Key& k : entries_) {
        std::snprintf(line, sizeof line, "%06x %x\n", k.offset, unsigned(k.mode));
        out += line;
    }
    return out;
}

void CodeMap::load_entries(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        unsigned offset = 0, mode = 0;
        if (std::sscanf(line.c_str(), "%x %x", &offset, &mode) != 2) continue;
        if (offset >= size_ || mode > kEmulation || (mode > 3 && mode != kEmulation)) continue;
        entries_.insert({offset, Mode(mode)});
    }
}

} // namespace offroad::recomp::w65
