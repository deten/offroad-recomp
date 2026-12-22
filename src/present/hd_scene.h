#pragma once
#include <SDL3/SDL.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "machine/machine.h"
#include "present/hd_board.h"
#include "present/hd_screen.h"

namespace offroad {

// HD scenes: a track drawn as one picture of any size, with 3D trucks driving in it.
//
// The game is untouched: it still draws its original frame, and the presenter swaps that for
// a scene when a pack has one for the view on screen. Trucks are drawn from the position and
// angles the game's own physics holds, so they turn, pitch and roll freely where the
// original picks from a set of pictures. The lap board and the track's name are drawn anew,
// too (hd_board.h). Other text and everything else the game draws in front stays as the game
// draws it.
//
// A pack keeps its scenes in folders under `scenes`, each with a scene.txt of "name = value"
// lines ('#' starts a comment); file names are relative to the scene's folder, and stay inside
// the pack's:
//   view       = which screen this is: 16 hex digits, a hash of the background's tiles
//   background = background.png   the whole screen, 4:3, as large as you like (4K: 3840x2880)
//   depth      = depth.png        what stands in front of a truck. Same view, any size: red and
//                                 green hold the height of what each pixel shows, in track
//                                 units (red*256 + green = (height + 128) * 256), and blue how
//                                 much sun falls on it (0-255)
//   truck      = truck.obj        a Wavefront model with its .mtl: +x forward, +z up, 1 unit =
//                                 1 track unit, wheels resting on z = 0. Objects named wheel*
//                                 turn. A material whose name starts with "team" is tinted in
//                                 the truck's colour; in a map_Kd picture the clear parts are,
//                                 and the solid ones keep their own.
//   money, nitro = .obj           the pickups, standing on z = 0: they turn on the spot
//   puff       = puff.png         a row of square pictures of a puff, for dust, smoke and spray
//   team_red, team_yellow, team_blue, team_grey, dust, smoke, splash, flag = r g b (0-1, linear)
//   sun        = x y z            towards the sun (x right, y up the screen, z up)
//   sun_light, sky_light, bounce_light = r g b, exposure, saturation: how trucks are lit
//   bottom     = the line of the game's screen that shows the track's point 0, 0 at height 0:
//                241 unless given; Blaster has 242 and Cliffhanger 209
//   camera     = arcade (unless given), nes or snes: the game's screen and how it shows the track.
//                The NES's is 256x240, its pixels 8/7 wide, and looks straight up the track
//                at 45 degrees: x across, y up the screen and height up it alike; bottom 271.
//                The SNES's is 256x224, its pixels 8/7 wide: the arcade's view of the same
//                track, 103/128 as wide, heights half a pixel each; bottom 205, left -58
//   left       = the column of the game's screen that shows x = 0 at y = 0 (with `bottom`)
//   x_scale, y_scale = the game's pixels across for a unit of x, and up the screen for a unit
//                of y (the SNES's tracks differ a little: 101-104 and 67-71 of 128)
//   settle     = how much lower than the height the game gives the trucks are drawn: 1.2
//                unless given, as the arcade's pictures sit a little into the ground
//   light      = the palette's brightness (palette_light()) when the screen is fully lit, for fades
class HdScenes {
public:
    HdScenes();
    ~HdScenes();
    HdScenes(const HdScenes&) = delete;
    HdScenes& operator=(const HdScenes&) = delete;

    // Finds the scenes in a pack's folder; their pictures load when first seen. Returns how many.
    int load(const std::filesystem::path& pack);
    void clear();
    // Lets go of every texture; they are made again as they are drawn, with this renderer. For
    // when the graphics device is reset, or (nullptr, then the new one) replaced.
    void remake(SDL_Renderer* r);
    bool empty() const { return entries_.empty() && screens_.empty(); }
    // Waits for the scene of this view to load, for tests and screenshots.
    bool wait(std::uint64_t view);
    // Loads the scenes of these views (0: none) in the background, so each is ready by the
    // time it comes on screen; a scene loaded ahead that none of them names is let go. Call it
    // as often as the views may change: it starts each load once.
    void expect(const std::array<std::uint64_t, 3>& views);
    // Whether this view's scene is loaded and ready to draw.
    bool ready(std::uint64_t view);
    std::size_t tracks() const { return entries_.size(); }

    // A scene no pack has a picture of, made on a thread of its own: `draw` gives the picture,
    // in the arcade's camera on a screen `width` wide and 240 high; the trucks, the pickups and
    // their colours are those of the pack's scene of view `like`. It takes the place of the one
    // made before, and stays until the pack is let go. False when the pack has no `like`. It
    // never waits, also when the one before is still being made: that one ends by itself.
    struct Made {
        int width = 320;
        Picture back;                      // the picture, as large as you like
        int dw = 0, dh = 0;
        std::vector<float> height;         // dw x dh: what each pixel shows, in track units
        std::vector<std::uint8_t> sunlit;  // dw x dh: how much sun falls there, 0-255
        // Turns true when the picture is no longer wanted: `draw` may then give up (return false).
        const std::atomic<bool>* stop = nullptr;
    };
    bool make(std::uint64_t view, std::uint64_t like, std::function<bool(Made&)> draw);
    // Whether there is a scene of this view, or one is being made.
    bool has(std::uint64_t view) const;
    std::size_t screens() const { return screens_.size(); }
    void wait_screens() { screens_.wait(); }

    struct Frame {
        const std::uint16_t* pens = nullptr;  // width x height
        int width = 320, height = 240;        // the game's screen: the scene's camera must match
        const std::uint32_t* palette = nullptr;
        const std::vector<FrameSprite>* sprites = nullptr;
        const std::uint8_t* sprite_at = nullptr;
        int age = 0, period = 1;
        std::uint64_t view = 0;     // view_hash()
        std::uint64_t serial = 0;   // changes with every frame
        const RaceBoard* board = nullptr;  // null: the lap board stays the game's own
        const BoardPlace* board_at = nullptr;  // a custom track's: where its board is
        float light = -1.0f;  // the machine's own fade (FrameBuffer::light); -1: none
    };
    // Draws the frame into dst. False when there is no scene for it (yet): nothing is drawn.
    // adjust: the colour settings as a table of 262,144 colours (6 bits a channel), or null;
    // adjust_key changes when it does.
    bool draw(SDL_Renderer* r, const Frame& f, const SDL_FRect& dst, const std::uint32_t* adjust, std::uint64_t adjust_key);

private:
    struct Scene;
    struct Entry {
        std::uint64_t view = 0;
        std::filesystem::path dir;
        std::future<std::shared_ptr<Scene>> loading;
        std::shared_ptr<Scene> scene;  // once loaded, while it is on screen or expected
        bool failed = false;
        bool made = false;  // by make(): kept once loaded
        std::shared_ptr<std::atomic<bool>> stop;  // see Made::stop
    };
    void start(Entry& e);
    static bool collect(Entry& e);  // takes a finished load: true when the scene is there
    void reap();  // forgets the pictures let go of that have ended
    class Crew;
    struct Thing;
    struct Layer;
    struct Spin {  // how far a truck's wheels have turned
        float angle = 0, x = 0, y = 0;
        bool known = false;
    };
    Scene* scene_for(std::uint64_t view);
    void keep_left_sprites(const Frame& f);
    std::vector<std::uint8_t> find_fresh_ink(const Frame& f, bool arcade);
    void release_textures();
    template <typename Tune> void make_board(SDL_Renderer* r, const RaceBoard& b, float k, std::uint64_t key, const Tune& tune);

    HdScreens screens_;  // the folders that hold a screen: see hd_screen.h
    std::filesystem::path pack_;
    std::vector<Entry> entries_;
    std::vector<std::future<std::shared_ptr<Scene>>> retired_;  // made for nothing, not yet ended
    std::shared_ptr<Scene> scene_;
    std::uint64_t scene_view_ = 0;

    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* back_ = nullptr;
    int back_level_ = -1;
    const Scene* back_scene_ = nullptr;
    std::uint64_t back_key_ = 0;
    SDL_Texture* puff_ = nullptr;
    SDL_Texture* text_ = nullptr;
    bool has_text_ = false;
    SDL_Rect text_at_{};               // where it goes, in the game's pixels
    std::vector<std::uint32_t> ink_;   // what it was made from
    // The lap board and the track's name: which are on the screen, and their pictures, made
    // for one size and one set of colours.
    BoardFinder found_;
    SDL_Texture* board_tex_ = nullptr;
    SDL_Texture* name_tex_ = nullptr;
    Picture board_blank_;
    RaceBoard board_says_;
    int name_of_ = -1;
    float board_k_ = 0;
    std::uint64_t board_key_ = 0;
    std::unique_ptr<Crew> crew_;                  // the threads that draw
    std::vector<std::unique_ptr<Thing>> things_;  // what they draw
    std::vector<Layer> layers_;
    std::size_t shadows_ = 0;  // so many of the layers are shadows, which come first
    std::uint64_t drawn_serial_ = 0, drawn_key_ = 0;
    int drawn_w_ = 0, drawn_h_ = 0;
    std::array<Spin, 8> spin_;
    std::map<int, float> lean_;  // how far each flag bends now, by where it stands
    float fade_ = 1.0f;

    // The sprites of the frame drawn last, with those the game left on the screen, and whose
    // each pixel was.
    std::vector<FrameSprite> sprites_;
    std::vector<std::uint8_t> owner_;
    std::vector<std::uint16_t> pens_;
    std::uint64_t sprites_view_ = 0;

    // The ink no sprite has: which, and since when (a frame's serial; 0: before this view).
    std::vector<std::uint8_t> loose_ink_;
    std::vector<std::uint64_t> loose_since_;
    std::uint64_t loose_view_ = 0, loose_serial_ = 0;
};

// Which screen a frame shows: a hash of its background tiles, whatever ROM they come from.
std::uint64_t view_hash(const TileSet& tiles, const std::vector<TileSpan>& spans);
// The view whose scene shows this one: itself, but for the tracks of the arcade's revision 3
// whose ground is shaded a little differently from revision 4's.
std::uint64_t scene_view(std::uint64_t view);
// The scene view of an arcade track (E045's layout, 0-7 or 8-15 for the other way round,
// which shows the same picture), for revisions 4 and 3 or the Track-Pak; 0 for no layout.
std::uint64_t track_view(int layout, bool track_pak = false);
// How bright the background is in this palette, 0-255.
float palette_light(const std::uint16_t* pens, const std::uint32_t* palette, int count = 320 * 240);

} // namespace offroad
