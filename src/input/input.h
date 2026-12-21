#pragma once
#include <array>
#include <SDL3/SDL.h>

#include <optional>
#include <string>
#include <vector>

#include "core/config.h"
#include "input/bindings.h"
#include "input/step_repeat.h"
#include "input/wheel.h"
#include "machine/machine.h"

namespace offroad {

enum class Action {
    ToggleView,          // F1 / left shoulder (L1, LB, L): Original View <-> Enhanced
    ToggleHud,           // F2
    ToggleControllerTest,// F3
    CycleSteerMode,      // F4 / right shoulder (only while the controller test is open)
    CycleScale,          // F5
    CycleScanlines,      // F6
    ToggleBlend,         // F7
    ToggleVsync,         // F8
    CycleSpeed,          // F9
    CycleVolume,         // F10
    ToggleFullscreen,    // F11 / Alt+Enter
    Confirm,             // Enter / south button
    Menu,                // Esc / Start: open or close the pause menu
    Back,                // Backspace / east button
    SystemBack,          // Android's back: a page back in the menus, the pause menu in the game
    Up, Down, Left, Right,  // arrow keys / D-pad (menus only; the game reads its own controls)
};

// A seat whose controller was unplugged, or that never had one, has no `pad`.
struct PadInfo {
    SDL_Gamepad* pad = nullptr;
    SDL_GUID guid{};
    bool left = false;  // it was unplugged: the seat is kept for it
    SDL_JoystickID id = 0;
    int axes_logged = 0;  // which stick and trigger directions have been logged
    std::string name;
    std::string type;
    bool via_steam_input = false;   // Steam's virtual pad: no gyro/trackpad data reaches us
    bool has_gyro = false;
    bool has_accel = false;
    int touchpads = 0;

    float gyro[3] = {0, 0, 0};      // rad/s: pitch, yaw, roll
    float accel[3] = {0, 0, 0};     // m/s^2
    struct Finger { bool down = false; float x = 0, y = 0, pressure = 0; };
    Finger fingers[2][2];           // [touchpad][finger]

    // Motion waiting to be turned into dial counts
    Uint64 last_gyro_ts = 0;
    double pending_roll = 0.0;      // radians
    double pending_touch_dx = 0.0;  // fraction of pad width
    bool touch_tracking = false;
    float touch_last_x = 0.0f;
    double share_roll = 0.0, share_touch = 0.0;  // per-emulated-frame portions
    bool view_trigger_down = false; // the view action bound to a trigger: act once per pull
};

class Input {
public:
    Input();
    ~Input();

    void configure(const Settings& s);
    void handle_event(const SDL_Event& e, std::vector<Action>* actions);

    // Spread motion collected since the last display frame across the `n`
    // emulated frames about to run, then call sample_frame() n times.
    void begin_frames(int n);
    // Forgets that motion: what the player did while the game stood still doesn't steer it.
    void drop_motion();
    MachineInputs sample_frame();
    // Scripted checks hold keys as a player would; they count as held with the real ones.
    void script_key(SDL_Scancode sc, bool held) { if (sc > 0 && sc < SDL_SCANCODE_COUNT) script_keys_[sc] = held; }
    // Rewind is held: R on the keyboard, or the left trigger past halfway.
    bool rewind_held();
    bool coin_held();  // any player's coin key or button, now
    bool enter_held();
    // Rumble player n's controller (0-3): low/high motor strength 0..1, scaled by the
    // rumble setting.
    void rumble(int player, float low, float high, int ms);

    // By seat: pads()[n] plays player n+1. A seat may be empty (no `pad`).
    const std::vector<PadInfo>& pads() const { return pads_; }
    bool any_pad() const;
    // A player's controller, or the wheel, has just been unplugged: whose. Then empty.
    struct Lost { int player = 0; std::string name; };
    std::optional<Lost> take_lost() { auto l = lost_; lost_.reset(); return l; }
    // No game is on: the players behind an unplugged controller move up.
    void close_seats();
    // One player on this computer (online play, Time Trial): every device is theirs.
    void set_solo(bool on) { solo_ = on; wheel_.set_solo(on); }
    Wheel& wheel() { return wheel_; }
    const Wheel& wheel() const { return wheel_; }

    // Seats: pad n plays player n+1. Swap a player's pad with the next or previous seat's.
    void swap_seats(int player, int dir);

    // On the game's own menu screens, arrow keys, D-pad and stick move its cursor one place
    // per tap (repeating when held) instead of spinning the steering continuously.
    void set_menu_steering(bool on) { menu_steering_ = on; }
    bool menu_steering() const { return menu_steering_; }
    // On those menus: an Up (-1) or Down (+1) tap by a player this frame, repeating while
    // held; 0 otherwise.
    int menu_vertical(int player) const { return menu_vertical_[player]; }
    // Playing the SNES or NES version: the Up and Down arrows are its D-pad, never gas...
    void set_dpad(bool on) { dpad_ = on; }
    // ...but while a race is on, an arrow bound to gas is gas, as on the arcade.
    void set_console_race(bool on) { console_race_ = on; }
    // The next controller to press a button takes this seat (-1: cancel). That press does
    // nothing else.
    void claim_seat(int player) { claiming_ = player; }
    int claiming_seat() const { return claiming_; }
    // The touch screen's pretend controller, which takes player 1's seat when it comes.
    void set_touch_pad(SDL_JoystickID id) { touch_pad_ = id; }

    // The symbols (ui/symbols.h) of what the menus and the game use, on the device used last:
    // key caps after the keyboard, or that controller's own buttons. A controller counts as
    // used from when it is connected until a key is pressed.
    struct ButtonSymbols {
        bool keyboard = true;
        std::string confirm, back, menu, coin, gas, rewind, steer, nitro, view, steer_mode;
        std::string arrows;       // moving every way: the arrow keys or the D-pad
        std::string up_down, left_right;
        std::string stick;        // a controller's left stick; empty on the keyboard
    };
    ButtonSymbols button_symbols() const;
    // What player 1's controller is, for its symbols: by the layout printed on its buttons.
    SDL_GamepadType first_pad_type() const;

    // In the menus: a stick pushed is a press of its direction, and a direction held goes on by
    // itself, up and down always, `sides` for left and right too. `keyboard`: its arrows as well.
    void menu_directions(bool on, bool keyboard, bool sides, std::vector<Action>& actions);

    // Rebinding: the next key (or controller button or trigger) pressed is taken for a
    // binding and does nothing else. Esc or Start cancels.
    // For a wheel, the next of its controls moved; Backspace passes over it.
    struct Captured { bool cancelled = false; SDL_Scancode key = SDL_SCANCODE_UNKNOWN; std::string pad; WheelControl wheel{}; bool skipped = false; };
    void begin_capture(bool pad) { capture_ = pad ? Capture::Pad : Capture::Key; captured_.reset(); }
    void begin_wheel_capture(WheelBind b) { capture_ = Capture::Wheel; captured_.reset(); wheel_.begin_capture(b); }
    bool capturing() const { return capture_ != Capture::None; }
    void cancel_capture() { capture_ = Capture::None; captured_.reset(); wheel_.cancel_capture(); }
    std::optional<Captured> take_capture();

private:
    const bool* keyboard();  // the keyboard's held keys, with the scripted ones
    std::array<bool, SDL_SCANCODE_COUNT> script_keys_{};
    std::array<bool, SDL_SCANCODE_COUNT> held_keys_{};
    PadInfo* find(SDL_JoystickID id);
    void add_pad(SDL_JoystickID id);
    void remove_pad(SDL_JoystickID id);

    std::vector<PadInfo> pads_;  // index = player (the first kMaxPlayers pads play)
    std::optional<Lost> lost_;
    bool solo_ = false;
    int claiming_ = -1;
    SDL_JoystickID touch_pad_ = 0;
    bool menu_steering_ = false;
    int menu_held_ = 0;            // the direction held (1 up, 2 down, 3 left, 4 right)
    bool menu_let_go_ = false;     // it was let go since the menu opened: one held from a race isn't meant for it
    Uint64 menu_next_ns_ = 0;
    bool dpad_ = false;
    bool console_race_ = false;
    StepRepeat menu_step_[kMaxPlayers];
    StepRepeat menu_vstep_[kMaxPlayers];
    int menu_vertical_[kMaxPlayers] = {};
    int presses_logged_ = 0;  // the first controller presses go in the log, to see what arrives
    SDL_JoystickID last_pad_ = 0;  // 0: the keyboard was used last
    bool key_used_ = false;
    SteerMode steer_mode_ = SteerMode::Stick;
    float sensitivity_ = 1.0f;
    bool invert_gyro_ = false;
    float rumble_ = 0.75f;

    void sample_wheel(MachineInputs& in, int (&dir)[kMaxPlayers]);
    Wheel wheel_;
    float wheel_owed_ = 0;      // steering a console: how much of a press of its D-pad is owed
    bool wheel_ready_ = false;  // in a menu: it has been in the middle since the menu opened
    float wheel_last_ = 0, wheel_spin_ = 0;  // free spin: where it was, and counts still to send
    Uint64 wheel_last_ns_ = 0;

    bool key_held(const bool* k, Bind b) const;
    bool shoulder_bound() const;  // the right shoulder has a job in the game: it changes no setting
    static bool pad_held(SDL_Gamepad* g, const PadBinding& p);
    std::vector<SDL_Scancode> keys_[kBindCount];
    PadBinding pad_[kBindCount];
    std::array<std::string, kBindCount> key_names_, pad_names_;
    enum class Capture { None, Key, Pad, Wheel };
    Capture capture_ = Capture::None;
    std::optional<Captured> captured_;
};

} // namespace offroad
