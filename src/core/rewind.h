#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace offroad {

// Rewind history: compressed save states, oldest dropped first.
class RewindBuffer {
public:
    explicit RewindBuffer(std::size_t capacity = 600) : capacity_(capacity) {}

    void push(const std::vector<std::uint8_t>& state);
    // The newest state, removed from the history; false when there is none.
    bool pop(std::vector<std::uint8_t>& state);
    void clear() { entries_.clear(); bytes_ = 0; }

    std::size_t size() const { return entries_.size(); }
    std::size_t bytes() const { return bytes_; }

private:
    struct Entry { std::vector<std::uint8_t> data; std::size_t raw_size; };
    std::deque<Entry> entries_;
    std::size_t capacity_;
    std::size_t bytes_ = 0;
};

} // namespace offroad
