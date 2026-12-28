#include "net/udp.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <system_error>
#include <thread>

#include "net/join_code.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
using socklen_t = int;
using sock_t = SOCKET;
#else
#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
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

// Address compares the sockaddr bytes. On macOS the kernel fills in the length byte,
// so the addresses we construct need it too.
// An IPv4 address as IPv6 (::ffff:a.b.c.d), for an IPv6 socket.
Address mapped(const Address& a) {
    if (a.length <= 0 || sa(a)->sa_family != AF_INET) return a;
    sockaddr_in v4;
    std::memcpy(&v4, a.storage, sizeof v4);
    sockaddr_in6 v6{};
#ifdef __APPLE__
    v6.sin6_len = sizeof v6;
#endif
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
#ifdef __APPLE__
    v4.sin_len = sizeof v4;
#endif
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

std::string Address::bytes() const {
    const Address a = unmapped(*this);
    if (a.length <= 0) return {};
    if (sa(a)->sa_family == AF_INET) {
        sockaddr_in v4;
        std::memcpy(&v4, a.storage, sizeof v4);
        return host_bytes() + std::string(reinterpret_cast<const char*>(&v4.sin_port), 2);
    }
    sockaddr_in6 v6;
    std::memcpy(&v6, a.storage, sizeof v6);
    return host_bytes() + std::string(reinterpret_cast<const char*>(&v6.sin6_port), 2);
}

std::string Address::host_bytes() const {
    const Address a = unmapped(*this);
    if (a.length <= 0) return {};
    if (sa(a)->sa_family == AF_INET) {
        sockaddr_in v4;
        std::memcpy(&v4, a.storage, sizeof v4);
        return std::string(reinterpret_cast<const char*>(&v4.sin_addr), 4);
    }
    sockaddr_in6 v6;
    std::memcpy(&v6, a.storage, sizeof v6);
    return std::string(reinterpret_cast<const char*>(&v6.sin6_addr), 16);
}

bool Address::v4(std::uint32_t& ip, std::uint16_t& port) const {
    const Address a = unmapped(*this);
    if (a.length <= 0 || sa(a)->sa_family != AF_INET) return false;
    sockaddr_in in;
    std::memcpy(&in, a.storage, sizeof in);
    ip = ntohl(in.sin_addr.s_addr);
    port = ntohs(in.sin_port);
    return true;
}

Address address_v4(std::uint32_t ip, std::uint16_t port) {
    sockaddr_in in{};
#ifdef __APPLE__
    in.sin_len = sizeof in;
#endif
    in.sin_family = AF_INET;
    in.sin_addr.s_addr = htonl(ip);
    in.sin_port = htons(port);
    Address a;
    std::memcpy(a.storage, &in, sizeof in);
    a.length = int(sizeof in);
    return a;
}

std::string text_v4(std::uint32_t ip) {
    return std::to_string(ip >> 24) + "." + std::to_string(ip >> 16 & 255) + "." + std::to_string(ip >> 8 & 255) + "." +
           std::to_string(ip & 255);
}

bool parse_v4(const std::string& text, std::uint32_t& ip) {
    std::uint32_t v = 0, part = 0;
    int parts = 0, digits = 0;
    for (const char c : text + ".") {
        if (c == '.') {
            if (digits == 0 || ++parts > 4) return false;
            v = v << 8 | part;
            part = 0;
            digits = 0;
        } else {
            if (c < '0' || c > '9' || ++digits > 3) return false;
            part = part * 10 + std::uint32_t(c - '0');
            if (part > 255) return false;
        }
    }
    if (parts != 4) return false;
    ip = v;
    return true;
}

bool private_v4(std::uint32_t ip) {
    return ip >> 24 == 10 || ip >> 20 == 0xac1 || ip >> 16 == 0xc0a8 || ip >> 16 == 0xa9fe || ip >> 24 == 127;
}

bool public_v4(std::uint32_t ip) {
    const bool shared = ip >> 22 == (100u << 2 | 1);  // 100.64.0.0/10: a provider's own network
    return ip >> 24 != 0 && ip >> 28 < 14 && !private_v4(ip) && !shared;
}

bool parse_place(const std::string& text, std::uint16_t default_port, Place& out, std::string& error) {
    out = {};
    std::string host = text;
    while (!host.empty() && host.back() == ' ') host.pop_back();
    while (!host.empty() && host.front() == ' ') host.erase(host.begin());
    if (host.empty()) {
        error = "no address";
        return false;
    }
    if (host.size() > 255) {
        error = "that address is too long";
        return false;
    }
    if (JoinCode code; decode_join(host, code)) {
        out.at.push_back(address_v4(code.ip, code.port));
        if (code.local_ip) out.at.push_back(address_v4(code.local_ip, code.local_port));
        return true;
    }
    out.like_code = looks_like_join_code(host);
    std::string port;
    bool v6 = false;
    if (host.front() == '[') {
        const auto close = host.find(']');
        if (close == std::string::npos) {
            error = "missing ] in the address";
            return false;
        }
        if (close + 1 < host.size() && host[close + 1] == ':') port = host.substr(close + 2);
        host = host.substr(1, close - 1);
        v6 = true;
    } else if (host.find(':') != std::string::npos) {
        if (host.find(':') == host.rfind(':')) {
            port = host.substr(host.find(':') + 1);
            host.resize(host.find(':'));
        } else {
            v6 = true;
        }
    }
    int number = default_port;
    if (!port.empty()) {
        number = port.size() > 5 ? 0 : 1;
        if (number) {
            number = 0;
            for (const char c : port) number = c < '0' || c > '9' || number < 0 ? -1 : number * 10 + (c - '0');
        }
        if (number < 1 || number > 65535) {
            error = "the port after : must be 1 to 65535";
            return false;
        }
    }
    out.port = std::uint16_t(number);
    if (host.empty()) {
        error = "no address";
        return false;
    }
    if (std::uint32_t ip = 0; !v6 && parse_v4(host, ip)) {
        out.at.push_back(address_v4(ip, out.port));
        return true;
    }
    if (v6) {
        // As numbers only, so that nothing is asked of anyone; "%eth0" at the end may name a network.
        addrinfo hints{};
        hints.ai_family = AF_INET6;
        hints.ai_socktype = SOCK_DGRAM;
        hints.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV;
        addrinfo* res = nullptr;
        if (!start_sockets() || getaddrinfo(host.c_str(), std::to_string(number).c_str(), &hints, &res) != 0 || !res) {
            error = "can't read that address";
            return false;
        }
        Address a;
        std::memcpy(a.storage, res->ai_addr, std::size_t(res->ai_addrlen));
        a.length = int(res->ai_addrlen);
        freeaddrinfo(res);
        out.at.push_back(a);
        return true;
    }
    out.name = host;
    return true;
}

bool resolve(const std::string& text, std::uint16_t default_port, Address& out, std::string& error) {
    if (!start_sockets()) {
        error = "networking isn't available";
        return false;
    }
    Place place;
    if (!parse_place(text, default_port, place, error)) return false;
    if (!place.at.empty()) {
        out = place.at.front();
        return true;
    }
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(place.name.c_str(), std::to_string(place.port).c_str(), &hints, &res) != 0 || !res) {
        error = place.like_code ? "that code has a mistake in it" : "can't find " + place.name;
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
    return set_up(h);
}

bool UdpSocket::set_up(std::intptr_t h) {
#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(SOCKET(h), FIONBIO, &nb);
    // Without this, a packet to a program that has gone makes a later receive fail.
    BOOL off = FALSE;
    DWORD got = 0;
    WSAIoctl(SOCKET(h), SIO_UDP_CONNRESET, &off, sizeof off, nullptr, 0, &got, nullptr, nullptr);
#else
    fcntl(int(h), F_SETFL, fcntl(int(h), F_GETFL, 0) | O_NONBLOCK);
#endif
    handle_ = h;
    return true;
}

bool UdpSocket::open_at(std::uint32_t ip) {
    close();
    if (!start_sockets()) return false;
    const auto s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
    if (s == INVALID_SOCKET) return false;
#else
    if (s < 0) return false;
#endif
    v6_ = false;
    set_up(std::intptr_t(s));
    const Address a = address_v4(ip, 0);
    if (bind(s, sa(a), socklen_t(a.length)) != 0) {
        close();
        return false;
    }
    in_addr out{};
    out.s_addr = htonl(ip);
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&out), sizeof out);
    return true;
}

bool UdpSocket::wait(int ms) const {
    if (handle_ == kNone) return false;
#ifdef _WIN32
    WSAPOLLFD p{SOCKET(handle_), POLLRDNORM, 0};
    return WSAPoll(&p, 1, ms) > 0;
#else
    pollfd p{int(handle_), POLLIN, 0};
    return ::poll(&p, 1, ms) > 0;
#endif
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
    // An error is about one datagram (too large, or one of ours that came back): the next may
    // be fine. The count is only so that a socket that always fails can't hold the game.
    for (int tries = 0; tries < 256; ++tries) {
        sockaddr_storage a{};
        socklen_t len = sizeof a;
#ifdef _WIN32
        const int n = recvfrom(sock_t(handle_), reinterpret_cast<char*>(buffer), int(capacity), 0,
                               reinterpret_cast<sockaddr*>(&a), &len);
        if (n == SOCKET_ERROR) {
            if (WSAGetLastError() == WSAEWOULDBLOCK) return -1;
            continue;
        }
#elif defined(__APPLE__)
        // Darwin reports a truncated datagram in the output flags of recvmsg.
        iovec buf{buffer, capacity};
        msghdr msg{};
        msg.msg_name = &a;
        msg.msg_namelen = len;
        msg.msg_iov = &buf;
        msg.msg_iovlen = 1;
        const ssize_t n = recvmsg(sock_t(handle_), &msg, 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) return -1;
            continue;
        }
        if (msg.msg_flags & MSG_TRUNC) continue;
        len = msg.msg_namelen;
#else
        // MSG_TRUNC: the datagram's own size, also when it didn't fit.
        const ssize_t n = recvfrom(sock_t(handle_), buffer, capacity, MSG_TRUNC, reinterpret_cast<sockaddr*>(&a), &len);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) return -1;
            continue;
        }
        if (std::size_t(n) > capacity) continue;
#endif
        Address got;
        std::memcpy(got.storage, &a, std::min(std::size_t(len), sizeof got.storage));
        got.length = int(len);
        from = unmapped(got);
        return int(n);
    }
    return -1;
}

namespace {
// A name a virtual machine or container program gives the network it makes. VPNs aren't
// counted: friends do play over them.
bool made_up_name(std::string name) {
    for (char& c : name)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    for (const char* part : {"hyper-v", "vethernet", "virtualbox", "vboxnet", "vmware", "vmnet", "docker", "virbr", "npcap", "wsl"})
        if (name.find(part) != std::string::npos) return true;
    return name.rfind("br-", 0) == 0 || name.rfind("veth", 0) == 0;
}
} // namespace

std::vector<Interface> read_interfaces() {
    std::vector<Interface> out;
#ifdef _WIN32
    if (!start_sockets()) return out;
    constexpr ULONG kFlags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS;
    std::vector<std::uint64_t> room(32 * 1024 / 8);
    ULONG size = 0, rc = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 3 && rc == ERROR_BUFFER_OVERFLOW; ++i) {
        if (size > room.size() * 8) room.resize(size / 8 + 512);
        size = ULONG(room.size() * 8);
        rc = GetAdaptersAddresses(AF_INET, kFlags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(room.data()), &size);
    }
    if (rc != NO_ERROR) return out;
    auto v4_of = [](const SOCKET_ADDRESS& s) -> std::uint32_t {
        if (!s.lpSockaddr || s.lpSockaddr->sa_family != AF_INET) return 0;
        sockaddr_in in;
        std::memcpy(&in, s.lpSockaddr, sizeof in);
        return ntohl(in.sin_addr.s_addr);
    };
    auto narrow = [](const wchar_t* w) {
        std::string s;
        for (; w && *w; ++w) s += *w < 128 ? char(*w) : '?';
        return s;
    };
    for (const auto* a = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(room.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        Interface f;
        f.metric = a->Ipv4Metric;
        f.made_up = made_up_name(narrow(a->Description)) || made_up_name(narrow(a->FriendlyName));
        for (const auto* g = a->FirstGatewayAddress; g && !f.gateway; g = g->Next) f.gateway = v4_of(g->Address);
        for (const auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            f.ip = v4_of(u->Address);
            if (f.ip) out.push_back(f);
        }
    }
#else
    // The routers: lines of "name destination gateway flags ... metric", in hex.
    struct Route {
        std::string name;
        std::uint32_t gateway, metric;
    };
    std::vector<Route> routes;
    if (std::FILE* f = std::fopen("/proc/net/route", "r")) {
        char line[512], name[64];
        unsigned dest = 0, gateway = 0, flags = 0, metric = 0;
        while (std::fgets(line, sizeof line, f))
            if (std::sscanf(line, "%63s %x %x %x %*s %*s %u", name, &dest, &gateway, &flags, &metric) == 5 && dest == 0 && (flags & 2))
                routes.push_back({name, ntohl(gateway), metric});
        std::fclose(f);
    }
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return out;
    for (const ifaddrs* a = list; a; a = a->ifa_next) {
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
        if (!(a->ifa_flags & IFF_UP) || !(a->ifa_flags & IFF_RUNNING) || (a->ifa_flags & IFF_LOOPBACK)) continue;
        sockaddr_in in;
        std::memcpy(&in, a->ifa_addr, sizeof in);
        Interface f;
        f.ip = ntohl(in.sin_addr.s_addr);
        f.made_up = made_up_name(a->ifa_name);
        f.metric = ~0u;
        for (const auto& r : routes)
            if (r.name == a->ifa_name && r.metric < f.metric) {
                f.gateway = r.gateway;
                f.metric = r.metric;
            }
        out.push_back(f);
    }
    freeifaddrs(list);
#endif
    // Those that made themselves an address, for want of a network, lead nowhere.
    std::erase_if(out, [](const Interface& f) { return f.ip >> 16 == 0xa9fe || f.ip >> 24 == 127; });
    std::stable_sort(out.begin(), out.end(), [](const Interface& a, const Interface& b) {
        if (a.made_up != b.made_up) return b.made_up;
        if ((a.gateway != 0) != (b.gateway != 0)) return a.gateway != 0;
        return a.metric < b.metric;
    });
    return out;
}

namespace {
// The interfaces as last read. Reading takes some milliseconds, so after the first time it is
// done on the side, and what was known before does until then.
std::vector<Interface> known_interfaces() {
    using Clock = std::chrono::steady_clock;
    struct Known {
        std::mutex m;
        std::vector<Interface> list;
        Clock::time_point read;
        bool any = false, reading = false;
    };
    static Known* const known = new Known;  // never destroyed: a thread may still be at it
    std::unique_lock<std::mutex> lock(known->m);
    if (!known->any) {
        known->list = read_interfaces();
        known->read = Clock::now();
        known->any = true;
    } else if (!known->reading && Clock::now() - known->read > std::chrono::seconds(10)) {
        known->reading = true;
        try {
            std::thread([k = known] {
                auto list = read_interfaces();
                const std::lock_guard<std::mutex> done(k->m);
                k->list = std::move(list);
                k->read = Clock::now();
                k->reading = false;
            }).detach();
        } catch (const std::system_error&) {
            known->reading = false;
        }
    }
    return known->list;
}
} // namespace

Interface main_interface() {
    const auto all = known_interfaces();
    return all.empty() ? Interface{} : all.front();
}

std::vector<std::string> local_addresses() {
    std::vector<std::string> out;
    const auto all = known_interfaces();
    for (const bool made_up : {false, true}) {
        for (const auto& f : all) {
            const std::string s = text_v4(f.ip);
            if (f.made_up == made_up && std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
        }
        if (!out.empty()) break;  // the made-up ones only when there is nothing else
    }
    return out;
}

} // namespace offroad::net
