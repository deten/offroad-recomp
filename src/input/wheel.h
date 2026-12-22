#pragma once
// Steering wheels and pedals. SDL hands these over as plain joysticks, not controllers: each
// axis and button has only a number, and the pedals may be a USB device of their own. Every
// control is therefore found by its device (the USB vendor and product) and its number, kept
// in Settings as "346e:0006/axis0+". "auto" is what this file knows of the device: all of a
// MOZA base and its pedals, and the steering axis of any other wheel.
#include <SDL3/SDL.h>

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "core/config.h"

namespace offroad {

struct WheelControl {
    enum class Kind { None, Axis, Button, Hat };
    Uint16 vendor = 0, product = 0;
    Kind kind = Kind::None;
    int index = 0;
    int way = 1;  // axis: +1 when it grows towards right, or pressed; hat: the SDL_HAT_ it is pushed to
    bool half = false;  // an axis at rest in its middle: this is one way of it, the other can be another pedal
    bool operator==(const WheelControl&) const = default;
};
WheelControl parse_wheel_control(const std::string& s);  // Kind::None for what isn't one
std::string wheel_control_text(const WheelControl& c);   // as the settings file has it
std::string wheel_control_name(const WheelControl& c);   // "Button 13", "Axis 3": for menus

// Give action `b` the control `c`, taking it off any other action it was set for.
void bind_wheel(Settings& s, WheelBind b, const WheelControl& c);

// How far a wheel is turned, -1..1 of the way to full steering: `turn` is -1..1 of the axis,
// `lock` how much of it (percent) is full steering. Dead in the very middle, finer near it.
float wheel_steering(float turn, int lock);

// A pedal axis as 0..1. Some rest at the bottom of their range and some at the top, and one
// that has not moved yet may read as halfway: it counts as let go until it has been at an end.
class PedalAxis {
public:
    float update(Sint16 raw, bool reported);
    void set_rest(Sint16 raw) { rest_ = raw < 0 ? -1 : 1; }

private:
    int rest_ = 0;  // the end it rests at: -1 or +1; 0 while unknown
};

// The forces a wheel is asked for. No setting asks for more than half of what the wheel can
// do: a direct-drive base is strong enough to hurt. The pull and the shake can both be on at
// once and add up, so each has its share of that half.
constexpr float kMostWheelForce = 0.5f;
constexpr float kSpringForce = kMostWheelForce * 0.6f, kShakeForce = kMostWheelForce - kSpringForce;
// Back to the middle, for as long as it runs. `level` 0..1: how far it has come in.
SDL_HapticEffect wheel_spring(int strength, int lock, float level = 1);
SDL_HapticEffect wheel_shake(int strength, float low, float high, int ms);

struct WheelDevice {
    SDL_Joystick* joy = nullptr;
    SDL_JoystickID id = 0;
    Uint16 vendor = 0, product = 0;
    std::string name;
    bool wheel = false;   // a wheel base
    bool pedals = false;  // pedals of their own
    std::vector<PedalAxis> axes;
};

class Wheel {
public:
    ~Wheel();

    // Before SDL_Init: the wheels this SDL doesn't know as wheels.
    static void add_known_wheels();
    // A wheel or pedals, or a joystick that could be: not a device SDL maps as a controller.
    static bool takes(SDL_JoystickID id);

    void configure(const Settings& s);
    void add(SDL_JoystickID id);
    void remove(SDL_JoystickID id);
    const std::vector<WheelDevice>& devices() const { return devices_; }
    bool connected() const;  // a wheel or pedals that can drive the game
    int player() const { return solo_ ? 0 : player_; }
    void set_solo(bool on) { solo_ = on; }  // one player on this computer: the wheel is theirs

    // The actions an event starts (menus and the view), as held() has them.
    struct Pressed { bool confirm = false, back = false, menu = false, view = false; int up_down = 0, left_right = 0; };
    Pressed handle_event(const SDL_Event& e);

    bool held(WheelBind b);
    float gas();            // 0..1
    float turn();           // the wheel, -1..1 of its whole travel, + is right
    float steering() { return wheel_steering(turn(), lock_); }
    bool free_spin() const { return free_spin_; }

    // What an action is on now: what was set, or what "auto" found on the devices connected.
    std::vector<WheelControl> controls(WheelBind b) const;
    std::string control_text(WheelBind b) const;  // for the menu

    // Rebinding: the next control moved well away from where it is now is the answer.
    void begin_capture(WheelBind b);
    void cancel_capture() { capturing_.reset(); }
    bool capturing() const { return capturing_.has_value(); }
    std::optional<WheelControl> poll_capture();
    // Turning the wheel well away from the middle, while a pedal or a button is asked for, passes over it.
    bool capture_passed();

    // Force feedback. Nothing is sent, and the wheel is left to its own settings, at 0.
    // Every frame: whether the game has the window. A wheel goes slack when it hasn't.
    void update(bool on);
    void shake(float low, float high, int ms);

    // The devices as they stand, for the controller test.
    std::vector<std::string> report();

    // One line for the player when a wheel or pedals are plugged in; then empty.
    std::string take_news() { std::string s; s.swap(news_); return s; }

private:
    const WheelDevice* find(const WheelControl& c) const;
    // 0..1: a pedal, or a button or hat held. On two devices of the same make: on either.
    float amount(const WheelControl& c);
    float amount(WheelDevice& d, const WheelControl& c);
    bool starts(const SDL_Event& e, WheelBind b);
    void open_forces();
    void close_forces();

    std::vector<WheelDevice> devices_;
    std::array<std::string, kWheelBindCount> binds_ = default_wheel();
    std::array<WheelControl, kWheelBindCount> set_{};  // binds_, read; none for "auto"
    bool axis_down_[kWheelBindCount] = {};
    int lock_ = 20, force_ = 0, player_ = 0;
    bool free_spin_ = false, solo_ = false;
    std::string news_;

    std::optional<WheelBind> capturing_;
    struct Start { SDL_JoystickID id; std::vector<std::optional<Sint16>> axes; std::vector<bool> buttons; std::vector<Uint8> hats; };
    std::vector<Start> starts_;
    bool centred_ = false;  // the wheel has been in the middle since the question

    bool active_ = false;
    SDL_Haptic* haptic_ = nullptr;
    SDL_JoystickID haptic_of_ = 0;
    SDL_HapticEffectID spring_ = -1, shake_ = -1;
    Uint64 spring_ms_ = 0;  // when it was last started
    float spring_level_ = 0;  // a strong pull all at once would snatch the wheel: it comes in over a second
    Uint64 spring_step_ms_ = 0;
};

} // namespace offroad
