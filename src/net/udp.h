#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace offroad::net {

// An IPv4 or IPv6 address and port.
struct Address {
    std::uint8_t storage[128] = {};  // a sockaddr_storage
    int length = 0;
    bool valid() const { return length > 0; }
    bool operator==(const Address& o) const;
    std::string text() const;  // "203.0.113.5:47800", "[2001:db8::1]:47800"
};

// "host", "host:port", "[v6]:port" -> an address; the port defaults to `default_port`.
bool resolve(const std::string& text, std::uint16_t default_port, Address& out, std::string& error);

// A non-blocking UDP socket.
class UdpSocket {
public:
    UdpSocket() = default;
    ~UdpSocket();
    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;

    // Binds to `port` on every address (0: any free port), IPv6 with IPv4 mapped when the
    // system allows, else IPv4 only. `this_computer_only`: 127.0.0.1 only, for tests.
    bool open(std::uint16_t port, std::string& error, bool this_computer_only = false);
    void close();
    bool is_open() const { return handle_ != kNone; }
    std::uint16_t port() const;

    bool send_to(const Address& to, const std::uint8_t* data, std::size_t size);
    // One datagram, if any waits: its size, or -1 when none.
    int receive(Address& from, std::uint8_t* buffer, std::size_t capacity);

private:
    static constexpr std::intptr_t kNone = -1;
    std::intptr_t handle_ = kNone;
    bool v6_ = false;
};

// This computer's own addresses, for telling a friend where to connect (not loopback).
std::vector<std::string> local_addresses();

} // namespace offroad::net
