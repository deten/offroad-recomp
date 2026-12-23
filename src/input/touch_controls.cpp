#include "input/touch_controls.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace offroad {

namespace {
// A thumb is wide: buttons answer this much beyond their edge. Gas and nitro stand close
// enough that a thumb between them holds both.
constexpr float kReach = 1.3f;
constexpr float kDead = 0.10f;
constexpr unsigned bit(TouchLayout::Button b) { return 1u << int(b); }
// The buttons a thumb can slide onto. The others must be meant: only where it comes down.
constexpr unsigned kSlide = bit(TouchLayout::Button::Gas) | bit(TouchLayout::Button::Nitro);
} // namespace

void TouchLayout::place(const SDL_FRect& safe) {
    if (safe.x == safe_.x && safe.y == safe_.y && safe.w == safe_.w && safe.h == safe_.h) return;
    safe_ = safe;
    fingers_.clear();
    // By the short side, so a tablet's controls aren't giants: a hand is a hand.
    const float u = std::min(safe.h, safe.w * 0.56f);
    const float l = safe.x, r = safe.x + safe.w, t = safe.y, b = safe.y + safe.h;
    auto set = [&](Button k, float x, float y, float radius) { spots_[std::size_t(k)] = {x, y, radius * u}; };
    set(Button::Gas, r - 0.19f * u, b - 0.25f * u, 0.14f);
    set(Button::Nitro, r - 0.44f * u, b - 0.15f * u, 0.105f);
    set(Button::Rewind, r - 0.12f * u, b - 0.55f * u, 0.07f);
    set(Button::Menu, r - 0.10f * u, t + 0.10f * u, 0.065f);
    set(Button::View, r - 0.27f * u, t + 0.10f * u, 0.065f);
    set(Button::Coin, l + 0.11f * u, t + 0.11f * u, 0.075f);
    rest_ = {l + 0.25f * u, b - 0.27f * u, 0.17f * u};
    base_ = rest_;
}

unsigned TouchLayout::under(float x, float y) const {
    unsigned hit = 0;
    for (int i = 0; i < kButtons; ++i) {
        const Spot& s = spots_[std::size_t(i)];
        if (std::hypot(x - s.x, y - s.y) <= s.r * kReach) hit |= 1u << i;
    }
    return hit;
}

TouchLayout::Finger* TouchLayout::find(SDL_FingerID id) {
    for (auto& f : fingers_)
        if (f.id == id) return &f;
    return nullptr;
}

const TouchLayout::Finger* TouchLayout::steering() const {
    for (const auto& f : fingers_)
        if (f.steers) return &f;
    return nullptr;
}

void TouchLayout::down(SDL_FingerID id, float x, float y) {
    up(id);
    Finger f;
    f.id = id;
    f.x = x, f.y = y;
    f.buttons = f.first = under(x, y);
    // Anywhere else on the left half is the stick, wherever the thumb comes down.
    if (!f.buttons && !steering() && x < safe_.x + safe_.w * 0.5f) {
        f.steers = true;
        base_ = rest_;
        // Near where it rests, a thumb beside the middle already steers; further off, the
        // stick comes to the thumb.
        if (std::hypot(x - rest_.x, y - rest_.y) > rest_.r) base_.x = x, base_.y = y;
    }
    fingers_.push_back(f);
}

void TouchLayout::move(SDL_FingerID id, float x, float y) {
    Finger* f = find(id);
    if (!f) return;
    f->x = x, f->y = y;
    if (f->steers) {
        // Pulled past its edge, the stick follows, so turning back answers at once.
        const float dx = x - base_.x, dy = y - base_.y, d = std::hypot(dx, dy);
        const float most = base_.r * 1.25f;
        if (d > most) base_.x = x - dx * most / d, base_.y = y - dy * most / d;
        return;
    }
    const unsigned at = under(x, y);
    f->buttons = at & (kSlide | f->first);
}

void TouchLayout::up(SDL_FingerID id) {
    std::erase_if(fingers_, [&](const Finger& f) { return f.id == id; });
}

void TouchLayout::release_all() { fingers_.clear(); }

bool TouchLayout::held(Button b) const {
    return std::any_of(fingers_.begin(), fingers_.end(), [&](const Finger& f) { return (f.buttons & bit(b)) != 0; });
}

float TouchLayout::stick_x() const {
    const Finger* f = steering();
    if (!f || base_.r <= 0) return 0;
    const float v = std::clamp((f->x - base_.x) / base_.r, -1.0f, 1.0f);
    return std::fabs(v) < kDead ? 0 : v;
}

float TouchLayout::stick_y() const {
    const Finger* f = steering();
    if (!f || base_.r <= 0) return 0;
    const float dx = f->x - base_.x, dy = f->y - base_.y;
    if (std::fabs(dy) <= std::fabs(dx)) return 0;
    const float v = std::clamp(dy / base_.r, -1.0f, 1.0f);
    return std::fabs(v) < kDead ? 0 : v;
}

TouchLayout::Spot TouchLayout::stick() const { return steering() ? base_ : rest_; }

SDL_FPoint TouchLayout::knob() const {
    const Finger* f = steering();
    if (!f) return {rest_.x, rest_.y};
    const float dx = f->x - base_.x, dy = f->y - base_.y, d = std::hypot(dx, dy);
    const float k = d > base_.r ? base_.r / d : 1.0f;
    return {base_.x + dx * k, base_.y + dy * k};
}

// --- the pretend gamepad --------------------------------------------------------------------

void TouchControls::close() {
    unplug();
    if (motor_) SDL_CloseHaptic(motor_);
    if (gyro_) SDL_CloseSensor(gyro_);
    motor_ = nullptr;
    gyro_ = nullptr;
}

void TouchControls::configure(const Settings& s) {
    // Each button on the screen presses what its action is bound to on a controller. An action
    // with no button there keeps the one it came with: the screen's has nowhere else to go.
    const auto standard = default_pad_buttons();
    auto bound = [&](Bind b) {
        const PadBinding p = parse_pad(s.pad_buttons[std::size_t(b)]);
        return p.valid ? p : parse_pad(standard[std::size_t(b)]);
    };
    layout_.release_all();
    if (joy_) send();
    using B = TouchLayout::Button;
    binds_[std::size_t(B::Gas)] = bound(Bind::Gas);
    binds_[std::size_t(B::Nitro)] = bound(Bind::Nitro);
    binds_[std::size_t(B::Coin)] = bound(Bind::Coin);
    binds_[std::size_t(B::Rewind)] = bound(Bind::Rewind);
    binds_[std::size_t(B::View)] = bound(Bind::View);
    binds_[std::size_t(B::Menu)] = parse_pad("start");
    want_gyro_ = s.steer_mode == SteerMode::Gyro;
    open_gyro();
}

// Tilt steering: the phone's own gyroscope stands in for the pretend gamepad's. Both count
// turning about the axis out of the screen, towards the player, so either landscape way works.
void TouchControls::open_gyro() {
    if (want_gyro_ && pad_ && !gyro_) {
        if (!SDL_WasInit(SDL_INIT_SENSOR) && !SDL_InitSubSystem(SDL_INIT_SENSOR)) return;
        int n = 0;
        if (SDL_SensorID* ids = SDL_GetSensors(&n)) {
            for (int i = 0; i < n && !gyro_; ++i)
                if (SDL_GetSensorTypeForID(ids[i]) == SDL_SENSOR_GYRO) gyro_ = SDL_OpenSensor(ids[i]);
            SDL_free(ids);
        }
        SDL_Log("Tilt steering: %s", gyro_ ? SDL_GetSensorName(gyro_) : "no gyroscope");
    } else if ((!want_gyro_ || !pad_) && gyro_) {
        SDL_CloseSensor(gyro_);
        gyro_ = nullptr;
    }
}

bool SDLCALL TouchControls::on_rumble(void* self, Uint16 low, Uint16 high) {
    static_cast<TouchControls*>(self)->shake(float(std::max(low, high)) / 65535.0f);
    return true;
}

// The phone's own motor. SDL stops it when the rumble's time is up, by asking for none.
void TouchControls::shake(float strength) {
    if (!motor_ && !motor_tried_ && strength > 0) {
        motor_tried_ = true;
        if (SDL_WasInit(SDL_INIT_HAPTIC) || SDL_InitSubSystem(SDL_INIT_HAPTIC)) {
            int n = 0;
            if (SDL_HapticID* ids = SDL_GetHaptics(&n)) {
                for (int i = 0; i < n && !motor_; ++i) {
                    const char* name = SDL_GetHapticNameForID(ids[i]);
                    if (name && std::strcmp(name, "VIBRATOR_SERVICE") == 0) motor_ = SDL_OpenHaptic(ids[i]);
                }
                SDL_free(ids);
            }
            if (motor_ && !SDL_InitHapticRumble(motor_)) {
                SDL_CloseHaptic(motor_);
                motor_ = nullptr;
            }
        }
    }
    if (!motor_) return;
    if (strength > 0) SDL_PlayHapticRumble(motor_, strength, 1000);
    else SDL_StopHapticRumble(motor_);
}

void TouchControls::plug_in() {
    if (pad_) return;
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    const SDL_VirtualJoystickSensorDesc gyro{SDL_SENSOR_GYRO, 0.0f};
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.nsensors = 1;
    d.sensors = &gyro;
    d.name = "Touch Screen";
    d.userdata = this;
    d.Rumble = on_rumble;
    pad_ = SDL_AttachVirtualJoystick(&d);
    if (!pad_) {
        SDL_Log("No touch controls: %s", SDL_GetError());
        return;
    }
    joy_ = SDL_OpenJoystick(pad_);
    send();
    open_gyro();
}

void TouchControls::unplug() {
    if (!pad_) return;
    layout_.release_all();
    shake(0);
    if (joy_) SDL_CloseJoystick(joy_);
    joy_ = nullptr;
    SDL_DetachVirtualJoystick(pad_);
    pad_ = 0;
    open_gyro();
}

void TouchControls::show(bool on) {
    if (on == shown_) return;
    shown_ = on;
    layout_.release_all();
    send();
}

void TouchControls::place(SDL_Window* w, SDL_Renderer* r) {
    int out_w = 0, out_h = 0, win_w = 0, win_h = 0;
    SDL_GetCurrentRenderOutputSize(r, &out_w, &out_h);
    SDL_GetWindowSize(w, &win_w, &win_h);
    SDL_Rect safe{};
    if (win_w <= 0 || win_h <= 0) return;
    if (!SDL_GetWindowSafeArea(w, &safe) || safe.w <= 0 || safe.h <= 0) safe = {0, 0, win_w, win_h};
    const float kx = float(out_w) / float(win_w), ky = float(out_h) / float(win_h);
    layout_.place({float(safe.x) * kx, float(safe.y) * ky, float(safe.w) * kx, float(safe.h) * ky});
}

bool TouchControls::handle_event(const SDL_Event& e, SDL_Renderer* r) {
    if (e.type == SDL_EVENT_SENSOR_UPDATE) {
        if (gyro_ && joy_ && e.sensor.which == SDL_GetSensorID(gyro_))
            SDL_SendJoystickVirtualSensorData(joy_, SDL_SENSOR_GYRO, e.sensor.sensor_timestamp, e.sensor.data, 3);
        return true;
    }
    if (!shown()) return false;
    // A finger also comes as a mouse, for the menus: not while it is on the controls.
    if ((e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) && e.button.which == SDL_TOUCH_MOUSEID) return true;
    if (e.type == SDL_EVENT_MOUSE_MOTION && e.motion.which == SDL_TOUCH_MOUSEID) return true;
    if (e.type != SDL_EVENT_FINGER_DOWN && e.type != SDL_EVENT_FINGER_MOTION && e.type != SDL_EVENT_FINGER_UP &&
        e.type != SDL_EVENT_FINGER_CANCELED)
        return false;
    int w = 0, h = 0;
    SDL_GetCurrentRenderOutputSize(r, &w, &h);
    const float x = e.tfinger.x * float(w), y = e.tfinger.y * float(h);
    if (e.type == SDL_EVENT_FINGER_DOWN) layout_.down(e.tfinger.fingerID, x, y);
    else if (e.type == SDL_EVENT_FINGER_MOTION) layout_.move(e.tfinger.fingerID, x, y);
    else layout_.up(e.tfinger.fingerID);
    send();
    return true;
}

void TouchControls::press(const PadBinding& p, bool held) {
    if (!p.valid) return;
    if (!p.trigger) {
        SDL_SetJoystickVirtualButton(joy_, int(p.button), held);
    } else {
        // A trigger at rest is the bottom of its axis, as on a real controller.
        SDL_SetJoystickVirtualAxis(joy_, int(p.axis), held ? SDL_JOYSTICK_AXIS_MAX : SDL_JOYSTICK_AXIS_MIN);
    }
}

void TouchControls::send() {
    if (!joy_) return;
    const bool on = shown_;
    SDL_SetJoystickVirtualAxis(joy_, SDL_GAMEPAD_AXIS_LEFTX, Sint16(on ? layout_.stick_x() * 32767.0f : 0.0f));
    SDL_SetJoystickVirtualAxis(joy_, SDL_GAMEPAD_AXIS_LEFTY, Sint16(on ? layout_.stick_y() * 32767.0f : 0.0f));
    for (const int a : {int(SDL_GAMEPAD_AXIS_LEFT_TRIGGER), int(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)})
        if (std::none_of(binds_.begin(), binds_.end(), [&](const PadBinding& b) { return b.valid && b.trigger && int(b.axis) == a; }))
            SDL_SetJoystickVirtualAxis(joy_, a, SDL_JOYSTICK_AXIS_MIN);
    // Released first, then held: two actions may share a button.
    for (const bool held : {false, true})
        for (int i = 0; i < TouchLayout::kButtons; ++i)
            if (const bool h = on && layout_.held(TouchLayout::Button(i)); h == held) press(binds_[std::size_t(i)], h);
}

} // namespace offroad
