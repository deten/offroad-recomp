#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "machine/machine.h"
#include "net/link.h"
#include "net/udp_link.h"
#include "net/wire.h"

namespace offroad::net {

// Rollback netplay for two or three players: a copy of the game on each computer, run in
// step. Each side plays its own seat and sends that seat's controls every frame. A side
// doesn't wait for the others' controls: it guesses them (the last ones it had, without a
// coin) and plays on. When the real controls arrive and differ from the guess, it goes back
// to the saved state of that frame and plays forward again with them. The game's code is
// deterministic, so all sides then hold the same game. Every 60 frames each side sends a hash
// of the game's RAM to check (each packet of controls carries the latest).
//
// The guests talk only to the host, which passes each one's controls on to the other, so only
// the host must be reachable. Whenever a guest joins, the host sends its whole machine to
// every guest and all start counting frames from 0 again: a new epoch, whose number is in
// every packet that belongs to one. When one of several guests goes, the host plays that seat with
// the controls let go, as if they came from the guest, and the others race on.

// Getting in: a guest says hello with a number of its own (its nonce) and the host answers with
// a cookie made from the guest's address, which the guest must send back. Until it has, the
// host has kept nothing, sent less than it was sent, and played on. The guest then gets a
// ticket, a secret that every later packet between the two carries, so nobody who can't read
// their packets can speak for either. The ticket also stands for the guest's seat: with it a
// guest gets its own seat back, from another address too.

// A seat's controls for one frame, as sent.
struct SeatInput {
    PlayerInput player;
    bool coin = false;
    bool operator==(const SeatInput& o) const;
};

enum class SessionState {
    Connecting,  // host: waiting for a first guest; guest: asking the host
    Syncing,     // the host's machine is on its way to the guests (again when one joins)
    Running,
    Ended,       // left, timed out, or refused: reason() says which
    Desynced,    // the games differ: reason() says from which frame
};

class Session {
public:
    static constexpr int kSeats = kMaxPlayers;
    static constexpr int kMaxRollback = 10;     // frames a side may run ahead of the others' controls
    static constexpr std::uint32_t kProtocol = kWireProtocol;
    // Seats whose frames every input packet names: three, or all of a machine with more.
    static constexpr int wire_seats(int seats) { return seats > 3 ? seats : 3; }

    // game_id: what all sides must be playing (the romset or cartridge, and the version).
    // The host takes as many guests as the machine has seats for, at any time.
    Session(Machine& machine, Link& link, bool host, std::uint32_t game_id, int input_delay = 2);

    // A guest's ticket: its seat in the host's game, 0 while it has none. After a lost
    // connection, a new session with the same host that is given it before the first poll()
    // gets the same seat. Worth keeping only as long as the program runs.
    std::uint64_t ticket() const { return ticket_; }
    void use_ticket(std::uint64_t ticket) { ticket_ = ticket; }

    // Network work: call every tick, playing or not.
    void poll(std::uint64_t now_ns);
    // One frame of play with this side's controls. Returns false when the frame couldn't be
    // played yet: waiting for another side, or letting it catch up.
    bool step(const SeatInput& local, std::uint64_t now_ns);
    // Ends the session and tells the other sides.
    void leave();

    SessionState state() const { return state_; }
    const std::string& reason() const { return reason_; }
    bool running() const { return state_ == SessionState::Running; }
    int local_seat() const { return seat_; }
    int seats() const { return std::min(kSeats, m_.players()); }  // how many can play
    unsigned present() const { return present_; }  // a bit per seat with its player there
    int input_delay() const { return delay_; }
    std::uint32_t frame() const { return frame_; }  // frames played since a guest last joined
    std::uint64_t frames_played() const { return played_; }  // since the session began
    // To the host and back (a guest), or to that seat's guest or the furthest one (the host).
    int ping_ms(int seat = -1) const;
    // The seat whose controls the game has stood waiting for, for a second or more; else -1.
    int waiting_for(std::uint64_t now_ns) const;
    std::uint64_t rollbacks() const { return rollbacks_; }       // times it went back
    std::uint64_t rolled_frames() const { return rolled_frames_; }  // frames played again
    std::uint64_t hashes_checked() const { return hashes_checked_; }
    std::uint64_t waits() const { return waits_; }  // frames waited to stay in step
    // Sound from frames as first played; frames played again after a rollback make none.
    void take_audio(std::vector<float>& out);
    // The seats' controls the game ran with for a frame (for tests): confirmed or guessed.
    SeatInput input_used(std::uint32_t frame, int seat) const;
    // Frames before this have every seat's real controls and were played with them (once a
    // pending replay is done: see step).
    std::uint32_t confirmed() const { return std::min(others_known(), std::min(frame_, rollback_to_)); }
    // The RAM hash after a frame was last played (for tests), 0 if no longer kept.
    std::uint64_t frame_hash(std::uint32_t frame) const {
        const Frame* s = find(frame);
        return s && s->played ? s->hash : 0;
    }

private:
    static constexpr int kRing = 128;  // frames of controls kept
    static constexpr std::uint32_t kNone = ~0u;
    struct Frame {
        std::uint32_t number = kNone;
        std::array<SeatInput, kSeats> input{};
        std::array<bool, kSeats> known{};
        std::array<SeatInput, kSeats> guessed{};  // what each seat was last played with
        bool played = false;
        std::uint64_t hash = 0;
    };
    using Hashes = std::vector<std::pair<std::uint32_t, std::uint64_t>>;  // frame, hash
    // Another side this one talks to: each guest, for the host; the host, for a guest.
    struct Peer {
        int link = 0;
        int seat = 0;
        std::uint64_t nonce = 0, ticket = 0;
        std::uint64_t heard_ns = 0, ping_ns = 0, sent_ns = 0;
        int rtt_ms = 0;
        // The game on its way to this guest.
        bool welcomed = false;  // it has answered the welcome
        bool ready = false;     // it has the whole game
        std::uint32_t chunks_acked = 0, chunks_sent = 0;
        std::uint64_t welcome_ns = 0, chunk_ns = 0;
        std::uint64_t begun_ns = 0, moved_ns = 0;  // when that started, and last got further
        // Play.
        std::array<std::uint32_t, kSeats> acked{};  // it has each seat's controls for frames < this
        std::uint32_t frame = 0;                    // its frame, as it last said
        float gap = 0;  // how much further ahead of it we are than it is of us, smoothed
        std::uint32_t hash_frame = kNone;
        Hashes hashes;  // its hashes of frames ours aren't in for yet
    };
    Frame& slot(std::uint32_t f);
    const Frame* find(std::uint32_t f) const;
    bool active(int seat) const { return (active_ >> seat & 1) != 0; }
    std::uint32_t others_known() const;
    SeatInput guess(std::uint32_t f, int seat) const;
    void run(std::uint32_t f, bool keep_audio);
    void take_input(int seat, std::uint32_t f, const SeatInput& in);
    void fill_left_seats();
    void handle(int from, const std::vector<std::uint8_t>& p, std::uint64_t now_ns);
    void handle_stranger(int from, const std::vector<std::uint8_t>& p, std::uint64_t now_ns);
    void handle_hello(int from, const std::vector<std::uint8_t>& p, std::uint64_t now_ns);
    void handle_answer(const std::vector<std::uint8_t>& p, std::uint64_t now_ns);
    void handle_welcome(const std::vector<std::uint8_t>& p, std::uint64_t now_ns);
    void handle_chunk(const std::vector<std::uint8_t>& p, std::uint64_t now_ns);
    void handle_input(Peer& peer, const std::vector<std::uint8_t>& p);
    void send_inputs(Peer& peer, std::uint64_t now_ns);
    void send_game(Peer& peer, std::uint64_t now_ns);
    void say_hello(std::uint64_t now_ns);
    void challenge(int to, std::uint64_t nonce, std::uint64_t now_ns);
    void refuse(int to, std::uint8_t why, std::uint64_t nonce);
    void say_bye(const Peer& peer, std::uint8_t why);
    std::uint64_t cookie(int from, std::uint64_t nonce, std::uint64_t period) const;
    void drop_stuck(std::uint64_t now_ns);
    void begin_epoch(std::uint64_t now_ns);
    void start_if_ready();
    void start_running();
    void drop_peer(std::size_t i, const std::string& why, bool desynced = false, bool remember = true);
    Peer* peer_of(int link);
    void check_hashes();
    void compare_hash(Peer& peer, std::uint32_t frame, std::uint64_t theirs, std::uint64_t ours);
    void end(SessionState s, std::string why);
    bool open() const { return state_ != SessionState::Ended && state_ != SessionState::Desynced; }

    Machine& m_;
    Link& link_;
    bool host_;
    std::uint32_t game_id_;
    int delay_;
    int seat_;
    SessionState state_ = SessionState::Connecting;
    std::string reason_;
    std::vector<Peer> peers_;

    // Getting in. The host's: what its cookies are made with, the guests that have gone (whose
    // seats are given to others last), and where guests came from that never got ready.
    std::array<std::uint64_t, 4> secret_{};
    struct Gone {
        std::uint64_t nonce = 0, ticket = 0;
    };
    std::array<Gone, kSeats> gone_{};
    std::vector<std::pair<std::string, std::uint64_t>> not_before_;  // place, until when
    bool ran_ = false;  // the session has been playing
    // A guest's.
    std::uint64_t nonce_ = 0, cookie_ = 0, ticket_ = 0;
    std::uint64_t cookie_ns_ = 0, full_ns_ = 0;  // when the cookie came, and the first "full"
    std::uint8_t epoch_ = 0;
    unsigned active_ = 1;   // a bit per seat that plays in this epoch
    unsigned present_ = 1;  // those whose player is still there

    std::array<Frame, kRing> ring_{};
    std::uint32_t frame_ = 0;                    // the next frame to play
    std::array<std::uint32_t, kSeats> known_{};  // each seat's controls are known for frames < this
    std::uint32_t rollback_to_ = kNone;          // earliest frame played with a wrong guess
    std::array<std::vector<std::uint8_t>, kMaxRollback + 2> states_;  // before frame f: states_[f % size]
    std::array<std::uint32_t, kMaxRollback + 2> state_frame_{};
    std::vector<float> audio_, discard_;

    // The host's machine, compressed, sent in chunks.
    std::vector<std::uint8_t> blob_;
    std::uint32_t blob_size_ = 0, chunks_ = 0;
    std::vector<bool> chunk_have_;                 // a guest's
    std::size_t most_state_ = 0;                   // a guest's: the largest game it takes, unpacked
    std::uint64_t started_ns_ = 0, asked_ns_ = 0;  // a guest's: asked_ns_ is its last hello, ack or ready
    bool heard_input_ = false;                     // a guest's: the host is playing this epoch

    // Hash checks: the latest of ours, sent with every packet of controls, and the last few.
    std::uint32_t hash_frame_ = kNone;
    std::uint64_t hash_ = 0;
    std::uint32_t next_hash_ = 60;
    Hashes my_hashes_;

    std::uint64_t stalled_ns_ = 0;  // since when the game has stood waiting for controls
    std::uint32_t last_wait_ = 0;
    std::uint64_t waits_ = 0, hashes_checked_ = 0, rollbacks_ = 0, rolled_frames_ = 0, played_ = 0;
};

} // namespace offroad::net
