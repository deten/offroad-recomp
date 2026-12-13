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
enum Refusal : std::uint8_t { kWrongGame = 1, kWrongProtocol };

constexpr std::size_t kChunkBytes = 1024;
constexpr std::uint32_t kWindow = 32;               // chunks in flight
constexpr std::uint64_t kMs = 1'000'000;            // ns
constexpr std::uint64_t kResendNs = 200 * kMs;
constexpr std::uint64_t kHelloNs = 250 * kMs;
constexpr std::uint64_t kKeepAliveNs = 16 * kMs;
constexpr std::uint64_t kTimeoutNs = 6000 * kMs;
constexpr std::uint64_t kConnectTimeoutNs = 12000 * kMs;
constexpr int kMaxInputsPerPacket = 64;
constexpr std::uint32_t kHashEvery = 60;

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
    peer_ = Address{};
    return socket_.open(port, error, this_computer_only);
}

bool UdpLink::join(const std::string& address, std::uint16_t default_port, std::string& error,
                   bool this_computer_only) {
    is_host_ = false;
    if (!resolve(address, default_port, peer_, error)) return false;
    return socket_.open(0, error, this_computer_only);
}

void UdpLink::send(const std::vector<std::uint8_t>& packet) {
    if (peer_.valid()) socket_.send_to(peer_, packet.data(), packet.size());
}

bool UdpLink::receive(std::vector<std::uint8_t>& packet) {
    for (;;) {
        Address from;
        const int n = socket_.receive(from, buffer_.data(), buffer_.size());
        if (n < 0) return false;
        // The host takes its guest from the first packet that arrives; after that, and for a
        // guest always, packets from anyone else are dropped.
        if (is_host_ && !peer_.valid()) peer_ = from;
        if (!(from == peer_)) continue;
        packet.assign(buffer_.begin(), buffer_.begin() + n);
        return true;
    }
}

// --- Session -------------------------------------------------------------------------------

Session::Session(Machine& machine, Link& link, bool host, std::uint32_t game_id, int input_delay)
    : m_(machine), link_(link), host_(host), game_id_(game_id), delay_(std::clamp(input_delay, 0, 8)) {}

Session::Frame& Session::slot(std::uint32_t f) {
    Frame& s = ring_[f % kRing];
    if (s.number != f) {
        s = Frame{};
        s.number = f;
        // The first frames, before either side's controls can arrive: nobody touches anything.
        if (f < std::uint32_t(delay_)) s.known = {true, true};
    }
    return s;
}

const Session::Frame* Session::find(std::uint32_t f) const {
    const Frame& s = ring_[f % kRing];
    return s.number == f ? &s : nullptr;
}

SeatInput Session::guess(std::uint32_t f) const {
    // The other seat's latest known controls, held on, with no coin dropped.
    const std::uint32_t last = std::min(f, remote_known_);
    SeatInput g;
    if (last > 0)
        if (const Frame* s = find(last - 1); s && s->known[std::size_t(remote())]) g = s->input[std::size_t(remote())];
    g.coin = false;
    return g;
}

SeatInput Session::input_used(std::uint32_t f, int seat) const {
    const Frame* s = find(f);
    if (!s) return {};
    if (seat == remote() && !s->known[std::size_t(seat)]) return s->guessed;
    return s->input[std::size_t(seat)];
}

void Session::run(std::uint32_t f, bool keep_audio) {
    const std::size_t i = f % states_.size();
    m_.save_state(states_[i]);
    state_frame_[i] = f;
    Frame& s = slot(f);
    const int me = local_seat(), them = remote();
    const SeatInput mine = s.input[std::size_t(me)];
    const SeatInput theirs = s.known[std::size_t(them)] ? s.input[std::size_t(them)] : guess(f);
    s.guessed = theirs;
    MachineInputs in;
    in.player[me] = mine.player;
    in.coin[me] = mine.coin;
    in.player[them] = theirs.player;
    in.coin[them] = theirs.coin;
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

bool Session::step(const SeatInput& local, std::uint64_t now_ns) {
    if (state_ != SessionState::Running) return false;
    // Too far ahead of the other side's controls: wait for them.
    if (frame_ >= remote_known_ + kMaxRollback) {
        send_inputs(now_ns);
        return false;
    }
    // Further ahead of the other side than it is of us: wait a frame (at most one in 20)
    // so the two stay in step and neither does all the replaying.
    if (advantage_gap_ >= 2.0f && frame_ >= last_wait_ + 20) {
        last_wait_ = frame_;
        ++waits_;
        advantage_gap_ -= 2.0f;
        return false;
    }

    Frame& mine = slot(frame_ + std::uint32_t(delay_));
    mine.input[std::size_t(local_seat())] = local;
    mine.known[std::size_t(local_seat())] = true;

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
    rollback_to_ = ~0u;
    run(frame_, true);
    ++frame_;
    send_inputs(now_ns);
    check_hashes();
    return true;
}

void Session::send_inputs(std::uint64_t now_ns) {
    if (state_ != SessionState::Running) return;
    Writer w(kInput, kProtocol);
    w.u32(frame_);
    w.u32(remote_frame_);
    w.u32(remote_known_);
    const std::uint32_t last = frame_ + std::uint32_t(delay_);  // our controls are known up to here
    std::uint32_t first = std::max(remote_acked_, last > std::uint32_t(kMaxInputsPerPacket) ? last - std::uint32_t(kMaxInputsPerPacket) : 0u);
    // Only frames whose slot still holds our controls.
    while (first < last) {
        const Frame* s = find(first);
        if (s && s->known[std::size_t(local_seat())]) break;
        ++first;
    }
    std::uint32_t count = 0;
    while (first + count < last && count < std::uint32_t(kMaxInputsPerPacket)) {
        const Frame* s = find(first + count);
        if (!s || !s->known[std::size_t(local_seat())]) break;
        ++count;
    }
    w.u32(hash_frame_);
    w.u64(hash_);
    w.u32(first);
    w.u8(std::uint8_t(count));
    for (std::uint32_t k = 0; k < count; ++k) put_input(w, find(first + k)->input[std::size_t(local_seat())]);
    link_.send(w.b);
    last_send_ns_ = now_ns;
}

// A hash of a frame from one side; when the other side's for that frame is in, they must match.
void Session::compare_hash(std::uint32_t frame, std::uint64_t hash, bool mine) {
    auto& others = mine ? their_hashes_ : my_hashes_;
    for (auto it = others.begin(); it != others.end(); ++it)
        if (it->first == frame) {
            const bool same = it->second == hash;
            others.erase(it);
            if (!same) end(SessionState::Desynced, "the two games differ from frame " + std::to_string(frame));
            else ++hashes_checked_;
            return;
        }
    auto& keep = mine ? my_hashes_ : their_hashes_;
    keep.push_back({frame, hash});
    if (keep.size() > 64) keep.erase(keep.begin(), keep.begin() + 32);
}

void Session::check_hashes() {
    // A frame's hash is final once both seats' controls are known for it, it was played,
    // and no replay before it is pending.
    while (next_hash_ < remote_known_ && next_hash_ < frame_ && next_hash_ < rollback_to_) {
        const Frame* s = find(next_hash_);
        if (s && s->played) {
            hash_frame_ = next_hash_;
            hash_ = s->hash;
            compare_hash(next_hash_, s->hash, true);
            if (state_ != SessionState::Running) return;
        }
        next_hash_ += kHashEvery;
    }
}

void Session::poll(std::uint64_t now_ns) {
    if (started_ns_ == 0) started_ns_ = now_ns;
    if (last_heard_ns_ == 0) last_heard_ns_ = now_ns;
    std::vector<std::uint8_t> p;
    while (state_ != SessionState::Ended && state_ != SessionState::Desynced && link_.receive(p)) handle(p, now_ns);
    if (state_ == SessionState::Ended || state_ == SessionState::Desynced) return;

    if (state_ == SessionState::Connecting) {
        if (!host_ && now_ns - last_send_ns_ >= kHelloNs) {
            Writer w(kHello, kProtocol);
            w.u32(game_id_);
            link_.send(w.b);
            last_send_ns_ = now_ns;
        }
        if (!host_ && now_ns - started_ns_ > kConnectTimeoutNs) end(SessionState::Ended, "no answer from the host");
        return;
    }
    if (now_ns - last_heard_ns_ > kTimeoutNs) {
        end(SessionState::Ended, "the other player stopped answering");
        return;
    }
    if (state_ == SessionState::Syncing) {
        if (host_) send_state_chunks(now_ns);
        else if (now_ns - last_send_ns_ >= kHelloNs) {
            Writer w(kChunkAck, kProtocol);
            std::uint32_t have = 0;
            while (have < chunks_ && chunk_have_[have]) ++have;
            w.u32(have);
            link_.send(w.b);
            last_send_ns_ = now_ns;
        }
        return;
    }
    // Running.
    if (now_ns - last_send_ns_ >= kKeepAliveNs) send_inputs(now_ns);
    // Until the host's controls come, it may not have heard we're ready: say it again.
    if (!host_ && !heard_input_ && now_ns - last_ready_ns_ >= kHelloNs) {
        Writer w(kReady, kProtocol);
        link_.send(w.b);
        last_ready_ns_ = now_ns;
    }
    if (now_ns - last_ping_ns_ >= 1000 * kMs) {
        Writer w(kPing, kProtocol);
        w.u64(now_ns);
        link_.send(w.b);
        last_ping_ns_ = now_ns;
    }
}

void Session::send_state_chunks(std::uint64_t now_ns) {
    if (!welcomed_) {
        // Until the guest answers the welcome (with an ack, even of nothing), say it again;
        // the game itself waits, as the guest would drop it.
        if (last_welcome_ns_ == 0 || now_ns - last_welcome_ns_ >= kHelloNs) {
            Writer w(kWelcome, kProtocol);
            w.u32(game_id_);
            w.u32(blob_size_);
            w.u32(chunks_);
            w.u8(std::uint8_t(delay_));
            link_.send(w.b);
            last_welcome_ns_ = now_ns;
        }
        return;
    }
    if (now_ns - last_send_ns_ >= kResendNs) chunks_sent_ = chunks_acked_;  // nothing new acked: go back
    const std::uint32_t until = std::min(chunks_, chunks_acked_ + kWindow);
    bool sent = false;
    while (chunks_sent_ < until) {
        const std::uint32_t i = chunks_sent_++;
        Writer w(kChunk, kProtocol);
        w.u32(i);
        const std::size_t at = std::size_t(i) * kChunkBytes;
        w.bytes(blob_.data() + at, std::min(kChunkBytes, blob_.size() - at));
        link_.send(w.b);
        sent = true;
    }
    if (sent) last_send_ns_ = now_ns;
}

void Session::handle(const std::vector<std::uint8_t>& p, std::uint64_t now_ns) {
    if (p.size() < 6 || p[0] != 'O' || p[1] != 'R' || p[2] != 'N' || p[3] != 'P') return;
    last_heard_ns_ = now_ns;
    const std::uint8_t type = p[5];
    if (p[4] != kProtocol) {
        if (host_ && type == kHello) {
            Writer w(kRefuse, kProtocol);
            w.u8(kWrongProtocol);
            link_.send(w.b);
        } else {
            end(SessionState::Ended, "the other player has another version of the game's netplay");
        }
        return;
    }
    Reader r(p, 6);
    switch (type) {
    case kHello: {
        if (host_ && state_ == SessionState::Syncing && !welcomed_) {
            last_welcome_ns_ = 0;  // our welcome was lost: say it again now
            send_state_chunks(now_ns);
            return;
        }
        if (!host_ || state_ != SessionState::Connecting) return;
        if (r.u32() != game_id_) {
            Writer w(kRefuse, kProtocol);
            w.u8(kWrongGame);
            link_.send(w.b);
            return;
        }
        // Send the whole machine: the guest's copy then starts the same as ours.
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
        chunks_acked_ = chunks_sent_ = 0;
        state_ = SessionState::Syncing;
        last_send_ns_ = 0;
        send_state_chunks(now_ns);
        return;
    }
    case kWelcome: {
        if (host_ || state_ != SessionState::Connecting) return;
        if (r.u32() != game_id_) return;
        blob_size_ = r.u32();
        chunks_ = r.u32();
        const int delay = r.u8();
        if (!r.ok || blob_size_ < 4 || blob_size_ > (64u << 20) || chunks_ != (blob_size_ + kChunkBytes - 1) / kChunkBytes) {
            end(SessionState::Ended, "the host sent a game this can't read");
            return;
        }
        delay_ = std::clamp(delay, 0, 8);
        blob_.assign(blob_size_, 0);
        chunk_have_.assign(chunks_, false);
        state_ = SessionState::Syncing;
        last_send_ns_ = 0;
        return;
    }
    case kRefuse: {
        const std::uint8_t why = r.u8();
        end(SessionState::Ended, why == kWrongGame ? "the host is playing another game or version"
                                                   : "the host has another version of the game's netplay");
        return;
    }
    case kChunk: {
        if (!host_ && state_ == SessionState::Running && !heard_input_) {
            // Our last acknowledgement was lost: the host is still sending. We have it all.
            Writer w(kReady, kProtocol);
            link_.send(w.b);
            return;
        }
        if (host_ || state_ != SessionState::Syncing) return;
        const std::uint32_t i = r.u32();
        if (!r.ok || i >= chunks_) return;
        const std::size_t at = std::size_t(i) * kChunkBytes;
        const std::size_t n = std::min(kChunkBytes, blob_.size() - at);
        if (p.size() - r.at != n) return;
        std::copy(p.begin() + std::ptrdiff_t(r.at), p.end(), blob_.begin() + std::ptrdiff_t(at));
        chunk_have_[i] = true;
        std::uint32_t have = 0;
        while (have < chunks_ && chunk_have_[have]) ++have;
        Writer w(kChunkAck, kProtocol);
        w.u32(have);
        link_.send(w.b);
        last_send_ns_ = now_ns;
        if (have < chunks_) return;
        // All here: unpack and load it.
        const std::size_t raw_size = std::size_t(blob_[0]) | std::size_t(blob_[1]) << 8 | std::size_t(blob_[2]) << 16 |
                                     std::size_t(blob_[3]) << 24;
        std::vector<std::uint8_t> raw(raw_size);
        mz_ulong out = mz_ulong(raw_size);
        if (raw_size > (256u << 20) ||
            mz_uncompress(raw.data(), &out, blob_.data() + 4, mz_ulong(blob_.size() - 4)) != MZ_OK || out != raw_size ||
            !m_.load_state(raw.data(), raw.size())) {
            end(SessionState::Ended, "couldn't load the host's game");
            return;
        }
        blob_.clear();
        blob_.shrink_to_fit();
        state_ = SessionState::Running;
        remote_known_ = remote_acked_ = std::uint32_t(delay_);
        Writer ready(kReady, kProtocol);
        link_.send(ready.b);
        last_ready_ns_ = now_ns;
        return;
    }
    case kChunkAck: {
        if (!host_ || state_ != SessionState::Syncing) return;
        const std::uint32_t have = r.u32();
        if (!r.ok || have > chunks_) return;
        if (have > chunks_acked_) {
            chunks_acked_ = have;
            chunks_sent_ = std::max(chunks_sent_, have);
            last_send_ns_ = now_ns;
        }
        welcomed_ = true;
        send_state_chunks(now_ns);
        return;
    }
    case kReady:
        // The guest has the whole game (READY comes only then), whatever acks were lost.
        if (host_ && state_ == SessionState::Syncing) start_running();
        return;
    case kInput: {
        if (host_ && state_ == SessionState::Syncing) start_running();  // its READY was lost
        if (state_ != SessionState::Running) return;
        heard_input_ = true;
        const std::uint32_t their_frame = r.u32();
        const std::uint32_t their_view = r.u32();  // our frame, as they last heard
        const std::uint32_t ack = r.u32();
        const std::uint32_t hash_frame = r.u32();
        const std::uint64_t hash = r.u64();
        const std::uint32_t first = r.u32();
        const std::uint32_t count = r.u8();
        if (!r.ok) return;
        if (their_frame >= remote_frame_) {
            remote_frame_ = their_frame;
            their_advantage_ = int(their_frame) - int(their_view);
            const int ours = int(frame_) - int(remote_frame_);
            advantage_gap_ += (float(ours - their_advantage_) - advantage_gap_) * 0.05f;
        }
        if (hash_frame != ~0u && hash_frame != their_hash_frame_) {
            their_hash_frame_ = hash_frame;
            compare_hash(hash_frame, hash, false);
            if (state_ != SessionState::Running) return;
        }
        remote_acked_ = std::max(remote_acked_, std::min(ack, frame_ + std::uint32_t(delay_) + 1));
        for (std::uint32_t k = 0; k < count; ++k) {
            const SeatInput in = get_input(r);
            if (!r.ok) return;
            const std::uint32_t f = first + k;
            if (f != remote_known_) continue;  // already had it, or a gap before it
            if (f >= frame_ + kRing / 2) return;  // far beyond anything we keep
            Frame& s = slot(f);
            s.input[std::size_t(remote())] = in;
            s.known[std::size_t(remote())] = true;
            if (s.played && !(s.guessed == in)) rollback_to_ = std::min(rollback_to_, f);
            ++remote_known_;
        }
        return;
    }
    case kPing: {
        Writer w(kPong, kProtocol);
        w.u64(r.u64());
        link_.send(w.b);
        return;
    }
    case kPong: {
        const std::uint64_t t = r.u64();
        if (r.ok && t <= now_ns) rtt_ms_ = int((now_ns - t) / kMs);
        return;
    }
    case kBye:
        end(SessionState::Ended, "the other player left");
        return;
    default:
        return;
    }
}

void Session::start_running() {
    blob_.clear();
    blob_.shrink_to_fit();
    chunks_acked_ = chunks_;
    state_ = SessionState::Running;
    remote_known_ = remote_acked_ = std::uint32_t(delay_);
}

void Session::leave() {
    if (state_ == SessionState::Ended) return;
    Writer w(kBye, kProtocol);
    for (int i = 0; i < 3; ++i) link_.send(w.b);  // one may be lost
    end(SessionState::Ended, "you left");
}

void Session::end(SessionState s, std::string why) {
    state_ = s;
    reason_ = std::move(why);
}

} // namespace offroad::net
