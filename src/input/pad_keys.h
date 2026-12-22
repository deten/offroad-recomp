#pragma once
// The keyboard on the screen, for typing with a controller: where its keys are, and which is
// next to which.
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace offroad {

struct PadKey {
    enum Kind { Letter, Space, Delete, Done, Shift, Signs } kind = Letter;
    std::string text;  // what is on it
    int row = 0;
    float x = 0, w = 1;  // in keys
};

inline const std::vector<PadKey>& pad_keys() {
    static const std::vector<PadKey> all = [] {
        std::vector<PadKey> v;
        int row = 0;
        for (const char* line : {"1234567890", "QWERTYUIOP", "ASDFGHJKL-", "ZXCVBNM.'!"}) {
            float x = 0;
            for (const char* c = line; *c; ++c) v.push_back({PadKey::Letter, std::string(1, *c), row, x++, 1});
            ++row;
        }
        v.push_back({PadKey::Letter, "&", row, 0, 1});
        v.push_back({PadKey::Space, "SPACE", row, 1, 3});
        v.push_back({PadKey::Delete, "DELETE", row, 4, 3});
        v.push_back({PadKey::Done, "DONE", row, 7, 3});
        return v;
    }();
    return all;
}

// The same for an address, a user name or a password: small letters, capitals, or every sign.
enum class TextKeys { Small, Capitals, Signs };
inline const std::vector<PadKey>& text_keys(TextKeys page) {
    static const auto all = [] {
        std::vector<std::vector<PadKey>> pages;
        const char* const lines[3][4] = {{"1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm.:_"},
                                         {"1234567890", "QWERTYUIOP", "ASDFGHJKL-", "ZXCVBNM.:_"},
                                         {"1234567890", "!\"#$%&'()*", "+,-./:;<=>", "?@[\\]^_`{|"}};
        for (int p = 0; p < 3; ++p) {
            std::vector<PadKey> v;
            int row = 0;
            for (const char* line : lines[p]) {
                float x = 0;
                for (const char* c = line; *c; ++c) v.push_back({PadKey::Letter, std::string(1, *c), row, x++, 1});
                ++row;
            }
            v.push_back({PadKey::Shift, p == 0 ? "ABC" : "abc", row, 0, 1.5f});
            v.push_back({PadKey::Signs, "#+=", row, 1.5f, 1.5f});
            if (p == 2) {
                v.push_back({PadKey::Letter, "}", row, 3, 1});
                v.push_back({PadKey::Letter, "~", row, 4, 1});
            } else {
                v.push_back({PadKey::Space, "SPACE", row, 3, 2});
            }
            v.push_back({PadKey::Delete, "DELETE", row, 5, 2.5f});
            v.push_back({PadKey::Done, "DONE", row, 7.5f, 2.5f});
            pages.push_back(std::move(v));
        }
        return pages;
    }();
    return all[std::size_t(page)];
}

// The key to one side (dx) or above or below (dy: 1 is down) of key `at`; round the edges.
inline int pad_key_next(int at, int dx, int dy, const std::vector<PadKey>& k = pad_keys()) {
    const PadKey& from = k[std::size_t(at)];
    const int rows = k.back().row + 1, row = (from.row + dy + rows) % rows;
    const float mid = from.x + from.w / 2;
    int first = -1, last = -1, best = at;
    float near = 1e9f;
    for (int i = 0; i < int(k.size()); ++i) {
        const PadKey& q = k[std::size_t(i)];
        if (q.row != row) continue;
        if (first < 0) first = i;
        last = i;
        if (const float d = std::abs(q.x + q.w / 2 - mid) - q.w / 2; d < near) near = d, best = i;
    }
    if (!dx) return best;
    return at + dx < first ? last : at + dx > last ? first : at + dx;
}

} // namespace offroad
