#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "machine/machine.h"
#include "net/udp.h"

namespace offroad::net {

// Rollback netplay: two copies of the game, one each side, run in step. Each side plays its
// own seat and sends that seat's controls every frame. A side doesn't wait for the other's
// controls: it guesses them (the last ones it had, without a coin) and plays on. When the
// real controls arrive and differ from the guess, it goes back to the saved state of that
// frame and plays forward again with them. The game's code is deterministic, so both sides
// then hold the same game. Every 60 frames each side sends a hash of the game's RAM to
// check (each packet of controls carries the latest). The host starts the session by sending
// its whole machine to the guest.

// One way to and from the other side, datagram by datagram (UDP, or a test's pipe).
class Link {
public:
    virtual ~Link() = default;
    virtual void send(const std::vector<std::uint8_t>& packet) = 0;
    // The next packet that has arrived, if any.
    virtual bool receive(std::vector<std::uint8_t>& packet) = 0;
};

// A UDP link. The host learns the guest's address from its first packet; a guest sends to
// the host's address.
class UdpLink final : public Link {
public:
    // this_computer_only: both copies on this computer (tests), 127.0.0.1 only.
    bool host(std::uint16_t port, std::string& error, bool this_computer_only = false);
    bool join(const std::string& address, std::uint16_t default_port, std::string& error,
              bool this_computer_only = false);
    void send(const std::vector<std::uint8_t>& packet) override;
    bool receive(std::vector<std::uint8_t>& packet) override;
    std::uint16_t port() const { return socket_.port(); }
    const Address& peer() const { return peer_; }

private:
    UdpSocket socket_;
    Address peer_;
    bool is_host_ = false;
    std::vector<std::uint8_t> buffer_ = std::vector<std::uint8_t>(2048);
};

// A seat's controls for one frame, as sent.
struct SeatInput {
    PlayerInput player;
    bool coin = false;
    bool operator==(const SeatInput& o) const;
};

enum class SessionState {
    Connecting,  // host: waiting for a guest; guest: asking the host
    Syncing,     // the host's machine is on its way to the guest
    Running,
    Ended,       // left, timed out, or refused: reason() says which
    Desynced,    // the two games differ: reason() says from which frame
};

class Session {
public:
    static constexpr int kMaxRollback = 10;     // frames a side may run ahead of the other's controls
    static constexpr std::uint32_t kProtocol = 1;

    // game_id: what both sides must be playing (the romset or cartridge, and the version).
    Session(Machine& machine, Link& link, bool host, std::uint32_t game_id, int input_delay = 2);

    // Network work: call every tick, playing or not.
    void poll(std::uint64_t now_ns);
    // One frame of play with this side's controls. Returns false when the frame couldn't be
    // played yet: waiting for the other side, or letting it catch up.
    bool step(const SeatInput& local, std::uint64_t now_ns);
    // Ends the session and tells the other side.
    void leave();

    SessionState state() const { return state_; }
    const std::string& reason() const { return reason_; }
    bool running() const { return state_ == SessionState::Running; }
    int local_seat() const { return host_ ? 0 : 1; }
    int input_delay() const { return delay_; }
    std::uint32_t frame() const { return frame_; }  // frames played since the session began
    int ping_ms() const { return rtt_ms_; }
    std::uint64_t rollbacks() const { return rollbacks_; }       // times it went back
    std::uint64_t rolled_frames() const { return rolled_frames_; }  // frames played again
    std::uint64_t hashes_checked() const { return hashes_checked_; }
    // Sound from frames as first played; frames played again after a rollback make none.
    void take_audio(std::vector<float>& out);
    // The seats' controls the game ran with for a frame (for tests): confirmed or guessed.
    SeatInput input_used(std::uint32_t frame, int seat) const;
    // Frames before this have both seats' real controls and were played with them (once a
    // pending replay is done: see step).
    std::uint32_t confirmed() const { return std::min(remote_known_, std::min(frame_, rollback_to_)); }
    // The RAM hash after a frame was last played (for tests), 0 if no longer kept.
    std::uint64_t frame_hash(std::uint32_t frame) const {
        const Frame* s = find(frame);
        return s && s->played ? s->hash : 0;
    }

private:
    static constexpr int kRing = 128;  // frames of controls kept
    struct Frame {
        std::uint32_t number = ~0u;
        std::array<SeatInput, 2> input{};
        std::array<bool, 2> known{};
        SeatInput guessed;  // the other seat's controls this frame was last played with
        bool played = false;
        std::uint64_t hash = 0;
    };
    Frame& slot(std::uint32_t f);
    const Frame* find(std::uint32_t f) const;
    SeatInput guess(std::uint32_t f) const;
    void run(std::uint32_t f, bool keep_audio);
    void handle(const std::vector<std::uint8_t>& p, std::uint64_t now_ns);
    void send_inputs(std::uint64_t now_ns);
    void send_state_chunks(std::uint64_t now_ns);
    void check_hashes();
    void end(SessionState s, std::string why);
    int remote() const { return host_ ? 1 : 0; }

    Machine& m_;
    Link& link_;
    bool host_;
    std::uint32_t game_id_;
    int delay_;
    SessionState state_ = SessionState::Connecting;
    std::string reason_;

    std::array<Frame, kRing> ring_{};
    std::uint32_t frame_ = 0;            // the next frame to play
    std::uint32_t remote_known_ = 0;     // the other seat's controls are known for frames < this
    std::uint32_t remote_acked_ = 0;     // the other side has our controls for frames < this
    std::uint32_t rollback_to_ = ~0u;    // earliest frame played with a wrong guess
    std::uint32_t remote_frame_ = 0;     // the other side's frame, as it last said
    std::array<std::vector<std::uint8_t>, kMaxRollback + 2> states_;  // before frame f: states_[f % size]
    std::array<std::uint32_t, kMaxRollback + 2> state_frame_{};
    std::vector<float> audio_, discard_;

    // Session start: the host's machine, compressed, in chunks.
    std::vector<std::uint8_t> blob_;
    std::uint32_t blob_size_ = 0, chunks_ = 0, chunks_acked_ = 0, chunks_sent_ = 0;
    std::vector<bool> chunk_have_;
    std::uint64_t last_send_ns_ = 0, last_heard_ns_ = 0, last_ping_ns_ = 0, started_ns_ = 0;
    int rtt_ms_ = 0;

    // Hash checks: ours and the other side's, by frame, until the other one comes.
    std::vector<std::pair<std::uint32_t, std::uint64_t>> my_hashes_, their_hashes_;
    void compare_hash(std::uint32_t frame, std::uint64_t hash, bool mine);
    bool welcomed_ = false;  // host: the guest has answered the welcome
    // The latest of our hashes to send (with every packet of controls), and theirs last seen.
    std::uint32_t hash_frame_ = ~0u, their_hash_frame_ = ~0u;
    std::uint64_t hash_ = 0;
    std::uint32_t next_hash_ = 60;
    std::uint64_t hashes_checked_ = 0;
    std::uint64_t rollbacks_ = 0, rolled_frames_ = 0;
    // Time sync: how far ahead each side sees itself (its frame less the other's, as last
    // heard), smoothed; the side further ahead waits a frame now and then.
    int their_advantage_ = 0;
    bool heard_input_ = false;        // the other side's controls have come: it is running
    std::uint64_t last_ready_ns_ = 0, last_welcome_ns_ = 0;
    void start_running();             // host: the guest has the game
    float advantage_gap_ = 0;
    std::uint32_t last_wait_ = 0;
    std::uint64_t waits_ = 0;
public:
    std::uint64_t waits() const { return waits_; }  // frames waited to stay in step
private:
};

} // namespace offroad::net
