#pragma once
// Reading and changing the key and button bindings kept in Settings (config.h).
#include <SDL3/SDL.h>

#include <string>
#include <vector>

#include "core/config.h"

namespace offroad {

// "Up,Z" -> the scancodes; unknown names are skipped.
std::vector<SDL_Scancode> parse_keys(const std::string& list);
// "Up,Z" -> "Up or Z"; "" -> "None".
std::string keys_label(const std::string& list);
// The first key only ("Up"), for short hints.
std::string first_key_label(const std::string& list);

// A controller binding: a button or a trigger.
struct PadBinding {
    bool valid = false;
    bool trigger = false;
    SDL_GamepadButton button = SDL_GAMEPAD_BUTTON_INVALID;
    SDL_GamepadAxis axis = SDL_GAMEPAD_AXIS_INVALID;
};
PadBinding parse_pad(const std::string& name);
// What the button is called on that kind of controller: "RT" / "R2" / "ZR", "A" / "Cross".
std::string pad_label(const std::string& name, SDL_GamepadType type);

// Keys and buttons the menus keep for themselves, which can't be bound.
bool key_reserved(SDL_Scancode k);
bool pad_reserved(const std::string& name);

// Make `key` the one key for action `b`, and take it off any other action.
void bind_key(Settings& s, Bind b, SDL_Scancode key);
// Give action `b` the controller button or trigger `name`, taking it off any other action.
void bind_pad(Settings& s, Bind b, const std::string& name);

} // namespace offroad
