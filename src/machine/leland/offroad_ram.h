#pragma once
// The game's own variables in master RAM (0xE000-0xEFFF), and the events read from them.
// The map comes from comparing RAM against what the screen shows over scripted sessions;
// docs/ram-map.md lists each field and how it was confirmed. Offsets are from 0xE000.
#include <cstdint>
#include <string>
#include <optional>
#include <vector>

#include "core/race_events.h"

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
// The lap board's clock, as the characters it shows: tenths, seconds and tens of seconds, '!'
// for a place left empty. It counts on its own, apart from the race clock.
constexpr int kBoardClock = 0x7e5;
// Time Trial (rev 4).
constexpr int kLayout = 0x045;       // the track: layout 0-7, plus 8 for the reverse direction
constexpr int kWinnerTime = 0x684;   // 16-bit: the winner's time in race clock ticks, written at the finish
constexpr int kRoutine = 0x0e;       // a truck's 16-bit routine, run once per update
constexpr std::uint16_t kTruckSetup = 0x515f;    // ...every truck's as a race loads: places it on the grid
constexpr std::uint16_t kTruckRoutine = 0x521d;  // ...then, for the race
constexpr std::uint16_t kReturn = 0x0328;        // a RET in the fixed ROM: a truck pointed here stands still
constexpr int kX = 0x14, kY = 0x16, kHeight = 0x18;  // 16-bit position, in 1/32 pixel
// The physics' workspace while it works on one truck: x, y, height, facing, pitch, roll and
// the ground's height below, 16 bits each.
constexpr int kPoseWork = 0x688;
} // namespace ram

// The race clock counts 33 ticks a second, as the game shows times: "1:31.76".
std::string race_time_text(int ticks);
// The same time in milliseconds (rounded down, so its hundredths are race_time_text's).
constexpr int race_time_ms(int ticks) { return int(std::int64_t(ticks) * 1000 / 33); }
// Layouts as RAM E045 numbers them (the SNES's first eight, in its order): "Blaster", ...
constexpr int kLayoutCount = 8;
const char* layout_name(int layout);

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

// Up and Down on the game's own menus (rev 4). The game moves a cursor one place at a
// time, in reading order on the grids and around the Speed Shop's boxes; MenuJump says
// where a press should take it and which way to step there. docs/ram-map.md, Menu cursor.
struct MenuJump {
    std::uint16_t addr = 0;  // the cursor, as an offset into master RAM
    int target = 0;
    int dir = 0;             // +1 a step to the right, -1 to the left
    std::uint16_t task = 0;  // the screen, as its task's resume address
};
// The player's (0-2) jump for an Up (-1) or Down (+1) press from cursor position `from`
// (-1: where the cursor is now); nothing when the screen has no place in that direction.
std::optional<MenuJump> menu_jump(const std::uint8_t* master_ram, int player, int vertical, int from = -1);
// The birth year screen's task, and the one that redraws it as its list scrolls.
constexpr std::uint16_t kYearTask = 0x508d, kYearRedrawTask = 0x4ffb;
// The resume address of a player's menu task: which menu screen that player is on.
std::uint16_t menu_task(const std::uint8_t* master_ram, int player);

using GameEventKind = offroad::GameEventKind;
using GameEvent = offroad::GameEvent;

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
