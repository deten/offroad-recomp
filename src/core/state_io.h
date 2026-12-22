#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

namespace offroad {

// One stream for saving and loading machine state. Each component writes one
// serialize(StateIO&) that lists its fields in order; the same function saves
// (into a byte buffer) and loads (from one), so the two can't drift apart.
//
// Save states are for this build of the program: fields are stored as raw bytes
// in host order, and the header carries a format version that is bumped whenever
// any component's list changes.
class StateIO {
public:
    static StateIO saver() { return StateIO(); }
    static StateIO loader(const std::uint8_t* data, std::size_t size) {
        StateIO s;
        s.loading_ = true;
        s.in_ = data;
        s.size_ = size;
        return s;
    }

    bool loading() const { return loading_; }
    bool ok() const { return ok_; }
    std::size_t position() const { return pos_; }
    bool at_end() const { return pos_ == size_; }  // while loading: everything has been read
    std::vector<std::uint8_t>& buffer() { return out_; }

    void bytes(void* p, std::size_t n) {
        if (!loading_) {
            const auto* b = static_cast<const std::uint8_t*>(p);
            out_.insert(out_.end(), b, b + n);
            return;
        }
        if (!ok_ || pos_ + n > size_) {
            ok_ = false;
            return;
        }
        std::memcpy(p, in_ + pos_, n);
        pos_ += n;
    }

    template <class T>
    void one(T& v) {
        static_assert(std::is_trivially_copyable_v<T>, "serialize fields one by one");
        bytes(&v, sizeof v);
    }
    void one(bool& v) {  // any other byte in a bool is undefined behaviour
        std::uint8_t b = v;
        one(b);
        if (!loading_) return;
        check(b <= 1);
        if (ok_) v = b != 0;
    }
    template <class T>
    void one(std::vector<T>& v) {
        // Sizes are fixed by the machine; a stored size that differs means a bad state.
        std::uint32_t n = std::uint32_t(v.size());
        one(n);
        if (loading_ && n != v.size()) {
            ok_ = false;
            return;
        }
        if (!v.empty()) bytes(v.data(), v.size() * sizeof(T));
    }

    template <class... T>
    void io(T&... v) {
        (one(v), ...);
    }

    // While loading: refuses the state unless a value just read is one the machine can hold.
    void check(bool good) {
        if (loading_ && !good) ok_ = false;
    }

    // A tag between sections catches a list that went out of step.
    void mark(std::uint32_t tag) {
        std::uint32_t t = tag;
        one(t);
        if (loading_ && t != tag) ok_ = false;
    }

private:
    StateIO() = default;
    bool loading_ = false;
    bool ok_ = true;
    std::vector<std::uint8_t> out_;
    const std::uint8_t* in_ = nullptr;
    std::size_t size_ = 0, pos_ = 0;
};

// No machine has run for this many cycles (years of play, for each of them): a clock past it is
// a bad state's, and sums of clocks below it can't overflow.
constexpr std::uint64_t kStateMaxClock = std::uint64_t(1) << 52;

// Whether a clock is within `slack` of where it should be.
constexpr bool clock_near(std::uint64_t t, std::uint64_t expected, std::uint64_t slack) {
    return t <= expected + slack && expected <= t + slack;
}

constexpr std::uint32_t state_tag(const char (&s)[5]) {
    return std::uint32_t(std::uint8_t(s[0])) | std::uint32_t(std::uint8_t(s[1])) << 8 |
           std::uint32_t(std::uint8_t(s[2])) << 16 | std::uint32_t(std::uint8_t(s[3])) << 24;
}

} // namespace offroad
