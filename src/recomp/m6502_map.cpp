#include "recomp/m6502_map.h"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <map>
#include <sstream>

#include "cpu/m6502/m6502.h"

namespace offroad::recomp::m65 {

bool transfers(std::uint8_t op) {
    using m6502::Mode;
    const Mode mode = m6502::addressing_mode(op);
    return mode == Mode::kRel || mode == Mode::kJsr || mode == Mode::kInd || op == 0x4c || op == 0x60 || op == 0x40 || op == 0x00;
}

Insn decode(const std::uint8_t* rom, std::size_t size, std::uint32_t offset) {
    Insn in;
    in.offset = offset;
    in.pc = std::uint16_t(0x8000u | (offset & (kBankSize - 1)));
    if (offset >= size) return in;
    in.op = rom[offset];
    const int len = m6502::instruction_length(in.op);
    if (std::uint32_t(in.pc) + std::uint32_t(len) > 0xffffu) return in;
    in.len = std::uint8_t(len);
    const std::uint16_t word = std::uint16_t(rom[offset + 1] | (len > 2 ? rom[offset + 2] << 8 : 0));
    if (m6502::addressing_mode(in.op) == m6502::Mode::kRel) {
        in.flow = Flow::Branch;
        in.target = std::uint16_t(in.pc + 2 + std::int8_t(rom[offset + 1]));
    } else if (in.op == 0x4c || in.op == 0x20) {
        in.flow = word < 0x8000 ? Flow::Leave : in.op == 0x4c ? Flow::Jump : Flow::Call;
        in.target = word;
    } else if (transfers(in.op) || m6502::mnemonic(in.op)[0] == 'K') {
        in.flow = Flow::Leave;
    }
    return in;
}

void CodeMap::add_vectors() {
    for (std::uint32_t bank = 0; bank + kBankSize <= size_; bank += kBankSize)
        for (const std::uint32_t at : {0x7ffau, 0x7ffcu, 0x7ffeu}) {
            const unsigned to = rom_[bank + at] | unsigned(rom_[bank + at + 1]) << 8;
            if (to >= 0x8000) add_entry(bank | (to & (kBankSize - 1)));
        }
}

void CodeMap::discover() {
    known_.clear();
    units_.clear();
    std::map<std::uint32_t, std::vector<Insn>> banks;
    std::deque<std::uint32_t> work(entries_.begin(), entries_.end());
    while (!work.empty()) {
        const std::uint32_t at = work.front();
        work.pop_front();
        if (known_.count(at)) continue;
        const Insn in = decode(rom_, size_, at);
        if (in.len == 0) continue;
        known_.insert(at);
        const std::uint32_t bank = at & ~(kBankSize - 1);
        banks[bank].push_back(in);
        if (in.flow != Flow::Next && in.flow != Flow::Leave && in.target >= 0x8000)
            work.push_back(bank | (in.target & (kBankSize - 1)));
        if (in.flow == Flow::Next || in.flow == Flow::Branch) work.push_back(at + in.len);
        if (in.op == 0x20) {  // where the subroutine's RTS comes back to
            entries_.insert(at + in.len);
            work.push_back(at + in.len);
        }
    }
    for (auto& [bank, insns] : banks) {
        std::sort(insns.begin(), insns.end(), [](const Insn& a, const Insn& b) { return a.pc < b.pc; });
        units_.push_back(Unit{bank, std::move(insns)});
    }
}

std::string CodeMap::save_entries() const {
    std::string out;
    char line[16];
    for (const std::uint32_t e : entries_) {
        std::snprintf(line, sizeof line, "%05x\n", unsigned(e));
        out += line;
    }
    return out;
}

void CodeMap::load_entries(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        unsigned offset = 0;
        if (std::sscanf(line.c_str(), "%x", &offset) == 1 && offset < size_) entries_.insert(offset);
    }
}

} // namespace offroad::recomp::m65
