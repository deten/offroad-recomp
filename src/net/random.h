#pragma once
#include <cstdint>
#include <random>

namespace offroad::net {

// Numbers nobody else can guess, from the system.
inline std::uint64_t random_number() {
    std::random_device d;
    return std::uint64_t(d()) << 32 | std::uint32_t(d());
}

} // namespace offroad::net
