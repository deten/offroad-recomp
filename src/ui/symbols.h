#pragma once
// Symbols for keys and controller buttons, in the middle of any text on screen: a key cap with
// what is printed on it, or the button as it looks on that kind of controller.
#include <SDL3/SDL.h>

#include <cstdint>
#include <string>
#include <vector>

namespace offroad {

// A symbol travels inside a string between two control characters. Overlay draws the picture
// where it stands; text_cells() says how wide the whole string comes out.
std::string symbol(const std::string& name);

std::string key_symbol(SDL_Scancode key);
// "Up,Z" -> the key caps with "or" between them; "" -> "None".
std::string keys_symbols(const std::string& list);
// The first key only, for short hints.
std::string first_key_symbol(const std::string& list);
// The four arrow keys, side by side.
std::string arrow_keys_symbols();

// A controller binding ("a", "righttrigger") as it looks on that kind of controller.
std::string pad_symbol(const std::string& binding, SDL_GamepadType type);
// The D-pad with the arms to press lit, or a stick: the left one unless it says Right.
enum class PadMove { Any, UpDown, LeftRight, Stick, RightStick, StickSteer };
std::string pad_move_symbol(PadMove m, SDL_GamepadType type);

// A string cut into its words and its symbols.
struct TextPiece {
    std::string text;  // a symbol's name, without the marks around it
    bool symbol = false;
};
std::vector<TextPiece> text_pieces(const std::string& s);
// A symbol is this much taller than the letters beside it.
inline constexpr float kSymbolHeight = 1.7f;
// How wide a string is, in letters.
float text_cells(const std::string& s);
// Capitals, leaving the symbols alone.
std::string upper_text(const std::string& s);

// Width over height.
float symbol_aspect(const std::string& name);
struct SymbolPicture {
    int w = 0, h = 0;
    std::vector<std::uint8_t> rgba;  // straight alpha
};
// Drawn for this many pixels of height, with smooth edges.
SymbolPicture draw_symbol(const std::string& name, int height);

} // namespace offroad
