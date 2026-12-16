#pragma once
// Finding a game's variables in a version of it that nobody has mapped. The same source, built
// for another region, keeps most of its instructions but may move them, and the RAM and tables
// they use may move too. A mark is a short run of instructions that uses one address, known only
// by a hash of its bytes with the addresses in it left out: found anywhere in a ROM, it gives
// the address that ROM uses.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace offroad {

struct CodeMark {
    int place;             // which address this is, as the version numbers them
    std::uint8_t len;      // the run's length, up to 16 bytes
    std::uint16_t skip;    // a bit per byte left out of the hash
    std::uint8_t at;       // where in the run the address is
    std::uint8_t size;     // and its size, 1 or 2 bytes
    std::uint8_t first;    // the run's first byte, to look quickly
    std::uint16_t usual;   // the address in the version the mark was made from
    std::uint64_t hash;    // FNV-1a of the rest
};

constexpr int kMarkMissing = -1;   // none of the place's marks are in this ROM
constexpr int kMarkDisagree = -2;  // they are, with different addresses

// The address each place (0 to places-1) has in `rom`.
std::vector<int> find_marks(const std::vector<std::uint8_t>& rom, const CodeMark* marks, std::size_t count, int places);

} // namespace offroad
