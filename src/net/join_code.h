#pragma once
#include <cstdint>
#include <string>

namespace offroad::net {

// A short code for where a copy of the game can be reached, to read out and to type with a
// controller: "7K2M-Q9XD-04HT". It holds the public IPv4 address and port and, for a friend
// on the same home network, the address there. Letters are Crockford's base 32: no I, L, O
// or U, and what looks alike is read as the one it stands for. The last one checks the rest:
// any one wrong letter, or two neighbours swapped, is noticed. Eight letters for the usual port,
// twelve with the usual kind of home address, at most twenty.
struct JoinCode {
    std::uint32_t ip = 0;
    std::uint16_t port = 0;
    std::uint32_t local_ip = 0;  // 0: none
    std::uint16_t local_port = 0;
    bool operator==(const JoinCode&) const = default;
};

constexpr std::uint16_t kUsualPort = 47800;

// A local address that isn't a home network's kind (192.168, 10, 172.16-31) is left out.
std::string encode_join(const JoinCode& where);
// Capitals, spaces and dashes don't matter. False when it isn't a code or has a mistake.
bool decode_join(const std::string& text, JoinCode& out);
// Whether the text could be meant as a code, right or wrong.
bool looks_like_join_code(const std::string& text);

} // namespace offroad::net
