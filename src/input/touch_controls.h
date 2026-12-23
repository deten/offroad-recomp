#pragma once
// On-screen controls for a touch screen (Android). The fingers work a pretend SDL gamepad, so
// the game, its menus, the bindings, rumble and the seats treat it as any other controller.
#include <SDL3/SDL.h>

#include <array>
#include <string>
#include <vector>

#include "core/config.h"
#include "input/bindings.h"

namespace offroad {

// Where the controls are and what the fingers hold. No SDL state of its own: tests drive it.
class TouchLayout {
public:
    enum class Button { Gas, Nitro, Coin, Rewind, View, Menu, Count };
    static constexpr int kButtons = int(Button::Count);
    struct Spot { float x = 0, y = 0, r = 0; };  // a round button: its middle and radius

    // `safe`: the part of the picture clear of notches and rounded corners, in render pixels.
    void place(const SDL_FRect& safe);
    void down(SDL_FingerID id, float x, float y);
    void move(SDL_FingerID id, float x, float y);
    void up(SDL_FingerID id);
    void release_all();

    bool held(Button b) const;
    // The stick, -1..1 each way. Up and down count only when they are most of the push, so
    // steering hard never presses a console's Up or Down as well.
    float stick_x() const;
    float stick_y() const;

    const Spot& spot(Button b) const { return spots_[std::size_t(b)]; }
    // Where the stick is drawn: round the thumb that holds it, or at rest.
    Spot stick() const;
    SDL_FPoint knob() const;

private:
    struct Finger {
        SDL_FingerID id = 0;
        bool steers = false;
        float x = 0, y = 0;
        unsigned buttons = 0;  // held, one bit each
        unsigned first = 0;    // the ones it came down on: a Menu press can't be slid into
    };
    unsigned under(float x, float y) const;
    Finger* find(SDL_FingerID id);
    const Finger* steering() const;

    SDL_FRect safe_{};
    std::array<Spot, kButtons> spots_{};
    Spot rest_{};    // the stick, untouched
    Spot base_{};    // the stick, held
    std::vector<Finger> fingers_;
};

class TouchControls {
public:
    ~TouchControls() { close(); }
    void close();  // before SDL_Quit
    void configure(const Settings& s);

    // The pretend gamepad: there while the screen is what the player uses, away once a real
    // controller's button is pressed. 0: not there.
    SDL_JoystickID pad() const { return pad_; }
    void plug_in();
    void unplug();

    // Whether the controls are on screen now; hiding them lets go of everything.
    void show(bool on);
    bool shown() const { return shown_ && pad_ != 0; }

    // True when the event was a finger's and the controls took it.
    bool handle_event(const SDL_Event& e, SDL_Renderer* r);
    void place(SDL_Window* w, SDL_Renderer* r);
    const TouchLayout& layout() const { return layout_; }

private:
    void send();  // the fingers to the pretend gamepad
    void press(const PadBinding& p, bool held);
    void open_gyro();
    void shake(float strength);
    static bool SDLCALL on_rumble(void* self, Uint16 low, Uint16 high);

    TouchLayout layout_;
    bool shown_ = false;
    SDL_JoystickID pad_ = 0;
    SDL_Joystick* joy_ = nullptr;
    std::array<PadBinding, TouchLayout::kButtons> binds_{};
    SDL_Sensor* gyro_ = nullptr;
    bool want_gyro_ = false;
    SDL_Haptic* motor_ = nullptr;
    bool motor_tried_ = false;
};

} // namespace offroad
