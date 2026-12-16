#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace offroad {

// SHA-256, used to check that a download is the file it should be.
class Sha256 {
public:
    void update(const void* data, std::size_t len);
    std::string hex();  // the digest of everything so far; ends the run

private:
    void block(const std::uint8_t* p);
    std::array<std::uint32_t, 8> h_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                    0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::array<std::uint8_t, 64> buf_{};
    std::size_t used_ = 0;
    std::uint64_t total_ = 0;
};

} // namespace offroad
