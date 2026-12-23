#include "input/input.h"

#include "ui/symbols.h"

#include <algorithm>
#include <cmath>

namespace offroad {

namespace {

// Provisional steering scales (dial counts). The real wheel's counts-per-turn is
// still unknown; these get tuned against the game in phase 4/5.
constexpr float kStickCountsPerFrame = 8.0f;     // full stick deflection
constexpr float kDigitalCountsPerFrame = 6.0f;   // arrow keys / d-pad
constexpr float kGyroCountsPerRadian = 40.0f;    // ~250 counts per full turn of the controller
constexpr float kTouchCountsPerWidth = 96.0f;    // one full swipe across the trackpad
// A wheel at full steering. The truck turns no faster for more than about this, about 40
// degrees a second, and slower in proportion for less: all of the wheel's way counts.
constexpr float kWheelCountsPerFrame = 5.0f;
constexpr float kWheelCountsPerTravel = 312.0f;  // from the middle to one end of a 900-degree wheel, as kGyro
constexpr float kDialMaxPerFrame = 31.0f;        // hardware reports at most 0x1f per read
constexpr float kStickDeadzone = 0.12f;

float shape_stick(Sint16 raw) {
    float v = float(raw) / 32767.0f;
    const float a = std::fabs(v);
    if (a < kStickDeadzone) return 0.0f;
    const float n = std::min(1.0f, (a - kStickDeadzone) / (1.0f - kStickDeadzone));
    return std::copysign(std::pow(n, 1.5f), v);
}

std::uint8_t trigger_to_pedal(Sint16 raw) {
    return std::uint8_t(std::clamp(int(raw), 0, 32767) * 255 / 32767);
}

} // namespace

Input::Input() = default;

Input::~Input() {
    for (auto& p : pads_)
        if (p.pad) SDL_CloseGamepad(p.pad);
}

void Input::configure(const Settings& s) {
    steer_mode_ = s.steer_mode;
    sensitivity_ = float(s.steer_sensitivity) / 100.0f;
    invert_gyro_ = s.steer_invert;
    rumble_ = float(s.rumble) / 100.0f;
    for (int i = 0; i < kBindCount; ++i) {
        keys_[i] = bind_on_keyboard(Bind(i)) ? parse_keys(s.keys[std::size_t(i)]) : std::vector<SDL_Scancode>{};
        pad_[i] = bind_on_pad(Bind(i)) ? parse_pad(s.pad_buttons[std::size_t(i)]) : PadBinding{};
    }
    key_names_ = s.keys;
    wheel_.configure(s);
    pad_names_ = s.pad_buttons;
}

bool Input::key_held(const bool* k, Bind b) const {
    for (SDL_Scancode c : keys_[int(b)]) {
        // On the consoles the Up and Down arrows are the D-pad's, whatever else they are bound
        // to, but in a race.
        if (dpad_ && !console_race_ && (c == SDL_SCANCODE_UP || c == SDL_SCANCODE_DOWN)) continue;
        if (k[c]) return true;
    }
    return false;
}

bool Input::pad_held(SDL_Gamepad* g, const PadBinding& p) {
    if (!p.valid) return false;
    if (p.trigger) return SDL_GetGamepadAxis(g, p.axis) > 16384;
    return SDL_GetGamepadButton(g, p.button);
}

std::optional<Input::Captured> Input::take_capture() {
    if (capture_ == Capture::Wheel) {
        if (const auto c = wheel_.poll_capture()) {
            captured_ = Captured{};
            captured_->wheel = *c;
            capture_ = Capture::None;
        } else if (wheel_.capture_passed()) {
            captured_ = Captured{};
            captured_->skipped = true;
            capture_ = Capture::None;
        }
    }
    auto c = captured_;
    captured_.reset();
    return c;
}

void Input::rumble(int player, float low, float high, int ms) {
    if (player == wheel_.player()) wheel_.shake(low, high, ms);
    if (solo_ && player == 0)  // whichever controller they are playing with
        for (std::size_t i = 0; i < pads_.size(); ++i)
            if (pads_[i].pad && pads_[i].id == last_pad_) player = int(i);
    if (player < 0 || player >= int(pads_.size()) || player >= kMaxPlayers || rumble_ <= 0.0f || !pads_[std::size_t(player)].pad) return;
    auto motor = [&](float v) { return Uint16(std::clamp(v * rumble_, 0.0f, 1.0f) * 65535.0f); };
    SDL_RumbleGamepad(pads_[std::size_t(player)].pad, motor(low), motor(high), Uint32(ms));
}

PadInfo* Input::find(SDL_JoystickID id) {
    for (auto& p : pads_)
        if (p.pad && p.id == id) return &p;
    return nullptr;
}

bool Input::any_pad() const {
    return std::any_of(pads_.begin(), pads_.end(), [](const PadInfo& p) { return p.pad != nullptr; });
}

void Input::close_seats() {
    std::erase_if(pads_, [](const PadInfo& p) { return !p.pad && p.left; });
    while (!pads_.empty() && !pads_.back().pad) pads_.pop_back();
}

void Input::add_pad(SDL_JoystickID id) {
    if (find(id)) return;
    SDL_Gamepad* g = SDL_OpenGamepad(id);
    if (!g) {
        SDL_Log("Could not open gamepad %u: %s", unsigned(id), SDL_GetError());
        return;
    }
    PadInfo p;
    p.pad = g;
    p.id = id;
    const char* name = SDL_GetGamepadName(g);
    p.name = name ? name : "Gamepad";
    const char* type = SDL_GetGamepadStringForType(SDL_GetGamepadType(g));
    p.type = type ? type : "unknown";
    p.via_steam_input = SDL_GetGamepadSteamHandle(g) != 0;
    p.has_gyro = SDL_GamepadHasSensor(g, SDL_SENSOR_GYRO);
    p.has_accel = SDL_GamepadHasSensor(g, SDL_SENSOR_ACCEL);
    if (p.has_gyro) SDL_SetGamepadSensorEnabled(g, SDL_SENSOR_GYRO, true);
    if (p.has_accel) SDL_SetGamepadSensorEnabled(g, SDL_SENSOR_ACCEL, true);
    p.touchpads = SDL_GetNumGamepadTouchpads(g);
    p.guid = SDL_GetGamepadGUIDForID(id);
    // Back to the seat it was unplugged from; else the first empty one, else the next.
    auto seat = std::find_if(pads_.begin(), pads_.end(), [&](const PadInfo& s) {
        return !s.pad && s.left && std::equal(std::begin(s.guid.data), std::end(s.guid.data), std::begin(p.guid.data));
    });
    if (seat == pads_.end()) seat = std::find_if(pads_.begin(), pads_.end(), [](const PadInfo& s) { return !s.pad; });
    SDL_Log("Gamepad connected: %s (type %s, gyro %d, accel %d, touchpads %d, steam input %d) -> player %d",
            p.name.c_str(), p.type.c_str(), p.has_gyro, p.has_accel, p.touchpads, p.via_steam_input,
            id == touch_pad_ ? 1 : int(seat - pads_.begin()) + 1);
    if (!key_used_ && last_pad_ == 0) last_pad_ = id;
    if (id == touch_pad_) {  // player 1's, whoever sits there
        last_pad_ = id;
        pads_.insert(pads_.begin(), std::move(p));
    } else if (seat != pads_.end()) *seat = std::move(p);
    else pads_.push_back(std::move(p));
}

void Input::remove_pad(SDL_JoystickID id) {
    auto it = std::find_if(pads_.begin(), pads_.end(), [&](const PadInfo& p) { return p.pad && p.id == id; });
    if (it == pads_.end()) return;
    SDL_Log("Gamepad disconnected: %s", it->name.c_str());
    SDL_CloseGamepad(it->pad);
    if (id == touch_pad_) {  // put away, not unplugged: no seat is kept, and nothing stops for it
        pads_.erase(it);
        if (last_pad_ == id) last_pad_ = 0;
        for (const auto& p : pads_)
            if (p.pad && !last_pad_) last_pad_ = p.id;
        return;
    }
    lost_ = Lost{int(it - pads_.begin()), it->name};
    // The others keep their seats, and so does this one: it may only be a flat battery.
    PadInfo gone;
    gone.guid = it->guid;
    gone.left = true;
    *it = std::move(gone);
    if (last_pad_ == id) {
        last_pad_ = 0;
        for (const auto& p : pads_)
            if (p.pad) { last_pad_ = p.id; break; }
    }
}

void Input::handle_event(const SDL_Event& e, std::vector<Action>* actions) {
    if (capture_ != Capture::None) {
        // Rebinding: the press is the answer, and nothing else sees it.
        auto done = [&](Captured c) { captured_ = std::move(c); capture_ = Capture::None; wheel_.cancel_capture(); };
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
            if (e.key.scancode == SDL_SCANCODE_ESCAPE || e.key.scancode == SDL_SCANCODE_AC_BACK) done({true});
            else if (capture_ == Capture::Wheel && e.key.scancode == SDL_SCANCODE_BACKSPACE) done({false, SDL_SCANCODE_UNKNOWN, {}, {}, true});
            else if (capture_ == Capture::Key && !key_reserved(e.key.scancode)) done({false, e.key.scancode, {}});
            return;
        }
        if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
            const auto b = SDL_GamepadButton(e.gbutton.button);
            const char* name = SDL_GetGamepadStringForButton(b);
            if (b == SDL_GAMEPAD_BUTTON_START || b == SDL_GAMEPAD_BUTTON_GUIDE) done({true});
            else if (capture_ != Capture::Pad && b == SDL_GAMEPAD_BUTTON_EAST) done({true});
            else if (capture_ == Capture::Pad && name) done({false, SDL_SCANCODE_UNKNOWN, name});
            return;
        }
        if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && capture_ == Capture::Pad && e.gaxis.value > 16000 &&
            (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)) {
            done({false, SDL_SCANCODE_UNKNOWN, SDL_GetGamepadStringForAxis(SDL_GamepadAxis(e.gaxis.axis))});
            return;
        }
    }
    if (const Wheel::Pressed w = wheel_.handle_event(e); claiming_ < 0) {
        if (w.confirm) actions->push_back(Action::Confirm);
        if (w.back) actions->push_back(Action::Back);
        if (w.menu) actions->push_back(Action::Menu);
        if (w.view) actions->push_back(Action::ToggleView);
        if (w.up_down) actions->push_back(w.up_down < 0 ? Action::Up : Action::Down);
        if (w.left_right) actions->push_back(w.left_right < 0 ? Action::Left : Action::Right);
    }
    switch (e.type) {
        case SDL_EVENT_JOYSTICK_ADDED: if (Wheel::takes(e.jdevice.which)) wheel_.add(e.jdevice.which); break;
        case SDL_EVENT_JOYSTICK_REMOVED:
            for (const auto& d : wheel_.devices())
                if (d.id == e.jdevice.which && (d.wheel || d.pedals)) lost_ = Lost{wheel_.player(), d.name};
            wheel_.remove(e.jdevice.which);
            break;
        case SDL_EVENT_GAMEPAD_ADDED: if (!Wheel::takes(e.gdevice.which)) add_pad(e.gdevice.which); break;
        case SDL_EVENT_GAMEPAD_REMOVED: remove_pad(e.gdevice.which); break;

        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            last_pad_ = e.gbutton.which;
            if (presses_logged_ < 40) {
                ++presses_logged_;
                const char* n = SDL_GetGamepadStringForButton(SDL_GamepadButton(e.gbutton.button));
                SDL_Log("Controller %u: %s pressed", unsigned(e.gbutton.which), n ? n : "?");
            }
            if (claiming_ >= 0) {
                // Seat claim: move this pad to the chosen seat, swapping with whoever had it.
                auto it = std::find_if(pads_.begin(), pads_.end(), [&](const PadInfo& p) { return p.pad && p.id == e.gbutton.which; });
                if (it != pads_.end()) {
                    const std::size_t from = std::size_t(it - pads_.begin());
                    const std::size_t to = std::min(std::size_t(claiming_), std::size_t(kMaxPlayers - 1));
                    if (to >= pads_.size()) pads_.resize(to + 1);
                    std::swap(pads_[from], pads_[to]);
                    SDL_Log("Controller %s is now player %d", pads_[to].name.c_str(), int(to) + 1);
                }
                claiming_ = -1;
                break;
            }
            if (pad_[int(Bind::View)].valid && !pad_[int(Bind::View)].trigger &&
                pad_[int(Bind::View)].button == SDL_GamepadButton(e.gbutton.button))
                actions->push_back(Action::ToggleView);
            switch (e.gbutton.button) {
                case SDL_GAMEPAD_BUTTON_START: actions->push_back(Action::Menu); break;
                case SDL_GAMEPAD_BUTTON_EAST: actions->push_back(Action::Back); break;
                case SDL_GAMEPAD_BUTTON_DPAD_UP: actions->push_back(Action::Up); break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN: actions->push_back(Action::Down); break;
                case SDL_GAMEPAD_BUTTON_DPAD_LEFT: actions->push_back(Action::Left); break;
                case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: actions->push_back(Action::Right); break;
                case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
                    if (!shoulder_bound()) actions->push_back(Action::CycleSteerMode);
                    break;
                case SDL_GAMEPAD_BUTTON_SOUTH: actions->push_back(Action::Confirm); break;
                default: break;
            }
            break;

        case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
            if (PadInfo* p = find(e.gsensor.which)) {
                if (e.gsensor.sensor == SDL_SENSOR_GYRO) {
                    std::copy(e.gsensor.data, e.gsensor.data + 3, p->gyro);
                    const Uint64 ts = e.gsensor.sensor_timestamp;
                    if (p->last_gyro_ts != 0 && ts > p->last_gyro_ts) {
                        const double dt = std::min(0.1, double(ts - p->last_gyro_ts) / 1e9);
                        p->pending_roll += double(e.gsensor.data[2]) * dt;  // roll: turning it like a wheel
                    }
                    p->last_gyro_ts = ts;
                } else if (e.gsensor.sensor == SDL_SENSOR_ACCEL) {
                    std::copy(e.gsensor.data, e.gsensor.data + 3, p->accel);
                }
            }
            break;

        case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
        case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
        case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
            if (e.type == SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN) last_pad_ = e.gtouchpad.which;
            if (PadInfo* p = find(e.gtouchpad.which)) {
                const int tp = e.gtouchpad.touchpad, fi = e.gtouchpad.finger;
                if (tp >= 0 && tp < 2 && fi >= 0 && fi < 2) {
                    auto& f = p->fingers[tp][fi];
                    f.down = e.type != SDL_EVENT_GAMEPAD_TOUCHPAD_UP;
                    f.x = e.gtouchpad.x;
                    f.y = e.gtouchpad.y;
                    f.pressure = e.gtouchpad.pressure;
                }
                // Steering uses touchpad 0 (the left pad on a Steam Controller, the only
                // pad on PlayStation controllers), first finger, as a relative spinner.
                if (tp == 0 && fi == 0) {
                    if (e.type == SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN) {
                        p->touch_tracking = true;
                    } else if (e.type == SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION && p->touch_tracking) {
                        p->pending_touch_dx += double(e.gtouchpad.x - p->touch_last_x);
                    } else if (e.type == SDL_EVENT_GAMEPAD_TOUCHPAD_UP) {
                        p->touch_tracking = false;
                    }
                    p->touch_last_x = e.gtouchpad.x;
                }
            }
            break;

        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            // A stick pushed or a trigger pressed well in counts as using that controller.
            if (e.gaxis.value > 16000 || e.gaxis.value < -16000) {
                last_pad_ = e.gaxis.which;
                if (presses_logged_ < 40) {
                    PadInfo* p = find(e.gaxis.which);
                    const int bit = 1 << (e.gaxis.axis * 2 + (e.gaxis.value < 0));
                    if (p && !(p->axes_logged & bit)) {  // once per axis and direction
                        p->axes_logged |= bit;
                        ++presses_logged_;
                        const char* n = SDL_GetGamepadStringForAxis(SDL_GamepadAxis(e.gaxis.axis));
                        SDL_Log("Controller %u: %s %s", unsigned(e.gaxis.which), n ? n : "?", e.gaxis.value < 0 ? "-" : "+");
                    }
                }
            }
            if (const PadBinding& v = pad_[int(Bind::View)]; v.valid && v.trigger && e.gaxis.axis == v.axis) {
                if (PadInfo* p = find(e.gaxis.which)) {
                    const bool down = e.gaxis.value > 16384;
                    if (down && !p->view_trigger_down) actions->push_back(Action::ToggleView);
                    p->view_trigger_down = down;
                }
            }
            break;

        case SDL_EVENT_KEY_DOWN:
            if (e.key.repeat) break;
            last_pad_ = 0;
            key_used_ = true;
            if (claiming_ >= 0 && (e.key.key == SDLK_ESCAPE || e.key.key == SDLK_AC_BACK)) { claiming_ = -1; break; }
            switch (e.key.key) {
                case SDLK_F1: actions->push_back(Action::ToggleView); break;
                case SDLK_F2: actions->push_back(Action::ToggleHud); break;
                case SDLK_F3: actions->push_back(Action::ToggleControllerTest); break;
                case SDLK_F4: actions->push_back(Action::CycleSteerMode); break;
                case SDLK_F5: actions->push_back(Action::CycleScale); break;
                case SDLK_F6: actions->push_back(Action::CycleScanlines); break;
                case SDLK_F7: actions->push_back(Action::ToggleBlend); break;
                case SDLK_F8: actions->push_back(Action::ToggleVsync); break;
                case SDLK_F9: actions->push_back(Action::CycleSpeed); break;
                case SDLK_F10: actions->push_back(Action::CycleVolume); break;
                case SDLK_F11: actions->push_back(Action::ToggleFullscreen); break;
                case SDLK_ESCAPE: actions->push_back(Action::Menu); break;
                case SDLK_BACKSPACE: actions->push_back(Action::Back); break;
                case SDLK_AC_BACK: actions->push_back(Action::SystemBack); break;  // Android's back gesture or button
                case SDLK_UP: actions->push_back(Action::Up); break;
                case SDLK_DOWN: actions->push_back(Action::Down); break;
                case SDLK_LEFT: actions->push_back(Action::Left); break;
                case SDLK_RIGHT: actions->push_back(Action::Right); break;
                case SDLK_RETURN:
                    actions->push_back((e.key.mod & SDL_KMOD_ALT) ? Action::ToggleFullscreen : Action::Confirm);
                    break;
                default: break;
            }
            break;
        default: break;
    }
}

void Input::menu_directions(bool on, bool keyboard, bool sides, std::vector<Action>& actions) {
    static constexpr Action kActions[] = {Action::Up, Action::Up, Action::Down, Action::Left, Action::Right};
    int dir = 0;
    bool stick = false;
    for (const auto& p : pads_) {
        if (!p.pad || dir) continue;
        auto held = [&](SDL_GamepadButton b) { return SDL_GetGamepadButton(p.pad, b); };
        dir = held(SDL_GAMEPAD_BUTTON_DPAD_UP) ? 1 : held(SDL_GAMEPAD_BUTTON_DPAD_DOWN) ? 2 : held(SDL_GAMEPAD_BUTTON_DPAD_LEFT) ? 3
              : held(SDL_GAMEPAD_BUTTON_DPAD_RIGHT) ? 4 : 0;
        if (dir) break;
        // Past two thirds, and until it is back under half.
        const int x = SDL_GetGamepadAxis(p.pad, SDL_GAMEPAD_AXIS_LEFTX), y = SDL_GetGamepadAxis(p.pad, SDL_GAMEPAD_AXIS_LEFTY);
        const int need = menu_held_ ? 15000 : 22000;
        if (std::max(std::abs(x), std::abs(y)) < need) continue;
        dir = std::abs(y) >= std::abs(x) ? (y < 0 ? 1 : 2) : (x < 0 ? 3 : 4);
        stick = true;
    }
    if (!dir && keyboard) {
        const bool* k = this->keyboard();
        dir = k[SDL_SCANCODE_UP] ? 1 : k[SDL_SCANCODE_DOWN] ? 2 : k[SDL_SCANCODE_LEFT] ? 3 : k[SDL_SCANCODE_RIGHT] ? 4 : 0;
    }
    const Uint64 now = SDL_GetTicksNS();
    if (!on || !dir) {
        menu_let_go_ = on && !dir;
        menu_held_ = dir;
        return;
    }
    if (dir != menu_held_) {  // the D-pad's and the arrow keys' first press has come as an event
        menu_held_ = dir;
        menu_next_ns_ = now + 400'000'000;
        if (stick && menu_let_go_) actions.push_back(kActions[dir]);
        if (!stick) menu_let_go_ = true;
    } else if (menu_let_go_ && now >= menu_next_ns_ && (dir <= 2 || sides)) {
        menu_next_ns_ = now + 110'000'000;
        actions.push_back(kActions[dir]);
    }
}

void Input::swap_seats(int player, int dir) {
    const int other = player + dir;
    if (player < 0 || other < 0 || player >= kMaxPlayers || other >= kMaxPlayers) return;
    if (std::max(player, other) >= int(pads_.size())) pads_.resize(std::size_t(std::max(player, other)) + 1);
    std::swap(pads_[std::size_t(player)], pads_[std::size_t(other)]);
    while (!pads_.empty() && !pads_.back().pad && !pads_.back().left) pads_.pop_back();
}

bool Input::shoulder_bound() const {
    return std::any_of(std::begin(pad_), std::end(pad_), [](const PadBinding& p) {
        return p.valid && !p.trigger && p.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER;
    });
}

namespace {
// The kind of controller whose buttons look like this one's. A few are sold in another
// layout than their type has: the labels SDL knows for the buttons decide.
SDL_GamepadType looks_like(SDL_Gamepad* g) {
    const SDL_GamepadType t = SDL_GetGamepadType(g);
    const bool ps = t == SDL_GAMEPAD_TYPE_PS3 || t == SDL_GAMEPAD_TYPE_PS4 || t == SDL_GAMEPAD_TYPE_PS5;
    switch (SDL_GetGamepadButtonLabel(g, SDL_GAMEPAD_BUTTON_SOUTH)) {
        case SDL_GAMEPAD_BUTTON_LABEL_B: return SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO;
        case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return ps ? t : SDL_GAMEPAD_TYPE_PS4;
        default: return t;
    }
}
} // namespace

SDL_GamepadType Input::first_pad_type() const {
    for (const auto& p : pads_)
        if (p.pad) return looks_like(p.pad);
    return SDL_GAMEPAD_TYPE_STANDARD;
}

Input::ButtonSymbols Input::button_symbols() const {
    const PadInfo* p = nullptr;
    for (const auto& pi : pads_)
        if (pi.pad && pi.id == last_pad_) p = &pi;
    ButtonSymbols n;
    if (!p) {
        auto first = [&](Bind b) { return first_key_symbol(key_names_[std::size_t(b)]); };
        n.confirm = key_symbol(SDL_SCANCODE_RETURN);
        n.back = key_symbol(SDL_SCANCODE_BACKSPACE);
        n.menu = key_symbol(SDL_SCANCODE_ESCAPE);
        n.coin = first(Bind::Coin);
        n.gas = first(Bind::Gas);
        n.rewind = first(Bind::Rewind);
        n.steer = first(Bind::Left) + first(Bind::Right);
        n.nitro = first(Bind::Nitro);
        n.view = key_symbol(SDL_SCANCODE_F1);
        n.steer_mode = key_symbol(SDL_SCANCODE_F4);
        n.arrows = arrow_keys_symbols();
        n.up_down = key_symbol(SDL_SCANCODE_UP) + key_symbol(SDL_SCANCODE_DOWN);
        n.left_right = key_symbol(SDL_SCANCODE_LEFT) + key_symbol(SDL_SCANCODE_RIGHT);
        return n;
    }
    const SDL_GamepadType t = looks_like(p->pad);
    auto bound = [&](Bind b) { return pad_symbol(pad_names_[std::size_t(b)], t); };
    n.keyboard = false;
    n.confirm = pad_symbol("a", t);  // by place: the lowest of the four
    n.back = pad_symbol("b", t);
    n.menu = pad_symbol("start", t);
    n.coin = bound(Bind::Coin);
    n.gas = bound(Bind::Gas);
    n.rewind = bound(Bind::Rewind);
    n.steer = pad_move_symbol(PadMove::StickSteer, t);
    n.nitro = bound(Bind::Nitro);
    n.view = bound(Bind::View);
    if (!shoulder_bound()) n.steer_mode = pad_symbol("rightshoulder", t);
    n.arrows = pad_move_symbol(PadMove::Any, t);
    n.up_down = pad_move_symbol(PadMove::UpDown, t);
    n.left_right = pad_move_symbol(PadMove::LeftRight, t);
    n.stick = pad_move_symbol(PadMove::Stick, t);
    return n;
}

void Input::begin_frames(int n) {
    if (n <= 0) return;  // keep accumulating until frames actually run
    for (auto& p : pads_) {
        p.share_roll = p.pending_roll / n;
        p.share_touch = p.pending_touch_dx / n;
        p.pending_roll = 0.0;
        p.pending_touch_dx = 0.0;
    }
}

void Input::drop_motion() {
    for (auto& p : pads_) p.pending_roll = p.pending_touch_dx = 0.0;
}

const bool* Input::keyboard() {
    int n = 0;
    const bool* real = SDL_GetKeyboardState(&n);
    for (int i = 0; i < SDL_SCANCODE_COUNT; ++i) held_keys_[std::size_t(i)] = (i < n && real[i]) || script_keys_[std::size_t(i)];
    return held_keys_.data();
}

MachineInputs Input::sample_frame() {
    MachineInputs in;

    // Keyboard drives player 1.
    const bool* k = keyboard();
    auto& p1 = in.player[0];
    const Uint64 now = SDL_GetTicksNS();
    // Left/right held on the keyboard (player 1) and on each player's D-pad or stick.
    int dir[kMaxPlayers] = {int(key_held(k, Bind::Right)) - int(key_held(k, Bind::Left))};
    if (!menu_steering_) {
        p1.dial_counts += float(dir[0]) * kDigitalCountsPerFrame * sensitivity_;
    }
    if (key_held(k, Bind::Gas)) p1.pedal = 255;
    if (key_held(k, Bind::Nitro)) p1.nitro = true;
    in.coin[0] = key_held(k, Bind::Coin);
    p1.steer = std::int8_t(dir[0]);
    // In a console race an arrow that is gas is no longer the D-pad's.
    auto arrow = [&](SDL_Scancode c) {
        if (!k[c]) return false;
        if (!dpad_ || !console_race_) return true;
        const auto& gas = keys_[int(Bind::Gas)];
        return std::find(gas.begin(), gas.end(), c) == gas.end();
    };
    p1.vertical = std::int8_t(int(arrow(SDL_SCANCODE_DOWN)) - int(arrow(SDL_SCANCODE_UP)));
    in.coin[1] = k[SDL_SCANCODE_6];
    in.coin[2] = k[SDL_SCANCODE_7];
    in.coin[3] = k[SDL_SCANCODE_8];
    in.service = k[SDL_SCANCODE_9];

    // Pads: the first four are players 1-4 (the machine takes as many as it has seats for).
    for (size_t seat = 0; seat < pads_.size() && seat < std::size_t(kMaxPlayers); ++seat) {
        auto& pad = pads_[seat];
        if (!pad.pad) continue;
        const std::size_t i = solo_ ? 0 : seat;
        auto& pl = in.player[i];
        SDL_Gamepad* g = pad.pad;

        float dial = 0.0f;
        const Sint16 stick = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);
        const int dpad = int(SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) -
                         int(SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_LEFT));
        // Held directions, for a console's D-pad: the D-pad itself, or the stick past halfway.
        {
            const Sint16 sy = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);
            const int sx_dir = stick > 16000 ? 1 : stick < -16000 ? -1 : 0;
            const int sy_dir = sy > 16000 ? 1 : sy < -16000 ? -1 : 0;
            const int dy = int(SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_DOWN)) -
                           int(SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_UP));
            if (pl.steer == 0) pl.steer = std::int8_t(dpad != 0 ? dpad : sx_dir);
            if (pl.vertical == 0) pl.vertical = std::int8_t(dy != 0 ? dy : sy_dir);
        }
        if (menu_steering_) {
            // Stick pushed past halfway, or the D-pad: one step per push.
            const int s = stick > 16000 ? 1 : stick < -16000 ? -1 : 0;
            if (dir[i] == 0) dir[i] = dpad != 0 ? dpad : s;
        } else {
            dial = shape_stick(stick) * kStickCountsPerFrame + float(dpad) * kDigitalCountsPerFrame;
        }
        if (steer_mode_ == SteerMode::Gyro)
            dial += float(pad.share_roll) * kGyroCountsPerRadian * (invert_gyro_ ? 1.0f : -1.0f);
        if (steer_mode_ == SteerMode::Trackpad)
            dial += float(pad.share_touch) * kTouchCountsPerWidth;
        pl.dial_counts += dial * sensitivity_;

        // Gas on a trigger is analog; on a button it is all or nothing.
        if (const PadBinding& gas = pad_[int(Bind::Gas)]; gas.valid)
            pl.pedal = std::max(pl.pedal, gas.trigger ? trigger_to_pedal(SDL_GetGamepadAxis(g, gas.axis))
                                                      : std::uint8_t(SDL_GetGamepadButton(g, gas.button) ? 255 : 0));
        pl.nitro = pl.nitro || pad_held(g, pad_[int(Bind::Nitro)]);
        in.coin[i] = in.coin[i] || pad_held(g, pad_[int(Bind::Coin)]);
    }

    if (wheel_.connected()) sample_wheel(in, dir);

    if (menu_steering_) {
        for (int p = 0; p < kMaxPlayers; ++p) {
            in.player[p].dial_counts += menu_step_[p].update(dir[p], now);
            const float v = menu_vstep_[p].update(in.player[p].vertical, now);
            menu_vertical_[p] = v > 0 ? 1 : v < 0 ? -1 : 0;
        }
    } else {
        for (auto& s : menu_step_) s.update(0, now);
        for (auto& s : menu_vstep_) s.update(0, now);
        for (int& v : menu_vertical_) v = 0;
    }
    for (auto& pl : in.player) pl.dial_counts = std::clamp(pl.dial_counts, -kDialMaxPerFrame, kDialMaxPerFrame);
    return in;
}

void Input::sample_wheel(MachineInputs& in, int (&dir)[kMaxPlayers]) {
    const int p = wheel_.player();
    PlayerInput& pl = in.player[p];
    const float t = wheel_.steering();
    const bool menus = dpad_ ? !console_race_ : menu_steering_;
    // In the games' own menus the wheel is a push left or right, once it has been let back
    // to the middle: a race can end with it turned.
    if (!menus) wheel_ready_ = false;
    else if (std::fabs(t) < 0.25f) wheel_ready_ = true;
    const int push = wheel_ready_ && std::fabs(t) > 0.5f ? (t > 0 ? 1 : -1) : 0;

    if (dpad_) {
        // A console has left and right only: pressed for as much of the time as the wheel is turned.
        int press = push;
        if (!menus) {
            wheel_owed_ = t == 0.0f ? 0.0f : wheel_owed_ + std::min(1.0f, std::fabs(t) * 1.25f);
            if (wheel_owed_ >= 1.0f) {
                wheel_owed_ -= 1.0f;
                press = t > 0 ? 1 : -1;
            }
        }
        if (pl.steer == 0) pl.steer = std::int8_t(press);
    } else if (wheel_.free_spin()) {
        const Uint64 now = SDL_GetTicksNS();
        const float at = wheel_.turn();
        if (now - wheel_last_ns_ < 250'000'000) wheel_spin_ += (at - wheel_last_) * kWheelCountsPerTravel * sensitivity_;
        else wheel_spin_ = 0;  // turned while the game stood still
        wheel_last_ = at;
        wheel_last_ns_ = now;
        const float now_counts = std::clamp(wheel_spin_, -kDialMaxPerFrame, kDialMaxPerFrame);
        wheel_spin_ -= now_counts;
        pl.dial_counts += now_counts;
    } else if (menus) {
        if (dir[p] == 0) dir[p] = push;
    } else {
        pl.dial_counts += t * kWheelCountsPerFrame * sensitivity_;
    }

    pl.pedal = std::max(pl.pedal, std::uint8_t(wheel_.gas() * 255.0f));
    pl.nitro = pl.nitro || wheel_.held(WheelBind::Nitro);
    in.coin[p] = in.coin[p] || wheel_.held(WheelBind::Coin);
}

bool Input::coin_held() {
    if (wheel_.held(WheelBind::Coin)) return true;
    const bool* k = keyboard();
    if (key_held(k, Bind::Coin) || k[SDL_SCANCODE_6] || k[SDL_SCANCODE_7] || k[SDL_SCANCODE_8]) return true;
    for (const auto& p : pads_)
        if (p.pad && pad_held(p.pad, pad_[int(Bind::Coin)])) return true;
    return false;
}

bool Input::enter_held() {
    const bool* k = keyboard();
    return k[SDL_SCANCODE_RETURN] || k[SDL_SCANCODE_KP_ENTER];
}

bool Input::rewind_held() {
    if (wheel_.held(WheelBind::Rewind)) return true;
    const bool* k = keyboard();
    if (key_held(k, Bind::Rewind)) return true;
    for (const auto& p : pads_)
        if (p.pad && pad_held(p.pad, pad_[int(Bind::Rewind)])) return true;
    return false;
}

} // namespace offroad
