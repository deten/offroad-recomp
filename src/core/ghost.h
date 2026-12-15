#pragma once
// Time Trial's ghost: a run kept frame by frame, as where the player's truck was drawn and
// what it looked like, to be drawn faintly over a later run of the same track.
#include <cstdint>
#include <filesystem>
#include <unordered_map>
#include <vector>

namespace offroad {

// A truck as drawn: w x h pixels, 0xAARRGGBB, 0 where clear.
struct GhostLook {
    int w = 0, h = 0;
    std::vector<std::uint32_t> argb;
    bool empty() const { return w <= 0 || h <= 0; }
};

class Ghost;

// Builds a ghost frame by frame while a run is on. A look cut from the screen may carry
// other things drawn next to the truck (dust, a flag); for those, `kind` (the truck's
// facing) and the anchor (where the truck's position puts it, in pixels) let finish()
// swap each frame's look for the cleanest one seen with the same facing — the one with the
// fewest pixels among those seen a few times — placed by its usual offset from the anchor.
// kind < 0 keeps the look as it is. Scenery (flags, the start line) is found by count_scenery
// as the pixels drawn in most frames, and taken out of the looks first.
class GhostRecorder {
public:
    void clear();
    void add(const GhostLook& look, int x, int y, int kind = -1, double anchor_x = 0, double anchor_y = 0);
    // The whole screen each frame: pixels where (pens[i] & mask) != 0 are drawn.
    void count_scenery(const std::uint16_t* pens, int w, int h, std::uint16_t mask);
    std::size_t frames() const { return frames_.size(); }
    Ghost finish(int time, int screen_w, int screen_h) const;

    static constexpr std::size_t kMaxLooks = 8000;

private:
    struct Frame {
        int look = -1, x = 0, y = 0, kind = -1;
        double ax = 0, ay = 0;
    };
    std::vector<GhostLook> looks_;
    std::vector<int> pixels_;  // each look's pixels that show
    std::vector<Frame> frames_;
    std::unordered_map<std::uint64_t, std::vector<int>> index_;
    std::vector<std::uint32_t> scenery_;  // per pixel, the frames it was drawn in
    int scenery_w_ = 0, scenery_h_ = 0, scenery_frames_ = 0;
};

class Ghost {
public:
    static constexpr std::uint16_t kNone = 0xffff;  // a frame with the truck off the screen
    struct Frame {
        std::int16_t x = 0, y = 0;  // the look's top left on the game's screen
        std::uint16_t look = kNone;
    };

    void clear();
    // The next frame: the truck's look at x, y, or nothing (look empty). Looks are kept once
    // each; past kMaxLooks new ones are dropped and the frame shows nothing.
    void add(int x, int y, const GhostLook& look);
    std::size_t frames() const { return frames_.size(); }
    const Frame* at(std::size_t frame) const { return frame < frames_.size() ? &frames_[frame] : nullptr; }
    const GhostLook& look(std::uint16_t i) const { return looks_[i]; }
    std::size_t looks() const { return looks_.size(); }
    bool empty() const { return frames_.empty(); }

    int time = 0;  // the run's time, as the best times keep it
    // The game's screen size when recorded: a ghost is only drawn on the same.
    int screen_w = 0, screen_h = 0;

    // Compressed, written whole or not at all.
    bool save(const std::filesystem::path& file) const;
    bool load(const std::filesystem::path& file);

    static constexpr std::size_t kMaxLooks = 2048;
    static constexpr std::size_t kMaxFrames = 60 * 60 * 30;  // half an hour

private:
    std::vector<GhostLook> looks_;
    std::vector<Frame> frames_;
    std::unordered_map<std::uint64_t, std::vector<std::uint16_t>> index_;  // look hash -> looks
};

} // namespace offroad
