#pragma once
// Tracks of the player's own for the arcade version (revision 4): a road drawn as a loop of
// points, turned into every table the game's race code reads (docs/phase0-research.md,
// section 20; docs/ram-map.md, "What a track is made of"), and a picture for it.
//
// A track takes the place of layout 7 (Wipeout) in the machine's copy of the ROM while it is
// raced, and the original is put back afterwards. The code is never changed, so recompiled
// code runs it as it does the game's own tracks.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace offroad::track {

// The world is 44 by 44 cells of 8 units; a track's points are in cells, X to the right and Y
// away from the viewer, as the game has them.
constexpr int kCells = 44;      // the game's own world, 44 cells each way: a 4:3 screen
constexpr int kWideCells = 62;  // 62 across fills a 16:9 screen (research 20.4)
constexpr int kSlot = 7;        // the layout a custom track stands in for
// The screen a world of `world` cells across fills: 320 or 427 pixels wide, 240 high.
constexpr int screen_width(int world) { return world > kCells ? 427 : 320; }

struct Point {
    double x = 0, y = 0;
};

// Something along the road, placed by its distance from the start line, in cells.
struct Feature {
    enum Kind { Bump, Table, Water, Whoops } kind = Bump;
    double from = 0, to = 0;  // Bump: its middle and half its length. The others: where it begins and ends
    double height = 0;        // Bump: up, or down for a dip. Table: the top's height (units, 8 to a cell)
};

// Something at a place on the map, whichever way the road goes there.
struct Object {
    enum Kind { Mound, Rocks, Crater, Pool, Hill } kind = Mound;
    Point at;
    double radius = 2;  // in cells
    double height = 8;  // a Crater's depth; a Pool takes none
};

// A billboard on the land, by the middle of its foot.
struct Sign {
    Point at;
    std::string text;  // up to 10 letters
};

struct TrackDesc {
    std::string name;
    int world = kCells;       // its width in cells: kCells, or kWideCells for widescreen
    double half_width = 3.9;  // the road's half width, in cells
    Point start;              // the start line, on a level straight along X
    std::vector<Point> path;  // the loop's corners, in driving order
    std::vector<double> widths;   // half widths at those corners; 0 or none: half_width
    double round = 4.5;           // how far from a corner the road begins to bend, in cells
    std::vector<Feature> features;
    std::vector<Object> objects;
    std::vector<Sign> signs;
};

// The text of a track file, and back. Lines of "key = value"; # starts a comment.
//   name = S-Bend
//   world = 62             widescreen: 62 cells across instead of 44 (16:9)
//   width = 3.9            the road's half width, in cells
//   start = 28 5.2
//   round = 4.5            how far from a corner the road begins to bend
//   path = 16.5 5.2, 39 5.2, 38.5 16 5, ...   corners; a third number is the half width there
//   bump = 7 2 10          middle, half length, height (negative for a dip)
//   table = 33 42 24       from, to, height
//   water = 92 96          from, to
//   whoops = 12 20 5       from, to, height: a row of logs
// and at a place, whichever way the road goes there:
//   mound = 20 30 2 9      x, y, radius, height
//   rocks = 20 30 3 4      x, y, radius, height
//   crater = 20 30 2 6     x, y, radius, depth
//   pool = 20 30 2.5       x, y, radius
//   hill = 20 30 8 20      x, y, radius, height: level on top
//   sign = 20 30 NITRO     x, y, text: a billboard
// A file may come from anyone, so numbers no track could use are refused. The limits are well
// past the editor's own, and past what build() takes: a track it turns down can still be opened
// and put right.
bool parse(const std::string& text, TrackDesc& out, std::string* error);
constexpr std::size_t kMostCorners = 200, kMostPieces = 300;  // pieces: features, objects and signs
constexpr std::uintmax_t kMostFileBytes = 256 * 1024;
std::string write(const TrackDesc& t);

// Bytes for one place in a ROM copy: `offset` into the master's or the slave's ROM as the
// machine holds them.
struct RomPatch {
    bool slave = false;
    std::uint32_t offset = 0;
    std::vector<std::uint8_t> bytes;
};

struct BuiltTrack {
    std::string name;
    TrackDesc desc;           // what it was built from
    std::vector<RomPatch> patches;
    int world = kCells;
    int screen_w = 320;       // the picture's width: 427 for a wide world
    // The game's code changes too (where trucks are stopped at the world's edges): these
    // bytes of the master ROM, which recompiled code must leave to the interpreter.
    std::vector<std::uint32_t> code_bytes;
    // The picture behind the game's own sprites, screen_w by 240, 0x00RRGGBB.
    std::vector<std::uint32_t> picture;
    std::uint32_t id = 0;     // a hash of all of it, so save states know their track
    double lap = 0;           // the lap's length, in cells
    int board_x = 0, board_y = 0;  // the lap board's corner on the screen
    int zones = 0;
    int terrain_bytes = 0;
};

// Everything the race needs. False, with the reason, when the track breaks a rule the game's
// code can't live with (too narrow, too long, off the world, ...).
// `where`, if given, gets the place that breaks it, in cells (or is left alone when it is
// the whole track that does).
bool build(const TrackDesc& t, BuiltTrack& out, std::string* error, Point* where = nullptr);

// Tracks to start from, always there.
const std::vector<TrackDesc>& samples();

} // namespace offroad::track
