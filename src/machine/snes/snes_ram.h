#pragma once
// The SNES game's own variables in WRAM, and the events read from them. The map comes from
// tracing WRAM over scripted games and reading the code that uses each field;
// docs/snes-ram-map.md lists them and how each was confirmed.
#include <cstdint>
#include <string>
#include <vector>

#include "core/race_events.h"

namespace offroad::snes {

namespace ram {
constexpr int kRacers = 0x0006;   // a bit per driver a player races, set as each race loads; 0 in the demo
constexpr int kTrack = 0x001b;    // track layout, 0-15 (track_name), set as each race loads
constexpr int kRace = 0x001c;     // race number in the championship, from 0
constexpr int kRandom = 0x004d;   // the game's random numbers: five bytes it shifts and mixes, never sets
constexpr int kRandomBytes = 5;
constexpr int kMode = 0x0083;     // the screen running; kRacing while a race is on, paused too
constexpr std::uint8_t kRacing = 0x1f;
constexpr int kReverse = 0x00d0;  // 1 when this race runs the track the other way
constexpr int kDrivers = 4;       // red, blue, yellow, grey; players drive the first two
constexpr int kLap = 0x04e5;      // per driver: the lap being run, 1-4, then 5 once finished
constexpr int kPlayers = 0x0558;  // a bit per driver a player has joined as; 0 on the title
constexpr int kMoney = 0x0562;    // per driver, 6 bytes: one decimal digit each, highest first
constexpr int kMoneyStride = 6;   // (a prize is added into a digit and carried over a few frames)
constexpr int kNitro = 0x061b;    // per driver: nitros, two BCD digits (99 each in the demo)
constexpr int kOrder = 0x062f;    // the four drivers in running order, leader first
constexpr int kLapsPerRace = 4;
// Time Trial.
constexpr int kRaceTableSize = 64;  // in ROM ($00:8216 on the USA cartridge): the races, each the layout, plus bit 7 for reverse
constexpr int kX = 0x04e9, kY = 0x04f1;  // per driver, 16 bits: position on the track
// HD scenes (USA cartridge; docs/snes-ram-map.md). Heights are 64 above the arcade's.
constexpr int kHeight = 0x04cd;      // per driver: the truck's height, its four wheels' average
constexpr int kWheels = 0x0499;      // per driver, 4 bytes: each wheel's height (rear left, rear
                                     // right, front left, front right)
constexpr int kGroundUnder = 0x0489; // per driver, 4 bytes: the ground's height under each wheel
constexpr int kFacing = 0x04f9;      // per driver: 256 to a turn, 0 along +X, rising towards +Y
constexpr int kScreenX = 0x0439;     // per driver, 16 bits: the truck sprite's left edge
constexpr int kScreenY = 0x0479;     // per driver: its top
constexpr int kSpeed = 0x0501;       // per driver, 16 bits
constexpr int kClock = 0x06c3;       // the race clock: three BCD bytes, low first, in tenths of a
                                     // second with two more digits (0684.96 is 68.496 s); it stops
                                     // when the winner finishes
// The finished race's prize is in the money two frames after the race ends: the results
// are read this many frames after it.
constexpr int kResultDelay = 30;
} // namespace ram

constexpr int kTrackCount = 16;
const char* track_name(int track);  // "Blaster", ...; nullptr when out of range

struct DriverView {
    bool human = false;
    int laps = 0;        // laps completed, 0-4
    int position = -1;   // place in the running order, 0 = leading; -1 before it is known
    int nitro = 0;
    int money = 0;       // dollars
};

struct RaceView {
    bool attract = false;  // nobody playing: the title, its demo race
    bool racing = false;   // a championship race is on screen (not the demo)
    int track = -1;        // 0-15 while racing
    bool reverse = false;
    int race = 0;          // race number in the championship, from 0
    DriverView driver[ram::kDrivers];
    int humans() const;
    static RaceView read(const std::uint8_t* wram);
};

// Watches WRAM frame by frame and reports what players do; the demo reports nothing. The
// SNES game keeps no per-truck record of landings, wall hits or bumps (it sends the sound
// unit one effect for any truck's wall hit), so it reports races, laps, nitros and results.
class Watcher {
public:
    void update(const std::uint8_t* wram, std::vector<GameEvent>& out);
    // After a jump in time (state loaded, rewind): take the new state as it is, no events.
    void resync();
    const RaceView& view() const { return now_; }
    int nitros_used(int driver) const { return nitros_used_[driver]; }  // the computer's too
    // The last finished race: driver d's place, 1-4 (0 unknown).
    int place(int driver) const { return place_[driver]; }

private:
    RaceView prev_, now_;
    bool have_prev_ = false;
    int nitros_used_[ram::kDrivers] = {};
    int result_in_ = 0;  // frames until the last race's results are reported; 0 when none
    int finish_place_[ram::kDrivers] = {};  // 1-4 for players' drivers, 0 for the others
    int place_[ram::kDrivers] = {};
};

// The race clock in thousandths of a second.
int race_time_ms(const std::uint8_t* wram);

// One line for rich presence, e.g. "Fandango, lap 2 of 4, 1st place".
std::string presence_text(const RaceView& v);

} // namespace offroad::snes
