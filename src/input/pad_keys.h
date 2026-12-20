#pragma once
// The keyboard on the screen, for typing with a controller: where its keys are, and which is
// next to which.
#include <cmath>
#include <string>
#include <vector>

namespace offroad {

struct PadKey {
    enum Kind { Letter, Space, Delete, Done } kind = Letter;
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

// The key to one side (dx) or above or below (dy: 1 is down) of key `at`; round the edges.
inline int pad_key_next(int at, int dx, int dy) {
    const auto& k = pad_keys();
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
