// Tests for online play's way between computers: getting in and staying in against strangers,
// lost connections and hostile sides; join codes; and being reached from outside, with pretend
// routers and STUN servers on this computer and a pretend internet in memory. Nothing here
// leaves this computer, unless OFFROAD_NET_CHECK=1 (or a router's address) asks for the check against real servers.
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <miniz.h>

#include "net/join_code.h"
#include "net/netplay.h"
#include "net/reach.h"
#include "net/router.h"
#include "net/stun.h"
#include "net/tcp.h"
#include "net/udp_link.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace offroad;

static std::atomic<int> failures{0};
#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            ++failures;                                                  \
        }                                                                \
    } while (0)

namespace {

using Bytes = std::vector<std::uint8_t>;
using State = net::SessionState;
constexpr std::uint64_t kMs = 1'000'000;

// --- A small game --------------------------------------------------------------------------

class Toy final : public Machine {
public:
    explicit Toy(std::uint64_t seed, int seats = 3, std::size_t words = 4096) : seats_(seats), ram_(words) {
        std::mt19937_64 r(seed);  // doesn't pack well, so sending it takes many packets
        for (auto& w : ram_) w = r();
    }
    const char* name() const override { return "toy"; }
    int players() const override { return seats_; }
    void run_frame(const MachineInputs& in) override {
        std::uint64_t x = frame_;
        for (int p = 0; p < seats_; ++p) {
            std::uint32_t bits;
            std::memcpy(&bits, &in.player[p].dial_counts, 4);
            x = x * 6364136223846793005ull + bits + in.player[p].pedal * 3u + std::uint64_t(in.player[p].steer + 2) * 13u;
            odd = odd || !std::isfinite(in.player[p].dial_counts) || std::abs(int(in.player[p].steer)) > 1;
        }
        for (std::size_t i = 0; i < 64; ++i) ram_[i] = (ram_[i] ^ x) * 1099511628211ull + 1;
        ++frame_;
    }
    const FrameBuffer& frame() const override { return *fb_; }
    std::uint64_t frame_number() const override { return frame_; }
    void drain_audio(std::vector<float>&) override {}
    bool save_state(Bytes& out) override {
        out.resize(ram_.size() * 8 + 8);
        std::memcpy(out.data(), ram_.data(), ram_.size() * 8);
        std::memcpy(out.data() + ram_.size() * 8, &frame_, 8);
        return true;
    }
    bool load_state(const std::uint8_t* d, std::size_t n) override {
        if (n != ram_.size() * 8 + 8) return false;
        std::memcpy(ram_.data(), d, ram_.size() * 8);
        std::memcpy(&frame_, d + ram_.size() * 8, 8);
        return true;
    }
    std::uint64_t sync_hash() const override {
        std::uint64_t h = 0;
        for (std::size_t i = 0; i < 64; ++i) h = h * 31 + ram_[i];
        return h;
    }
    bool odd = false;  // it was given controls no player can make

private:
    int seats_;
    std::vector<std::uint64_t> ram_;
    std::uint64_t frame_ = 0;
    std::unique_ptr<FrameBuffer> fb_ = std::make_unique<FrameBuffer>();
};

// --- The pretend internet ------------------------------------------------------------------

struct Internet {
    enum class Filter { None, Address, Port };  // whose packets a router lets in
    struct Router {
        std::uint32_t ip = 0;
        bool symmetric = false;  // another port outside for each address sent to
        Filter filter = Filter::Port;
        struct Way {
            std::string inside, to;  // to: only for symmetric ones
            net::Address back;
            std::uint16_t port = 0;
            std::uint64_t used = 0;
            std::vector<std::string> sent_to;  // addresses and whole addresses
        };
        std::vector<Way> ways;
        std::uint16_t next = 30000;
        std::map<std::uint16_t, net::Address> opened;  // forwarded by hand
        std::map<std::string, std::uint16_t> through;  // who came in by those, and by which
    };
    struct Packet {
        std::uint64_t at;
        net::Address from, to;
        Bytes data;
        std::string where;  // the home network it is on; empty: the internet
    };
    struct Box {  // one computer's socket
        net::Address address;
        std::string home;  // empty: straight on the internet
        std::vector<Packet> in;
        std::uint64_t bytes_in = 0, bytes_out = 0;
    };
    std::map<std::string, Router> routers;  // by home
    std::vector<std::unique_ptr<Box>> boxes;
    std::vector<net::Address> stun;  // servers
    std::vector<Packet> flying;
    std::uint64_t now = 1'000 * kMs;
    std::mt19937 rng{7};
    int delay_ms = 25, jitter_ms = 15, loss_pct = 3;
    std::uint64_t stun_asked = 0;

    static constexpr std::uint64_t kForget = 30'000 * kMs;  // a router drops a quiet way in after this

    void put(const net::Address& from, const net::Address& to, const Bytes& data, const std::string& where) {
        if (int(rng() % 100) < loss_pct) return;
        flying.push_back({now + std::uint64_t(delay_ms + int(rng() % unsigned(jitter_ms + 1))) * kMs, from, to, data, where});
    }
    void send(Box& box, const net::Address& to, const Bytes& data) {
        box.bytes_out += data.size();
        std::uint32_t ip = 0;
        std::uint16_t port = 0;
        if (!to.v4(ip, port)) return;
        if (net::private_v4(ip)) {
            if (!box.home.empty()) put(box.address, to, data, box.home);
            return;
        }
        if (box.home.empty()) return put(box.address, to, data, "");
        Router& r = routers[box.home];
        if (ip == r.ip) return;  // no way out and back in again, as with many home routers
        if (const auto t = r.through.find(to.bytes()); t != r.through.end() && r.opened[t->second] == box.address)
            return put(net::address_v4(r.ip, t->second), to, data, "");
        const std::string inside = box.address.bytes(), dest = r.symmetric ? to.bytes() : "";
        auto way = std::find_if(r.ways.begin(), r.ways.end(), [&](const auto& w) { return w.inside == inside && w.to == dest && now - w.used < kForget; });
        if (way == r.ways.end()) {
            r.ways.push_back({inside, dest, box.address, r.next++, now, {}});
            way = r.ways.end() - 1;
        }
        way->used = now;
        way->sent_to.push_back(to.bytes());
        way->sent_to.push_back(to.host_bytes());
        put(net::address_v4(r.ip, way->port), to, data, "");
    }
    void step(std::uint64_t ns) {
        now += ns;
        for (std::size_t i = 0; i < flying.size();) {
            if (flying[i].at > now) { ++i; continue; }
            Packet p = std::move(flying[i]);
            flying.erase(flying.begin() + std::ptrdiff_t(i));
            deliver(std::move(p));
        }
    }
    void deliver(Packet p) {
        if (p.where.empty()) {
            for (const auto& s : stun)
                if (s == p.to) return answer_stun(p);
            for (auto& [home, r] : routers) {
                std::uint32_t ip = 0;
                std::uint16_t port = 0;
                p.to.v4(ip, port);
                if (ip != r.ip) continue;
                if (const auto o = r.opened.find(port); o != r.opened.end()) {
                    p.to = o->second;
                    r.through[p.from.bytes()] = port;
                } else {
                    const auto way = std::find_if(r.ways.begin(), r.ways.end(), [&](const auto& w) { return w.port == port && now - w.used < kForget; });
                    if (way == r.ways.end()) return;
                    const std::string who = r.filter == Filter::Port ? p.from.bytes() : p.from.host_bytes();
                    if (r.filter != Filter::None && std::find(way->sent_to.begin(), way->sent_to.end(), who) == way->sent_to.end()) return;
                    p.to = way->back;
                }
                p.where = home;
                break;
            }
        }
        for (auto& b : boxes)
            if (b->home == p.where && b->address == p.to) {
                b->bytes_in += p.data.size();
                b->in.push_back(std::move(p));
                return;
            }
    }
    void answer_stun(const Packet& q) {
        ++stun_asked;
        if (q.data.size() != 20) return;
        std::uint32_t ip = 0;
        std::uint16_t port = 0;
        q.from.v4(ip, port);
        put(q.to, q.from, stun_answer(q.data, ip, port), "");
    }
    static Bytes stun_answer(const Bytes& q, std::uint32_t ip, std::uint16_t port) {
        Bytes a = q;
        a[0] = 1, a[1] = 1, a[2] = 0, a[3] = 12;
        const std::uint32_t x = ip ^ 0x2112a442u;
        const std::uint16_t y = std::uint16_t(port ^ 0x2112);
        for (const std::uint32_t v : {0u, 0x20u, 0u, 8u, 0u, 1u, unsigned(y >> 8), unsigned(y & 255), x >> 24, x >> 16 & 255, x >> 8 & 255, x & 255})
            a.push_back(std::uint8_t(v));
        return a;
    }
};

class PretendSocket final : public net::DatagramSocket {
public:
    PretendSocket(Internet& net, std::uint32_t ip, std::string home) : net_(net), ip_(ip), home_(std::move(home)) {}
    bool open(std::uint16_t port, std::string&, bool) override {
        port_ = port ? port : std::uint16_t(50000 + net_.boxes.size());
        net_.boxes.push_back(std::make_unique<Internet::Box>());
        box_ = net_.boxes.back().get();
        box_->address = net::address_v4(ip_, port_);
        box_->home = home_;
        return true;
    }
    std::uint16_t port() const override { return port_; }
    bool send_to(const net::Address& to, const std::uint8_t* d, std::size_t n) override {
        net_.send(*box_, to, Bytes(d, d + n));
        return true;
    }
    int receive(net::Address& from, std::uint8_t* b, std::size_t capacity) override {
        if (box_->in.empty()) return -1;
        const auto p = box_->in.front();
        box_->in.erase(box_->in.begin());
        const std::size_t n = std::min(capacity, p.data.size());
        std::copy_n(p.data.begin(), n, b);
        from = p.from;
        return int(n);
    }
    // Another network: a new address, the old one gone.
    void move(std::uint32_t ip, const std::string& home) {
        box_->address = net::address_v4(ip, port_);
        box_->home = home;
    }

private:
    Internet& net_;
    std::uint32_t ip_;
    std::string home_;
    std::uint16_t port_ = 0;
    Internet::Box* box_ = nullptr;
};

constexpr std::uint32_t ip4(unsigned a, unsigned b, unsigned c, unsigned d) { return a << 24 | b << 16 | c << 8 | d; }

struct Player {
    PretendSocket* socket = nullptr;
    std::unique_ptr<net::UdpLink> link;
    std::unique_ptr<Toy> game;
    std::unique_ptr<net::Session> session;
};
Player make_player(Internet& net, std::uint32_t ip, const std::string& home, int seats = 3) {
    Player p;
    auto socket = std::make_unique<PretendSocket>(net, ip, home);
    p.socket = socket.get();
    p.link = std::make_unique<net::UdpLink>(std::move(socket));
    net::ReachConfig c;
    c.stun.clear();
    for (const auto& s : net.stun) c.stun.push_back(s.text());
    c.ask_router = false;
    c.local_ip = ip;
    p.link->ask_these(c);
    p.game = std::make_unique<Toy>(ip, seats);
    return p;
}
void start_session(Player& p, bool host) { p.session = std::make_unique<net::Session>(*p.game, *p.link, host, 5, 2); }
void run(Internet& net, std::vector<Player*> who, int ms, const std::function<bool()>& until = {}) {
    for (int t = 0; t < ms / 15 && !(until && until()); ++t) {
        net.step(15 * kMs);
        for (Player* p : who) {
            if (!p->session) continue;
            p->session->poll(net.now);
            net::SeatInput in;
            in.player.pedal = std::uint8_t(t / 7 * 31 + p->session->local_seat());
            p->session->step(in, net.now);
        }
    }
}
bool same_game(const std::vector<Player*>& who) {
    std::uint32_t f = ~0u;
    for (const Player* p : who) {
        if (!p->session->running() || std::popcount(p->session->present()) != int(who.size())) return false;
        f = std::min(f, p->session->confirmed());
    }
    if (f < 60) return false;
    for (const Player* p : who)
        if (p->session->frame_hash(f - 1) == 0 || p->session->frame_hash(f - 1) != who[0]->session->frame_hash(f - 1)) return false;
    return true;
}

// --- Codes ---------------------------------------------------------------------------------

void test_codes() {
    std::mt19937 r(3);
    std::size_t longest = 0;
    for (int i = 0; i < 3000; ++i) {
        net::JoinCode c;
        c.ip = ip4(1 + r() % 223, r() % 256, r() % 256, r() % 256);
        c.port = i % 3 ? net::kUsualPort : std::uint16_t(1 + r() % 65535);
        const unsigned low = r();
        switch (i % 4) {
        case 0: c.local_ip = ip4(192, 168, low >> 8 & 255, low & 255); break;
        case 1: c.local_ip = ip4(10, low >> 16 & 255, low >> 8 & 255, low & 255); break;
        case 2: c.local_ip = ip4(172, 16 + (low >> 16 & 15), low >> 8 & 255, low & 255); break;
        default: break;
        }
        if (c.local_ip) c.local_port = i % 5 ? c.port : std::uint16_t(1 + r() % 65535);
        const std::string code = net::encode_join(c);
        net::JoinCode back;
        CHECK(net::decode_join(code, back) && back == c);
        std::string plain;
        for (const char ch : code)
            if (ch != '-') plain += ch;
        longest = std::max(longest, plain.size());
        if (i > 200) continue;
        // One wrong letter, or two neighbours swapped: noticed.
        for (std::size_t k = 0; k < plain.size(); ++k) {
            for (const char other : std::string("0123456789ABCDEFGHJKMNPQRSTVWXYZ")) {
                std::string wrong = plain;
                if (wrong[k] == other) continue;
                wrong[k] = other;
                CHECK(!net::decode_join(wrong, back));
            }
            if (k + 1 < plain.size() && plain[k] != plain[k + 1]) {
                std::string wrong = plain;
                std::swap(wrong[k], wrong[k + 1]);
                CHECK(!net::decode_join(wrong, back));
            }
        }
    }
    CHECK(longest == 20);
    net::JoinCode usual{ip4(203, 0, 113, 5), net::kUsualPort, ip4(192, 168, 1, 10), net::kUsualPort}, back;
    const std::string code = net::encode_join(usual);
    CHECK(code.size() == 14);  // three groups of four
    std::string typed;
    for (const char c : code) typed += c == '-' ? ' ' : c == '0' ? 'o' : c == '1' ? 'l' : char(std::tolower(c));
    CHECK(net::decode_join(typed, back) && back == usual);
    std::printf("join codes: the usual kind looks like %s\n", code.c_str());

    net::Place place;
    std::string error;
    CHECK(net::parse_place(typed, 1, place, error) && place.at.size() == 2 && place.at[0].text() == "203.0.113.5:47800" &&
          place.at[1].text() == "192.168.1.10:47800");
    CHECK(net::parse_place(" 203.0.113.5 ", 99, place, error) && place.at.size() == 1 && place.at[0].text() == "203.0.113.5:99");
    CHECK(net::parse_place("203.0.113.5:80", 99, place, error) && place.at[0].text() == "203.0.113.5:80");
    CHECK(net::parse_place("[2001:db8::1]:81", 99, place, error) && place.at.size() == 1 && place.at[0].text() == "[2001:db8::1]:81");
    CHECK(net::parse_place("2001:db8::1", 99, place, error) && place.at.size() == 1 && place.at[0].text() == "[2001:db8::1]:99");
    CHECK(net::parse_place("play.example.com:82", 99, place, error) && place.at.empty() && place.name == "play.example.com" && place.port == 82);
    for (const char* bad : {"", "  ", "[::1", "a:b", "host:0", "host:70000", "host:123456789", ":80", "[zz]:5"})
        CHECK(!net::parse_place(bad, 99, place, error) && !error.empty());
    CHECK(net::private_v4(ip4(192, 168, 0, 1)) && net::private_v4(ip4(172, 31, 0, 1)) && !net::private_v4(ip4(172, 32, 0, 1)));
    CHECK(net::public_v4(ip4(203, 0, 113, 5)) && !net::public_v4(ip4(100, 64, 3, 1)) && net::public_v4(ip4(100, 128, 0, 1)) &&
          !net::public_v4(ip4(10, 0, 0, 1)) && !net::public_v4(0));
}

// --- STUN ----------------------------------------------------------------------------------

void test_stun() {
    const net::StunId id = net::random_stun_id(), other = net::random_stun_id();
    CHECK(id != other);
    const auto q = net::stun_request(id);
    // Nothing in it but the fixed start and the random number.
    CHECK(q.size() == 20 && q[0] == 0 && q[1] == 1 && q[2] == 0 && q[3] == 0);
    const Bytes a = Internet::stun_answer(Bytes(q.begin(), q.end()), ip4(203, 0, 113, 5), 1234);
    std::uint32_t ip = 0;
    std::uint16_t port = 0;
    CHECK(net::is_stun(a.data(), a.size()) && net::read_stun_answer(a.data(), a.size(), id, ip, port) && ip == ip4(203, 0, 113, 5) && port == 1234);
    CHECK(!net::read_stun_answer(a.data(), a.size(), other, ip, port));
    CHECK(!net::read_stun_answer(q.data(), q.size(), id, ip, port));  // our own question back
    for (std::size_t n = 0; n < a.size(); ++n) CHECK(!net::read_stun_answer(a.data(), n, id, ip, port));
    std::mt19937 r(5);
    for (int i = 0; i < 20000; ++i) {  // whatever it holds, it is read within its bounds
        Bytes b(a.begin(), a.begin() + 20);
        b.resize(20 + r() % 60);
        for (std::size_t k = 20; k < b.size(); ++k) b[k] = std::uint8_t(r() % (i % 2 ? 256 : 12));
        b[2] = 0, b[3] = std::uint8_t(b.size() - 20);
        net::read_stun_answer(b.data(), b.size(), id, ip, port);
    }
}

// --- Getting in, and staying in ------------------------------------------------------------

// Sides that hand each other packets with no delay, and a place to send anything as anyone.
struct Wire {
    std::map<int, std::vector<std::pair<int, Bytes>>> to;
    std::map<int, std::uint64_t> sent_to;  // bytes, by whom they went to
    std::vector<Bytes> log;                // everything the host sent
};
struct WireLink final : net::Link {
    Wire& wire;
    int me, host = 0;
    WireLink(Wire& w, int m) : wire(w), me(m) {}
    void send(int s, const Bytes& p) override {
        wire.to[me == 0 ? s : 0].push_back({me, p});
        if (me == 0) {
            wire.sent_to[s] += p.size();
            wire.log.push_back(p);
        }
    }
    bool receive(int& from, Bytes& p) override {
        auto& q = wire.to[me];
        if (q.empty()) return false;
        from = q.front().first;
        p = q.front().second;
        q.erase(q.begin());
        return true;
    }
};
struct Table {
    Wire wire;
    std::uint64_t now = 1000 * kMs;
    struct Side {
        int number;
        std::unique_ptr<Toy> game;
        std::unique_ptr<WireLink> link;
        std::unique_ptr<net::Session> session;
        bool here = true;
    };
    std::vector<std::unique_ptr<Side>> sides;
    int seats;
    explicit Table(int s = 3) : seats(s) {}
    Side& add(int number, std::uint64_t ticket = 0) {
        auto s = std::make_unique<Side>();
        s->number = number;
        s->game = std::make_unique<Toy>(std::uint64_t(number) + 1, seats);
        s->link = std::make_unique<WireLink>(wire, number);
        s->session = std::make_unique<net::Session>(*s->game, *s->link, number == 0, 5, 2);
        if (ticket) s->session->use_ticket(ticket);
        sides.push_back(std::move(s));
        return *sides.back();
    }
    void run(int ms, const std::function<void()>& each = {}) {
        for (int t = 0; t < ms / 15; ++t) {
            now += 15 * kMs;
            if (each) each();
            for (auto& s : sides) {
                if (!s->here) continue;
                s->session->poll(now);
                net::SeatInput in;
                in.player.pedal = std::uint8_t(t + s->number);
                s->session->step(in, now);
            }
        }
    }
};

constexpr std::uint8_t kNow = std::uint8_t(net::kWireProtocol);

Bytes packet(std::uint8_t protocol, std::uint8_t type, std::initializer_list<std::uint64_t> longs = {}, const Bytes& more = {}) {
    Bytes b{'O', 'R', 'N', 'P', protocol, type};
    for (const std::uint64_t v : longs)
        for (int i = 0; i < 8; ++i) b.push_back(std::uint8_t(v >> (8 * i)));
    b.insert(b.end(), more.begin(), more.end());
    return b;
}
std::uint64_t long_at(const Bytes& b, std::size_t at) {
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= std::uint64_t(b[at + std::size_t(i)]) << (8 * i);
    return v;
}
Bytes hello(std::uint64_t nonce, std::uint64_t cookie, std::uint64_t ticket = 0, std::uint8_t game = 5) {
    Bytes b{'O', 'R', 'N', 'P', kNow, 1, game, 0, 0, 0};
    for (const std::uint64_t v : {nonce, cookie, ticket})
        for (int i = 0; i < 8; ++i) b.push_back(std::uint8_t(v >> (8 * i)));
    return b;
}

void test_versions() {
    // A guest with 0.16.0 or before (protocol 2) is told so in words its release can read: any
    // other protocol's number in a packet of six bytes or more says "another version".
    Table t;
    auto& host = t.add(0);
    const Bytes old_hello = packet(2, 1, {}, {5, 0, 0, 0});
    t.wire.to[0].push_back({7, old_hello});
    t.run(15);
    CHECK(t.wire.to[7].size() == 1);
    if (t.wire.to[7].size() == 1) CHECK(t.wire.to[7][0].second == (Bytes{'O', 'R', 'N', 'P', kNow, 3, 2}));
    CHECK(t.wire.sent_to[7] <= old_hello.size() && host.session->state() == State::Connecting);
    // The same for a release to come, however its hello goes on.
    t.wire.to[0].push_back({8, packet(kNow + 1, 1, {1, 2, 3, 4})});
    t.run(15);
    CHECK(t.wire.to[8].size() == 1 && t.wire.sent_to[8] == 7);
    // Our guest and a host with protocol 2, whose refusal is seven bytes; or a later one.
    for (const int version : {2, 3, kNow + 1}) {
        Table g;
        auto& guest = g.add(1);
        g.run(15);
        CHECK(g.wire.to[0].size() == 1 && g.wire.to[0][0].second.size() >= 10 && g.wire.to[0][0].second[4] == kNow);
        g.wire.to[1].push_back({0, Bytes{'O', 'R', 'N', 'P', std::uint8_t(version), 3, 2}});
        g.run(15);
        CHECK(guest.session->state() == State::Ended);
        CHECK(guest.session->reason().find(version < kNow ? "older release" : "newer release") != std::string::npos);
    }
}

void test_strangers() {
    Table t;
    auto& host = t.add(0);
    auto& guest = t.add(1);
    t.run(1500);
    CHECK(host.session->running() && guest.session->running());
    // Hellos from addresses that can't read the answer, a flood of them: the race goes on, and
    // each address gets less than was sent in its name.
    const std::uint32_t before = host.session->frame();
    std::map<int, std::uint64_t> said;
    std::mt19937_64 r(11);
    int who = 100;
    t.run(3000, [&] {
        for (int i = 0; i < 20; ++i) {
            const Bytes h = hello(r() | 1, i % 3 ? r() : 0, i % 2 ? r() : 0);
            said[++who] += h.size();
            t.wire.to[0].push_back({who, h});
        }
    });
    CHECK(host.session->frame() >= before + 190 && host.session->present() == 0b011);
    for (const auto& [w, n] : said) CHECK(t.wire.sent_to[w] <= n);
    // A cookie is good for its own address and nonce only.
    t.wire.to[200000].clear();
    t.wire.to[0].push_back({200000, hello(77, 0)});
    t.run(15);
    CHECK(t.wire.to[200000].size() == 1);
    const std::uint64_t cookie = long_at(t.wire.to[200000].at(0).second, 14);
    t.wire.to[0].push_back({200001, hello(77, cookie)});
    t.wire.to[0].push_back({200000, hello(78, cookie)});
    t.run(300);
    CHECK(host.session->running() && host.session->present() == 0b011 && t.wire.sent_to[200001] <= 34);
    // Anything at all, from anyone: never more back than came.
    said.clear();
    who = 300000;
    t.run(3000, [&] {
        for (int i = 0; i < 30; ++i) {
            Bytes b(r() % 80);
            for (auto& v : b) v = std::uint8_t(r());
            const Bytes start{'O', 'R', 'N', 'P', std::uint8_t(i % 5 ? 3 : r() % 6), std::uint8_t(r() % 14)};
            std::copy_n(start.begin(), std::min(start.size(), b.size()), b.begin());
            said[++who] += b.size();
            t.wire.to[0].push_back({who, b});
        }
    });
    for (const auto& [w, n] : said) CHECK(t.wire.sent_to[w] <= n);
    CHECK(host.session->running() && host.session->present() == 0b011);

    // With the guest's or the host's address but not the ticket: goodbye, controls, a new
    // game, a refusal. None is heard.
    const std::uint32_t at = host.session->frame();
    for (std::uint8_t type = 1; type < 14; ++type)
        for (const int version : {kNow - 1, int(kNow), kNow + 1})
            for (int i = 0; i < 5; ++i) {
                Bytes b(std::size_t(r() % 90));
                for (auto& v : b) v = std::uint8_t(r() % 3);
                const Bytes p = packet(std::uint8_t(version), type, {i ? r() : 0, r()}, b);
                t.wire.to[0].push_back({1, p});
                t.wire.to[1].push_back({0, p});
            }
    t.run(1500);
    CHECK(host.session->running() && guest.session->running() && host.session->present() == 0b011);
    CHECK(host.session->frame() >= at + 90 && guest.session->state() == State::Running);
    std::printf("netplay strangers: %d addresses, none heard, none sent more than it sent\n", who - 300000 + 1);
}

// The host drops a guest that answers but never takes the game, or takes it a crumb at a time.
void test_stuck_guest(bool crumbs) {
    Table t;
    auto& host = t.add(0);
    auto& guest = t.add(1);
    t.run(1500);
    CHECK(host.session->running() && guest.session->running());
    std::uint64_t cookie = 0, ticket = 0;
    std::uint32_t have = 0;
    std::uint64_t acked = 0;
    std::uint8_t epoch = 0;
    int full = 0;
    auto bad = [&] {
        for (const auto& [from, p] : t.wire.to[9]) {
            if (p[5] == 12) cookie = long_at(p, 14);
            if (p[5] == 2) ticket = long_at(p, 6), epoch = p[26];
            if (p[5] == 3) ++full;
            if (p[5] == 8) t.wire.to[0].push_back({9, packet(kNow, 9, {ticket, long_at(p, 14)})});  // its pings it does answer
        }
        t.wire.to[9].clear();
        if (!ticket) return t.wire.to[0].push_back({9, hello(1234, cookie)});
        if (crumbs && t.now - acked > 3000 * kMs) {
            acked = t.now;
            t.wire.to[0].push_back({9, packet(kNow, 5, {ticket}, {epoch, std::uint8_t(have++), 0, 0, 0})});
        }
    };
    t.run(300, bad);
    CHECK(ticket != 0 && host.session->state() == State::Syncing);
    t.run(crumbs ? 21000 : 7000, bad);
    CHECK(host.session->running() && guest.session->running() && host.session->present() == 0b011);
    // It can't do that again at once.
    const std::uint32_t frame = host.session->frame();
    ticket = cookie = 0;
    t.run(3000, bad);
    CHECK(full > 0 && ticket == 0 && host.session->running() && host.session->frame() > frame + 150);

    // With nobody else there, the host goes on waiting for a first guest.
    if (crumbs) return;
    Table u;
    auto& alone = u.add(0);
    u.wire.to[0].push_back({9, hello(1, 0)});
    u.run(15);
    CHECK(u.wire.to[9].size() == 1);
    u.wire.to[0].push_back({9, hello(1, long_at(u.wire.to[9].at(0).second, 14))});
    u.run(30);
    CHECK(alone.session->state() == State::Syncing);
    u.run(8000);
    CHECK(alone.session->state() == State::Connecting && alone.session->present() == 1);
    auto& later = u.add(1);
    u.run(1500);
    CHECK(alone.session->running() && later.session->running());
}

void test_coming_back() {
    // Two guests; the second one's program is started again within the host's six seconds, and
    // comes from another address with its ticket: the same seat, though the first is free too.
    {
        Table t(4);
        auto& host = t.add(0);
        auto& first = t.add(1);
        auto& second = t.add(2);
        t.run(2000);
        CHECK(host.session->present() == 0b0111 && second.session->local_seat() == 2);
        const std::uint64_t ticket = second.session->ticket();
        CHECK(ticket != 0 && ticket != first.session->ticket());
        second.here = false;
        first.session->leave();
        t.run(1000);
        auto& again = t.add(3, ticket);
        t.run(1000);
        CHECK(again.session->running() && again.session->local_seat() == 2 && host.session->present() == 0b0101);
        // Given up on, and only then back: still its own seat. A newcomer gets one nobody left.
        again.here = false;
        t.add(4);
        t.run(8000);
        CHECK(host.session->running() && t.sides.back()->session->local_seat() == 3);
        auto& late = t.add(5, ticket);
        t.run(1000);
        CHECK(late.session->running() && late.session->local_seat() == 2);
        // A ticket that was never given is nothing.
        auto& liar = t.add(6, 12345);
        t.run(1000);
        CHECK(liar.session->running() && liar.session->local_seat() == 1 && liar.session->ticket() != 12345);
    }
    // A copy of a guest's first hello that comes when it has left again brings nobody back.
    {
        Table t;
        auto& host = t.add(0);
        t.add(1);
        auto& second = t.add(2);
        std::vector<Bytes> hellos;
        t.run(1500, [&] {
            for (const auto& [from, p] : t.wire.to[0])
                if (from == 2 && p[5] == 1) hellos.push_back(p);
        });
        CHECK(host.session->present() == 0b111 && hellos.size() == 2);
        second.session->leave();
        t.run(300);
        for (const auto& p : hellos) t.wire.to[0].push_back({2, p});
        t.run(300);
        CHECK(host.session->running() && host.session->present() == 0b011);
    }
    // A full game, a guest that crashed and has no ticket: "full" at first, then in.
    {
        Table t(3);
        auto& host = t.add(0);
        t.add(1);
        auto& second = t.add(2);
        t.run(2000);
        second.here = false;
        t.run(500);
        auto& again = t.add(3);
        t.run(2000);
        CHECK(again.session->state() == State::Connecting);
        t.run(6000);
        CHECK(again.session->running() && again.session->local_seat() == 2 && host.session->present() == 0b111);
        // Full with players who stay: told so, after a while.
        auto& fourth = t.add(4);
        t.run(8000);
        CHECK(fourth.session->state() == State::Connecting);
        t.run(4000);
        CHECK(fourth.session->state() == State::Ended && fourth.session->reason() == "the host's game is full");
        CHECK(host.session->running() && host.session->present() == 0b111);
    }
    // A guest whose address changes in the middle of a race plays on, with no new start; and
    // the host sends nothing much to the new address before it is proven.
    {
        Table t;
        auto& host = t.add(0);
        auto& guest = t.add(1);
        t.run(1500);
        const std::uint32_t frame = host.session->frame();
        guest.link->me = 41;
        t.wire.to[41].clear();
        t.run(1500);
        CHECK(host.session->running() && guest.session->running() && host.session->frame() > frame + 90);
        // Someone who has seen one of its packets sends it on from elsewhere: one small answer.
        Bytes seen;
        t.wire.to[0].clear();
        guest.session->poll(t.now += 20 * kMs);
        if (!t.wire.to[0].empty()) seen = t.wire.to[0].back().second;
        CHECK(!seen.empty());
        t.wire.to[0].push_back({50, seen});
        t.run(500);
        CHECK(t.wire.sent_to[50] <= seen.size() && t.wire.sent_to[50] > 0 && host.session->running() && guest.session->running());
    }
}

// A guest with a host that means harm.
void test_bad_host() {
    auto guest_with_ticket = [](Table& t, const std::function<Bytes(std::uint64_t nonce)>& welcome) -> Table::Side& {
        auto& g = t.add(1);
        t.run(15);
        const std::uint64_t nonce = long_at(t.wire.to[0].at(0).second, 10);
        t.wire.to[1].push_back({0, packet(kNow, 12, {nonce, 99})});
        t.run(15);
        t.wire.to[1].push_back({0, welcome(nonce)});
        t.run(15);
        return g;
    };
    auto le = [](std::uint32_t v) { return Bytes{std::uint8_t(v), std::uint8_t(v >> 8), std::uint8_t(v >> 16), std::uint8_t(v >> 24)}; };
    auto welcome = [&](std::uint64_t nonce, std::uint32_t size, int seat = 1, int active = 3) {
        Bytes more = le(5);
        more.push_back(1);
        for (const auto v : le(size)) more.push_back(v);
        for (const auto v : le((size + 1023) / 1024)) more.push_back(v);
        for (const int v : {2, seat, active}) more.push_back(std::uint8_t(v));
        return packet(kNow, 2, {555, nonce}, more);
    };
    // The guest's own game is 32 KB: one of megabytes isn't the same game.
    for (const std::uint32_t size : {60u << 20, 4u << 20, 3u}) {
        Table t;
        auto& g = guest_with_ticket(t, [&](std::uint64_t n) { return welcome(n, size); });
        CHECK(g.session->state() == State::Ended);
    }
    for (const auto& [seat, active] : {std::pair{0, 3}, {3, 0xff}, {1, 1}, {1, 2}, {200, 3}}) {
        Table t;
        auto& g = guest_with_ticket(t, [&, s = seat, a = active](std::uint64_t n) { return welcome(n, 100, s, a); });
        CHECK(g.session->state() == State::Ended);
    }
    // A small packet that says it unpacks to much, and one that does.
    for (const std::uint32_t says : {200u << 20, 40000u}) {
        Bytes zeros(8 << 20, 0);
        mz_ulong n = mz_compressBound(mz_ulong(zeros.size()));
        Bytes blob(4 + n);
        CHECK(mz_compress(blob.data() + 4, &n, zeros.data(), mz_ulong(zeros.size())) == MZ_OK);
        blob.resize(4 + n);
        const Bytes head = le(says);
        std::copy(head.begin(), head.end(), blob.begin());
        Table t;
        auto& g = guest_with_ticket(t, [&](std::uint64_t nonce) { return welcome(nonce, std::uint32_t(blob.size())); });
        CHECK(g.session->state() == State::Syncing);
        for (std::uint32_t i = 0; i * 1024 < blob.size(); ++i) {
            Bytes more{1};
            for (const auto v : le(i)) more.push_back(v);
            more.insert(more.end(), blob.begin() + i * 1024, blob.begin() + std::min<std::ptrdiff_t>(i * 1024 + 1024, std::ptrdiff_t(blob.size())));
            t.wire.to[1].push_back({0, packet(kNow, 4, {555}, more)});
        }
        t.run(15);
        CHECK(g.session->state() == State::Ended && g.session->reason() == "couldn't load the host's game");
    }
    // Controls that aren't numbers, or frames from nowhere, from a side that is in.
    {
        Table t;
        auto& host = t.add(0);
        auto& guest = t.add(1);
        t.run(1500);
        const std::uint64_t ticket = guest.session->ticket();
        auto r = [g = std::mt19937(9)]() mutable { return std::uint32_t(g()); };
        t.run(1500, [&] {
            const std::uint32_t f = r() % 4 ? host.session->frame() + r() % 9 : r();
            Bytes more{1, 3};
            const std::uint32_t nan = 0x7fc00000;
            for (const std::uint32_t v : {f, r() % 2 ? r() : f, r(), r(), r(), r(), r(), r()})
                for (const auto b : le(v)) more.push_back(b);
            more.push_back(1);
            for (const auto b : le(host.session->confirmed())) more.push_back(b);
            more.push_back(12);
            for (int i = 0; i < 12; ++i) {
                for (const auto b : le(i % 2 ? nan : 0x7f800000)) more.push_back(b);
                for (const int b : {255, 255, 100, 156}) more.push_back(std::uint8_t(b));
            }
            t.wire.to[0].push_back({1, packet(kNow, 7, {ticket}, more)});
        });
        CHECK(!host.game->odd && !guest.game->odd);
    }
    // The player's own controls go through the same bounds, so both sides use the same.
    {
        Table t;
        auto& host = t.add(0);
        auto& guest = t.add(1);
        t.run(1500);
        for (int i = 0; i < 200; ++i) {
            t.now += 15 * kMs;
            net::SeatInput in;
            in.player.dial_counts = i % 2 ? std::numeric_limits<float>::infinity() : 1e30f;
            in.player.steer = 9;
            for (auto* s : {&host, &guest}) s->session->poll(t.now), s->session->step(in, t.now);
        }
        CHECK(host.session->running() && guest.session->running() && !host.game->odd && host.session->hashes_checked() > 2);
    }
}

// --- The socket ----------------------------------------------------------------------------

void test_socket() {
    net::UdpSocket a, b;
    std::string error;
    CHECK(a.open(0, error, true) && b.open(0, error, true));
    const net::Address to_a = net::address_v4(0x7f000001, a.port()), to_b = net::address_v4(0x7f000001, b.port());
    std::uint8_t buffer[2048];
    net::Address from;
    // Packets to a program that has gone (on Windows each makes a receive fail), and one that
    // is too large, before three good ones: all three are there at once.
    net::Address gone;
    {
        net::UdpSocket c;
        CHECK(c.open(0, error, true));
        gone = net::address_v4(0x7f000001, c.port());
    }
    const std::uint8_t one[] = {1};
    for (int i = 0; i < 5; ++i) a.send_to(gone, one, 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const Bytes large(5000, 7);
    CHECK(b.send_to(to_a, large.data(), large.size()));
    for (std::uint8_t i = 1; i <= 3; ++i) {
        CHECK(b.send_to(to_a, &i, 1));
        if (i == 2) CHECK(b.send_to(to_a, large.data(), large.size()));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    for (std::uint8_t i = 1; i <= 3; ++i) CHECK(a.receive(from, buffer, sizeof buffer) == 1 && buffer[0] == i && from == to_b);
    CHECK(a.receive(from, buffer, sizeof buffer) == -1);

    // A one-byte overflow must be dropped, but an exact fit is a valid datagram.
    const std::uint8_t over[] = {7, 7, 7, 7, 7}, fit[] = {1, 2, 3, 4};
    CHECK(b.send_to(to_a, over, sizeof over));
    CHECK(b.send_to(to_a, fit, sizeof fit));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(a.receive(from, buffer, sizeof fit) == int(sizeof fit) && std::equal(fit, fit + sizeof fit, buffer));
    CHECK(from == to_b);
    CHECK(a.receive(from, buffer, sizeof fit) == -1);

    // The link gives the session only what may be the game's.
    net::UdpLink host;
    CHECK(host.host(0, error, true));
    CHECK(host.reach().state == net::Reach::State::Unknown);
    const net::Address to_host = net::address_v4(0x7f000001, host.port());
    Bytes big = packet(kNow, 1);
    big.resize(1201);
    const Bytes good = packet(kNow, 1);
    const auto stun = net::stun_request(net::random_stun_id());
    b.send_to(to_host, big.data(), big.size());
    b.send_to(to_host, one, 1);
    b.send_to(to_host, stun.data(), stun.size());
    b.send_to(to_host, good.data(), good.size());
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    Bytes p;
    int side = -1;
    CHECK(host.receive(side, p) && p == good);
    CHECK(!host.receive(side, p));
    // Names are for the network: this computer only means no question to anyone.
    net::UdpLink guest;
    CHECK(!guest.join("example.com", 1, error, true) && guest.join("localhost:5", 1, error, true));

    const auto t0 = std::chrono::steady_clock::now();
    const auto here = net::local_addresses();
    const auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000; ++i) CHECK(net::local_addresses() == here);
    const auto t2 = std::chrono::steady_clock::now();
    for (const auto& s : here) {
        std::uint32_t ip = 0;
        CHECK(net::parse_v4(s, ip) && ip >> 24 != 127);
    }
    using Ms = std::chrono::duration<double, std::milli>;
    std::printf("own addresses: %zu, read in %.2f ms, then %.4f ms a time\n", here.size(), Ms(t1 - t0).count(), Ms(t2 - t1).count() / 1000);
}

// --- Through pretend routers ---------------------------------------------------------------

Internet make_internet() {
    Internet net;
    net.stun = {net::address_v4(ip4(198, 51, 100, 1), 3478), net::address_v4(ip4(198, 51, 100, 2), 19302)};
    return net;
}
enum class Nat { None, Full, Restricted, Port, Symmetric };
void set_router(Internet& net, const std::string& home, std::uint32_t ip, Nat kind) {
    auto& r = net.routers[home];
    r.ip = ip;
    r.symmetric = kind == Nat::Symmetric;
    r.filter = kind == Nat::Full ? Internet::Filter::None : kind == Nat::Restricted ? Internet::Filter::Address : Internet::Filter::Port;
}

// A host and a guest behind such routers. Returns 0: never met, 1: with the host's code alone,
// 2: once the host had entered the guest's.
int meet(Nat host_nat, Nat guest_nat) {
    Internet net = make_internet();
    if (host_nat != Nat::None) set_router(net, "h", ip4(203, 0, 113, 5), host_nat);
    if (guest_nat != Nat::None) set_router(net, "g", ip4(203, 0, 113, 77), guest_nat);
    Player host = host_nat == Nat::None ? make_player(net, ip4(203, 0, 113, 5), "") : make_player(net, ip4(192, 168, 1, 10), "h");
    Player guest = guest_nat == Nat::None ? make_player(net, ip4(203, 0, 113, 77), "") : make_player(net, ip4(192, 168, 1, 10), "g");
    std::string error;
    CHECK(host.link->host(net::kUsualPort, error));
    start_session(host, true);
    CHECK(host.link->reach().state == net::Reach::State::Looking && host.link->reach().code.empty());
    run(net, {&host}, 3000);
    using R = net::Reach::State;
    const net::Reach& hr = host.link->reach();
    CHECK(hr.state == (host_nat == Nat::None ? R::Open : host_nat == Nat::Symmetric ? R::Blocked : R::Punch));
    CHECK(!hr.code.empty() && !hr.text.empty());
    run(net, {&host}, 90'000);  // the friend takes a while to read the code; the way in must last
    CHECK(guest.link->join(hr.code, 1, error));
    start_session(guest, false);
    auto in = [&] { return same_game({&host, &guest}); };
    run(net, {&host, &guest}, 8000, in);
    if (in()) return 1;
    CHECK(guest.session->state() == State::Connecting);
    run(net, {&host, &guest}, 40'000);
    CHECK(guest.session->state() == State::Connecting || guest_nat == Nat::None);  // still trying
    if (guest.session->state() != State::Connecting) return 0;
    CHECK(!guest.link->reach().code.empty());
    CHECK(host.link->invite(guest.link->reach().code, error) && host.link->inviting());
    run(net, {&host, &guest}, 15'000, in);
    if (!in()) return 0;
    CHECK(!host.link->inviting());
    return 2;
}

void test_nats() {
    const char* const names[] = {"none", "full cone", "address restricted", "port restricted", "symmetric"};
    // Host down, guest across.
    static constexpr int kExpect[5][5] = {
        {1, 1, 1, 1, 1},  // no router
        {1, 1, 1, 1, 1},  // full cone
        {2, 2, 2, 2, 2},  // address restricted
        {2, 2, 2, 2, 0},  // port restricted: a symmetric guest comes from another port than its code says
        {2, 2, 2, 0, 0},  // symmetric
    };
    for (int h = 0; h < 5; ++h)
        for (int g = 0; g < 5; ++g) {
            const int got = meet(Nat(h), Nat(g));
            if (got != kExpect[h][g]) std::printf("host behind %s, guest behind %s: %d\n", names[h], names[g], got);
            CHECK(got == kExpect[h][g]);
        }
    std::printf("hole punching: 25 pairs of routers as expected\n");
}

void test_home_network() {
    // Both behind one router that can't loop back: the code's home address does it. A third
    // from outside, invited; a fourth on the open internet through a port opened by hand.
    Internet net = make_internet();
    net.loss_pct = 8;
    set_router(net, "h", ip4(203, 0, 113, 5), Nat::Port);
    set_router(net, "g", ip4(203, 0, 113, 77), Nat::Port);
    set_router(net, "g2", ip4(203, 0, 113, 78), Nat::Full);
    Player host = make_player(net, ip4(192, 168, 1, 10), "h", 4), beside = make_player(net, ip4(192, 168, 1, 11), "h", 4),
           away = make_player(net, ip4(10, 0, 0, 7), "g", 4), last = make_player(net, ip4(203, 0, 113, 90), "", 4);
    std::string error;
    CHECK(host.link->host(net::kUsualPort, error));
    start_session(host, true);
    run(net, {&host}, 5000);
    const std::string code = host.link->reach().code;
    CHECK(beside.link->join(code, 1, error));
    start_session(beside, false);
    run(net, {&host, &beside}, 5000, [&] { return same_game({&host, &beside}); });
    CHECK(same_game({&host, &beside}));
    CHECK(beside.link->host_address().text() == "192.168.1.10:47800");
    CHECK(away.link->join(code, 1, error));
    start_session(away, false);
    run(net, {&host, &beside, &away}, 6000);
    CHECK(away.session->state() == State::Connecting);
    CHECK(!host.link->invite("AAAA-AAAA-AAAA", error) && !error.empty());
    CHECK(!host.link->invite("", error) && !beside.link->invite(code, error));
    CHECK(host.link->invite(away.link->reach().code, error));
    run(net, {&host, &beside, &away}, 10'000, [&] { return same_game({&host, &beside, &away}); });
    CHECK(same_game({&host, &beside, &away}));
    net.routers["h"].opened[40000] = net::address_v4(ip4(192, 168, 1, 10), net::kUsualPort);
    CHECK(last.link->join("203.0.113.5:40000", 1, error));
    start_session(last, false);
    run(net, {&host, &beside, &away, &last}, 10'000, [&] { return same_game({&host, &beside, &away, &last}); });
    CHECK(same_game({&host, &beside, &away, &last}));

    // Mid-race one of them goes over to another network (Wi-Fi to phone), and plays on.
    const std::uint32_t frame = host.session->frame();
    beside.socket->move(ip4(192, 168, 9, 9), "g2");
    run(net, {&host, &beside, &away, &last}, 3000);
    CHECK(host.session->present() == 0b1111 && host.session->running() && host.session->frame() > frame);
}

void test_lost_servers() {
    // No STUN server answers: said so, and the home network still works by code.
    Internet net = make_internet();
    set_router(net, "h", ip4(203, 0, 113, 5), Nat::Port);
    Player host = make_player(net, ip4(192, 168, 1, 10), "h");
    net.stun.clear();
    std::string error;
    CHECK(host.link->host(net::kUsualPort, error));
    start_session(host, true);
    run(net, {&host}, 10'000);
    CHECK(host.link->reach().state == net::Reach::State::Unknown);
    for (int i = 0; i < 50; ++i) {  // asking again now and then doesn't take the code away
        run(net, {&host}, 1000);
        CHECK(host.link->reach().state == net::Reach::State::Unknown);
    }
    net::Place place;
    CHECK(net::parse_place(host.link->reach().code, 1, place, error) && place.at.size() == 1 && place.at[0].text() == "192.168.1.10:47800");
    // They come back: found without starting again.
    net.stun = make_internet().stun;
    run(net, {&host}, 45'000);
    CHECK(host.link->reach().state == net::Reach::State::Punch);
    // Answers from anyone else, or to no question, change nothing.
    const std::string code = host.link->reach().code;
    const auto q = net::stun_request(net::random_stun_id());
    for (int i = 0; i < 50; ++i) {
        const Bytes lie = Internet::stun_answer(Bytes(q.begin(), q.end()), ip4(6, 6, 6, 6), 666);
        net.boxes[0]->in.push_back({0, net.stun[i % 2], net.boxes[0]->address, lie, "h"});
        run(net, {&host}, 30);
    }
    CHECK(host.link->reach().code == code);
    // Joining an address nobody answers at, without a code of its own to give: soon over.
    Player guest = make_player(net, ip4(192, 168, 1, 20), "h");
    net.stun.clear();
    CHECK(guest.link->join("203.0.113.99", 1, error));
    start_session(guest, false);
    run(net, {&guest}, 13'000);
    CHECK(guest.session->state() == State::Ended && guest.session->reason() == "no answer from the host");
}

// --- Pretend home routers, on this computer ------------------------------------------------

#ifdef _WIN32
using Sock = SOCKET;
void close_sock(Sock s) { closesocket(s); }
#else
using Sock = int;
void close_sock(Sock s) { ::close(s); }
#endif

struct FakeRouter {
    enum class Speaks { Nothing, Pcp, Pmp, Upnp };
    Speaks speaks;
    // How a UPnP one misbehaves.
    std::string location, description, answer;
    bool taken = false, never_ends = false, chunked = false, by_hand = false, only_permanent = false;
    std::uint32_t outside_ip = ip4(203, 0, 113, 5);

    net::UdpSocket pmp, ssdp;
    Sock listener{};
    std::uint16_t http_port = 0;
    std::atomic<bool> stop{false};
    std::thread thread;
    std::mutex m;
    std::map<std::uint16_t, std::uint16_t> open;  // outside, inside
    std::vector<std::string> requests;
    int opened = 0, closed = 0;

    explicit FakeRouter(Speaks s) : speaks(s) {
        std::string error;
        CHECK(pmp.open(0, error, true) && ssdp.open(0, error, true));
        listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        const net::Address a = net::address_v4(0x7f000001, 0);
        CHECK(bind(listener, reinterpret_cast<const sockaddr*>(a.storage), socklen_t(a.length)) == 0 && listen(listener, 8) == 0);
        sockaddr_in in{};
        socklen_t n = sizeof in;
        getsockname(listener, reinterpret_cast<sockaddr*>(&in), &n);
        http_port = ntohs(in.sin_port);
        location = "http://127.0.0.1:" + std::to_string(http_port) + "/desc.xml";
        description = "<?xml version=\"1.0\"?><root xmlns=\"urn:schemas-upnp-org:device-1-0\"><device><serviceList>"
                      "<service><serviceType>urn:schemas-upnp-org:service:Layer3Forwarding:1</serviceType><controlURL>/no</controlURL></service>"
                      "<service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>"
                      "<controlURL>/ctl?a=1&amp;b=2</controlURL></service></serviceList></device></root>";
    }
    void start() {
        thread = std::thread([this] {
            while (!stop) {
                serve_udp();
                serve_http();
            }
        });
    }
    ~FakeRouter() {
        stop = true;
        if (thread.joinable()) thread.join();
        close_sock(listener);
    }
    net::RouterConfig config() const {
        return {net::address_v4(0x7f000001, pmp.port()), net::address_v4(0x7f000001, ssdp.port()), 0x7f000001, 3600};
    }
    std::size_t open_ports() {
        const std::lock_guard<std::mutex> lock(m);
        return open.size();
    }
    void serve_udp() {
        std::uint8_t b[2048];
        net::Address from;
        pmp.wait(2);
        for (int n; (n = pmp.receive(from, b, sizeof b)) >= 0;) {
            const std::lock_guard<std::mutex> lock(m);
            const std::uint8_t ip[4] = {std::uint8_t(outside_ip >> 24), std::uint8_t(outside_ip >> 16), std::uint8_t(outside_ip >> 8), std::uint8_t(outside_ip)};
            auto map = [&](std::uint16_t inside, std::uint16_t outside, bool on) {
                on ? ++opened : ++closed;
                if (on) open[outside] = inside;
                else std::erase_if(open, [&](const auto& o) { return o.second == inside; });
            };
            if (speaks == Speaks::Pcp && n == 60 && b[0] == 2) {
                CHECK(b[1] == 1 && b[36] == 17 && b[18] == 0xff && b[20] == 127);
                const std::uint16_t in = std::uint16_t(b[40] << 8 | b[41]);
                const bool on = b[4] | b[5] | b[6] | b[7];
                Bytes a(b, b + 60);
                a[1] = 0x81;
                a[2] = a[3] = 0;
                std::fill(a.begin() + 8, a.begin() + 24, std::uint8_t(0));
                a[42] = 40001 >> 8, a[43] = 40001 & 255;
                a[54] = a[55] = 0xff;
                std::copy(ip, ip + 4, a.begin() + 56);
                Bytes wrong = a;  // someone else's nonce, first
                wrong[30] ^= 1;
                pmp.send_to(from, wrong.data(), wrong.size());
                ssdp.send_to(from, a.data(), a.size());  // the right answer from the wrong place
                map(in, 40001, on);
                pmp.send_to(from, a.data(), a.size());
            } else if (speaks == Speaks::Pmp && b[0] == 2) {
                const std::uint8_t a[8] = {0, 129, 0, 1};
                pmp.send_to(from, a, sizeof a);
            } else if (speaks == Speaks::Pmp && n == 2) {
                const std::uint8_t a[12] = {0, 128, 0, 0, 0, 0, 0, 1, ip[0], ip[1], ip[2], ip[3]};
                pmp.send_to(from, a, sizeof a);
            } else if (speaks == Speaks::Pmp && n == 12) {
                CHECK(b[1] == 1);
                const std::uint16_t in = std::uint16_t(b[4] << 8 | b[5]), out = std::uint16_t(b[6] << 8 | b[7]);
                const std::uint8_t a[16] = {0, 129, 0, 0, 0, 0, 0, 1, b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11]};
                map(in, out, b[8] | b[9] | b[10] | b[11]);
                pmp.send_to(from, a, sizeof a);
            }
        }
        for (int n; (n = ssdp.receive(from, b, sizeof b)) >= 0;) {
            const std::string q(reinterpret_cast<char*>(b), std::size_t(n));
            CHECK(q.rfind("M-SEARCH * HTTP/1.1\r\n", 0) == 0);
            if (speaks != Speaks::Upnp) continue;
            const std::string a = "HTTP/1.1 200 OK\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\nLocation: " + location + "\r\n\r\n";
            ssdp.send_to(from, reinterpret_cast<const std::uint8_t*>(a.data()), a.size());
        }
    }
    void serve_http() {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(listener, &set);
        timeval none{0, 1000};
        if (select(int(listener) + 1, &set, nullptr, nullptr, &none) <= 0) return;
        const Sock c = accept(listener, nullptr, nullptr);
        std::string q;
        char b[4096];
        for (;;) {
            const auto head = q.find("\r\n\r\n");
            if (head != std::string::npos) {
                const auto at = q.find("Content-Length: ");
                if (at == std::string::npos || q.size() >= head + 4 + std::size_t(std::atoi(q.c_str() + at + 16))) break;
            }
            const auto n = recv(c, b, sizeof b, 0);
            if (n <= 0) break;
            q.append(b, std::size_t(n));
        }
        reply(c, q);
        close_sock(c);
    }
    static std::string inner(const std::string& q, const char* name) { return net::router_text::element(q, name); }
    void reply(Sock c, const std::string& q) {
        std::string body, status = "200 OK";
        {
            const std::lock_guard<std::mutex> lock(m);
            requests.push_back(q);
            auto fail = [&](const char* code) {
                status = "500 Internal Server Error";
                body = "<s:Envelope><s:Body><s:Fault><detail><UPnPError><errorCode>" + std::string(code) + "</errorCode></UPnPError></detail></s:Fault></s:Body></s:Envelope>";
            };
            const std::uint16_t out = std::uint16_t(std::atoi(inner(q, "NewExternalPort").c_str()));
            if (q.rfind("GET /desc.xml ", 0) == 0) body = description;
            else if (q.rfind("POST /ctl?a=1&b=2 ", 0) != 0) status = "404 Not Found";
            else if (!answer.empty()) body = answer;
            else if (q.find("#GetExternalIPAddress\"") != std::string::npos) body = "<a:x><NewExternalIPAddress>" + net::text_v4(outside_ip) + "</NewExternalIPAddress></a:x>";
            else if (q.find("#GetSpecificPortMappingEntry\"") != std::string::npos) {
                if (by_hand) body = "<x><NewInternalPort>" + std::to_string(out) + "</NewInternalPort><NewInternalClient>127.0.0.1</NewInternalClient><NewEnabled>1</NewEnabled><NewPortMappingDescription>mine</NewPortMappingDescription></x>";
                else if (taken && opened == 0 && closed == 0 && out == 5000) body = "<x><NewInternalPort>5000</NewInternalPort><NewInternalClient>192.168.1.99</NewInternalClient></x>";
                else fail("714");
            } else if (q.find("#AddPortMapping\"") != std::string::npos) {
                CHECK(inner(q, "NewProtocol") == "UDP" && inner(q, "NewInternalClient") == "127.0.0.1" && inner(q, "NewLeaseDuration") != "0");
                CHECK(inner(q, "NewPortMappingDescription") == "Off-road game");
                if (only_permanent) fail("725");
                else ++opened, open[out] = std::uint16_t(std::atoi(inner(q, "NewInternalPort").c_str())), body = "<ok/>";
            } else if (q.find("#DeletePortMapping\"") != std::string::npos) {
                ++closed;
                open.erase(out);
                body = "<ok/>";
            }
        }
        std::string a = "HTTP/1.1 " + status + "\r\n";
        if (never_ends) a += "\r\n";
        else if (chunked) {
            char size[16];
            std::snprintf(size, sizeof size, "%zx", body.size() - 5);
            a += "Transfer-Encoding: chunked\r\n\r\n5\r\n" + body.substr(0, 5) + "\r\n" + size + "\r\n" + body.substr(5) + "\r\n0\r\n\r\n";
        } else a += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        // The client deliberately closes an unbounded reply while we are still writing.
#ifdef MSG_NOSIGNAL
        constexpr int flags = MSG_NOSIGNAL;
#else
        constexpr int flags = 0;
#endif
        for (std::size_t at = 0; at < a.size();) {
            const auto n = send(c, a.data() + at, int(a.size() - at), flags);
            if (n <= 0) return;
            at += std::size_t(n);
        }
        const std::string junk(4096, 'x');
        for (int i = 0; never_ends && i < 1000 && !stop; ++i)
            if (send(c, junk.data(), int(junk.size()), flags) <= 0) return;
    }
};

double seconds(const std::function<void()>& what) {
    const auto t0 = std::chrono::steady_clock::now();
    what();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

void test_routers() {
    using S = FakeRouter::Speaks;
    const std::atomic<bool> go{false};
    for (const S speaks : {S::Pcp, S::Pmp, S::Upnp})
        for (const bool chunked : {false, true}) {
            if (chunked && speaks != S::Upnp) continue;
            FakeRouter f(speaks);
            f.chunked = chunked;
            f.start();
            net::Router r(f.config(), go);
            CHECK(r.open(5000));
            CHECK(r.outside_ip() == ip4(203, 0, 113, 5) && r.outside_port() == (speaks == S::Pcp ? 40001 : 5000) && r.lease_s() == 3600);
            CHECK(f.open_ports() == 1);
            CHECK(r.renew() && f.open_ports() == 1);
            r.close();
            CHECK(f.open_ports() == 0 && f.opened == 2 && f.closed == 1);
            std::printf("pretend router: %s opens, renews and closes the port\n", speaks == S::Pcp ? "PCP" : speaks == S::Pmp ? "NAT-PMP" : "UPnP");
            // Nothing sent says who the player is.
            for (const auto& q : f.requests) CHECK(q.find("User-Agent") == std::string::npos);
        }
    {
        FakeRouter f(S::Upnp);  // the port belongs to another computer: another one is opened
        f.taken = true;
        f.start();
        net::Router r(f.config(), go);
        CHECK(r.open(5000) && r.outside_port() != 5000 && r.outside_port() >= 20000);
        r.close();
        CHECK(f.open_ports() == 0);
    }
    {
        FakeRouter f(S::Upnp);  // the player has forwarded it: used as it is, and left alone
        f.by_hand = true;
        f.start();
        net::Router r(f.config(), go);
        CHECK(r.open(5000) && r.outside_port() == 5000 && r.lease_s() == 0 && r.renew());
        r.close();
        CHECK(f.opened == 0 && f.closed == 0);
    }
    // Routers, or something that says it is one, up to no good.
    const std::vector<std::function<void(FakeRouter&)>> bad = {
        [](FakeRouter& f) { f.only_permanent = true; },
        [](FakeRouter& f) { f.location = "http://192.0.2.1:80/desc.xml"; },
        [](FakeRouter& f) { f.location = "http://localhost:80/desc.xml"; },
        [](FakeRouter& f) { f.location = "https://127.0.0.1/"; },
        [](FakeRouter& f) { f.location = "http://127.0.0.1@192.0.2.1/"; },
        [](FakeRouter& f) { f.location += std::string(600, 'a'); },
        [](FakeRouter& f) { f.never_ends = true; },
        [](FakeRouter& f) { f.description = std::string(100'000, '<'); },
        [](FakeRouter& f) { f.description = "<service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>"; },
        [](FakeRouter& f) { f.description = "<service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>http://192.0.2.1/x</controlURL></service>"; },
        [](FakeRouter& f) { f.description = "<service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>/a\r\nHost: b</controlURL></service>"; },
        [](FakeRouter& f) { f.description.clear(); },
    };
    std::vector<std::thread> all;  // at the same time, as most of it is waiting
    for (const auto& how : bad)
        all.emplace_back([&go, &how] {
            FakeRouter f(S::Upnp);
            how(f);
            f.start();
            net::Router r(f.config(), go);
            const double took = seconds([&] { CHECK(!r.open(5000)); });
            CHECK(took < 12.0 && f.opened == 0);
            r.close();
        });
    for (auto& t : all) t.join();
    // The texts by themselves.
    std::uint16_t port = 0;
    std::string path;
    CHECK(net::router_text::split_url("http://192.168.1.1:5000/a/b?c", ip4(192, 168, 1, 1), port, path) && port == 5000 && path == "/a/b?c");
    CHECK(net::router_text::split_url("HTTP://192.168.1.1", ip4(192, 168, 1, 1), port, path) && port == 80 && path == "/");
    for (const char* u : {"http://192.168.1.2/", "http://192.168.1.1:0/", "http://192.168.1.1:99999/", "http://192.168.1.1:/", "ftp://192.168.1.1/",
                          "http://192.168.1.1/a b", "http://192.168.1.1.evil.example/", "http://", ""})
        CHECK(!net::router_text::split_url(u, ip4(192, 168, 1, 1), port, path));
    CHECK(net::router_text::element("<a><m:B x=\"1\"> 7&amp;8 </m:B></a>", "B") == "7&8");
    CHECK(net::router_text::element("<!-- <B>1</B>", "C").empty() && net::router_text::element("<B>1", "B").empty());
}

// The whole of it as the app runs it: a real socket, threads, a router and STUN servers, all on
// this computer.
void test_reach_live() {
    using S = FakeRouter::Speaks;
    using R = net::Reach::State;
    // A pretend STUN server that sees everyone at `ip`.
    struct Stun {
        net::UdpSocket socket;
        std::uint32_t ip;
        explicit Stun(std::uint32_t i) : ip(i) {
            std::string error;
            CHECK(socket.open(0, error, true));
        }
        void serve() {
            std::uint8_t b[256];
            net::Address from;
            for (int n; (n = socket.receive(from, b, sizeof b)) >= 0;) {
                std::uint32_t their = 0;
                std::uint16_t port = 0;
                from.v4(their, port);
                const Bytes a = Internet::stun_answer(Bytes(b, b + n), ip, port);
                socket.send_to(from, a.data(), a.size());
            }
        }
    };
    auto run_host = [&](FakeRouter& f, std::uint32_t seen, std::uint32_t lease, int ms, const std::function<bool(net::UdpLink&)>& until) {
        Stun s1(seen), s2(seen);
        net::ReachConfig c;
        c.stun = {"127.0.0.1:" + std::to_string(s1.socket.port()), "127.0.0.1:" + std::to_string(s2.socket.port())};
        c.router = f.config().router;
        c.router_search = f.config().search;
        c.local_ip = 0x7f000001;
        c.lease_s = lease;
        net::UdpLink link;
        link.ask_these(c);
        std::string error;
        double slowest = seconds([&] { CHECK(link.host(0, error, true)); });
        const auto t0 = std::chrono::steady_clock::now();
        while (!until(link) && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(ms)) {
            const std::uint64_t now = std::uint64_t(std::chrono::steady_clock::now().time_since_epoch() / std::chrono::nanoseconds(1));
            int side = 0;
            Bytes p;
            slowest = std::max(slowest, seconds([&] {
                                   link.tick(now);
                                   while (link.receive(side, p)) {}
                               }));
            s1.serve();
            s2.serve();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        CHECK(until(link));
        CHECK(slowest < 0.5);  // the game's thread never waits
        const net::Reach r = link.reach();
        return r;
    };
    {
        FakeRouter f(S::Upnp);
        f.start();
        // Opened, renewed twice (a lease of two seconds), and closed when the link goes.
        const net::Reach r = run_host(f, f.outside_ip, 2, 8000, [&](net::UdpLink& l) {
            const std::lock_guard<std::mutex> lock(f.m);
            return l.reach().state == R::Open && f.opened >= 3;
        });
        CHECK(r.state == R::Open && r.public_address.rfind("203.0.113.5:", 0) == 0 && !r.code.empty());
        net::finish_net(2000);
        CHECK(f.open_ports() == 0 && f.closed == 1);
    }
    {
        // The router has another router above it: its open port isn't enough.
        FakeRouter f(S::Pmp);
        f.outside_ip = ip4(100, 64, 1, 2);
        f.start();
        const net::Reach r = run_host(f, ip4(203, 0, 113, 9), 3600, 8000, [&](net::UdpLink& l) { return l.reach().state != R::Looking; });
        CHECK(r.state == R::Punch && r.public_address.rfind("203.0.113.9:", 0) == 0);
        net::finish_net(2000);
        CHECK(f.open_ports() == 0);
    }
    {
        // Leaving while a silent router is being asked: at once, and the thread is soon gone.
        FakeRouter f(S::Nothing);
        f.start();
        auto link = std::make_unique<net::UdpLink>();
        net::ReachConfig c;
        c.stun.clear();
        c.router = f.config().router;
        c.router_search = f.config().search;
        c.local_ip = 0x7f000001;
        link->ask_these(c);
        std::string error;
        CHECK(link->host(0, error, true));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        CHECK(seconds([&] { link.reset(); }) < 0.5);
        CHECK(seconds([&] { net::finish_net(4000); }) < 2.0);
    }
    std::printf("reach: router opened, renewed and closed behind the game's back\n");
}

// Against the real servers and the home router: asks only, opens nothing, and prints no address.
// `router`: its address, when the system's gateway isn't it (in a virtual machine). On Windows
// the firewall may ask about the program, as it uses the network.
void real_check(const std::string& router) {
    net::Interface main = net::main_interface();
    std::uint32_t other = 0;
    const bool given = net::parse_v4(router, other) && other != 0;
    if (given) main.gateway = other;
    std::printf("real check: %s a network, %s a router\n", main.ip ? "on" : "NOT on", main.gateway ? "with" : "without");
    const std::atomic<bool> go{false};
    if (main.gateway) {
        net::RouterConfig c;
        c.router = net::address_v4(main.gateway, 5351);
        c.search = net::address_v4(given ? main.gateway : ip4(239, 255, 255, 250), 1900);
        c.local_ip = main.ip;
        net::Router r(c, go);
        const auto a = r.ask();
        std::printf("real check: router: NAT-PMP %s, UPnP %s, its outside address: %s\n", a.pmp ? "yes" : "no", a.upnp ? "yes" : "no",
                    a.ip == 0 ? "not told" : net::public_v4(a.ip) ? "public" : "not public");
    }
    for (const bool host : {true, false}) {
        net::UdpLink link;
        net::ReachConfig c;
        c.ask_router = false;  // asking would open the port
        link.ask_these(c);
        std::string error;
        // A guest of an address set aside for documents, where nobody is.
        CHECK(host ? link.host(0, error) : link.join("192.0.2.1", 1, error));
        std::uint64_t now = 1;
        for (int i = 0; i < 1500 && link.reach().state == net::Reach::State::Looking; ++i) {
            link.tick(now += 10 * kMs);
            int side = 0;
            Bytes p;
            while (link.receive(side, p)) {}
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        const auto& r = link.reach();
        std::printf("real check: %s: %s after %.1f s, public address %s, code of %zu letters\n", host ? "host" : "guest",
                    r.state == net::Reach::State::Punch ? "punch" : r.state == net::Reach::State::Open ? "open"
                    : r.state == net::Reach::State::Blocked ? "blocked" : r.state == net::Reach::State::Unknown ? "unknown" : "looking",
                    double(now) / 1e9, r.public_address.empty() ? "not learnt" : "learnt", r.code.size());
    }
}

} // namespace

int net_unit_tests() {
    failures = 0;
    if (const char* check = std::getenv("OFFROAD_NET_CHECK")) real_check(check);
    test_codes();
    test_stun();
    test_versions();
    test_strangers();
    test_stuck_guest(false);
    test_stuck_guest(true);
    test_coming_back();
    test_bad_host();
    test_socket();
    test_nats();
    test_home_network();
    test_lost_servers();
    test_routers();
    test_reach_live();
    return failures;
}
