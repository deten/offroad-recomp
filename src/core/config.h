#pragma once
#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace offroad {

enum class ScaleMode { Integer, Fit, Stretch };
// Nearest: hard pixels. Sharp: pixels scaled up whole first, then smoothed only at their
// edges, so any size stays crisp without uneven pixels. Smooth: plain bilinear.
enum class FilterMode { Nearest, Sharp, Smooth };
enum class SteerMode { Stick, Gyro, Trackpad };
// Colour-blind filters: shift the colours a type of colour blindness confuses toward ones it
// can tell apart. Protan (red-weak), Deutan (green-weak), Tritan (blue-weak).
enum class ColourFilter { None, Protan, Deutan, Tritan };

const char* scale_mode_name(ScaleMode m);
const char* filter_mode_name(FilterMode m);
const char* steer_mode_name(SteerMode m);
const char* colour_filter_name(ColourFilter m);

// Game controls that can be rebound. The keyboard has Left to Rewind (F1 stays the view key);
// controllers have Gas to View (they steer with the stick and D-pad). The menus' own keys and
// buttons (Enter, Esc, Backspace, arrows, Start) never change, so a binding can't lock anyone out.
enum class Bind { Left, Right, Gas, Nitro, Coin, Rewind, View, Count };
constexpr int kBindCount = int(Bind::Count);
const char* bind_id(Bind b);     // "left", "gas"...: the settings file's key names
const char* bind_title(Bind b);  // "Steer Left", "Gas"...: for menus
inline bool bind_on_keyboard(Bind b) { return b != Bind::View; }
inline bool bind_on_pad(Bind b) { return b != Bind::Left && b != Bind::Right; }
// Keyboard: SDL key names, comma-separated ("Up,Z"). Controller: one SDL button or trigger name
// ("a", "righttrigger"); "" is unbound.
std::array<std::string, kBindCount> default_keys();
std::array<std::string, kBindCount> default_pad_buttons();

// A steering wheel's own controls (wheel.h). "auto" is what the game knows of the wheel, "" is none.
enum class WheelBind { Steer, Gas, Nitro, Coin, Rewind, View, Confirm, Back, Menu, Count };
constexpr int kWheelBindCount = int(WheelBind::Count);
const char* wheel_bind_id(WheelBind b);
const char* wheel_bind_title(WheelBind b);
std::array<std::string, kWheelBindCount> default_wheel();

// How the original 320x240 frame is turned into what's on screen.
// Presentation only: nothing here can change the game.
struct PresentSettings {
    ScaleMode scale = ScaleMode::Integer;
    FilterMode filter = FilterMode::Nearest;
    int scanlines = 0;          // 0..100 strength
    bool frame_blend = false;   // blend the last two emulated frames (smoother on 60 Hz, ~1 frame latency)
    bool crt = false;           // CRT look: aperture-grille mask, with soft scanlines of the strength above
    int brightness = 0;         // -50..50
    int contrast = 100;         // 50..150 percent
    int saturation = 100;       // 0..200 percent
    int gamma = 100;            // 50..200 percent of the game's own curve; higher lightens the mid-tones
    ColourFilter colour_filter = ColourFilter::None;  // set from Settings in both views, never by a profile
    bool blur_border = false;   // fill the bars beside the picture with a dim blur of it, not black
    bool hd_tiles = false;      // draw the background with the HD tile pack, when one is loaded
    bool shader = false;        // draw the picture through the slang shader, when one is loaded
    bool neutral_colour() const {
        return brightness == 0 && contrast == 100 && saturation == 100 && gamma == 100 &&
               colour_filter == ColourFilter::None;
    }

    // The built-in, read-only "Original View" profile: what the arcade showed.
    static PresentSettings original() { return {}; }
};

// How often a picture is drawn. Screen: the display's refresh rate (with vsync that is
// what vsync gives anyway). Game: the arcade's 65.96 Hz, a new game frame every time:
// best with VRR, and the least work. Off: as fast as possible (capped at 500).
enum class FrameLimit { Screen, Game, Off };
// Cabinet: the amp and speaker's roll-off of the 8-bit DACs' hiss. Clean: the DACs as they are.
enum class SoundCharacter { Clean, Cabinet };
const char* frame_limit_name(FrameLimit m);
const char* sound_character_name(SoundCharacter m);

struct Settings {
    std::string romset;                 // remembered romset path (UTF-8)
    std::string game_version;           // MAME set id to play when several are found ("" = automatic)
    std::string snes_file;              // remembered SNES cartridge dump (UTF-8), for the SNES version
    std::string nes_file;               // remembered NES cartridge dump (UTF-8), for the NES version
    bool original_view = false;         // which profile is active (remembered across sessions)
    bool fullscreen = false;
    bool vsync = true;
    FrameLimit frame_limit = FrameLimit::Screen;
    double speed_percent = 100.0;       // game speed; anything but 100 is "Casual" for achievements
    bool show_hud = false;

    PresentSettings enhanced{ScaleMode::Fit, FilterMode::Sharp, 35, false};
    int ui_scale = 100;                 // menus and text, 75..200 percent
    bool control_hints = true;          // a bar naming the keys or buttons for the screen you are on
    // An aid, not a look: it stays on in Original View too.
    ColourFilter colour_filter = ColourFilter::None;
    bool pause_unfocused = true;        // open the pause menu when the window loses focus (Steam overlay, alt-tab)

    SteerMode steer_mode = SteerMode::Stick;
    int steer_sensitivity = 100;        // percent
    bool steer_invert = false;
    std::array<std::string, kBindCount> keys = default_keys();
    std::array<std::string, kBindCount> pad_buttons = default_pad_buttons();
    std::array<std::string, kWheelBindCount> wheel = default_wheel();
    int wheel_lock = 20;                // percent of the wheel's travel, each way, that is full steering
    bool wheel_free_spin = false;       // steer by how far it spins, as the cabinet's wheel, not by where it is
    int wheel_force = 50;               // force feedback, percent; 0 leaves the wheel to itself
    int wheel_player = 0;               // whose truck it drives, from 0

    int volume = 80;                    // 0..100; 0 = muted
    int music_volume = 100;             // 0..100, under the volume above
    int effects_volume = 100;
    SoundCharacter sound = SoundCharacter::Clean;
    bool stereo_wide = false;           // mono-safe widening: left and right still sum to the original
    int audio_latency = 1;              // 0 low (40 ms), 1 normal (60 ms), 2 safe (100 ms)
    std::string audio_device;           // output device name; "" = the system default
    // HD tile pack: a folder in {data}/hd-packs ("" = none). Drawn in the enhanced view only.
    std::string hd_pack;
    // The HD art from inside the game (hd_art.h): the set last offered ("" never), and
    // whether a download the player asked for is still going, to carry on at the next start.
    std::string hd_art_offered;
    bool hd_art_fetching = false;
    // Slang shader: a preset in {data}/shaders, as a path from there with '/' ("" = none).
    // Drawn in the enhanced view only.
    std::string shader;
    // RetroAchievements (casual, SNES version): on from the next start. The sign-in itself is
    // kept by the library in {data}/retroachievements.json (a token, never the password).
    bool retroachievements = false;

    // Online play: the port to host on, the address last joined, and the input delay a host
    // asks for (frames before a press takes effect, which hides the network's lag).
    int net_port = 47800;
    std::string net_address;
    int net_delay = 2;

    // Mods switched on, by folder name in {data}/mods, "|" between them.
    std::string mods;

    // Run the game's code recompiled to native code (compiled on this machine at start),
    // or on the interpreter only. Same game either way; only the speed differs.
    bool recompile = true;

    int rumble = 75;                    // controller rumble strength, percent; 0 = off
    bool rewind = true;                 // hold R or the left trigger to go back in time
    int run_ahead = 0;                  // frames run ahead of the shown picture to cut input lag (0..2)
    bool trial_ghost = true;            // Time Trial: race the ghost of your best run
};

bool load_settings(const std::filesystem::path& file, Settings* s);
bool save_settings(const std::filesystem::path& file, const Settings& s);
// What a report of a problem needs to know of them, in lines for the log: no file names or
// addresses, as the log gets sent around.
std::vector<std::string> settings_summary(const Settings& s);

} // namespace offroad
