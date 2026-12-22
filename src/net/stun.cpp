#include "net/stun.h"

#include <algorithm>

#include "net/random.h"

namespace offroad::net {

namespace {
constexpr std::uint32_t kCookie = 0x2112a442;  // in every STUN message
std::uint32_t be(const std::uint8_t* p, int n) {
    std::uint32_t v = 0;
    for (int i = 0; i < n; ++i) v = v << 8 | p[i];
    return v;
}
} // namespace

StunId random_stun_id() {
    StunId id;
    for (std::size_t i = 0; i < id.size(); i += 6) {
        const std::uint64_t r = random_number();
        for (std::size_t k = 0; k < 6; ++k) id[i + k] = std::uint8_t(r >> (8 * k));
    }
    return id;
}

std::array<std::uint8_t, 20> stun_request(const StunId& id) {
    std::array<std::uint8_t, 20> b{0, 1, 0, 0, 0x21, 0x12, 0xa4, 0x42};
    std::copy(id.begin(), id.end(), b.begin() + 8);
    return b;
}

bool is_stun(const std::uint8_t* p, std::size_t n) { return n >= 20 && (p[0] & 0xc0) == 0 && be(p + 4, 4) == kCookie; }

bool read_stun_answer(const std::uint8_t* p, std::size_t n, const StunId& id, std::uint32_t& ip, std::uint16_t& port) {
    if (!is_stun(p, n) || be(p, 2) != 0x0101 || be(p + 2, 2) != n - 20 || !std::equal(id.begin(), id.end(), p + 8)) return false;
    bool plain = false;
    for (std::size_t at = 20; at + 4 <= n;) {
        const std::uint32_t type = be(p + at, 2);
        const std::size_t size = be(p + at + 2, 2);
        at += 4;
        if (size > n - at) return false;
        if (size == 8 && p[at + 1] == 1) {
            if (type == 0x0020) {  // XOR-MAPPED-ADDRESS
                port = std::uint16_t(be(p + at + 2, 2) ^ kCookie >> 16);
                ip = be(p + at + 4, 4) ^ kCookie;
                return port != 0;
            }
            if (type == 0x0001) {  // MAPPED-ADDRESS, from old servers
                port = std::uint16_t(be(p + at + 2, 2));
                ip = be(p + at + 4, 4);
                plain = port != 0;
            }
        }
        at += (size + 3) & ~std::size_t(3);
    }
    return plain;
}

} // namespace offroad::net
