#include "core/rewind.h"

#include <miniz.h>

namespace offroad {

void RewindBuffer::push(const std::vector<std::uint8_t>& state) {
    if (capacity_ == 0 || state.empty()) return;
    mz_ulong len = mz_compressBound(mz_ulong(state.size()));
    Entry e{std::vector<std::uint8_t>(len), state.size()};
    if (mz_compress2(e.data.data(), &len, state.data(), mz_ulong(state.size()), 1) != MZ_OK) return;
    e.data.resize(len);
    e.data.shrink_to_fit();
    bytes_ += e.data.size();
    entries_.push_back(std::move(e));
    while (entries_.size() > capacity_) {
        bytes_ -= entries_.front().data.size();
        entries_.pop_front();
    }
}

bool RewindBuffer::pop(std::vector<std::uint8_t>& state) {
    while (!entries_.empty()) {
        Entry e = std::move(entries_.back());
        entries_.pop_back();
        bytes_ -= e.data.size();
        state.resize(e.raw_size);
        mz_ulong len = mz_ulong(e.raw_size);
        if (mz_uncompress(state.data(), &len, e.data.data(), mz_ulong(e.data.size())) == MZ_OK && len == e.raw_size)
            return true;
    }
    return false;
}

} // namespace offroad
