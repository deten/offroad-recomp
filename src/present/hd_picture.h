#pragma once
#include <SDL3/SDL.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace offroad {

// Pictures of HD scenes and HD screens, and the text files that describe them.

struct Picture {
    int w = 0, h = 0;
    std::vector<std::uint32_t> px;  // ARGB
    bool empty() const { return px.empty(); }
};

// A PNG file. Empty when it can't be read, or is larger than any pack needs.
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

// --- what a pack says, which may come from anyone ---------------------------------------------

// A path to show, or to give to SDL: UTF-8, or "" for a name that has none.
std::string path_text(const std::filesystem::path& p);
// The file a pack means by `name`, which is relative to the folder `dir` of the pack. Empty, with
// a line in the log, unless it is a plain name of something inside the pack's own folder.
std::filesystem::path pack_file(const std::filesystem::path& pack, const std::filesystem::path& dir, const std::string& name);
// Reads `count` numbers. False, leaving `out` as it was, when one is missing, isn't a number or
// is outside low to high.
bool read_numbers(const std::string& text, float* out, int count, float low, float high);
// What is in a folder, sorted: its files, or the folders in it.
std::vector<std::filesystem::path> list_folder(const std::filesystem::path& dir, bool folders, std::error_code& ec);

} // namespace offroad
