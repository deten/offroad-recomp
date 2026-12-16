#include "machine/code_marks.h"

namespace offroad {

std::vector<int> find_marks(const std::vector<std::uint8_t>& rom, const CodeMark* marks, std::size_t count, int places) {
    std::vector<int> found(std::size_t(places), kMarkMissing);
    std::vector<const CodeMark*> by_first[256];
    for (std::size_t i = 0; i < count; ++i) by_first[marks[i].first].push_back(&marks[i]);
    for (std::size_t p = 0; p < rom.size(); ++p)
        for (const CodeMark* m : by_first[rom[p]]) {
            if (p + m->len > rom.size()) continue;
            std::uint64_t h = 0xcbf29ce484222325ull;
            for (unsigned i = 0; i < m->len; ++i)
                if (!(m->skip >> i & 1)) h = (h ^ rom[p + i]) * 0x100000001b3ull;
            if (h != m->hash) continue;
            const int value = rom[p + m->at] | (m->size > 1 ? rom[p + m->at + 1] << 8 : 0);
            int& to = found[std::size_t(m->place)];
            if (to == kMarkMissing) to = value;
            else if (to != value) to = kMarkDisagree;
        }
    return found;
}

} // namespace offroad
