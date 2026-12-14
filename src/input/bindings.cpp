#include "input/bindings.h"

#include <algorithm>

namespace offroad {

namespace {

std::vector<std::string> split(const std::string& list) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (pos <= list.size()) {
        const std::size_t end = std::min(list.find(',', pos), list.size());
        std::string item = list.substr(pos, end - pos);
        const auto b = item.find_first_not_of(" \t"), e = item.find_last_not_of(" \t");
        if (b != std::string::npos) out.push_back(item.substr(b, e - b + 1));
        pos = end + 1;
    }
    return out;
}

std::string join(const std::vector<std::string>& v) {
    std::string out;
    for (const auto& s : v) out += (out.empty() ? "" : ",") + s;
    return out;
}

bool is_ps(SDL_GamepadType t) {
    return t == SDL_GAMEPAD_TYPE_PS3 || t == SDL_GAMEPAD_TYPE_PS4 || t == SDL_GAMEPAD_TYPE_PS5;
}

bool is_nintendo(SDL_GamepadType t) {
    return t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO || t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR ||
           t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT || t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT;
}

} // namespace

std::vector<SDL_Scancode> parse_keys(const std::string& list) {
    std::vector<SDL_Scancode> out;
    for (const auto& n : split(list)) {
        const SDL_Scancode k = SDL_GetScancodeFromName(n.c_str());
        if (k != SDL_SCANCODE_UNKNOWN) out.push_back(k);
    }
    return out;
}

std::string keys_label(const std::string& list) {
    const auto v = split(list);
    if (v.empty()) return "None";
    std::string out;
    for (std::size_t i = 0; i < v.size(); ++i)
        out += (i == 0 ? "" : i + 1 == v.size() ? " or " : ", ") + v[i];
    return out;
}

std::string first_key_label(const std::string& list) {
    const auto v = split(list);
    return v.empty() ? "None" : v[0];
}

PadBinding parse_pad(const std::string& name) {
    PadBinding p;
    if (name.empty()) return p;
    const SDL_GamepadAxis a = SDL_GetGamepadAxisFromString(name.c_str());
    if (a == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || a == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
        p.valid = p.trigger = true;
        p.axis = a;
        return p;
    }
    const SDL_GamepadButton b = SDL_GetGamepadButtonFromString(name.c_str());
    if (b != SDL_GAMEPAD_BUTTON_INVALID) {
        p.valid = true;
        p.button = b;
    }
    return p;
}

std::string pad_label(const std::string& name, SDL_GamepadType t) {
    const PadBinding p = parse_pad(name);
    if (!p.valid) return "None";
    const bool ps = is_ps(t), nin = is_nintendo(t);
    const bool steam = t == SDL_GAMEPAD_TYPE_STEAM;  // a Steam Deck or Steam Controller, as printed on it
    if (p.trigger) {
        const bool left = p.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
        return ps || steam ? (left ? "L2" : "R2") : nin ? (left ? "ZL" : "ZR") : (left ? "LT" : "RT");
    }
    switch (p.button) {
        // Face buttons by position: south, east, west, north.
        case SDL_GAMEPAD_BUTTON_SOUTH: return ps ? "Cross" : nin ? "B" : "A";
        case SDL_GAMEPAD_BUTTON_EAST: return ps ? "Circle" : nin ? "A" : "B";
        case SDL_GAMEPAD_BUTTON_WEST: return ps ? "Square" : nin ? "Y" : "X";
        case SDL_GAMEPAD_BUTTON_NORTH: return ps ? "Triangle" : nin ? "X" : "Y";
        case SDL_GAMEPAD_BUTTON_BACK:
            return t == SDL_GAMEPAD_TYPE_PS5 ? "Create" : t == SDL_GAMEPAD_TYPE_PS4 ? "Share" : ps ? "Select"
                 : nin ? "-" : t == SDL_GAMEPAD_TYPE_XBOXONE || steam ? "View" : "Back";
        case SDL_GAMEPAD_BUTTON_START: return ps ? "Options" : nin ? "+" : steam ? "Menu" : "Start";
        case SDL_GAMEPAD_BUTTON_GUIDE: return "Home";
        case SDL_GAMEPAD_BUTTON_LEFT_STICK: return ps ? "L3" : "Left Stick";
        case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return ps ? "R3" : "Right Stick";
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return ps || steam ? "L1" : nin ? "L" : "LB";
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return ps || steam ? "R1" : nin ? "R" : "RB";
        case SDL_GAMEPAD_BUTTON_DPAD_UP: return "D-pad Up";
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return "D-pad Down";
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return "D-pad Left";
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return "D-pad Right";
        // Back grips: a Steam Deck's and a Steam Controller's are R4, L4, R5, L5.
        case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1: return steam ? "R4" : "Right Paddle";
        case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1: return steam ? "L4" : "Left Paddle";
        case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2: return steam ? "R5" : "Right Paddle 2";
        case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2: return steam ? "L5" : "Left Paddle 2";
        case SDL_GAMEPAD_BUTTON_TOUCHPAD: return "Touchpad Click";
        default: return name;
    }
}

bool key_reserved(SDL_Scancode k) {
    // Esc cancels the capture and opens the menu; F1-F12 are fixed shortcuts.
    return k == SDL_SCANCODE_ESCAPE || (k >= SDL_SCANCODE_F1 && k <= SDL_SCANCODE_F12) || k == SDL_SCANCODE_UNKNOWN;
}

bool pad_reserved(const std::string& name) {
    const PadBinding p = parse_pad(name);
    return !p.valid || (!p.trigger && (p.button == SDL_GAMEPAD_BUTTON_START || p.button == SDL_GAMEPAD_BUTTON_GUIDE));
}

void bind_key(Settings& s, Bind b, SDL_Scancode key) {
    const char* name = SDL_GetScancodeName(key);
    if (!name || !*name || key_reserved(key) || !bind_on_keyboard(b)) return;
    for (int i = 0; i < kBindCount; ++i) {
        auto list = split(s.keys[std::size_t(i)]);
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [&](const std::string& n) { return SDL_GetScancodeFromName(n.c_str()) == key; }),
                   list.end());
        s.keys[std::size_t(i)] = join(list);
    }
    s.keys[std::size_t(b)] = name;
}

void bind_pad(Settings& s, Bind b, const std::string& name) {
    if (pad_reserved(name) || !bind_on_pad(b)) return;
    for (auto& p : s.pad_buttons)
        if (p == name) p.clear();
    s.pad_buttons[std::size_t(b)] = name;
}

} // namespace offroad
