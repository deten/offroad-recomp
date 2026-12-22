#pragma once
#include <cstddef>
#include <cstdint>

namespace offroad::net {

// What every packet between two copies of the game starts with: "ORNP", the protocol, and the
// packet's type. This much, and the refusal of another protocol (see netplay.cpp), stays the
// same in every release, so that releases can tell each other apart.
constexpr std::uint8_t kMagic[4] = {'O', 'R', 'N', 'P'};
constexpr std::uint32_t kWireProtocol = 4;
constexpr std::size_t kHeaderBytes = 6;

// The largest packet any side sends; anything larger isn't the game's.
constexpr std::size_t kMaxPacketBytes = 1200;

// A host's packet to a guest that can't get through yet: it only opens the way for the guest's
// own, and has nothing after the header.
constexpr std::uint8_t kKnock = 11;

} // namespace offroad::net
