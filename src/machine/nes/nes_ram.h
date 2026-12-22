#pragma once
// The NES game's own variables in RAM, and the events read from them. The map comes from
// recording RAM over scripted games and reading the code that uses each field;
// docs/nes-ram-map.md lists them and how each was confirmed.
#include <cstdint>
#include <string>
#include <vector>

#include "core/race_events.h"

namespace offroad::nes {

namespace ram {
// Where the interrupt routine jumps (two bytes), which tells the screens apart.
constexpr int kScreen = 0x0000;
struct Screens {
    std::uint16_t race = 0x81ef;    // a race, its countdown included
    std::uint16_t paused = 0x80a8;  // the same, paused
    std::uint16_t menu = 0xe3a2;    // everything that isn't a track
};
constexpr int kOrder = 0x005a;     // the four trucks in finishing order, once the race is over
constexpr int kX = 0x0083;         // per truck: where it is on the screen
constexpr int kY = 0x008b;         // 0 isn't drawn (3:83AF)
constexpr int kSpeed = 0x0097;
constexpr int kFacing = 0x0093;   // per truck: 192 to a turn, by the direction table (nes_machine.cpp)
constexpr int kHeight = 0x009b;   // per truck: how high it is; drawn at x, y - height
constexpr int kGround = 0x074e;   // per truck: the ground's height under it (2:8AA0)
constexpr int kKnock = 0x00df;     // per truck: 3 as it is knocked back, by a wall or a truck
constexpr int kContact = 0x0133;   // per pair (4 * other + truck): frames they have touched, to 5
constexpr int kEffect = 0x0153;    // per sound channel, 4 apart: the effect that has it over the music, or 0
constexpr int kTruck = 0x0300;     // the trucks' records, kTruckSize bytes each
constexpr int kTruckSize = 0x47;
constexpr int kMoney = 0x05;       // in a record: dollars, 8 bytes of one decimal digit, highest first
constexpr int kNitro = 0x10;       // nitros left
constexpr int kLap = 0x3f;         // the lap being run, 1-4, then 5 once finished
constexpr int kCheckpoint = 0x44;  // the next checkpoint: counts down, or up on a reversed track
constexpr int kAirborne = 0x46;    // 1 while off the ground
constexpr int kChoosing = 0x0512;  // set from the choice of players on, and in the demo's
constexpr int kTrack = 0x0723;     // track layout: 0-7, plus 8 the other way round
constexpr int kClock = 0x0737;     // the race clock's digits: ten seconds, seconds, tenths, hundredths
constexpr int kPlayers = 0x072d;   // players in the game: the first trucks are theirs
constexpr int kOut = 0x07a8;       // per truck: set once its player has quit
constexpr int kPlaying = 0x07ac;   // set while somebody is playing; 0 on the title and in its demo
constexpr int kRace = 0x07af;      // race number, from 1; 0 until the first one
constexpr int kRaceTableSize = 43;  // in ROM (3:FB69 on the USA cartridge): the races' track layouts, in order
constexpr int kTrucks = 4;         // red, yellow, blue, grey; pad n drives truck n
constexpr int kLapsPerRace = 4;
// A landing to report: after this many frames in the air. Trucks hop all the time, some 90
// times a minute, and most land at the game's top falling speed; about 12 of them are this long.
constexpr int kLongJump = 17;
// The order and the prizes are in place by the frame the results screen is up; the results
// are read this many frames after it.
constexpr int kResultDelay = 4;
} // namespace ram

constexpr int kTrackCount = 8;
const char* track_name(int track);  // "Sidewinder", ...; nullptr when out of range

// The race clock in milliseconds. It stops as the winner finishes, or at 100 seconds, when the
// game calls the race off.
int race_time_ms(const std::uint8_t* ram);
constexpr int kTimeLimitMs = 100000;

struct TruckView {
    bool human = false;
    int laps = 0;        // laps completed, 0-4
    int nitro = 0;
    int money = 0;       // dollars
    int checkpoint = 0;  // how far round the lap, for comparing trucks
    bool airborne = false;
    int knock = 0;
    int contact[ram::kTrucks] = {};  // with each other truck
};

struct RaceView {
    bool attract = false;  // nobody playing: the title, its demo
    bool racing = false;   // a race is on screen (not the demo's)
    bool paused = false;   // and paused
    int track = -1;        // 0-7 while racing
    bool reverse = false;
    int race = 0;          // race number, from 1; 0 before the first
    TruckView truck[ram::kTrucks];
    int humans() const;
    static RaceView read(const std::uint8_t* m, const ram::Screens& at = {});
};

// Watches RAM frame by frame and reports what players do; the demo reports nothing.
class Watcher {
public:
    void set_screens(const ram::Screens& s) { screens_ = s; }  // when the cartridge has them elsewhere
    void update(const std::uint8_t* m, std::vector<GameEvent>& out);
    // After a jump in time (state loaded, rewind): take the new state as it is, no events.
    void resync();
    const RaceView& view() const { return now_; }
    int nitros_used(int truck) const { return nitros_used_[truck]; }  // the computer's too
    // The last finished race: truck t's place, 1-4 (0 unknown).
    int place(int truck) const { return place_[truck]; }
    // Place in the running order, 0 = leading; -1 until a checkpoint has been passed. Trucks
    // between the same two checkpoints keep the order they came in.
    int position(int truck) const;

private:
    void update_order();

    ram::Screens screens_;
    RaceView prev_, now_;
    bool have_prev_ = false;
    int nitros_used_[ram::kTrucks] = {};
    int place_[ram::kTrucks] = {};
    int air_[ram::kTrucks] = {};  // frames since each truck left the ground
    int order_[ram::kTrucks] = {0, 1, 2, 3};
    bool order_known_ = false;
    bool result_due_ = false;  // a race has ended and its results haven't been reported
    int result_in_ = 0;        // frames until they are, once the results screen is up
};

// One line for rich presence, e.g. "Fandango, lap 2 of 4, 1st place".
std::string presence_text(const Watcher& w);

} // namespace offroad::nes
