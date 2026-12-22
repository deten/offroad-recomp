#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace offroad::net {

// The two STUN messages used here (RFC 8489): "what address do my packets come from?" and
// the answer. The question holds nothing but a random number, which the answer must repeat.
using StunId = std::array<std::uint8_t, 12>;
StunId random_stun_id();
std::array<std::uint8_t, 20> stun_request(const StunId& id);
// Whether a packet is STUN's at all, right or wrong (never one of the game's).
bool is_stun(const std::uint8_t* data, std::size_t size);
// The IPv4 address in the answer to `id`; false for any other packet.
bool read_stun_answer(const std::uint8_t* data, std::size_t size, const StunId& id, std::uint32_t& ip, std::uint16_t& port);

} // namespace offroad::net
