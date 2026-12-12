#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace offroad {

// Small self-contained SHA-1, used only to identify the user's romset files.
class Sha1 {
public:
    Sha1();
    void update(const void* data, std::size_t len);
    std::array<std::uint8_t, 20> finish();

    static std::string hex(const void* data, std::size_t len);

private:
    void block(const std::uint8_t* p);
    std::uint32_t h_[5];
    std::uint8_t buf_[64];
    std::size_t buf_len_ = 0;
    std::uint64_t total_ = 0;
};

} // namespace offroad
