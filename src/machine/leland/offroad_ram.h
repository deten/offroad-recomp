#pragma once
// The game's own variables in master RAM (0xE000-0xEFFF), and the events read from them.
// The map comes from comparing RAM against what the screen shows over scripted sessions;
// docs/ram-map.md lists each field and how it was confirmed. Offsets are from 0xE000.
#include <cstdint>
#include <string>
#include <vector>

namespace offroad::leland {

namespace ram {
constexpr int kStateRoutine = 0x004;          // 16-bit pointer to the running game-state routine
constexpr std::uint16_t kRaceRoutine = 0x7889;  // ...while a race runs (demo races too)
constexpr int kAttract = 0x03e;               // 1 in attract mode, 0 from a coin until game over
constexpr int kTrackA = 0x00e, kTrackB = 0x010;  // per-track values while racing
constexpr int kTrucks = 4;                    // red, yellow, blue (players 1-3), grey (Ironman)
constexpr int truck(int t) { return 0x100 + 0x100 * t; }
// One byte per pair of trucks, 1 while those two are touching (the game's collision loop
// at 0x4586 sets it, with the bump sound, and clears it when they part).
constexpr int kBumpPairs = 0x676;
constexpr int kPairCount = 6;
constexpr int kPair[kPairCount][2] = {{0, 1}, {0, 2}, {0, 3}, {1, 3}, {2, 3}, {2, 1}};
// Fields of a truck's record.
constexpr int kVerticalSpeed = 0x34;  // 16-bit signed; negative while falling
constexpr int kNitro = 0x68;     // nitros left
constexpr int kMoney = 0x72;     // 16-bit, in thousands of dollars
constexpr int kPlace = 0x74;     // finishing place, 1-4, set when the race ends; 0 while racing
constexpr int kHuman = 0x76;     // 1 when a player drives this truck (during a race)
constexpr int kLaps = 0x86;      // laps completed
constexpr int kPosition = 0x8f;  // place in the running order, 0 = leading
constexpr int kWallContact = 0xaf;  // frames in contact with a wall (0 when clear; the wall sound starts it)
constexpr int kLapsPerRace = 4;
// The game plays its landing thud when a truck comes down faster than this.
constexpr int kHardLanding = -64;
} // namespace ram

struct TruckView {
    bool human = false;
    int laps = 0, position = 0, place = 0, nitro = 0, money = 0;
    int vertical_speed = 0;
    int wall_contact = 0;
};

struct GameView {
    bool attract = false;
    bool racing = false;  // a race is on screen (in attract mode, the demo race)
    int track = -1;       // index into track_name(), -1 when not racing or not known
    TruckView truck[ram::kTrucks];
    bool touching[ram::kPairCount] = {};
    int humans() const;
    static GameView read(const std::uint8_t* master_ram);
};

constexpr int kTrackCount = 7;
const char* track_name(int track);  // "Fandango", ...; nullptr when unknown

enum class GameEventKind {
    RaceStart,   // value: track (-1 if unknown)
    Lap,         // a player's truck completed a lap; value: laps completed
    Nitro,       // a player used a nitro; value: nitros left
    RaceResult,  // a player's finishing place when the race ends; value: 1-4
    Landing,     // a player's truck landed hard; value: speed it came down at (64 and up)
    WallHit,     // a player's truck hit a wall
    Bump,        // a player's truck bumped another truck; value: the other truck
};

struct GameEvent {
    GameEventKind kind;
    int truck;  // -1 for RaceStart
    int value;
};

// Watches RAM frame by frame and reports what players do. Demo races report nothing.
class GameWatcher {
public:
    void update(const std::uint8_t* master_ram, std::vector<GameEvent>& out);
    // After a jump in time (state loaded, rewind): take the new state as it is, no events.
    void resync() { have_prev_ = false; }
    const GameView& view() const { return now_; }
    // Nitros used by a player's truck in the current (or last) race.
    int nitros_used(int truck) const { return nitros_used_[truck]; }

private:
    GameView prev_, now_;
    bool have_prev_ = false;
    int nitros_used_[ram::kTrucks] = {};
};

// One line for rich presence, e.g. "Fandango, lap 2 of 4, 1st place".
std::string presence_text(const GameView& v);

} // namespace offroad::leland
