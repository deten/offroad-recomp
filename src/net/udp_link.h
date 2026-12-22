#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "net/link.h"
#include "net/reach.h"
#include "net/udp.h"

namespace offroad::net {

// A UDP link. The host learns each address from the first packet that comes from it; a guest
// tries every address its host may have (a code can hold two) until one answers.
//
// While hosting or joining it also finds out how this side can be reached from outside: see
// Reach. When both sides are behind routers that let nothing in, each must send to the other
// at the same time: the guest does so by calling, the host once it is given the guest's code.
class UdpLink final : public Link {
public:
    UdpLink() : UdpLink(std::make_unique<UdpSocket>()) {}
    explicit UdpLink(std::unique_ptr<DatagramSocket> socket) : socket_(std::move(socket)) {}

    // For tests, before host() or join(): other servers and routers to ask.
    void ask_these(ReachConfig config) {
        config_ = std::move(config);
        config_given_ = true;
    }

    // this_computer_only: all copies on this computer (tests), 127.0.0.1 only, asking nobody.
    // Neither waits for anything; a name is looked up in the background (see failure()).
    bool host(std::uint16_t port, std::string& error, bool this_computer_only = false);
    // `address`: a code, or an address with or without a port.
    bool join(const std::string& address, std::uint16_t default_port, std::string& error, bool this_computer_only = false);

    // How the other players can reach this side, as far as is known by now.
    const Reach& reach() const { return reacher_ ? reacher_->reach() : nobody_; }
    // The host: a guest's code (or address), to let that guest through. Sends to it for some
    // minutes, until it gets in.
    bool invite(const std::string& code, std::string& error);
    bool inviting() const { return !invites_.empty(); }

    void send(int to, const std::vector<std::uint8_t>& packet) override;
    bool receive(int& from, std::vector<std::uint8_t>& packet) override;
    void keep(int side, bool on) override;
    void tick(std::uint64_t now_ns) override;
    std::string address_of(int side) const override { return sides_[std::size_t(side)].address.bytes(); }
    std::string place_of(int side) const override;
    bool patient() const override;
    std::string failure() const override { return failure_; }

    std::uint16_t port() const { return socket_->port(); }
    const Address& host_address() const { return sides_[0].address; }  // a guest's

private:
    struct Side {
        Address address;
        bool kept = false;
    };
    struct Invite {
        std::vector<Address> at;
        std::uint64_t since_ns = 0, next_ns = 0;
    };
    void start_reach(bool this_computer_only);
    bool from_host(const Address& address, bool knock);

    std::unique_ptr<DatagramSocket> socket_;
    ReachConfig config_;
    bool config_given_ = false;
    std::unique_ptr<Reacher> reacher_;  // uses the socket: goes first
    Reach nobody_;
    std::array<Side, 16> sides_{};
    std::size_t next_ = 0;  // the last one given to a stranger
    bool is_host_ = false;
    std::vector<Address> tries_;  // a guest's: where its host may be
    std::vector<Invite> invites_;
    std::string failure_;
    int left_this_tick_ = 0;  // datagrams still to be read
    std::vector<std::uint8_t> buffer_ = std::vector<std::uint8_t>(2048);
};

} // namespace offroad::net
