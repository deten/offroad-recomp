#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

#include "core/machine_timing.h"

namespace offroad {

// Inputs as the cabinet sees them, sampled once per emulated frame.
struct PlayerInput {
    float dial_counts = 0.0f;   // steering: relative encoder movement this frame (+ = right)
    std::uint8_t pedal = 0;     // gas: 0..255
    bool nitro = false;
    // Directions held, for a machine steered with a D-pad (the SNES): -1 left or up,
    // +1 right or down.
    std::int8_t steer = 0;
    std::int8_t vertical = 0;
};

// The most players any machine takes (the NES, through its Four Score).
constexpr int kMaxPlayers = 4;

struct MachineInputs {
    PlayerInput player[kMaxPlayers];
    bool coin[kMaxPlayers] = {};
    bool service = false;
};

// A machine's background tiles, for HD tile packs: each 8x8 tile's colour numbers (0-7,
// 64 a tile, row by row) and a hash of them that names the tile whatever ROM it is in.
struct TileSet {
    int count = 0;
    std::vector<std::uint8_t> pixels;
    std::vector<std::uint64_t> hashes;
};

// A run of one background tile along a line of the frame: pixels x .. x+len-1 show the
// tile's row fy from column fx on, in colours group*8 .. group*8+7 of the palette.
struct TileSpan {
    std::int16_t x = 0;
    std::uint8_t len = 0, fx = 0, fy = 0, group = 0;
    std::uint16_t tile = 0;
};

// Which tile each pixel of a frame shows, for HD tile packs on machines that draw tiles a
// pixel at a time with effects over them (the SNES). A pixel names a tile only when it shows
// that tile's colour as is: no colour math, at most dimmed by the line's brightness.
struct PixelTiles {
    struct Ref {
        std::uint64_t tile = 0;     // hash of the tile's 64 colour numbers
        std::uint32_t colours = 0;  // hash of its palette's colours (all but colour 0, transparent)
        std::array<std::uint32_t, 64> argb{};  // the tile as drawn, 0 where transparent (for dumps)
    };
    std::vector<Ref> refs;                // refs[0] is unused
    // width x height: 0, or ref << 8 | mirrored across << 7 | mirrored up-down << 6 |
    // the tile's row << 3 | its column, of the pixel's tile as stored (before mirroring).
    std::vector<std::uint32_t> pixel;
    std::vector<std::uint8_t> bright;     // each line's brightness, 0-15 (15: full)
};

// Where a truck is in the track's own space, as the game's physics holds it. x and y lie
// along the ground and h is up, in 1/32 of a track unit; angles are 65536 to a turn.
struct TruckPose {
    std::int16_t x = 0, y = 0, h = 0;
    std::uint16_t facing = 0;             // 0 = along +x, rising towards +y
    std::int16_t pitch = 0, roll = 0;     // nose up, left side down
    std::int16_t ground = 0;              // the ground's height under it
};

// The first of the arcade trucks' 32 shadows, one for each direction: a FrameSprite's id.
inline constexpr std::uint16_t kTruckShadows = 0x434d;

// One sprite of the foreground, for HD scenes: what the game drew, where, and for a truck
// the pose it was drawn from. `next` is the pose it has `period` frames after this one was
// first shown, known ahead because the game draws a picture before showing it.
struct FrameSprite {
    std::uint16_t id = 0;        // which picture
    std::uint8_t flags = 0;      // the game's draw flags: bits 4-6 the truck's colour
    std::uint8_t depth = 0;      // higher is nearer
    std::int16_t x = 0, y = 0;   // where the game places it
    std::int16_t left = 0, top = 0, width = 0, height = 0;  // its picture's box on the screen
    bool posed = false, has_next = false;
    bool gone = false;  // of the picture before this one, which is still being painted over
    bool truck = false; // a truck, whatever its id: from a machine without the arcade's pictures
    TruckPose pose, next;
    // Which of a truck's pixels the game shows, and where it hides it behind its walls, when the
    // machine can tell: 24 rows of 24, from 4 to the left of the picture's box and 4 above it.
    std::array<std::uint32_t, 24> shown{}, hidden{};
};

// What the lap board of an arcade race says, for HD scenes to draw it themselves.
struct RaceBoard {
    std::uint8_t laps[4] = {}, nitro[4] = {};  // red, yellow, blue, grey; laps completed
    std::uint8_t clock[3] = {};                // tenths, seconds, tens of seconds; 10: a blank
    bool operator==(const RaceBoard&) const = default;
};

// The machine's output for one frame, exactly as the hardware composes it. The arcade
// board: 10-bit pens (background d0-d5, VRAM foreground d6-d9) into a 1024-entry palette,
// 320x240. A machine that makes colours directly (the SNES, 256x224) fills `xrgb` instead,
// sets `direct` and its own size, which is at most 320x240; or 427x240 for the arcade on a
// widescreen custom track, whose pens stay the game's 320x240.
struct FrameBuffer {
    static constexpr int kWidth = timing::kScreenWidth;
    static constexpr int kHeight = timing::kScreenHeight;
    std::array<std::uint16_t, kWidth * kHeight> pens{};
    std::array<std::uint32_t, 1024> palette{};  // 0x00RRGGBB
    int width = kWidth, height = kHeight;
    bool direct = false;
    std::vector<std::uint32_t> xrgb;  // width x height, 0x00RRGGBB, when direct
    // A pixel's width over its height on the original screen: 1 for the arcade monitor,
    // 8/7 for the SNES on a TV.
    float pixel_aspect = 1.0f;
    // The background tile layout, filled only while the machine is asked to record it
    // (Machine::record_tiles): the spans of line y are spans[span_line[y] .. span_line[y+1]).
    // A pixel shows its tile when its pen's foreground bits (d6-d9) are 0.
    std::shared_ptr<const TileSet> tiles;
    std::vector<TileSpan> spans;
    std::array<std::uint32_t, kHeight + 1> span_line{};
    bool has_spans = false;
    // A direct-colour machine's tiles, pixel by pixel, while recording; else null.
    std::shared_ptr<const PixelTiles> pixel_tiles;
    // The sprites of the foreground, also filled only while recording, on machines that can
    // tell (the arcade): in drawing order, and for each pixel 1 + the index of the last one
    // with ink there, or 0. Frames since these were first shown, of how many they last.
    std::vector<FrameSprite> sprites;
    std::vector<std::uint8_t> sprite_at;
    int sprite_age = 0, sprite_period = 1;
    bool has_sprites = false;
    RaceBoard board;  // with them
    // The HD scene to show, from a machine that knows which track is up (0: find it by the
    // background's tiles). Its sprites then come with `pens`, `palette` and `sprite_at` for
    // the whole picture, which is direct: a pen of 64 or more is the game's own, kept in front.
    std::uint64_t scene = 0;
    // With a scene wider than `pens` holds (a widescreen custom track's), its pens: width x height.
    std::vector<std::uint16_t> scene_pens;
    int board_x = -1, board_y = -1;  // and its lap board's corner, if the arcade's is in it
    // How bright the machine shows its screen now, 0-1, on a machine that fades it itself
    // (the SNES), for the scene to fade with it; -1 to go by the palette.
    float light = -1.0f;
};

// Palette RAM byte -> colour. MAME: palette_device::BGR_233 (R = bits 0-2, G = 3-5, B = 6-7).
std::uint32_t bgr233_to_xrgb(std::uint8_t v);

class Machine {
public:
    virtual ~Machine() = default;
    virtual const char* name() const = 0;
    virtual void run_frame(const MachineInputs& in) = 0;
    virtual const FrameBuffer& frame() const = 0;
    virtual std::uint64_t frame_number() const = 0;

    // Non-volatile memory (EEPROM, battery RAM) kept in the user's data folder.
    // save_nvram only writes when something changed since the last save.
    virtual void load_nvram(const std::filesystem::path& /*dir*/) {}
    virtual bool save_nvram(const std::filesystem::path& /*dir*/) { return true; }  // false: tried, and will be again

    // Audio produced so far, float at kAudioRate, appended to `out`: mono, or interleaved
    // left and right when audio_channels() is 2.
    static constexpr int kAudioRate = 48000;
    virtual void drain_audio(std::vector<float>& /*out*/) {}
    virtual int audio_channels() const { return 1; }
    // Music and effects volumes of their own (linear, 1 = as the game mixes them). Settings,
    // not part of save states. splits_sound(): the machine can tell the two apart.
    virtual bool splits_sound() const { return false; }
    virtual void set_sound_mix(float /*music*/, float /*effects*/) {}

    // Timing: frames last frame_ticks() of a clock_hz() clock (the arcade board's by default).
    virtual std::int64_t clock_hz() const { return timing::kVideoXtalHz; }
    virtual std::int64_t frame_ticks() const { return timing::kFrameXtalTicks; }
    double frame_rate_hz() const { return double(clock_hz()) / double(frame_ticks()); }
    // HD tile packs: record each frame's background tile layout in the frame (false: don't,
    // the default, and spare the work). Machines without a tile layer ignore it.
    virtual void record_tiles(bool /*on*/) {}
    // How many players the machine takes.
    virtual int players() const { return 3; }

    // Save states: the whole machine at a frame boundary. load_state returns false, and
    // changes nothing, when the data isn't a state of this machine and build.
    virtual bool save_state(std::vector<std::uint8_t>& /*out*/) { return false; }
    virtual bool load_state(const std::uint8_t* /*data*/, std::size_t /*size*/) { return false; }
    // For a saved game the player loads, which shouldn't take back records and settings made
    // since: load_state, then the machine's own non-volatile memory as it was before it, where
    // the game in the state can carry on with that. Rewind, run-ahead and netplay need
    // everything as it was, so they use load_state.
    enum class SlotLoad {
        Refused,       // as load_state: nothing changed
        RecordsKept,   // loaded, and no records were lost
        StateRecords,  // loaded, but the records had to be the state's too: the game in it was
                       // writing them, or has players in it whose places other players now hold
    };
    virtual SlotLoad load_state_keeping_records(const std::uint8_t* data, std::size_t size) {
        return load_state(data, size) ? SlotLoad::RecordsKept : SlotLoad::Refused;  // a machine that keeps none
    }
    // A hash of the game's working RAM, for netplay to check both sides hold the same game.
    // RAM only: sound filters and the like may round differently between compilers.
    virtual std::uint64_t sync_hash() const { return 0; }
};

} // namespace offroad
