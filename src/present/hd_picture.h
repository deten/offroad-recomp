#pragma once
#include <SDL3/SDL.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace offroad {

// Pictures of HD scenes and HD screens, and the text files that describe them.

struct Picture {
    int w = 0, h = 0;
    std::vector<std::uint32_t> px;  // ARGB
    bool empty() const { return px.empty(); }
};

Picture load_picture(const std::filesystem::path& file);
// The picture, and halves of it down to `least` pixels wide, so that a smaller window stays smooth.
std::vector<Picture> with_halves(Picture p, int least);
// Twice the size, keeping edges (Scale2x).
void twice(const std::vector<std::uint32_t>& in, int w, int h, std::vector<std::uint32_t>& out);
// The game's text at four times its size, over a soft dark edge to read it by. `ink` is the
// w x h screen with 0 where nothing is drawn. Returns the rectangle of the screen it covers,
// empty when there is nothing.
SDL_Rect enlarge_text(const std::vector<std::uint32_t>& ink, std::vector<std::uint32_t>& out, int w = 320, int h = 240);

SDL_Texture* make_texture(SDL_Renderer* r, int w, int h, SDL_TextureAccess access);

// A file of "name = value" lines, in order; '#' starts a comment.
std::vector<std::pair<std::string, std::string>> read_settings(const std::filesystem::path& file);

} // namespace offroad
