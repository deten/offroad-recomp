#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "net/stun.h"
#include "net/udp.h"

namespace offroad::net {

// How the other players can reach this copy of the game.
struct Reach {
    enum class State {
        Looking,  // still finding out
        Open,     // anyone with the code can join: the router let the port in, or there is no router
        Punch,    // works if the host enters the guest's code
        Blocked,  // the network gives each connection another port: a code alone may not do
        Unknown,  // nobody answered, or nobody was asked (this computer only)
    };
    State state = State::Unknown;
    std::string code;            // to read out: the host's to its friends, a guest's to the host; may be empty
    std::string public_address;  // "203.0.113.5:47800", empty while not known
    std::string local_address;   // the same on the home network
    std::string text;            // one short sentence for the player
};

// Whom to ask. The defaults are for play; tests give pretend servers and routers.
struct ReachConfig {
    std::vector<std::string> stun = {"stun.l.google.com:19302", "stun.cloudflare.com:3478", "stun.nextcloud.com:3478"};
    bool ask_router = true;             // only a host does
    Address router, router_search;      // none: the system's router, and UPnP's multicast address
    std::uint32_t local_ip = 0;         // 0: as the system says
    std::uint32_t lease_s = 3600;
};

// Finds out how this side can be reached, from when it is made until it goes. STUN questions
// leave from the game's own socket, on the game's thread, as only that socket's address
// counts; what may take time (names, the router) is done on threads that are never waited
// for. When it goes, the router's port is closed again in the background: see finish_net().
class Reacher {
public:
    Reacher(ReachConfig config, bool host, DatagramSocket& socket);
    ~Reacher();
    Reacher(const Reacher&) = delete;
    Reacher& operator=(const Reacher&) = delete;

    // Looks a name up, for a guest: `found` once it is known.
    void look_up(const Place& place);
    bool found(Address& out, std::string& error);  // true once, with either

    // Every tick. `needed`: false once nobody new has to get through.
    void tick(std::uint64_t now_ns, bool needed);
    // A STUN packet from the game's socket: true if it was one, good or bad.
    bool take(const Address& from, const std::uint8_t* data, std::size_t size);
    const Reach& reach() const { return reach_; }

    struct Shared;  // with the threads

private:
    struct Server {
        std::string name;
        Address address;
        StunId id{};
        bool asking = false, answered = false, failed = false;
        int sent = 0, missed = 0;
        std::uint64_t next_ns = 0;
        std::uint32_t ip = 0;  // what it saw
        std::uint16_t port = 0;
    };
    void update();
    ReachConfig config_;
    bool host_;
    DatagramSocket& socket_;
    std::shared_ptr<Shared> shared_;
    std::vector<Server> servers_;
    std::size_t in_use_ = 2;
    std::uint32_t local_ip_ = 0;
    bool looked_ = false;  // everybody has been given time to answer once
    std::uint64_t now_ns_ = 0, retry_ns_ = 0;
    Reach reach_;
};

// Before the program ends: waits, at most this long, for routers to be told to close the
// game's port. Without it the port closes by itself when its hour is over.
void finish_net(int most_ms);

} // namespace offroad::net
