#pragma once
// What the watchers of both versions read from the game's RAM and report, frame by frame:
// the arcade's in machine/leland/offroad_ram.h, the SNES's in machine/snes/snes_ram.h.

namespace offroad {

enum class GameEventKind {
    RaceStart,   // value: track (the version's own numbering; -1 if unknown)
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

} // namespace offroad
