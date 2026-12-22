#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace offroad::net {

// The way to and from the other sides, datagram by datagram (UDP, or a test's pipe). Each
// side that has sent something has a number; a guest's host is number 0.
class Link {
public:
    virtual ~Link() = default;
    virtual void send(int to, const std::vector<std::uint8_t>& packet) = 0;
    // The next packet that has arrived, if any, and who sent it.
    virtual bool receive(int& from, std::vector<std::uint8_t>& packet) = 0;
    // The side is in the session (or no longer): its number must stay its own.
    virtual void keep(int /*side*/, bool /*on*/) {}
    // Work of the link's own, once a tick before anything is received.
    virtual void tick(std::uint64_t /*now_ns*/) {}
    // The side's address, as bytes that no other address has; and without the port.
    virtual std::string address_of(int side) const { return std::to_string(side); }
    virtual std::string place_of(int side) const { return address_of(side); }
    // A guest's: the host may need minutes to answer (its player has a code to type).
    virtual bool patient() const { return false; }
    // A guest's: why the host can never be reached; empty while it may be.
    virtual std::string failure() const { return {}; }
};

} // namespace offroad::net
