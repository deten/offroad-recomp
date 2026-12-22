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
    std::string bytes() const;       // the address and port, for comparing and hashing
    std::string host_bytes() const;  // without the port
    // An IPv4 address (also one written as IPv6): the first number is the top byte.
    bool v4(std::uint32_t& ip, std::uint16_t& port) const;
};
Address address_v4(std::uint32_t ip, std::uint16_t port);
std::string text_v4(std::uint32_t ip);                       // "203.0.113.5"
bool parse_v4(const std::string& text, std::uint32_t& ip);   // exactly that form
// Kinds of IPv4 address.
bool private_v4(std::uint32_t ip);  // a home network's, or this computer's own
bool public_v4(std::uint32_t ip);   // one the internet can reach (not a provider's shared one)

// What a player typed to join: a code (see join_code.h) or an address as numbers gives `at`,
// at once; a name gives `name` and `port`, to be looked up with resolve(), which takes time.
struct Place {
    std::vector<Address> at;  // all to be tried, the most likely first
    std::string name;
    std::uint16_t port = 0;
    bool like_code = false;  // a name that may be a code with a mistake in it
};
bool parse_place(const std::string& text, std::uint16_t default_port, Place& out, std::string& error);

// "host", "host:port", "[v6]:port" or a code -> an address; the port defaults to `default_port`.
// A name is looked up, which can take many seconds.
bool resolve(const std::string& text, std::uint16_t default_port, Address& out, std::string& error);

// Datagrams in and out: the system's UDP, or a test's pretend network.
class DatagramSocket {
public:
    virtual ~DatagramSocket() = default;
    virtual bool open(std::uint16_t port, std::string& error, bool this_computer_only) = 0;
    virtual std::uint16_t port() const = 0;
    virtual bool send_to(const Address& to, const std::uint8_t* data, std::size_t size) = 0;
    // One datagram, if any waits: its size, or -1 when none.
    virtual int receive(Address& from, std::uint8_t* buffer, std::size_t capacity) = 0;
};

// A non-blocking UDP socket.
class UdpSocket final : public DatagramSocket {
public:
    UdpSocket() = default;
    ~UdpSocket() override;
    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;

    // Binds to `port` on every address (0: any free port), IPv6 with IPv4 mapped when the
    // system allows, else IPv4 only. `this_computer_only`: 127.0.0.1 only, for tests.
    bool open(std::uint16_t port, std::string& error, bool this_computer_only) override;
    // IPv4, any free port, on one of this computer's addresses only; multicast goes out there.
    bool open_at(std::uint32_t ip);
    void close();
    bool is_open() const { return handle_ != kNone; }
    std::uint16_t port() const override;

    bool send_to(const Address& to, const std::uint8_t* data, std::size_t size) override;
    // Skips datagrams larger than `capacity` and the errors that earlier sends left behind.
    int receive(Address& from, std::uint8_t* buffer, std::size_t capacity) override;
    bool wait(int ms) const;  // until a datagram waits, at most this long

private:
    bool set_up(std::intptr_t handle);
    static constexpr std::intptr_t kNone = -1;
    std::intptr_t handle_ = kNone;
    bool v6_ = false;
};

// One of this computer's IPv4 addresses.
struct Interface {
    std::uint32_t ip = 0;
    std::uint32_t gateway = 0;  // the router behind it, 0 for none
    std::uint32_t metric = 0;   // the system prefers the lowest
    bool made_up = false;       // a virtual machine's or container's, not a network's
};
std::vector<Interface> read_interfaces();
// The one that leads to the internet, or else the likeliest; ip 0 when there is none.
Interface main_interface();

// This computer's own addresses, for telling a friend where to connect (not loopback), the
// likeliest first. Cheap enough for every frame: read from the system every ten seconds at most.
std::vector<std::string> local_addresses();

} // namespace offroad::net
