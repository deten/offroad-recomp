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

// SDL's name for the comma key is the comma that parts the names in a list.
constexpr const char* kComma = "Comma";
SDL_Scancode key_named(const std::string& n) {
    return SDL_strcasecmp(n.c_str(), kComma) == 0 ? SDL_SCANCODE_COMMA : SDL_GetScancodeFromName(n.c_str());
}

} // namespace

std::vector<SDL_Scancode> parse_keys(const std::string& list) {
    std::vector<SDL_Scancode> out;
    if (list == ",") return {SDL_SCANCODE_COMMA};
    for (const auto& n : split(list)) {
        const SDL_Scancode k = key_named(n);
        if (k != SDL_SCANCODE_UNKNOWN) out.push_back(k);
    }
    return out;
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

bool key_reserved(SDL_Scancode k) {
    // Esc cancels the capture and opens the menu; F1-F12 are fixed shortcuts.
    return k == SDL_SCANCODE_ESCAPE || (k >= SDL_SCANCODE_F1 && k <= SDL_SCANCODE_F12) || k == SDL_SCANCODE_UNKNOWN;
}

bool pad_reserved(const std::string& name) {
    const PadBinding p = parse_pad(name);
    return !p.valid || (!p.trigger && (p.button == SDL_GAMEPAD_BUTTON_START || p.button == SDL_GAMEPAD_BUTTON_GUIDE));
}

void bind_key(Settings& s, Bind b, SDL_Scancode key) {
    const char* name = key == SDL_SCANCODE_COMMA ? kComma : SDL_GetScancodeName(key);
    if (!name || !*name || key_reserved(key) || !bind_on_keyboard(b)) return;
    for (int i = 0; i < kBindCount; ++i) {
        auto list = split(s.keys[std::size_t(i)]);
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [&](const std::string& n) { return key_named(n) == key; }),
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
