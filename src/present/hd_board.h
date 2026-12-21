#pragma once
#include <cstdint>

#include "machine/machine.h"
#include "present/hd_picture.h"

namespace offroad {

// The lap board and the track's name of the arcade version's races, for HD scenes: the
// original's, place for place, drawn from shapes at the size they are shown. The board shows
// what the game's own does: the clock, and each truck's laps and nitros (RaceBoard).
//
// The original's is never redrawn whole, and trucks rub holes in it as they cross it. This one
// stays whole; the trucks drive over it, as they do there.

constexpr int kBoards = 16;  // one a track: rev 4's by layout (E045), then the Track-Pak's
struct BoardPlace {
    int x, y;                            // the board's corner on the 320x240 screen
    int name_x, name_y, name_w, name_h;  // the name's rectangle
    int name_ink;                        // how many red pixels it has
};
extern const BoardPlace kBoardPlace[kBoards];
constexpr int kBoardW = 71, kBoardH = 31;

// Finds them in the game's picture. They count as shown from when half of one is there until
// nearly all of it is gone.
class BoardFinder {
public:
    // pens: 240 lines of `stride`, of which the game's 320 columns. `own`: a custom track's
    // board, which is looked for in its place alone, as kBoards; it has no name.
    void update(const std::uint16_t* pens, int stride = 320, const BoardPlace* own = nullptr);
    void reset() { board_ = name_ = -1; }
    int board() const { return board_; }  // which track's, or -1
    int name() const { return name_; }
    const BoardPlace& place(int i) const { return i == kBoards ? own_ : kBoardPlace[i]; }

private:
    int board_ = -1, name_ = -1;
    BoardPlace own_{};
};

// Around the pictures, in the game's pixels: room for their soft shadow.
constexpr int kBoardEdge = 3;
// The board without its numbers, at k pixels to one of the game's; and the numbers drawn on it.
Picture draw_board(float k);
void draw_board_numbers(Picture& board, float k, const RaceBoard& b);
Picture draw_track_name(int layout, float k);

} // namespace offroad
