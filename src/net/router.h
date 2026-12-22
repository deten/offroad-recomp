#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <string>

#include "net/udp.h"

namespace offroad::net {

// Asks the home router to let the game's UDP port in, for a limited time, with whichever of
// PCP, NAT-PMP and UPnP it speaks. Only the router itself is ever asked, and only its own
// answers are taken. The requests say "Off-road game" and nothing about the player.
// Everything here waits for answers, so it belongs on a thread of its own.
struct RouterConfig {
    Address router;           // where PCP and NAT-PMP are asked (port 5351)
    Address search;           // where UPnP routers are looked for (239.255.255.250:1900)
    std::uint32_t local_ip = 0;
    std::uint32_t lease_s = 3600;
};

class Router {
public:
    // Setting `stop` makes open() and renew() give up within moments.
    Router(const RouterConfig& config, const std::atomic<bool>& stop) : c_(config), stop_(stop) {}

    // Opens `port` (or another one outside, when that one is taken). False when the router
    // can't or won't.
    bool open(std::uint16_t port);
    bool renew();
    // Closes what was opened, taking at most a second. Also after an open() that was stopped.
    void close();

    std::uint16_t outside_port() const { return outside_; }
    std::uint32_t outside_ip() const { return outside_ip_; }  // as the router says; 0: it didn't
    std::uint32_t lease_s() const { return granted_; }        // 0: for good, by the player's own hand
    const char* method() const { return how_ == How::Pcp ? "PCP" : how_ == How::Pmp ? "NAT-PMP" : how_ == How::Upnp ? "UPnP" : "none"; }

    // What the router says of itself, changing nothing (for checks by hand).
    struct Answers {
        bool pmp = false, upnp = false;
        std::uint32_t ip = 0;
    };
    Answers ask();

private:
    enum class How { None, Pcp, Pmp, Upnp };
    using Time = std::uint64_t;  // ms
    bool stopped() const { return !closing_ && stop_; }
    int ask_router(const std::uint8_t* request, std::size_t size, std::uint8_t* answer, std::size_t capacity, int tries,
                   bool (*fits)(const std::uint8_t* request, const std::uint8_t* answer, int size));
    bool pcp(std::uint32_t lease);
    bool pmp_address();
    bool pmp(std::uint32_t lease);
    bool find_upnp();
    bool upnp_open();
    bool upnp_add(std::uint16_t outside, int& code);
    bool soap(const char* action, const std::string& arguments, std::string& answer, int& code);
    bool http(const std::string& request, std::uint16_t port, int& status, std::string& body);

    RouterConfig c_;
    const std::atomic<bool>& stop_;
    bool closing_ = false;
    Time until_ = 0;  // while closing: when to give up
    How how_ = How::None;
    bool ours_ = false;  // there may be a mapping of ours to remove
    std::uint16_t inside_ = 0, outside_ = 0;
    std::uint32_t outside_ip_ = 0, granted_ = 0;
    std::array<std::uint8_t, 12> pcp_nonce_{};
    // The router's UPnP service.
    std::uint16_t http_port_ = 0;
    std::string control_, service_;
};

// For tests: the parts that read what a router sends.
namespace router_text {
// "http://ADDRESS:PORT/PATH" at exactly this address; anything else is refused.
bool split_url(const std::string& url, std::uint32_t only_ip, std::uint16_t& port, std::string& path);
// The service that opens ports, from a router's description of itself.
bool find_service(const std::string& xml, std::string& type, std::string& control);
// The text inside the first <name> element, with or without a namespace prefix; "" if none.
std::string element(const std::string& xml, const std::string& name);
} // namespace router_text

} // namespace offroad::net
