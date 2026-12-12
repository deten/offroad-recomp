#pragma once
#include <filesystem>
#include <string>

namespace offroad {

enum class ScaleMode { Integer, Fit, Stretch };
// Nearest: hard pixels. Sharp: pixels scaled up whole first, then smoothed only at their
// edges, so any size stays crisp without uneven pixels. Smooth: plain bilinear.
enum class FilterMode { Nearest, Sharp, Smooth };
enum class SteerMode { Stick, Gyro, Trackpad };

const char* scale_mode_name(ScaleMode m);
const char* filter_mode_name(FilterMode m);
const char* steer_mode_name(SteerMode m);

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
    bool neutral_colour() const { return brightness == 0 && contrast == 100 && saturation == 100; }

    // The built-in, read-only "Original View" profile: what the arcade showed.
    static PresentSettings original() { return {}; }
};

struct Settings {
    std::string romset;                 // remembered romset path (UTF-8)
    std::string game_version;           // MAME set id to play when several are found ("" = automatic)
    bool original_view = false;         // which profile is active (remembered across sessions)
    bool fullscreen = false;
    bool vsync = true;
    double speed_percent = 100.0;       // game speed; anything but 100 is "Casual" for achievements
    bool show_hud = false;

    PresentSettings enhanced{ScaleMode::Fit, FilterMode::Sharp, 35, false};
    int ui_scale = 100;                 // menus and text, 75..200 percent
    bool control_hints = true;          // a bar naming the keys or buttons for the screen you are on
    bool pause_unfocused = true;        // open the pause menu when the window loses focus (Steam overlay, alt-tab)

    SteerMode steer_mode = SteerMode::Stick;
    int steer_sensitivity = 100;        // percent
    bool steer_invert = false;

    int volume = 80;                    // 0..100; 0 = muted

    // Run the game's code recompiled to native code (compiled on this machine at start),
    // or on the interpreter only. Same game either way; only the speed differs.
    bool recompile = true;

    int rumble = 75;                    // controller rumble strength, percent; 0 = off
    bool rewind = true;                 // hold R or the left trigger to go back in time
    int run_ahead = 0;                  // frames run ahead of the shown picture to cut input lag (0..2)
};

bool load_settings(const std::filesystem::path& file, Settings* s);
bool save_settings(const std::filesystem::path& file, const Settings& s);

} // namespace offroad
