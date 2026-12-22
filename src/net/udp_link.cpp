#include "net/udp_link.h"

#include <algorithm>
#include <cstring>

#include "net/join_code.h"
#include "net/wire.h"

namespace offroad::net {

namespace {
constexpr std::uint64_t kMs = 1'000'000;
constexpr std::uint64_t kInviteNs = 180'000 * kMs;  // how long the host sends to an invited guest
constexpr std::size_t kMostInvites = 4, kMostTries = 6;
constexpr int kMostPerTick = 2048;  // datagrams: more must wait, so that a flood can't hold the game
} // namespace

void UdpLink::start_reach(bool this_computer_only) {
    reacher_.reset();
    if (this_computer_only && !config_given_) return;
    reacher_ = std::make_unique<Reacher>(config_, is_host_, *socket_);
}

bool UdpLink::host(std::uint16_t port, std::string& error, bool this_computer_only) {
    reacher_.reset();
    is_host_ = true;
    sides_ = {};
    tries_.clear();
    invites_.clear();
    failure_.clear();
    left_this_tick_ = kMostPerTick;
    if (!socket_->open(port, error, this_computer_only)) return false;
    start_reach(this_computer_only);
    return true;
}

bool UdpLink::join(const std::string& address, std::uint16_t default_port, std::string& error, bool this_computer_only) {
    reacher_.reset();
    is_host_ = false;
    sides_ = {};
    invites_.clear();
    failure_.clear();
    left_this_tick_ = kMostPerTick;
    Place place;
    if (!parse_place(address, default_port, place, error)) return false;
    if (this_computer_only && !place.name.empty()) {
        if (place.name != "localhost") {
            error = "only this computer can be joined";
            return false;
        }
        place.at.push_back(address_v4(0x7f000001, place.port));
        place.name.clear();
    }
    if (!socket_->open(0, error, this_computer_only)) return false;
    tries_ = place.at;
    if (!tries_.empty()) sides_[0].address = tries_.front();
    start_reach(this_computer_only);
    if (!place.name.empty()) reacher_->look_up(place);
    return true;
}

bool UdpLink::invite(const std::string& code, std::string& error) {
    Place place;
    if (!is_host_) {
        error = "only the host can let a friend in";
        return false;
    }
    if (!parse_place(code, kUsualPort, place, error)) return false;
    if (place.at.empty()) {
        error = place.like_code ? "that code has a mistake in it" : "that isn't a code";
        return false;
    }
    std::erase_if(invites_, [&](const Invite& i) { return i.at.front() == place.at.front(); });
    if (invites_.size() == kMostInvites) invites_.erase(invites_.begin());
    invites_.push_back({place.at, 0, 0});
    return true;
}

bool UdpLink::patient() const {
    if (is_host_ || !reacher_) return false;
    if (tries_.empty()) return true;  // the name is still being looked up
    // With a code to give, the host's player needs time to type it. Otherwise only an address
    // that needs no help can work, and that one answers at once.
    const Reach& r = reacher_->reach();
    return r.state == Reach::State::Looking || !r.code.empty();
}

void UdpLink::tick(std::uint64_t now_ns) {
    left_this_tick_ = kMostPerTick;
    if (reacher_) {
        reacher_->tick(now_ns, is_host_ || !sides_[0].kept);
        Address a;
        if (std::string error; reacher_->found(a, error)) {
            if (a.valid()) {
                tries_ = {a};
                sides_[0].address = a;
            } else {
                failure_ = error;
            }
        }
    }
    for (auto& i : invites_) {
        if (i.since_ns == 0) i.since_ns = now_ns;
        if (now_ns < i.next_ns) continue;
        const std::uint8_t knock[kHeaderBytes] = {kMagic[0], kMagic[1], kMagic[2], kMagic[3], std::uint8_t(kWireProtocol), kKnock};
        for (const auto& a : i.at) socket_->send_to(a, knock, sizeof knock);
        i.next_ns = now_ns + (now_ns - i.since_ns < 20'000 * kMs ? 250 : 1000) * kMs;
    }
    std::erase_if(invites_, [&](const Invite& i) { return now_ns - i.since_ns > kInviteNs; });
}

void UdpLink::send(int to, const std::vector<std::uint8_t>& packet) {
    const Side& s = sides_[std::size_t(to)];
    if (!is_host_ && !s.kept) {
        for (const auto& a : tries_) socket_->send_to(a, packet.data(), packet.size());
    } else if (s.address.valid()) {
        socket_->send_to(s.address, packet.data(), packet.size());
    }
}

void UdpLink::keep(int side, bool on) {
    Side& s = sides_[std::size_t(side)];
    s.kept = on;
    if (!is_host_ || !on) return;
    // An invited guest has got in: from the address in its code, or from another port there.
    auto invited = [&](auto&& same) {
        return std::find_if(invites_.begin(), invites_.end(), [&](const Invite& i) { return std::any_of(i.at.begin(), i.at.end(), same); });
    };
    auto it = invited([&](const Address& a) { return a == s.address; });
    if (it == invites_.end()) it = invited([&](const Address& a) { return a.host_bytes() == s.address.host_bytes(); });
    if (it != invites_.end()) invites_.erase(it);
}

// Of an IPv6 address only the network: a home has all the addresses in it.
std::string UdpLink::place_of(int side) const {
    std::string s = sides_[std::size_t(side)].address.host_bytes();
    if (s.size() == 16) s.resize(8);
    return s;
}

// A guest hears only its host: once one has answered, that address and no other.
bool UdpLink::from_host(const Address& address, bool knock) {
    if (sides_[0].kept) return address == sides_[0].address;
    if (std::find(tries_.begin(), tries_.end(), address) != tries_.end()) {
        sides_[0].address = address;
        return true;
    }
    // The host knocks from another port than its code says when its router gives every
    // connection its own: try that one too.
    if (knock && tries_.size() < kMostTries &&
        std::any_of(tries_.begin(), tries_.end(), [&](const Address& a) { return a.host_bytes() == address.host_bytes(); }))
        tries_.push_back(address);
    return false;
}

bool UdpLink::receive(int& from, std::vector<std::uint8_t>& packet) {
    while (left_this_tick_ > 0) {
        Address address;
        const int n = socket_->receive(address, buffer_.data(), buffer_.size());
        if (n < 0) return false;
        --left_this_tick_;
        const std::size_t size = std::size_t(n);
        if (reacher_ && reacher_->take(address, buffer_.data(), size)) continue;
        if (size < kHeaderBytes || size > kMaxPacketBytes || std::memcmp(buffer_.data(), kMagic, sizeof kMagic) != 0) continue;
        const bool knock = buffer_[5] == kKnock;
        if (!is_host_) {
            if (!from_host(address, knock) || knock) continue;
            from = 0;
        } else {
            if (knock) continue;
            std::size_t i = 0;
            while (i < sides_.size() && !(sides_[i].address.valid() && sides_[i].address == address)) ++i;
            if (i == sides_.size()) {
                // Someone new: the next place that isn't a player's.
                do next_ = (next_ + 1) % sides_.size();
                while (sides_[next_].kept);
                i = next_;
                sides_[i].address = address;
            }
            from = int(i);
        }
        packet.assign(buffer_.begin(), buffer_.begin() + n);
        return true;
    }
    return false;
}

} // namespace offroad::net
