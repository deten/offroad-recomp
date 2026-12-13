#include "net/udp.h"

#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socklen_t = int;
using sock_t = SOCKET;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using sock_t = int;
#endif

namespace offroad::net {

namespace {

bool start_sockets() {
#ifdef _WIN32
    static const bool ok = [] {
        WSADATA d;
        return WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    return ok;
#else
    return true;
#endif
}

const sockaddr* sa(const Address& a) { return reinterpret_cast<const sockaddr*>(a.storage); }

// An IPv4 address as IPv6 (::ffff:a.b.c.d), for an IPv6 socket.
Address mapped(const Address& a) {
    if (a.length <= 0 || sa(a)->sa_family != AF_INET) return a;
    sockaddr_in v4;
    std::memcpy(&v4, a.storage, sizeof v4);
    sockaddr_in6 v6{};
    v6.sin6_family = AF_INET6;
    v6.sin6_port = v4.sin_port;
    v6.sin6_addr.s6_addr[10] = 0xff;
    v6.sin6_addr.s6_addr[11] = 0xff;
    std::memcpy(&v6.sin6_addr.s6_addr[12], &v4.sin_addr, 4);
    Address out;
    std::memcpy(out.storage, &v6, sizeof v6);
    out.length = int(sizeof v6);
    return out;
}

// An IPv4-mapped IPv6 address as plain IPv4, so addresses compare and print the same.
Address unmapped(const Address& a) {
    if (a.length <= 0 || sa(a)->sa_family != AF_INET6) return a;
    sockaddr_in6 v6;
    std::memcpy(&v6, a.storage, sizeof v6);
    static const std::uint8_t prefix[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    if (std::memcmp(v6.sin6_addr.s6_addr, prefix, 12) != 0) return a;
    sockaddr_in v4{};
    v4.sin_family = AF_INET;
    v4.sin_port = v6.sin6_port;
    std::memcpy(&v4.sin_addr, &v6.sin6_addr.s6_addr[12], 4);
    Address out;
    std::memcpy(out.storage, &v4, sizeof v4);
    out.length = int(sizeof v4);
    return out;
}

} // namespace

bool Address::operator==(const Address& o) const {
    const Address a = unmapped(*this), b = unmapped(o);
    return a.length == b.length && std::memcmp(a.storage, b.storage, std::size_t(a.length)) == 0;
}

std::string Address::text() const {
    const Address a = unmapped(*this);
    if (a.length <= 0) return "";
    char host[INET6_ADDRSTRLEN] = {};
    unsigned port = 0;
    if (sa(a)->sa_family == AF_INET) {
        sockaddr_in v4;
        std::memcpy(&v4, a.storage, sizeof v4);
        inet_ntop(AF_INET, &v4.sin_addr, host, sizeof host);
        port = ntohs(v4.sin_port);
        return std::string(host) + ":" + std::to_string(port);
    }
    sockaddr_in6 v6;
    std::memcpy(&v6, a.storage, sizeof v6);
    inet_ntop(AF_INET6, &v6.sin6_addr, host, sizeof host);
    port = ntohs(v6.sin6_port);
    return "[" + std::string(host) + "]:" + std::to_string(port);
}

bool resolve(const std::string& text, std::uint16_t default_port, Address& out, std::string& error) {
    if (!start_sockets()) {
        error = "networking isn't available";
        return false;
    }
    std::string host = text, port = std::to_string(default_port);
    while (!host.empty() && host.back() == ' ') host.pop_back();
    while (!host.empty() && host.front() == ' ') host.erase(host.begin());
    if (!host.empty() && host.front() == '[') {
        const auto close = host.find(']');
        if (close == std::string::npos) {
            error = "missing ] in the address";
            return false;
        }
        if (close + 1 < host.size() && host[close + 1] == ':') port = host.substr(close + 2);
        host = host.substr(1, close - 1);
    } else if (host.find(':') != std::string::npos && host.find(':') == host.rfind(':')) {
        port = host.substr(host.find(':') + 1);
        host.resize(host.find(':'));
    }
    if (host.empty()) {
        error = "no address";
        return false;
    }
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
        error = "can't find " + host;
        return false;
    }
    // Prefer IPv4: it reaches through more home routers.
    const addrinfo* pick = res;
    for (const addrinfo* r = res; r; r = r->ai_next)
        if (r->ai_family == AF_INET) {
            pick = r;
            break;
        }
    std::memcpy(out.storage, pick->ai_addr, std::size_t(pick->ai_addrlen));
    out.length = int(pick->ai_addrlen);
    freeaddrinfo(res);
    return true;
}

UdpSocket::~UdpSocket() { close(); }

bool UdpSocket::open(std::uint16_t port, std::string& error, bool this_computer_only) {
    close();
    if (!start_sockets()) {
        error = "networking isn't available";
        return false;
    }
    auto make = [&](int family) -> std::intptr_t {
        const auto s = socket(family, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
        if (s == INVALID_SOCKET) return kNone;
#else
        if (s < 0) return kNone;
#endif
        return std::intptr_t(s);
    };
    auto close_handle = [](std::intptr_t h) {
#ifdef _WIN32
        closesocket(SOCKET(h));
#else
        ::close(int(h));
#endif
    };
    // IPv6 with IPv4 mapped first.
    std::intptr_t h = this_computer_only ? kNone : make(AF_INET6);
    if (h != kNone) {
        int off = 0;
        setsockopt(sock_t(h), IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&off), sizeof off);
        sockaddr_in6 a{};
        a.sin6_family = AF_INET6;
        a.sin6_port = htons(port);
        a.sin6_addr = in6addr_any;
        if (bind(sock_t(h), reinterpret_cast<const sockaddr*>(&a), sizeof a) == 0) {
            v6_ = true;
        } else {
            close_handle(h);
            h = kNone;
        }
    }
    if (h == kNone) {
        h = make(AF_INET);
        if (h == kNone) {
            error = "can't make a network socket";
            return false;
        }
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(port);
        a.sin_addr.s_addr = htonl(this_computer_only ? INADDR_LOOPBACK : INADDR_ANY);
        if (bind(sock_t(h), reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0) {
            close_handle(h);
            error = "port " + std::to_string(port) + " is in use";
            return false;
        }
        v6_ = false;
    }
#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(SOCKET(h), FIONBIO, &nb);
#else
    fcntl(int(h), F_SETFL, fcntl(int(h), F_GETFL, 0) | O_NONBLOCK);
#endif
    handle_ = h;
    return true;
}

void UdpSocket::close() {
    if (handle_ == kNone) return;
#ifdef _WIN32
    closesocket(SOCKET(handle_));
#else
    ::close(int(handle_));
#endif
    handle_ = kNone;
}

std::uint16_t UdpSocket::port() const {
    if (handle_ == kNone) return 0;
    sockaddr_storage a{};
    socklen_t len = sizeof a;
    if (getsockname(sock_t(handle_), reinterpret_cast<sockaddr*>(&a), &len) != 0) return 0;
    if (a.ss_family == AF_INET6) return ntohs(reinterpret_cast<sockaddr_in6*>(&a)->sin6_port);
    return ntohs(reinterpret_cast<sockaddr_in*>(&a)->sin_port);
}

bool UdpSocket::send_to(const Address& to, const std::uint8_t* data, std::size_t size) {
    if (handle_ == kNone || !to.valid()) return false;
    const Address a = v6_ ? mapped(to) : unmapped(to);
    if (!v6_ && sa(a)->sa_family != AF_INET) return false;
    const auto n = sendto(sock_t(handle_), reinterpret_cast<const char*>(data), int(size), 0, sa(a),
                          socklen_t(a.length));
    return n >= 0 && std::size_t(n) == size;
}

int UdpSocket::receive(Address& from, std::uint8_t* buffer, std::size_t capacity) {
    if (handle_ == kNone) return -1;
    sockaddr_storage a{};
    socklen_t len = sizeof a;
    const auto n = recvfrom(sock_t(handle_), reinterpret_cast<char*>(buffer), int(capacity), 0,
                            reinterpret_cast<sockaddr*>(&a), &len);
    if (n < 0) return -1;
    Address got;
    std::memcpy(got.storage, &a, std::size_t(len));
    got.length = int(len);
    from = unmapped(got);
    return int(n);
}

std::vector<std::string> local_addresses() {
    std::vector<std::string> out;
    if (!start_sockets()) return out;
    char name[256] = {};
    if (gethostname(name, sizeof name - 1) != 0) return out;
    addrinfo hints{};
    hints.ai_family = AF_INET;  // what a friend will type
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(name, nullptr, &hints, &res) != 0) return out;
    for (const addrinfo* r = res; r; r = r->ai_next) {
        char host[INET6_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(r->ai_addr)->sin_addr, host, sizeof host);
        const std::string s = host;
        if (s.rfind("127.", 0) == 0) continue;
        bool dup = false;
        for (const auto& o : out) dup = dup || o == s;
        if (!dup) out.push_back(s);
    }
    freeaddrinfo(res);
    return out;
}

} // namespace offroad::net
