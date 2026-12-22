#include "input/wheel.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace offroad {

namespace {

constexpr Uint16 kMoza = 0x346e;

struct MozaBase { Uint16 product; const char* name; };
// Two numbers each: the second is a later firmware's.
constexpr MozaBase kMozaBases[] = {
    {0x0000, "MOZA R16/R21"}, {0x0010, "MOZA R16/R21"}, {0x0002, "MOZA R9"}, {0x0012, "MOZA R9"},
    {0x0004, "MOZA R5"},      {0x0014, "MOZA R5"},      {0x0005, "MOZA R3"}, {0x0015, "MOZA R3"},
    {0x0006, "MOZA R12"},     {0x0016, "MOZA R12"}};

const char* moza_base(Uint16 vendor, Uint16 product) {
    if (vendor != kMoza) return nullptr;
    for (const auto& b : kMozaBases)
        if (b.product == product) return b.name;
    return nullptr;
}

bool has_word(std::string name, const char* word) {
    for (char& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
    return name.find(word) != std::string::npos;
}

// The order SDL numbers a wheel's axes in is X, Y, Z, RX, RY, RZ and two sliders, on Windows and Linux.
// A MOZA base has all eight: the wheel on X, and pedals plugged into it on Z, RZ and the first
// slider. MOZA pedals plugged into the computer have the gas, brake and clutch on RX, RY, RZ.
constexpr int kMozaBaseGas = 2;
constexpr int kMozaPaddles[] = {12, 13};  // the shift paddles: buttons 13 and 14, as they are numbered from 1

int pedal_gas_axis(const WheelDevice& d) { return SDL_GetNumJoystickAxes(d.joy) >= 6 ? 3 : 0; }

} // namespace

// --- the settings' text ---------------------------------------------------------------------

WheelControl parse_wheel_control(const std::string& s) {
    WheelControl c;
    unsigned vendor = 0, product = 0;
    char what[32] = {};
    if (std::sscanf(s.c_str(), "%4x:%4x/%31s", &vendor, &product, what) != 3) return {};
    c.vendor = Uint16(vendor);
    c.product = Uint16(product);
    char* end = nullptr;
    auto number = [&](const char* word) {
        const std::size_t n = std::strlen(word);
        if (std::strncmp(what, word, n) != 0 || !std::isdigit(static_cast<unsigned char>(what[n]))) return false;
        const long v = std::strtol(what + n, &end, 10);
        c.index = int(v);
        return v < 256;
    };
    if (number("axis") && (*end == '+' || *end == '-') && (end[1] == 0 || std::strcmp(end + 1, "half") == 0)) {
        c.kind = WheelControl::Kind::Axis;
        c.way = *end == '+' ? 1 : -1;
        c.half = end[1] != 0;
        return c;
    }
    if (number("button") && *end == 0) {
        c.kind = WheelControl::Kind::Button;
        return c;
    }
    if (number("hat")) {
        const std::pair<const char*, int> ways[] = {
            {"up", SDL_HAT_UP}, {"right", SDL_HAT_RIGHT}, {"down", SDL_HAT_DOWN}, {"left", SDL_HAT_LEFT}};
        for (const auto& [n, w] : ways)
            if (std::strcmp(end, n) == 0) {
                c.kind = WheelControl::Kind::Hat;
                c.way = w;
                return c;
            }
    }
    return {};
}

static const char* hat_way(int way) {
    return way == SDL_HAT_UP ? "up" : way == SDL_HAT_RIGHT ? "right" : way == SDL_HAT_DOWN ? "down" : "left";
}

std::string wheel_control_text(const WheelControl& c) {
    if (c.kind == WheelControl::Kind::None) return {};
    char s[64];
    std::snprintf(s, sizeof s, "%04x:%04x/", unsigned(c.vendor), unsigned(c.product));
    std::string t = s;
    if (c.kind == WheelControl::Kind::Axis) return t + "axis" + std::to_string(c.index) + (c.way < 0 ? "-" : "+") + (c.half ? "half" : "");
    if (c.kind == WheelControl::Kind::Button) return t + "button" + std::to_string(c.index);
    return t + "hat" + std::to_string(c.index) + hat_way(c.way);
}

std::string wheel_control_name(const WheelControl& c) {
    // Counted from 1, as wheels' own software does.
    if (c.kind == WheelControl::Kind::Axis) return "Axis " + std::to_string(c.index + 1);
    if (c.kind == WheelControl::Kind::Button) return "Button " + std::to_string(c.index + 1);
    if (c.kind == WheelControl::Kind::Hat) return std::string("D-pad ") + hat_way(c.way);
    return "Not set";
}

void bind_wheel(Settings& s, WheelBind b, const WheelControl& c) {
    if (c.kind == WheelControl::Kind::None) return;
    for (auto& w : s.wheel) {
        const WheelControl had = parse_wheel_control(w);
        if (had.kind != c.kind || had.vendor != c.vendor || had.product != c.product || had.index != c.index) continue;
        // A whole axis is one control whichever way it goes; two halves are two.
        if (had.way == c.way || (c.kind == WheelControl::Kind::Axis && !(had.half && c.half))) w.clear();
    }
    s.wheel[std::size_t(b)] = wheel_control_text(c);
}

// --- the numbers ------------------------------------------------------------------------------

float wheel_steering(float turn, int lock) {
    constexpr float kDead = 0.02f;
    const float t = std::clamp(turn * 100.0f / float(std::clamp(lock, 5, 100)), -1.0f, 1.0f);
    const float a = std::fabs(t);
    if (a <= kDead) return 0.0f;
    return std::copysign(std::pow((a - kDead) / (1.0f - kDead), 1.2f), t);
}

float PedalAxis::update(Sint16 raw, bool reported) {
    if (!reported) return 0.0f;
    if (rest_ == 0) {
        if (raw > -26000 && raw < 26000) return 0.0f;
        rest_ = raw < 0 ? -1 : 1;
    }
    const float v = (float(raw) * float(-rest_) + 32767.0f) / 65534.0f;
    return std::clamp((v - 0.04f) / 0.91f, 0.0f, 1.0f);  // neither end need be quite reached
}

static SDL_HapticDirection along_the_wheel() {
    SDL_HapticDirection d;
    SDL_zero(d);
#ifdef _WIN32
    // DirectInput wants a direction along the axis, as SDL's own rumble has it.
    d.type = SDL_HAPTIC_CARTESIAN;
    d.dir[0] = 1;
#else
    d.type = SDL_HAPTIC_STEERING_AXIS;
#endif
    return d;
}

SDL_HapticEffect wheel_spring(int strength, int lock, float level) {
    SDL_HapticEffect e;
    SDL_zero(e);
    const float most = float(std::clamp(strength, 0, 100)) / 100.0f * kSpringForce * std::clamp(level, 0.0f, 1.0f);
    e.type = SDL_HAPTIC_SPRING;
    e.condition.direction = along_the_wheel();
    e.condition.length = SDL_HAPTIC_INFINITY;
    // At its strongest from full steering on, or as steep as a spring goes.
    const float slope = std::min(1.0f, most * 100.0f / float(std::clamp(lock, 5, 100)));
    for (int i = 0; i < 3; ++i) {
        e.condition.right_sat[i] = e.condition.left_sat[i] = Uint16(most * 65535.0f);
        e.condition.right_coeff[i] = e.condition.left_coeff[i] = Sint16(slope * 32767.0f);
    }
    return e;
}

SDL_HapticEffect wheel_shake(int strength, float low, float high, int ms) {
    SDL_HapticEffect e;
    SDL_zero(e);
    const float k = std::clamp(std::max(low, high), 0.0f, 1.0f) * float(std::clamp(strength, 0, 100)) / 100.0f * kShakeForce;
    e.type = SDL_HAPTIC_SINE;
    e.periodic.direction = along_the_wheel();
    e.periodic.period = low >= high ? 50 : 30;  // a thud, or a buzz
    e.periodic.magnitude = Sint16(k * 32767.0f);
    e.periodic.length = Uint32(std::clamp(ms, 10, 1000));
    e.periodic.fade_length = Uint16(e.periodic.length / 3);
    return e;
}

// --- devices ------------------------------------------------------------------------------------

Wheel::~Wheel() {
    close_forces();
    for (auto& d : devices_) SDL_CloseJoystick(d.joy);
}

void Wheel::add_known_wheels() {
    SDL_SetHint(SDL_HINT_JOYSTICK_WHEEL_DEVICES, "0x346e/0x0010,0x346e/0x0012,0x346e/0x0014,0x346e/0x0015,0x346e/0x0016");
}

bool Wheel::takes(SDL_JoystickID id) {
    if (!SDL_IsGamepad(id)) return true;
    // A wheel's many buttons can make one look like a controller to SDL, with everything in the
    // wrong place. One in its Xbox mode ('x') is a controller, and right as it is.
    if (SDL_GetJoystickGUIDForID(id).data[14] == 'x') return false;
    return SDL_GetJoystickTypeForID(id) == SDL_JOYSTICK_TYPE_WHEEL || SDL_GetJoystickVendorForID(id) == kMoza;
}

void Wheel::configure(const Settings& s) {
    binds_ = s.wheel;
    for (std::size_t i = 0; i < binds_.size(); ++i) set_[i] = parse_wheel_control(binds_[i]);
    lock_ = s.wheel_lock;
    player_ = std::clamp(s.wheel_player, 0, 3);
    free_spin_ = s.wheel_free_spin;
    const int force = std::clamp(s.wheel_force, 0, 100);
    close_forces();
    force_ = force;
    if (active_) open_forces();
}

void Wheel::add(SDL_JoystickID id) {
    for (const auto& d : devices_)
        if (d.id == id) return;
    SDL_Joystick* j = SDL_OpenJoystick(id);
    if (!j) {
        SDL_Log("Could not open joystick %u: %s", unsigned(id), SDL_GetError());
        return;
    }
    WheelDevice d;
    d.joy = j;
    d.id = id;
    d.vendor = SDL_GetJoystickVendor(j);
    d.product = SDL_GetJoystickProduct(j);
    const char* name = SDL_GetJoystickName(j);
    d.name = name && *name ? name : "Joystick";
    const char* base = moza_base(d.vendor, d.product);
    d.wheel = base || SDL_GetJoystickType(j) == SDL_JOYSTICK_TYPE_WHEEL;
    // Some systems give MOZA pedals no name of their own; its other devices (a handbrake, a
    // shifter) have fewer axes than the three pedals.
    d.pedals = !d.wheel && (has_word(d.name, "pedal") || (d.vendor == kMoza && SDL_GetNumJoystickAxes(j) >= 3));
    if (base) d.name = base;
    else if (d.name.rfind("Gudsen ", 0) == 0) d.name.erase(0, 7);  // the maker's own name, before MOZA's
    d.axes.resize(std::size_t(std::max(0, SDL_GetNumJoystickAxes(j))));
    SDL_Log("%s connected: %s (%04x:%04x, %d axes, %d buttons, %d hats)", d.wheel ? "Wheel" : d.pedals ? "Pedals" : "Joystick",
            d.name.c_str(), unsigned(d.vendor), unsigned(d.product), SDL_GetNumJoystickAxes(j), SDL_GetNumJoystickButtons(j), SDL_GetNumJoystickHats(j));
    const bool drives = d.wheel || d.pedals;
    const std::string shown = d.name;
    devices_.push_back(std::move(d));
    if (drives) {
        news_ = shown + " connected: set up in Options, Controls";
        if (active_ && !haptic_) open_forces();
    }
}

void Wheel::remove(SDL_JoystickID id) {
    const auto it = std::find_if(devices_.begin(), devices_.end(), [&](const WheelDevice& d) { return d.id == id; });
    if (it == devices_.end()) return;
    SDL_Log("Disconnected: %s", it->name.c_str());
    if (haptic_of_ == id) close_forces();
    SDL_CloseJoystick(it->joy);
    devices_.erase(it);
}

bool Wheel::connected() const {
    for (const auto& d : devices_)
        if (d.wheel || d.pedals) return true;
    // Or a device it was set up for by hand.
    return std::any_of(set_.begin(), set_.end(), [&](const WheelControl& c) { return find(c) != nullptr; });
}

static bool is_on(const WheelControl& c, const WheelDevice& d) {
    return c.kind != WheelControl::Kind::None && d.vendor == c.vendor && d.product == c.product;
}

const WheelDevice* Wheel::find(const WheelControl& c) const {
    for (const auto& d : devices_)
        if (is_on(c, d)) return &d;
    return nullptr;
}

std::vector<WheelControl> Wheel::controls(WheelBind b) const {
    std::vector<WheelControl> out;
    if (binds_[std::size_t(b)] != "auto") {
        if (const WheelControl& c = set_[std::size_t(b)]; c.kind != WheelControl::Kind::None) out.push_back(c);
        return out;
    }
    // What was set for another action is that action's alone.
    auto offer = [&](const WheelDevice& d, WheelControl::Kind kind, int index) {
        if (kind == WheelControl::Kind::Axis ? index >= SDL_GetNumJoystickAxes(d.joy) : index >= SDL_GetNumJoystickButtons(d.joy)) return;
        for (const WheelControl& c : set_)
            if (c.vendor == d.vendor && c.product == d.product && c.kind == kind && c.index == index) return;
        const WheelControl c{d.vendor, d.product, kind, index, 1};
        if (std::find(out.begin(), out.end(), c) == out.end()) out.push_back(c);
    };
    for (const auto& d : devices_) {
        const bool moza = moza_base(d.vendor, d.product) != nullptr;
        if (b == WheelBind::Steer && d.wheel && out.empty()) offer(d, WheelControl::Kind::Axis, 0);
        if (b == WheelBind::Gas && moza) offer(d, WheelControl::Kind::Axis, kMozaBaseGas);
        if (b == WheelBind::Gas && d.pedals && d.vendor == kMoza) offer(d, WheelControl::Kind::Axis, pedal_gas_axis(d));
        if (b == WheelBind::Nitro && moza)
            for (int p : kMozaPaddles) offer(d, WheelControl::Kind::Button, p);
    }
    return out;
}

std::string Wheel::control_text(WheelBind b) const {
    if (binds_[std::size_t(b)] == "auto") {
        const auto v = controls(b);
        if (v.empty()) return "Not set";
        return b == WheelBind::Steer ? "Auto: wheel" : b == WheelBind::Gas ? "Auto: gas pedal" : "Auto: paddles";
    }
    const WheelControl& c = set_[std::size_t(b)];
    if (c.kind == WheelControl::Kind::None) return "Not set";
    const WheelDevice* d = find(c);
    return !d ? "Not connected" : wheel_control_name(c) + (d->pedals ? ", pedals" : "");
}

// --- reading them -----------------------------------------------------------------------------------

float Wheel::amount(const WheelControl& c) {
    float most = 0.0f;
    for (auto& d : devices_)
        if (is_on(c, d)) most = std::max(most, amount(d, c));
    return most;
}

float Wheel::amount(WheelDevice& d, const WheelControl& c) {
    switch (c.kind) {
        case WheelControl::Kind::Button: return SDL_GetJoystickButton(d.joy, c.index) ? 1.0f : 0.0f;
        case WheelControl::Kind::Hat: return (SDL_GetJoystickHat(d.joy, c.index) & c.way) ? 1.0f : 0.0f;
        case WheelControl::Kind::Axis: {
            if (c.index >= int(d.axes.size())) return 0.0f;
            const Sint16 raw = SDL_GetJoystickAxis(d.joy, c.index);
            if (c.half) return std::clamp((float(raw) * float(c.way) / 32767.0f - 0.04f) / 0.91f, 0.0f, 1.0f);
            // Set by hand: which end it rests at is known. Otherwise it shows.
            if (std::find(set_.begin(), set_.end(), c) != set_.end())
                d.axes[std::size_t(c.index)].set_rest(c.way > 0 ? -1 : 1);
            const bool reported = SDL_GetJoystickAxisInitialState(d.joy, c.index, nullptr);
            return d.axes[std::size_t(c.index)].update(raw, reported);
        }
        default: return 0.0f;
    }
}

bool Wheel::held(WheelBind b) {
    for (const auto& c : controls(b))
        if (amount(c) > 0.5f) return true;
    return false;
}

float Wheel::gas() {
    float most = 0.0f;  // pedals on the base, or their own: whichever is pressed
    for (const auto& c : controls(WheelBind::Gas)) most = std::max(most, amount(c));
    return most;
}

float Wheel::turn() {
    float most = 0.0f;  // of two wheels of the same make, the one turned further
    for (const auto& c : controls(WheelBind::Steer))
        for (const auto& d : devices_)
            if (is_on(c, d) && c.kind == WheelControl::Kind::Axis) {
                const float t = std::clamp(float(SDL_GetJoystickAxis(d.joy, c.index)) / 32767.0f * float(c.way), -1.0f, 1.0f);
                if (std::fabs(t) > std::fabs(most)) most = t;
            }
    return most;
}

bool Wheel::starts(const SDL_Event& e, WheelBind b) {
    bool now = false;
    for (const auto& c : controls(b)) {
        const auto d = std::find_if(devices_.begin(), devices_.end(), [&](const WheelDevice& w) { return w.id == e.jdevice.which && is_on(c, w); });
        if (d == devices_.end()) continue;
        if (c.kind == WheelControl::Kind::Button && e.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN && e.jbutton.which == d->id &&
            e.jbutton.button == c.index)
            now = true;
        if (c.kind == WheelControl::Kind::Hat && e.type == SDL_EVENT_JOYSTICK_HAT_MOTION && e.jhat.which == d->id &&
            e.jhat.hat == c.index && (e.jhat.value & c.way))
            now = true;
        if (c.kind == WheelControl::Kind::Axis && e.type == SDL_EVENT_JOYSTICK_AXIS_MOTION && e.jaxis.which == d->id &&
            e.jaxis.axis == c.index) {
            // Once a push: past halfway, until it is well back.
            const float a = amount(c);
            bool& down = axis_down_[std::size_t(b)];
            if (a > 0.5f && !down) now = down = true;
            else if (a < 0.3f) down = false;
        }
    }
    return now;
}

Wheel::Pressed Wheel::handle_event(const SDL_Event& e) {
    Pressed p;
    const bool ours = std::any_of(devices_.begin(), devices_.end(), [&](const WheelDevice& d) { return d.id == e.jdevice.which; });
    if (!ours || capturing_) return p;
    if (e.type != SDL_EVENT_JOYSTICK_BUTTON_DOWN && e.type != SDL_EVENT_JOYSTICK_HAT_MOTION && e.type != SDL_EVENT_JOYSTICK_AXIS_MOTION)
        return p;
    p.confirm = starts(e, WheelBind::Confirm);
    p.back = starts(e, WheelBind::Back);
    p.menu = starts(e, WheelBind::Menu);
    p.view = starts(e, WheelBind::View);
    if (e.type == SDL_EVENT_JOYSTICK_HAT_MOTION) {
        // The rim's D-pad moves in the menus, but where it was given something else to do.
        for (const auto& d : devices_) {
            if (d.id != e.jhat.which || !d.wheel) continue;
            for (const WheelControl& c : set_)
                if (c.kind == WheelControl::Kind::Hat && c.vendor == d.vendor && c.product == d.product && c.index == e.jhat.hat && (e.jhat.value & c.way))
                    return p;
            p.up_down = int((e.jhat.value & SDL_HAT_DOWN) != 0) - int((e.jhat.value & SDL_HAT_UP) != 0);
            p.left_right = int((e.jhat.value & SDL_HAT_RIGHT) != 0) - int((e.jhat.value & SDL_HAT_LEFT) != 0);
        }
    }
    return p;
}

std::vector<std::string> Wheel::report() {
    std::vector<std::string> out;
    char s[160];
    for (const auto& d : devices_) {
        std::snprintf(s, sizeof s, "%s  [%s, %04x:%04x]", d.name.c_str(), d.wheel ? "wheel" : d.pedals ? "pedals" : "joystick",
                      unsigned(d.vendor), unsigned(d.product));
        out.push_back(s);
        std::string axes = "   axes", down = "   pressed";
        for (int a = 0; a < SDL_GetNumJoystickAxes(d.joy); ++a) {
            std::snprintf(s, sizeof s, "  %d:%+4d", a + 1, SDL_GetJoystickAxis(d.joy, a) * 100 / 32767);
            axes += s;
        }
        for (int n = 0; n < SDL_GetNumJoystickButtons(d.joy); ++n)
            if (SDL_GetJoystickButton(d.joy, n)) down += "  Button " + std::to_string(n + 1);
        for (int n = 0; n < SDL_GetNumJoystickHats(d.joy); ++n)
            for (const int way : {SDL_HAT_UP, SDL_HAT_RIGHT, SDL_HAT_DOWN, SDL_HAT_LEFT})
                if (SDL_GetJoystickHat(d.joy, n) & way) down += std::string("  D-pad ") + hat_way(way);
        out.push_back(axes);
        out.push_back(down);
    }
    if (connected()) {
        std::snprintf(s, sizeof s, "Player %d: steering %+4d%%, gas %d%%, force feedback %s", player_ + 1, int(steering() * 100),
                      int(gas() * 100), haptic_ ? "on" : force_ ? "not found" : "off");
        out.push_back(s);
    }
    return out;
}

// --- rebinding ---------------------------------------------------------------------------------------

void Wheel::begin_capture(WheelBind b) {
    capturing_ = b;
    centred_ = false;
    starts_.clear();
    for (const auto& d : devices_) {
        Start s;
        s.id = d.id;
        for (int a = 0; a < int(d.axes.size()); ++a)
            s.axes.push_back(SDL_GetJoystickAxisInitialState(d.joy, a, nullptr) ? std::optional<Sint16>(SDL_GetJoystickAxis(d.joy, a)) : std::nullopt);
        for (int n = 0; n < SDL_GetNumJoystickButtons(d.joy); ++n) s.buttons.push_back(SDL_GetJoystickButton(d.joy, n));
        for (int n = 0; n < SDL_GetNumJoystickHats(d.joy); ++n) s.hats.push_back(SDL_GetJoystickHat(d.joy, n));
        starts_.push_back(std::move(s));
    }
}

bool Wheel::capture_passed() {
    if (!capturing_ || *capturing_ == WheelBind::Steer) return false;
    const float t = std::fabs(turn());
    if (t < 0.08f) centred_ = true;  // let go after the last answer, which is no answer to this one
    if (!centred_ || t < 0.25f) return false;
    capturing_.reset();
    return true;
}

std::optional<WheelControl> Wheel::poll_capture() {
    if (!capturing_) return std::nullopt;
    const WheelBind b = *capturing_;
    // The wheel turned, or the gas let go, while a button is asked for is no answer.
    std::vector<WheelControl> skip;
    if (b != WheelBind::Steer) skip = controls(WheelBind::Steer);
    if (b != WheelBind::Steer && b != WheelBind::Gas)
        for (const auto& c : controls(WheelBind::Gas)) skip.push_back(c);
    WheelControl best;
    int moved = 0;
    for (auto& s : starts_) {
        const auto it = std::find_if(devices_.begin(), devices_.end(), [&](const WheelDevice& d) { return d.id == s.id; });
        if (it == devices_.end()) continue;
        const WheelDevice& d = *it;
        for (int a = 0; a < int(s.axes.size()); ++a) {
            if (!SDL_GetJoystickAxisInitialState(d.joy, a, nullptr)) continue;
            const Sint16 v = SDL_GetJoystickAxis(d.joy, a);
            if (!s.axes[std::size_t(a)]) s.axes[std::size_t(a)] = v;  // its first word: where it rests
            const int by = int(v) - int(*s.axes[std::size_t(a)]);
            // A pedal pressed from the middle of its axis: from there on is all it has.
            const bool half = b != WheelBind::Steer && std::abs(int(*s.axes[std::size_t(a)])) < 6500;
            const bool skipped = std::any_of(skip.begin(), skip.end(), [&](const WheelControl& c) {
                return c.kind == WheelControl::Kind::Axis && c.vendor == d.vendor && c.product == d.product && c.index == a;
            });
            if (skipped || std::abs(by) < (b == WheelBind::Steer ? 5000 : half ? 26000 : 32000) || std::abs(by) <= moved) continue;
            moved = std::abs(by);
            best = {d.vendor, d.product, WheelControl::Kind::Axis, a, by > 0 ? 1 : -1, half};
        }
        if (b == WheelBind::Steer) continue;  // a wheel is an axis
        for (int n = 0; n < int(s.buttons.size()); ++n) {
            const bool down = SDL_GetJoystickButton(d.joy, n);
            if (down && !s.buttons[std::size_t(n)]) best = {d.vendor, d.product, WheelControl::Kind::Button, n, 1}, moved = 1 << 20;
            s.buttons[std::size_t(n)] = down;
        }
        for (int n = 0; n < int(s.hats.size()); ++n) {
            const Uint8 h = SDL_GetJoystickHat(d.joy, n);
            for (const int way : {SDL_HAT_UP, SDL_HAT_RIGHT, SDL_HAT_DOWN, SDL_HAT_LEFT})
                if ((h & way) && !(s.hats[std::size_t(n)] & way)) best = {d.vendor, d.product, WheelControl::Kind::Hat, n, way}, moved = 1 << 20;
            s.hats[std::size_t(n)] = h;
        }
    }
    if (best.kind == WheelControl::Kind::None) return std::nullopt;
    capturing_.reset();
    return best;
}

// --- force feedback ------------------------------------------------------------------------------------

void Wheel::update(bool on) {
    // Where each pedal rests shows before it is needed: one can be down when a race starts.
    for (auto& d : devices_)
        for (int a = 0; a < int(d.axes.size()); ++a)
            d.axes[std::size_t(a)].update(SDL_GetJoystickAxis(d.joy, a), SDL_GetJoystickAxisInitialState(d.joy, a, nullptr));
    if (on == active_) {
        const Uint64 now = SDL_GetTicks();
        if (spring_ >= 0 && spring_level_ < 1.0f && now - spring_step_ms_ >= 50) {
            spring_level_ = std::min(1.0f, spring_level_ + float(now - spring_step_ms_) / 1000.0f);
            spring_step_ms_ = now;
            const SDL_HapticEffect e = wheel_spring(force_, lock_, spring_level_);
            SDL_UpdateHapticEffect(haptic_, spring_, &e);
        }
        // Windows lets an effect run for 71 minutes at the most: start it over well before.
        if (spring_ >= 0 && SDL_GetTicks() - spring_ms_ > 600'000) {
            SDL_RunHapticEffect(haptic_, spring_, 1);
            spring_ms_ = SDL_GetTicks();
        }
        return;
    }
    active_ = on;
    if (on) open_forces();
    else close_forces();
}

void Wheel::open_forces() {
    if (haptic_ || force_ <= 0) return;
    for (const auto& d : devices_) {
        if (!d.wheel) continue;
        if (!SDL_WasInit(SDL_INIT_HAPTIC) && !SDL_InitSubSystem(SDL_INIT_HAPTIC)) return;
        if (!SDL_IsJoystickHaptic(d.joy)) continue;
        haptic_ = SDL_OpenHapticFromJoystick(d.joy);
        if (!haptic_) {
            SDL_Log("No force feedback on %s: %s", d.name.c_str(), SDL_GetError());
            continue;
        }
        haptic_of_ = d.id;
        // A wheel that turns the truck by how far it spins has no middle to come back to.
        if (!free_spin_ && (SDL_GetHapticFeatures(haptic_) & SDL_HAPTIC_SPRING)) {
            spring_level_ = 0;
            spring_step_ms_ = SDL_GetTicks();
            const SDL_HapticEffect e = wheel_spring(force_, lock_, spring_level_);
            spring_ = SDL_CreateHapticEffect(haptic_, &e);
            if (spring_ < 0 || !SDL_RunHapticEffect(haptic_, spring_, 1)) SDL_Log("No centring on %s: %s", d.name.c_str(), SDL_GetError());
            spring_ms_ = SDL_GetTicks();
        }
        SDL_Log("Force feedback on %s at %d%%", d.name.c_str(), force_);
        return;
    }
}

void Wheel::close_forces() {
    if (haptic_) {
        SDL_StopHapticEffects(haptic_);
        SDL_CloseHaptic(haptic_);
    }
    haptic_ = nullptr;
    haptic_of_ = 0;
    spring_ = shake_ = -1;
}

void Wheel::shake(float low, float high, int ms) {
    if (!haptic_ || !(SDL_GetHapticFeatures(haptic_) & SDL_HAPTIC_SINE)) return;
    const SDL_HapticEffect e = wheel_shake(force_, low, high, ms);
    if (shake_ < 0) shake_ = SDL_CreateHapticEffect(haptic_, &e);
    else SDL_UpdateHapticEffect(haptic_, shake_, &e);
    if (shake_ >= 0) SDL_RunHapticEffect(haptic_, shake_, 1);
}

} // namespace offroad
