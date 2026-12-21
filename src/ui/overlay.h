#pragma once
#include <SDL3/SDL.h>

#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/config.h"
#include "input/input.h"
#include "input/pad_keys.h"
#include "input/touch_controls.h"
#include "ui/symbols.h"

namespace offroad {

struct HudStats {
    double display_fps = 0;
    double sim_fps = 0;
    double speed_percent = 100;
    unsigned long long frame = 0;
    bool vsync = true;
    bool original_view = false;
    const PresentSettings* active = nullptr;
    SteerMode steer = SteerMode::Stick;
    const char* machine = "";
    const char* cpu = "";
    const char* game = "";
};

struct MenuLine {
    std::string label;
    std::string value;     // shown as "< value >" when the line can be changed with left/right
    bool adjustable = false;
    bool enabled = true;
    bool info = false;     // a line to read, not to select: drawn normally, skipped by the cursor
    std::string help;      // the main menu: a sentence on what the line does
    float level = -1;      // 0-1 for a setting with a range (drawn as a meter); -1 none
    std::string icon;      // the main menu: a character before the label
};

// One of the main menu's meters: a setting at a glance.
struct BoardMeter {
    std::string name, value;
    float level = 0;  // 0-1
};

// What the main menu shows: its own lines, or a page opened from it.
struct BoardView {
    std::string crumb;    // the page's name; empty on the main menu itself
    std::string version;  // "ARCADE", "SNES" or "NES"
    int look = 0;         // whose colours: 0 the arcade's, 1 the SNES's, 2 the NES's
    std::vector<MenuLine> lines;
    int selected = 0;
    std::string help;     // along the kerb line when the selected line has none
    std::vector<BoardMeter> glance;
    std::vector<std::pair<std::string, std::string>> legend;  // a key or button (its symbol), and what it does
    std::string corner;   // small, bottom right
};

// The track builder's frame: everything round the track's picture.
struct EditorView {
    std::string name;
    bool changed = false;  // since it was saved
    std::vector<std::string> pieces;
    int piece = 0;
    std::string heading;  // what the settings below are of
    struct Row {
        std::string label, value;
        bool words = false, typing = false;
    };
    std::vector<Row> rows;
    int row = -1;  // the one the controller is on
    bool can_undo = false, can_redo = false;
    bool ready = false;       // it can be raced
    std::string state;        // "Lap 114", on the sticker beside the name
    std::string line;         // along the kerb
    bool line_bad = false;    // a problem
    std::vector<std::pair<std::string, std::string>> legend;
    std::string corner;
    SDL_FPoint pointer{-1, -1};  // the mouse, in window pixels
    int key = -1;                // the keyboard on the screen: the key picked; -1: not shown
    std::string typing, typing_what;  // the words so far, and what they are
    int typing_most = 0;         // how many letters they can have
};
// Something in that frame to press.
struct EditorHit {
    enum Kind { None, Piece, Row, Less, More, Undo, Redo, Save, Menu, Drive, Key } kind = None;
    int index = 0;
    SDL_FRect area{};
};

// Text overlays drawn on top of the game, at window resolution.
// Uses SDL's built-in 8x8 debug font, scaled to at least 24 px at 1080p (the Steam Deck and
// Steam Machine guidance) times the Menu Size setting. Any text can hold the symbols of keys
// and controller buttons (symbols.h), drawn at the size they are shown.
class Overlay {
public:
    explicit Overlay(SDL_Renderer* r) : r_(r) {}
    ~Overlay();
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;

    // Short "ORIGINAL" / "ENHANCED" tag after the view is switched.
    void view_tag(bool original, double seconds_since_toggle);
    void hud(const HudStats& s);
    void controller_test(const std::vector<PadInfo>& pads, SteerMode mode, const std::vector<std::string>& wheels);
    void message_screen(const std::string& title, const std::vector<std::string>& lines);
    // A centred menu. Returns each line's rectangle in render coordinates, for the mouse.
    std::vector<SDL_FRect> menu(const std::string& title, const std::vector<MenuLine>& lines, int selected,
                                const std::string& footer);
    // The main menu ("Pit Board"): slanted bars down the left, the game's attract mode in a
    // TV at the top right, meters under it, a kerb stripe with a line of help, and the keys
    // along the bottom. Drawn on a 1280x720 canvas scaled to the window. board_back draws
    // the background and the TV and returns where the game's picture goes (window pixels);
    // board draws the rest over it and returns each line's area for the mouse (empty for
    // lines not drawn as a bar).
    SDL_FRect board_back(int look);
    std::vector<SDL_FRect> board(const BoardView& v);
    // The track builder: editor_back draws the background and returns where the picture goes,
    // editor the rest over it, and returns what can be pressed.
    SDL_FRect editor_back(float aspect);
    std::vector<EditorHit> editor(const EditorView& v);
    // A few words on a dark plate, its middle at x, kept inside `in` (window pixels).
    void tag(float x, float y, const std::string& s, SDL_Color c, const SDL_FRect& in);
    // A one-line bar of control hints along the bottom (or top) edge; returns its height.
    float hint_bar(const std::string& hints, float alpha, bool top = false);
    // The touch screen's controls, faint until pressed. `coin`: what its coin button says.
    void touch_controls(const TouchLayout& t, const char* coin);
    // A short message near the bottom that fades out.
    // Longer messages stay longer.
    void toast(const std::string& msg, double seconds_since);
    // The keyboard on the screen: returns each key's area for the mouse. `count`: how much of
    // the room is used, or empty.
    std::vector<SDL_FRect> keyboard(const std::vector<PadKey>& keys, int key, const std::string& typing, const std::string& what,
                                    const std::string& count, SDL_FPoint pointer);
    // Every picture kept for drawing text is gone with the graphics device: draw them again.
    void forget_textures();
    void set_renderer(SDL_Renderer* r) { forget_textures(); r_ = r; }
    void set_ui_scale(float k) { ui_scale_ = k; }

private:
    float text_scale() const;
    void text(float x, float y, const std::string& s, SDL_Color c = {255, 255, 255, 255});
    void panel(float x, float y, float w, float h, Uint8 alpha = 200);
    // A disc, or with `inner` a ring, with a soft edge.
    void disc(float x, float y, float r, float inner, SDL_Color c);
    // The board's canvas: 1280x720 units, scaled by s and centred in the window.
    // A window taller than 16:9 makes the canvas taller (ex): the content moves down by dy and
    // the list reaches further; the kerb and the keys stay at the bottom.
    struct Canvas { float x = 0, y = 0, s = 1, ex = 0, dy = 0; } cv_;
    // The Menu Size setting on the board, where the list and the TV share the window: `size`
    // times the letters, `split` where the list ends, `tv` times the TV.
    struct BoardSize { float size = 1, split = 700, tv = 1; };
    BoardSize board_size() const;
    void begin_canvas();
    SDL_FPoint at(float x, float y) const { return {cv_.x + x * cv_.s, cv_.y + y * cv_.s}; }
    SDL_FRect area(float x, float y, float w, float h) const { return {cv_.x + x * cv_.s, cv_.y + y * cv_.s, w * cv_.s, h * cv_.s}; }
    // Four corners (canvas units, clockwise from the top left), filled.
    void quad(const SDL_FPoint (&p)[4], SDL_Color c, SDL_Color c2 = {0, 0, 0, 0});
    void box(float x, float y, float w, float h, SDL_Color c);
    // A bar with its right end slanted back by `cut`.
    void slant(float x, float y, float w, float h, float cut, SDL_Color c);
    // Text from the 8x8 font, `h` units tall, leaning right by skew * h, thickened when bold.
    void big(float x, float y, float h, const std::string& s, SDL_Color c, float skew = 0.22f, bool bold = true);
    void kerb(float ex, const std::string& line, SDL_Color c);
    void legend_strip(float ex, const std::vector<std::pair<std::string, std::string>>& legend, const std::string& corner);
    void sticker(float x, float y, const std::string& s, SDL_Color bg, SDL_Color fg);
    void meter(float x, float y, float w, float level);
    SDL_Texture* glyphs(const std::string& s);
    // A symbol with letters `h` window pixels tall beside it, whose top left is x, y. Returns
    // how far along the next letter goes.
    float draw_symbol_at(float x, float y, float h, const std::string& name, Uint8 alpha);
    SDL_Texture* cached(const std::string& key);
    void keep(const std::string& key, SDL_Texture* t);
    std::unordered_map<std::string, SDL_Texture*> glyph_cache_;
    int board_scroll_ = 0;
    std::string board_crumb_;

    SDL_Renderer* r_;
    float ui_scale_ = 1.0f;
    float fit_scale_ = 0;  // while drawing a menu that had to shrink to fit: its text scale
};

} // namespace offroad
