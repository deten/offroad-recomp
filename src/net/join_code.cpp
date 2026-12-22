#include "net/join_code.h"

#include <vector>

namespace offroad::net {

namespace {

constexpr char kLetters[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
constexpr std::size_t kLeast = 8, kMost = 20;

int value_of(char c) {
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    if (c == 'O') c = '0';
    if (c == 'I' || c == 'L') c = '1';
    for (int i = 0; i < 32; ++i)
        if (kLetters[i] == c) return i;
    return -1;
}

// The text's letters as numbers; empty when something else is in it or the length is wrong.
std::vector<int> letters_of(const std::string& text) {
    std::vector<int> v;
    for (const char c : text) {
        if (c == ' ' || c == '-') continue;
        const int n = value_of(c);
        if (n < 0 || v.size() >= kMost) return {};
        v.push_back(n);
    }
    if (v.size() < kLeast) v.clear();
    return v;
}

// Each letter times its own power of x in GF(32): a wrong letter, or two different ones
// swapped, always changes the sum.
int check_of(const std::vector<int>& v, std::size_t n) {
    int sum = 0;
    for (std::size_t i = 0; i < n; ++i) {
        sum ^= v[i];
        sum <<= 1;
        if (sum & 32) sum ^= 0b100101;
    }
    return sum;
}

struct Bits {
    std::vector<bool> b;
    std::size_t at = 0;
    bool ok = true;
    void put(std::uint32_t v, int n) {
        while (n-- > 0) b.push_back(v >> n & 1);
    }
    std::uint32_t get(int n) {
        std::uint32_t v = 0;
        while (n-- > 0) {
            if (at >= b.size()) ok = false;
            v = v << 1 | std::uint32_t(ok && b[at++]);
        }
        return v;
    }
};

enum : std::uint32_t { kNoLocal, kLocal192, kLocal10, kLocal172 };

} // namespace

std::string encode_join(const JoinCode& where) {
    Bits bits;
    bits.put(where.ip, 32);
    bits.put(where.port != kUsualPort, 1);
    if (where.port != kUsualPort) bits.put(where.port, 16);
    const std::uint32_t l = where.local_ip;
    const std::uint32_t kind = l >> 16 == 0xc0a8 ? kLocal192 : l >> 24 == 10 ? kLocal10 : l >> 20 == 0xac1 ? kLocal172 : kNoLocal;
    const bool same = l == where.ip && where.local_port == where.port;
    if (kind == kNoLocal || same || where.local_port == 0) {
        bits.put(kNoLocal, 2);
    } else {
        bits.put(kind, 2);
        bits.put(l, kind == kLocal192 ? 16 : kind == kLocal10 ? 24 : 20);
        bits.put(where.local_port != where.port, 1);
        if (where.local_port != where.port) bits.put(where.local_port, 16);
    }
    while (bits.b.size() % 5) bits.b.push_back(false);
    std::vector<int> v;
    while (bits.at < bits.b.size()) v.push_back(int(bits.get(5)));
    v.push_back(check_of(v, v.size()));
    std::string s;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i && i % 4 == 0) s += '-';
        s += kLetters[v[i]];
    }
    return s;
}

bool decode_join(const std::string& text, JoinCode& out) {
    const std::vector<int> v = letters_of(text);
    if (v.empty() || check_of(v, v.size() - 1) != v.back()) return false;
    Bits bits;
    for (std::size_t i = 0; i + 1 < v.size(); ++i) bits.put(std::uint32_t(v[i]), 5);
    JoinCode c;
    c.ip = bits.get(32);
    c.port = bits.get(1) ? std::uint16_t(bits.get(16)) : kUsualPort;
    switch (bits.get(2)) {
    case kLocal192: c.local_ip = 0xc0a80000u | bits.get(16); break;
    case kLocal10: c.local_ip = 10u << 24 | bits.get(24); break;
    case kLocal172: c.local_ip = 0xac100000u | bits.get(20); break;
    default: break;
    }
    if (c.local_ip) c.local_port = bits.get(1) ? std::uint16_t(bits.get(16)) : c.port;
    // Nothing may be left over but the zeros that fill the last letter.
    if (!bits.ok || bits.b.size() - bits.at >= 5) return false;
    while (bits.at < bits.b.size())
        if (bits.get(1)) return false;
    if (c.port == 0 || (c.local_ip && c.local_port == 0) || c.ip >> 24 == 0 || c.ip >> 28 >= 14) return false;
    out = c;
    return true;
}

bool looks_like_join_code(const std::string& text) { return !letters_of(text).empty(); }

} // namespace offroad::net
