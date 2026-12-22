#include "net/reach.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <system_error>
#include <thread>

#include "net/join_code.h"
#include "net/router.h"

namespace offroad::net {

namespace {
constexpr std::uint64_t kMs = 1'000'000;
constexpr std::uint64_t kKeepNs = 17'000 * kMs;     // routers forget a quiet UDP port after 30 s or more
constexpr std::uint64_t kFirstTryNs = 500 * kMs;    // then twice as long each time
constexpr int kTries = 3;
constexpr std::uint64_t kAgainNs = 30'000 * kMs;    // after nobody answered

// How many threads still have a router to talk to. Never destroyed: they may outlast main().
struct Busy {
    std::mutex m;
    std::condition_variable changed;
    int threads = 0;
};
Busy& busy() {
    static Busy* const b = new Busy;
    return *b;
}
} // namespace

struct Reacher::Shared {
    std::atomic<bool> stop{false};
    std::mutex m;
    std::condition_variable stopping;
    // The router's answer.
    bool router_done = true, router_open = false;
    std::uint32_t router_ip = 0;
    std::uint16_t router_port = 0;
    // Names looked up: the STUN servers, and the host's.
    struct Name {
        bool done = false;
        Address address;
        std::string error;
    };
    std::vector<Name> servers;
    Name host;
};

namespace {

void talk_to_router(std::shared_ptr<Reacher::Shared> shared, RouterConfig config, std::uint16_t port) {
    {
        Router router(config, shared->stop);
        auto tell = [&](bool open) {
            const std::lock_guard<std::mutex> lock(shared->m);
            shared->router_done = true;
            shared->router_open = open;
            shared->router_ip = router.outside_ip();
            shared->router_port = router.outside_port();
        };
        bool open = router.open(port);
        tell(open);
        while (open && !shared->stop) {
            {
                // Renewed at half time. A port the player opened by hand has none.
                std::unique_lock<std::mutex> lock(shared->m);
                const auto wait = std::chrono::seconds(router.lease_s() ? std::clamp<std::uint32_t>(router.lease_s() / 2, 1, 86400) : 86400);
                shared->stopping.wait_for(lock, wait, [&] { return shared->stop.load(); });
            }
            if (shared->stop) break;
            open = router.renew() || (!shared->stop && router.open(port));  // it may have been restarted
            if (!shared->stop) tell(open);
        }
        router.close();
    }
    Busy& b = busy();
    const std::lock_guard<std::mutex> lock(b.m);
    --b.threads;
    b.changed.notify_all();
}

bool run_apart(void (*what)(std::shared_ptr<Reacher::Shared>, RouterConfig, std::uint16_t), const std::shared_ptr<Reacher::Shared>& shared,
               const RouterConfig& config, std::uint16_t port) {
    Busy& b = busy();
    const std::lock_guard<std::mutex> lock(b.m);
    try {
        std::thread(what, shared, config, port).detach();
    } catch (const std::system_error&) {
        return false;
    }
    ++b.threads;
    return true;
}

} // namespace

void finish_net(int most_ms) {
    Busy& b = busy();
    std::unique_lock<std::mutex> lock(b.m);
    b.changed.wait_for(lock, std::chrono::milliseconds(most_ms), [&] { return b.threads == 0; });
}

Reacher::Reacher(ReachConfig config, bool host, DatagramSocket& socket)
    : config_(std::move(config)), host_(host), socket_(socket), shared_(std::make_shared<Shared>()) {
    const Interface main = config_.local_ip ? Interface{} : main_interface();
    local_ip_ = config_.local_ip ? config_.local_ip : main.ip;
    shared_->servers.resize(config_.stun.size());
    std::vector<std::pair<std::size_t, std::string>> names;
    for (std::size_t i = 0; i < config_.stun.size(); ++i) {
        Server s;
        s.name = config_.stun[i];
        Place place;
        std::string error;
        if (parse_place(s.name, 3478, place, error) && !place.at.empty()) s.address = place.at.front();
        else names.push_back({i, s.name});
        servers_.push_back(s);
    }
    if (!names.empty()) {
        // One after the other: the first two are nearly always enough.
        try {
            std::thread([shared = shared_, names] {
                for (const auto& [i, name] : names) {
                    if (shared->stop) return;
                    Shared::Name n;
                    resolve(name, 3478, n.address, n.error);
                    n.done = true;
                    const std::lock_guard<std::mutex> lock(shared->m);
                    shared->servers[i] = n;
                }
            }).detach();
        } catch (const std::system_error&) {
            for (auto& s : servers_) s.failed = !s.address.valid();
        }
    }
    if (host_ && config_.ask_router) {
        RouterConfig r;
        r.local_ip = local_ip_;
        r.lease_s = config_.lease_s;
        r.router = config_.router.valid() ? config_.router : address_v4(main.gateway, 5351);
        r.search = config_.router_search.valid() ? config_.router_search : address_v4(0xeffffffa, 1900);
        std::uint32_t ip = 0;
        std::uint16_t port = 0;
        // Only a router on the home network is asked anything.
        if (local_ip_ && r.router.v4(ip, port) && private_v4(ip)) {
            shared_->router_done = false;
            if (!run_apart(talk_to_router, shared_, r, socket_.port())) shared_->router_done = true;
        }
    }
    reach_.state = Reach::State::Looking;
    update();
}

Reacher::~Reacher() {
    {
        const std::lock_guard<std::mutex> lock(shared_->m);
        shared_->stop = true;
    }
    shared_->stopping.notify_all();
}

void Reacher::look_up(const Place& place) {
    std::string error;
    try {
        std::thread([shared = shared_, place] {
            Shared::Name n;
            resolve(place.name, place.port, n.address, n.error);
            n.done = true;
            if (!n.address.valid() && place.like_code) n.error = "that code has a mistake in it";
            const std::lock_guard<std::mutex> lock(shared->m);
            shared->host = n;
        }).detach();
    } catch (const std::system_error&) {
        const std::lock_guard<std::mutex> lock(shared_->m);
        shared_->host.done = true;
        shared_->host.error = "can't look that address up";
    }
}

bool Reacher::found(Address& out, std::string& error) {
    const std::lock_guard<std::mutex> lock(shared_->m);
    if (!shared_->host.done) return false;
    shared_->host.done = false;
    out = shared_->host.address;
    error = shared_->host.error;
    return true;
}

void Reacher::tick(std::uint64_t now_ns, bool needed) {
    now_ns_ = now_ns;
    if (!needed) return;
    {
        const std::lock_guard<std::mutex> lock(shared_->m);
        for (std::size_t i = 0; i < servers_.size(); ++i) {
            Shared::Name& n = shared_->servers[i];
            if (!n.done) continue;
            servers_[i].address = n.address;
            servers_[i].failed = !n.address.valid();
            n.done = false;
        }
    }
    // The first two servers; another one for each that doesn't answer.
    in_use_ = 2;
    for (std::size_t i = 0; i < in_use_ && i < servers_.size(); ++i)
        if (servers_[i].failed) ++in_use_;
    in_use_ = std::min(in_use_, servers_.size());
    for (std::size_t i = 0; i < in_use_; ++i) {
        Server& s = servers_[i];
        if (s.failed || !s.address.valid() || now_ns < s.next_ns) continue;
        if (!s.asking) {
            s.asking = true;
            s.sent = 0;
            s.id = random_stun_id();
        }
        if (s.sent == kTries) {
            // The first time: another server is asked. Later: a few chances more, as the
            // answers may just have been lost.
            s.asking = false;
            if (!s.answered || ++s.missed >= 3) {
                s.answered = false;
                s.failed = true;
            }
            s.next_ns = now_ns + kKeepNs;
            continue;
        }
        const auto q = stun_request(s.id);
        socket_.send_to(s.address, q.data(), q.size());
        s.next_ns = now_ns + (kFirstTryNs << s.sent);
        ++s.sent;
    }
    // Nobody at all: the connection may come back.
    if (!servers_.empty() && std::all_of(servers_.begin(), servers_.end(), [](const Server& s) { return s.failed; })) {
        if (retry_ns_ == 0) retry_ns_ = now_ns + kAgainNs;
        if (now_ns >= retry_ns_) {
            retry_ns_ = 0;
            for (auto& s : servers_)
                if (s.address.valid()) s.failed = s.asking = false, s.missed = 0, s.next_ns = 0;
        }
    }
    update();
}

bool Reacher::take(const Address& from, const std::uint8_t* data, std::size_t size) {
    if (!is_stun(data, size)) return false;
    for (auto& s : servers_) {
        if (!s.asking || !(s.address == from) || !read_stun_answer(data, size, s.id, s.ip, s.port)) continue;
        s.asking = false;
        s.answered = true;
        s.missed = 0;
        s.next_ns = now_ns_ + kKeepNs;
        break;
    }
    return true;
}

// What is known by now, put together.
void Reacher::update() {
    bool router_done, router_open;
    std::uint32_t router_ip;
    std::uint16_t router_port;
    {
        const std::lock_guard<std::mutex> lock(shared_->m);
        router_done = shared_->router_done;
        router_open = shared_->router_open;
        router_ip = shared_->router_ip;
        router_port = shared_->router_port;
    }
    const std::uint16_t port = socket_.port();
    const Server* seen = nullptr;
    bool same = true, all_in = true;
    for (std::size_t i = 0; i < servers_.size() && i < in_use_; ++i) {
        const Server& s = servers_[i];
        if (!s.answered) {
            all_in = all_in && s.failed;
            continue;
        }
        if (seen) same = same && s.ip == seen->ip && s.port == seen->port;
        else seen = &s;
    }
    if (looked_) all_in = true;  // servers asked again later change what is known only by answering
    JoinCode where;
    where.local_ip = local_ip_;
    where.local_port = port;
    using State = Reach::State;
    State state = State::Looking;
    if (seen && seen->ip == local_ip_ && seen->port == port) {
        state = State::Open;  // no router in between
        where.ip = seen->ip;
        where.port = port;
    } else if (router_open && (public_v4(router_ip) || (router_ip == 0 && seen)) && (!seen || router_ip == 0 || router_ip == seen->ip)) {
        // A router whose own address isn't the one the internet sees sits behind another
        // router, and opening its port wasn't enough.
        state = State::Open;
        where.ip = router_ip ? router_ip : seen->ip;
        where.port = router_port;
    } else if (seen) {
        state = !all_in ? State::Looking : same ? State::Punch : State::Blocked;
        where.ip = seen->ip;
        where.port = seen->port;
    } else if (all_in) {
        state = State::Unknown;
    }
    if (!router_done || (state == State::Open && !all_in)) state = State::Looking;  // the code may change yet
    looked_ = looked_ || state != State::Looking;
    Reach r;
    r.state = state;
    if (local_ip_) r.local_address = text_v4(local_ip_) + ":" + std::to_string(port);
    if (state != State::Looking) {
        if (where.ip) {
            r.public_address = text_v4(where.ip) + ":" + std::to_string(where.port);
        } else {
            where.ip = local_ip_;  // still good on the home network
            where.port = port;
        }
        if (!host_) {
            where.local_ip = 0;  // a friend on the same network gets in without it
            if (r.public_address.empty()) where.ip = 0;
        }
        if (where.ip) r.code = encode_join(where);
    }
    switch (state) {
    case State::Looking: r.text = host_ ? "Finding out how friends can reach you..." : "Finding a way to the host..."; break;
    case State::Open: r.text = host_ ? "Friends can join with this code." : "If it takes long, give the host this code to enter."; break;
    case State::Punch:
        r.text = host_ ? "Friends can join with this code. If one can't, enter the code on their screen."
                       : "If it takes long, give the host this code to enter.";
        break;
    case State::Blocked:
        r.text = host_ ? "Your network may keep friends out: forward UDP port " + std::to_string(port) + ", or let a friend host."
                       : "Your network makes joining hard: give the host this code, or be the host yourself.";
        break;
    case State::Unknown:
        r.text = host_ ? (r.code.empty() ? "This computer isn't on a network." : "The internet doesn't answer: only friends on your home network can join.")
                       : "Calling the host...";
        break;
    }
    reach_ = std::move(r);
}

} // namespace offroad::net
