#include "net/netplay.h"

#include <algorithm>
#include <cstring>

#include "miniz.h"

namespace offroad::net {

namespace {

enum Type : std::uint8_t {
    kHello = 1,
    kWelcome,
    kRefuse,
    kChunk,
    kChunkAck,
    kReady,
    kInput,
    kPing,
    kPong,
    kBye,
};
enum Refusal : std::uint8_t { kWrongGame = 1, kWrongProtocol, kFull };

constexpr std::size_t kChunkBytes = 1024;
constexpr std::uint32_t kWindow = 32;               // chunks in flight
constexpr std::uint64_t kMs = 1'000'000;            // ns
constexpr std::uint64_t kResendNs = 200 * kMs;
constexpr std::uint64_t kHelloNs = 250 * kMs;
constexpr std::uint64_t kKeepAliveNs = 16 * kMs;
constexpr std::uint64_t kTimeoutNs = 6000 * kMs;
constexpr std::uint64_t kConnectTimeoutNs = 12000 * kMs;
constexpr std::uint32_t kMaxInputsPerSeat = 64;
constexpr std::uint32_t kHashEvery = 60;
constexpr std::uint64_t kPingNs = 1000 * kMs;
constexpr std::uint64_t kStalledNs = 1000 * kMs;

struct Writer {
    std::vector<std::uint8_t> b;
    explicit Writer(Type t, std::uint32_t protocol) {
        b = {'O', 'R', 'N', 'P', std::uint8_t(protocol), t};
    }
    void u8(std::uint8_t v) { b.push_back(v); }
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) b.push_back(std::uint8_t(v >> (8 * i)));
    }
    void u64(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) b.push_back(std::uint8_t(v >> (8 * i)));
    }
    void bytes(const std::uint8_t* p, std::size_t n) { b.insert(b.end(), p, p + n); }
};

struct Reader {
    const std::vector<std::uint8_t>& b;
    std::size_t at;
    bool ok = true;
    Reader(const std::vector<std::uint8_t>& p, std::size_t start) : b(p), at(start) {}
    bool need(std::size_t n) {
        if (at + n > b.size()) ok = false;
        return ok;
    }
    std::uint8_t u8() { return need(1) ? b[at++] : 0; }
    std::uint32_t u32() {
        if (!need(4)) return 0;
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= std::uint32_t(b[at++]) << (8 * i);
        return v;
    }
    std::uint64_t u64() {
        if (!need(8)) return 0;
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= std::uint64_t(b[at++]) << (8 * i);
        return v;
    }
};

void put_input(Writer& w, const SeatInput& in) {
    std::uint32_t bits;
    std::memcpy(&bits, &in.player.dial_counts, 4);
    w.u32(bits);
    w.u8(in.player.pedal);
    w.u8(std::uint8_t((in.player.nitro ? 1 : 0) | (in.coin ? 2 : 0)));
    w.u8(std::uint8_t(in.player.steer));
    w.u8(std::uint8_t(in.player.vertical));
}

SeatInput get_input(Reader& r) {
    SeatInput in;
    const std::uint32_t bits = r.u32();
    std::memcpy(&in.player.dial_counts, &bits, 4);
    in.player.pedal = r.u8();
    const std::uint8_t f = r.u8();
    in.player.nitro = f & 1;
    in.coin = f & 2;
    in.player.steer = std::int8_t(r.u8());
    in.player.vertical = std::int8_t(r.u8());
    return in;
}

} // namespace

bool SeatInput::operator==(const SeatInput& o) const {
    return std::memcmp(&player.dial_counts, &o.player.dial_counts, sizeof(float)) == 0 &&
           player.pedal == o.player.pedal && player.nitro == o.player.nitro && player.steer == o.player.steer &&
           player.vertical == o.player.vertical && coin == o.coin;
}

// --- UDP link ------------------------------------------------------------------------------

bool UdpLink::host(std::uint16_t port, std::string& error, bool this_computer_only) {
    is_host_ = true;
    sides_ = {};
    return socket_.open(port, error, this_computer_only);
}

bool UdpLink::join(const std::string& address, std::uint16_t default_port, std::string& error,
                   bool this_computer_only) {
    is_host_ = false;
    sides_ = {};
    if (!resolve(address, default_port, sides_[0].address, error)) return false;
    return socket_.open(0, error, this_computer_only);
}

void UdpLink::send(int to, const std::vector<std::uint8_t>& packet) {
    const Address& a = sides_[std::size_t(to)].address;
    if (a.valid()) socket_.send_to(a, packet.data(), packet.size());
}

void UdpLink::keep(int side, bool on) { sides_[std::size_t(side)].kept = on; }

bool UdpLink::receive(int& from, std::vector<std::uint8_t>& packet) {
    for (;;) {
        Address address;
        const int n = socket_.receive(address, buffer_.data(), buffer_.size());
        if (n < 0) return false;
        std::size_t i = 0;
        while (i < sides_.size() && !(sides_[i].address.valid() && sides_[i].address == address)) ++i;
        if (i == sides_.size()) {
            if (!is_host_) continue;  // a guest hears only its host
            // Someone new: the next place that isn't a player's.
            do next_ = (next_ + 1) % sides_.size();
            while (sides_[next_].kept);
            i = next_;
            sides_[i].address = address;
        }
        from = int(i);
        packet.assign(buffer_.begin(), buffer_.begin() + n);
        return true;
    }
}

// --- Session: the game ---------------------------------------------------------------------

Session::Session(Machine& machine, Link& link, bool host, std::uint32_t game_id, int input_delay)
    : m_(machine), link_(link), host_(host), game_id_(game_id), delay_(std::clamp(input_delay, 0, 8)),
      seat_(host ? 0 : 1) {
    if (!host_) peers_.emplace_back();  // the host: link 0, seat 0
}

Session::Frame& Session::slot(std::uint32_t f) {
    Frame& s = ring_[f % kRing];
    if (s.number != f) {
        s = Frame{};
        s.number = f;
        // The first frames, before any side's controls can arrive: nobody touches anything.
        if (f < std::uint32_t(delay_)) s.known.fill(true);
    }
    return s;
}

const Session::Frame* Session::find(std::uint32_t f) const {
    const Frame& s = ring_[f % kRing];
    return s.number == f ? &s : nullptr;
}

// Every other seat's controls are known for frames before this.
std::uint32_t Session::others_known() const {
    std::uint32_t least = kNone;
    for (int s = 0; s < kSeats; ++s)
        if (s != seat_ && active(s)) least = std::min(least, known_[std::size_t(s)]);
    return least;
}

SeatInput Session::guess(std::uint32_t f, int seat) const {
    // The seat's latest known controls, held on, with no coin dropped.
    const std::size_t i = std::size_t(seat);
    const std::uint32_t last = std::min(f, known_[i]);
    SeatInput g;
    if (last > 0)
        if (const Frame* s = find(last - 1); s && s->known[i]) g = s->input[i];
    g.coin = false;
    return g;
}

SeatInput Session::input_used(std::uint32_t f, int seat) const {
    const Frame* s = find(f);
    if (!s || !active(seat)) return {};
    const std::size_t i = std::size_t(seat);
    return s->known[i] ? s->input[i] : s->guessed[i];
}

void Session::run(std::uint32_t f, bool keep_audio) {
    const std::size_t at = f % states_.size();
    m_.save_state(states_[at]);
    state_frame_[at] = f;
    Frame& s = slot(f);
    MachineInputs in;
    for (int seat = 0; seat < kSeats; ++seat) {
        if (!active(seat)) continue;
        const std::size_t i = std::size_t(seat);
        const SeatInput use = s.known[i] ? s.input[i] : guess(f, seat);
        s.guessed[i] = use;
        in.player[seat] = use.player;
        in.coin[seat] = use.coin;
    }
    m_.run_frame(in);
    if (keep_audio) {
        m_.drain_audio(audio_);
    } else {
        discard_.clear();
        m_.drain_audio(discard_);
    }
    s.played = true;
    s.hash = m_.sync_hash();
}

void Session::take_audio(std::vector<float>& out) {
    out.insert(out.end(), audio_.begin(), audio_.end());
    audio_.clear();
}

// Another seat's controls for the frame after the last one known.
void Session::take_input(int seat, std::uint32_t f, const SeatInput& in) {
    const std::size_t i = std::size_t(seat);
    Frame& s = slot(f);
    s.input[i] = in;
    s.known[i] = true;
    if (s.played && !(s.guessed[i] == in)) rollback_to_ = std::min(rollback_to_, f);
    ++known_[i];
}

// The host plays the seat of a guest that has gone, hands off the controls, from where the
// guest's own end. The other guest gets them like any other controls.
void Session::fill_left_seats() {
    if (!host_) return;
    for (int seat = 1; seat < kSeats; ++seat) {
        if (!active(seat) || (present_ >> seat & 1)) continue;
        const std::uint32_t& known = known_[std::size_t(seat)];
        while (known <= frame_ + std::uint32_t(delay_)) take_input(seat, known, {});
    }
}

bool Session::step(const SeatInput& local, std::uint64_t now_ns) {
    if (state_ != SessionState::Running) return false;
    if (!host_ && !heard_input_) return false;  // the host is still waiting for the other guest
    fill_left_seats();
    // Too far ahead of another side's controls: wait for them.
    if (frame_ >= others_known() + std::uint32_t(kMaxRollback)) {
        if (stalled_ns_ == 0) stalled_ns_ = now_ns;
        for (auto& p : peers_) send_inputs(p, now_ns);
        return false;
    }
    stalled_ns_ = 0;
    // Further ahead of another side than it is of us: wait a frame (at most one in 20) so all
    // stay in step and no side does all the replaying. The host waits for the slowest guest,
    // and the guests keep to the host.
    float gap = 0;
    for (const auto& p : peers_) gap = std::max(gap, p.gap);
    if (gap >= 2.0f && frame_ >= last_wait_ + 20) {
        last_wait_ = frame_;
        ++waits_;
        for (auto& p : peers_) p.gap -= 2.0f;
        return false;
    }

    const std::uint32_t pressed = frame_ + std::uint32_t(delay_);
    Frame& mine = slot(pressed);
    mine.input[std::size_t(seat_)] = local;
    mine.known[std::size_t(seat_)] = true;
    known_[std::size_t(seat_)] = pressed + 1;

    if (rollback_to_ < frame_) {
        const std::size_t i = rollback_to_ % states_.size();
        if (state_frame_[i] != rollback_to_ || !m_.load_state(states_[i].data(), states_[i].size())) {
            end(SessionState::Desynced, "couldn't go back to frame " + std::to_string(rollback_to_));
            return false;
        }
        ++rollbacks_;
        for (std::uint32_t f = rollback_to_; f < frame_; ++f) {
            run(f, false);
            ++rolled_frames_;
        }
    }
    rollback_to_ = kNone;
    run(frame_, true);
    ++frame_;
    ++played_;
    for (auto& p : peers_) send_inputs(p, now_ns);
    check_hashes();
    return true;
}

int Session::ping_ms(int seat) const {
    int ms = 0;
    for (const auto& p : peers_)
        if (seat < 0 || p.seat == seat) ms = std::max(ms, p.rtt_ms);
    return ms;
}

int Session::waiting_for(std::uint64_t now_ns) const {
    if (state_ != SessionState::Running || stalled_ns_ == 0 || now_ns - stalled_ns_ < kStalledNs) return -1;
    int slowest = -1;
    for (int s = 0; s < kSeats; ++s)
        if (s != seat_ && active(s) && (slowest < 0 || known_[std::size_t(s)] < known_[std::size_t(slowest)])) slowest = s;
    return slowest;
}

// --- Session: checking the games against each other ------------------------------------------

void Session::compare_hash(Peer& peer, std::uint32_t frame, std::uint64_t theirs, std::uint64_t ours) {
    if (theirs == ours) {
        ++hashes_checked_;
        return;
    }
    say_bye(peer.link, true);
    const std::string why = "the two games differ from frame " + std::to_string(frame);
    if (host_) drop_peer(std::size_t(&peer - peers_.data()), why, true);
    else end(SessionState::Desynced, why);
}

void Session::check_hashes() {
    // A frame's hash is final once every seat's controls are known for it, it was played,
    // and no replay before it is pending.
    while (next_hash_ < others_known() && next_hash_ < frame_ && next_hash_ < rollback_to_) {
        const std::uint32_t f = next_hash_;
        next_hash_ += kHashEvery;
        const Frame* s = find(f);
        if (!s || !s->played) continue;
        hash_frame_ = f;
        hash_ = s->hash;
        my_hashes_.push_back({f, s->hash});
        if (my_hashes_.size() > 32) my_hashes_.erase(my_hashes_.begin());
        for (std::size_t i = peers_.size(); i-- > 0 && open();) {
            Hashes& theirs = peers_[i].hashes;
            const auto it = std::find_if(theirs.begin(), theirs.end(), [f](const auto& h) { return h.first == f; });
            if (it == theirs.end()) continue;
            const std::uint64_t h = it->second;
            theirs.erase(it);
            compare_hash(peers_[i], f, h, hash_);
        }
        if (!open()) return;
    }
}

// --- Session: the network --------------------------------------------------------------------

Session::Peer* Session::peer_of(int link) {
    for (auto& p : peers_)
        if (p.link == link) return &p;
    return nullptr;
}

void Session::send_inputs(Peer& peer, std::uint64_t now_ns) {
    if (state_ != SessionState::Running) return;
    Writer w(kInput, kProtocol);
    w.u8(epoch_);
    w.u8(std::uint8_t(present_));
    w.u32(frame_);
    w.u32(peer.frame);
    for (int s = 0; s < seats(); ++s) w.u32(known_[std::size_t(s)]);  // as many as the machine seats
    w.u32(hash_frame_);
    w.u64(hash_);
    // Ours, and from the host the other guests': all that this side hasn't said it has. The
    // games keep within some 40 frames of each other's controls; with three seats' to pass on,
    // fewer of each are sent so that a packet stays under what networks carry whole.
    const std::uint32_t most = host_ && std::popcount(active_) > 3 ? kMaxInputsPerSeat * 2 / 3 : kMaxInputsPerSeat;
    for (int seat = 0; seat < kSeats; ++seat) {
        if (!active(seat) || seat == peer.seat || (!host_ && seat != seat_)) continue;
        const std::size_t i = std::size_t(seat);
        const std::uint32_t last = known_[i];
        std::uint32_t first = std::max(peer.acked[i], last > most ? last - most : 0u);
        // Only frames whose slot still holds them.
        auto held = [&](std::uint32_t f) {
            const Frame* s = find(f);
            return s && s->known[i];
        };
        while (first < last && !held(first)) ++first;
        std::uint32_t count = 0;
        while (first + count < last && held(first + count)) ++count;
        w.u8(std::uint8_t(seat));
        w.u32(first);
        w.u8(std::uint8_t(count));
        for (std::uint32_t k = 0; k < count; ++k) put_input(w, find(first + k)->input[i]);
    }
    link_.send(peer.link, w.b);
    peer.sent_ns = now_ns;
}

void Session::refuse(int to, std::uint8_t why) {
    Writer w(kRefuse, kProtocol);
    w.u8(why);
    link_.send(to, w.b);
}

void Session::say_bye(int to, bool differ) {
    Writer w(kBye, kProtocol);
    w.u8(differ ? 1 : 0);
    for (int i = 0; i < 3; ++i) link_.send(to, w.b);  // one may be lost
}

void Session::poll(std::uint64_t now_ns) {
    if (started_ns_ == 0) started_ns_ = now_ns;
    std::vector<std::uint8_t> p;
    int from = 0;
    while (open() && link_.receive(from, p)) handle(from, p, now_ns);
    if (!open()) return;

    if (state_ == SessionState::Connecting) {
        if (host_) return;
        if (now_ns - asked_ns_ >= kHelloNs) {
            Writer w(kHello, kProtocol);
            w.u32(game_id_);
            link_.send(0, w.b);
            asked_ns_ = now_ns;
        }
        if (now_ns - started_ns_ > kConnectTimeoutNs) end(SessionState::Ended, "no answer from the host");
        return;
    }
    for (std::size_t i = peers_.size(); i-- > 0 && open();) {
        if (now_ns - peers_[i].heard_ns <= kTimeoutNs) continue;
        if (host_) drop_peer(i, "the other player stopped answering");
        else end(SessionState::Ended, "the host stopped answering");
    }
    if (!open()) return;
    for (auto& peer : peers_) {
        if (now_ns - peer.ping_ns < kPingNs) continue;
        Writer w(kPing, kProtocol);
        w.u64(now_ns);
        link_.send(peer.link, w.b);
        peer.ping_ns = now_ns;
    }
    if (state_ == SessionState::Syncing) {
        if (host_) {
            for (auto& peer : peers_) send_game(peer, now_ns);
        } else if (now_ns - asked_ns_ >= kHelloNs) {
            Writer w(kChunkAck, kProtocol);
            std::uint32_t have = 0;
            while (have < chunks_ && chunk_have_[have]) ++have;
            w.u8(epoch_);
            w.u32(have);
            link_.send(0, w.b);
            asked_ns_ = now_ns;
        }
        return;
    }
    // Running.
    for (auto& peer : peers_)
        if (now_ns - peer.sent_ns >= kKeepAliveNs) send_inputs(peer, now_ns);
    // Until the host's controls come, it may not have heard we're ready: say it again.
    if (!host_ && !heard_input_ && now_ns - asked_ns_ >= kHelloNs) {
        Writer w(kReady, kProtocol);
        w.u8(epoch_);
        link_.send(0, w.b);
        asked_ns_ = now_ns;
    }
}

// The host, when a guest joins: everyone starts from the host's game as it is now.
void Session::begin_epoch(std::uint64_t now_ns) {
    std::vector<std::uint8_t> raw;
    if (!m_.save_state(raw)) {
        end(SessionState::Ended, "this game can't be shared");
        return;
    }
    mz_ulong size = mz_compressBound(mz_ulong(raw.size()));
    blob_.resize(4 + size);
    for (int i = 0; i < 4; ++i) blob_[std::size_t(i)] = std::uint8_t(raw.size() >> (8 * i));
    if (mz_compress2(blob_.data() + 4, &size, raw.data(), mz_ulong(raw.size()), 6) != MZ_OK) {
        end(SessionState::Ended, "couldn't pack the game to send");
        return;
    }
    blob_.resize(4 + size);
    blob_size_ = std::uint32_t(blob_.size());
    chunks_ = std::uint32_t((blob_.size() + kChunkBytes - 1) / kChunkBytes);
    ++epoch_;
    active_ = 1;
    for (auto& p : peers_) {
        active_ |= 1u << p.seat;
        p.welcomed = p.ready = false;
        p.chunks_acked = p.chunks_sent = 0;
        p.welcome_ns = p.chunk_ns = 0;
    }
    present_ = active_;
    state_ = SessionState::Syncing;
    for (auto& p : peers_) send_game(p, now_ns);
}

void Session::send_game(Peer& peer, std::uint64_t now_ns) {
    if (peer.ready) return;
    if (!peer.welcomed) {
        // Until the guest answers the welcome (with an ack, even of nothing), say it again;
        // the game itself waits, as the guest would drop it.
        if (peer.welcome_ns == 0 || now_ns - peer.welcome_ns >= kHelloNs) {
            Writer w(kWelcome, kProtocol);
            w.u32(game_id_);
            w.u8(epoch_);
            w.u32(blob_size_);
            w.u32(chunks_);
            w.u8(std::uint8_t(delay_));
            w.u8(std::uint8_t(peer.seat));
            w.u8(std::uint8_t(active_));
            link_.send(peer.link, w.b);
            peer.welcome_ns = now_ns;
        }
        return;
    }
    if (now_ns - peer.chunk_ns >= kResendNs) peer.chunks_sent = peer.chunks_acked;  // nothing new acked: go back
    const std::uint32_t until = std::min(chunks_, peer.chunks_acked + kWindow);
    bool sent = false;
    while (peer.chunks_sent < until) {
        const std::uint32_t i = peer.chunks_sent++;
        Writer w(kChunk, kProtocol);
        w.u8(epoch_);
        w.u32(i);
        const std::size_t at = std::size_t(i) * kChunkBytes;
        w.bytes(blob_.data() + at, std::min(kChunkBytes, blob_.size() - at));
        link_.send(peer.link, w.b);
        sent = true;
    }
    if (sent) peer.chunk_ns = now_ns;
}

// The host: when every guest has the game, play.
void Session::start_if_ready() {
    if (state_ != SessionState::Syncing) return;
    for (const auto& p : peers_)
        if (!p.ready) return;
    start_running();
}

void Session::start_running() {
    blob_.clear();
    blob_.shrink_to_fit();
    ring_.fill(Frame{});
    state_frame_.fill(kNone);
    frame_ = 0;
    known_.fill(std::uint32_t(delay_));
    rollback_to_ = kNone;
    hash_frame_ = kNone;
    next_hash_ = kHashEvery;
    my_hashes_.clear();
    last_wait_ = 0;
    stalled_ns_ = 0;
    heard_input_ = false;
    for (auto& p : peers_) {
        p.acked.fill(std::uint32_t(delay_));
        p.frame = 0;
        p.gap = 0;
        p.hash_frame = kNone;
        p.hashes.clear();
    }
    state_ = SessionState::Running;
}

// The host: a guest has gone. With another still here the race goes on.
void Session::drop_peer(std::size_t i, const std::string& why, bool desynced) {
    link_.keep(peers_[i].link, false);
    present_ &= ~(1u << peers_[i].seat);
    peers_.erase(peers_.begin() + std::ptrdiff_t(i));
    if (peers_.empty()) {
        end(desynced ? SessionState::Desynced : SessionState::Ended, why);
        return;
    }
    start_if_ready();  // the one that went may have been the one not ready
}

// The host: a packet from someone who isn't in the session.
void Session::handle_stranger(int from, const std::vector<std::uint8_t>& p, std::uint64_t now_ns) {
    if (p[5] == kInput && p[4] == kProtocol) say_bye(from, false);  // a guest given up on
    if (p[5] != kHello) return;
    if (p[4] != kProtocol) return refuse(from, kWrongProtocol);
    Reader r(p, 6);
    if (r.u32() != game_id_) return refuse(from, kWrongGame);
    unsigned taken = 1;
    for (const auto& other : peers_) taken |= 1u << other.seat;
    int seat = 1;
    while (seat < seats() && (taken >> seat & 1)) ++seat;
    if (seat >= seats()) return refuse(from, kFull);
    Peer peer;
    peer.link = from;
    peer.seat = seat;
    peer.heard_ns = now_ns;
    peers_.push_back(peer);
    link_.keep(from, true);
    begin_epoch(now_ns);
}

void Session::handle_welcome(const std::vector<std::uint8_t>& p) {
    Reader r(p, 6);
    if (r.u32() != game_id_) return;
    const std::uint8_t epoch = r.u8();
    // Once in, only a newer epoch counts: someone else has joined.
    if (state_ != SessionState::Connecting && std::int8_t(std::uint8_t(epoch - epoch_)) <= 0) return;
    const std::uint32_t size = r.u32(), chunks = r.u32();
    const int delay = r.u8(), seat = r.u8();
    const unsigned active = r.u8();
    if (!r.ok || size < 4 || size > (64u << 20) || chunks != (size + kChunkBytes - 1) / kChunkBytes || seat < 1 ||
        seat >= seats() || !(active >> seat & 1) || !(active & 1) || active >= (1u << seats())) {
        end(SessionState::Ended, "the host sent a game this can't read");
        return;
    }
    epoch_ = epoch;
    blob_size_ = size;
    chunks_ = chunks;
    delay_ = std::clamp(delay, 0, 8);
    seat_ = seat;
    active_ = present_ = active;
    blob_.assign(blob_size_, 0);
    chunk_have_.assign(chunks_, false);
    state_ = SessionState::Syncing;
    asked_ns_ = 0;  // answer it now
}

void Session::handle_chunk(const std::vector<std::uint8_t>& p, std::uint64_t now_ns) {
    Reader r(p, 6);
    if (r.u8() != epoch_ || state_ != SessionState::Syncing) return;
    const std::uint32_t i = r.u32();
    if (!r.ok || i >= chunks_) return;
    const std::size_t at = std::size_t(i) * kChunkBytes;
    const std::size_t n = std::min(kChunkBytes, blob_.size() - at);
    if (p.size() - r.at != n) return;
    std::copy(p.begin() + std::ptrdiff_t(r.at), p.end(), blob_.begin() + std::ptrdiff_t(at));
    chunk_have_[i] = true;
    std::uint32_t have = 0;
    while (have < chunks_ && chunk_have_[have]) ++have;
    if (have < chunks_) {
        Writer w(kChunkAck, kProtocol);
        w.u8(epoch_);
        w.u32(have);
        link_.send(0, w.b);
        asked_ns_ = now_ns;
        return;
    }
    // All here: unpack and load it.
    const std::size_t raw_size = std::size_t(blob_[0]) | std::size_t(blob_[1]) << 8 | std::size_t(blob_[2]) << 16 |
                                 std::size_t(blob_[3]) << 24;
    if (raw_size > (256u << 20)) {
        end(SessionState::Ended, "couldn't load the host's game");
        return;
    }
    std::vector<std::uint8_t> raw(raw_size);
    mz_ulong out = mz_ulong(raw_size);
    if (mz_uncompress(raw.data(), &out, blob_.data() + 4, mz_ulong(blob_.size() - 4)) != MZ_OK || out != raw_size ||
        !m_.load_state(raw.data(), raw.size())) {
        end(SessionState::Ended, "couldn't load the host's game");
        return;
    }
    start_running();
    Writer ready(kReady, kProtocol);
    ready.u8(epoch_);
    link_.send(0, ready.b);
    asked_ns_ = now_ns;
}

void Session::handle_input(Peer& peer, const std::vector<std::uint8_t>& p) {
    Reader r(p, 6);
    if (r.u8() != epoch_) return;
    if (host_ && state_ == SessionState::Syncing) {  // its READY was lost
        peer.ready = true;
        start_if_ready();
    }
    if (state_ != SessionState::Running) return;
    const unsigned present = r.u8();
    const std::uint32_t their_frame = r.u32();
    const std::uint32_t their_view = r.u32();  // our frame, as they last heard
    std::array<std::uint32_t, kSeats> acks{};
    for (int s = 0; s < seats(); ++s) acks[std::size_t(s)] = r.u32();
    const std::uint32_t hash_frame = r.u32();
    const std::uint64_t hash = r.u64();
    if (!r.ok) return;
    heard_input_ = true;
    if (their_frame >= peer.frame) {
        peer.frame = their_frame;
        const int theirs = int(their_frame) - int(their_view);
        const int ours = int(frame_) - int(their_frame);
        peer.gap += (float(ours - theirs) - peer.gap) * 0.05f;
        if (!host_) present_ &= present;
    }
    for (std::size_t i = 0; i < acks.size(); ++i) peer.acked[i] = std::max(peer.acked[i], std::min(acks[i], known_[i]));
    while (r.at < p.size()) {
        const int seat = r.u8();
        const std::uint32_t first = r.u32(), count = r.u8();
        if (!r.ok || seat >= seats() || seat == seat_ || !active(seat) || (host_ && seat != peer.seat)) return;
        for (std::uint32_t k = 0; k < count; ++k) {
            const SeatInput in = get_input(r);
            if (!r.ok) return;
            const std::uint32_t f = first + k;
            if (f != known_[std::size_t(seat)]) continue;          // already had it, or a gap before it
            if (f >= frame_ + std::uint32_t(kRing / 2)) continue;  // far beyond anything we keep
            take_input(seat, f, in);
        }
    }
    // Last, as it may end the session or drop this side.
    if (hash_frame == kNone || hash_frame == peer.hash_frame) return;
    peer.hash_frame = hash_frame;
    const auto it = std::find_if(my_hashes_.begin(), my_hashes_.end(), [&](const auto& h) { return h.first == hash_frame; });
    if (it != my_hashes_.end()) {
        compare_hash(peer, hash_frame, hash, it->second);
    } else if (hash_frame >= next_hash_) {
        peer.hashes.push_back({hash_frame, hash});
        if (peer.hashes.size() > 32) peer.hashes.erase(peer.hashes.begin());
    }
}

void Session::handle(int from, const std::vector<std::uint8_t>& p, std::uint64_t now_ns) {
    if (p.size() < 6 || p[0] != 'O' || p[1] != 'R' || p[2] != 'N' || p[3] != 'P') return;
    Peer* const peer = peer_of(from);
    if (!peer) {
        if (host_) handle_stranger(from, p, now_ns);
        return;
    }
    if (p[4] != kProtocol) {
        if (!host_) end(SessionState::Ended, "the host has another version of the game's netplay");
        return;
    }
    peer->heard_ns = now_ns;
    Reader r(p, 6);
    switch (p[5]) {
    case kHello:
        if (host_ && state_ == SessionState::Syncing && !peer->welcomed) {
            peer->welcome_ns = 0;  // our welcome was lost: say it again now
            send_game(*peer, now_ns);
        }
        return;
    case kWelcome:
        if (!host_) handle_welcome(p);
        return;
    case kRefuse: {
        if (host_ || state_ != SessionState::Connecting) return;
        const std::uint8_t why = r.u8();
        end(SessionState::Ended, why == kWrongGame ? "the host is playing another game or version"
                                 : why == kFull    ? "the host's game is full"
                                                   : "the host has another version of the game's netplay");
        return;
    }
    case kChunk:
        if (!host_) handle_chunk(p, now_ns);
        return;
    case kChunkAck: {
        const std::uint8_t epoch = r.u8();
        const std::uint32_t have = r.u32();
        if (!host_ || state_ != SessionState::Syncing || !r.ok || epoch != epoch_ || have > chunks_) return;
        if (have > peer->chunks_acked) {
            peer->chunks_acked = have;
            peer->chunks_sent = std::max(peer->chunks_sent, have);
            peer->chunk_ns = now_ns;
        }
        peer->welcomed = true;
        send_game(*peer, now_ns);
        return;
    }
    case kReady:
        // The guest has the whole game (READY comes only then), whatever acks were lost.
        if (!host_ || state_ != SessionState::Syncing || r.u8() != epoch_) return;
        peer->ready = true;
        start_if_ready();
        return;
    case kInput:
        handle_input(*peer, p);
        return;
    case kPing: {
        Writer w(kPong, kProtocol);
        w.u64(r.u64());
        link_.send(from, w.b);
        return;
    }
    case kPong: {
        const std::uint64_t t = r.u64();
        if (r.ok && t <= now_ns) peer->rtt_ms = int((now_ns - t) / kMs);
        return;
    }
    case kBye: {
        const bool differ = r.u8() == 1;
        const std::string why = differ ? "the two games differ" : host_ ? "the other player left" : "the host left";
        if (host_) drop_peer(std::size_t(peer - peers_.data()), why, differ);
        else end(differ ? SessionState::Desynced : SessionState::Ended, why);
        return;
    }
    default:
        return;
    }
}

void Session::leave() {
    if (!open()) return;
    for (const auto& p : peers_) say_bye(p.link, false);
    end(SessionState::Ended, "you left");
}

void Session::end(SessionState s, std::string why) {
    state_ = s;
    reason_ = std::move(why);
}

} // namespace offroad::net
