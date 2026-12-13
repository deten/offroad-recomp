#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "machine/machine.h"

namespace offroad {

// HD tile packs: replacement art for the background tiles, drawn by the presenter over the
// original frame's tile layout. The game still makes its original frame; a pack only
// changes how the background looks, and Original View never shows one.
//
// A pack is a folder of PNG files, one a tile, each 8N x 8N pixels for one scale N (2-8)
// shared by the whole pack. A file is named by the tile's content and, optionally, its
// colours:
//   <tile>_<colours>.png  this tile in these eight colours
//   <tile>.png            this tile in any colours, when no file names its colours
// <tile> is 16 hex digits, a hash of the tile's 64 colour numbers; <colours> is 8 hex
// digits, a hash of the palette colours it is drawn in (the arcade's eight; the SNES's 3, 15
// or 255, colour 0 being transparent). Dumping (TileDumper) writes every tile a game shows
// under exactly these names, at 1x, ready to be redrawn. A pixel less than half opaque in a
// pack's tile shows the original picture there.
class HdPack {
public:
    // Loads every tile in `dir`. Returns false, with a reason in `error`, when the folder
    // has no usable tile; files of another size than the first are skipped and counted.
    bool load(const std::filesystem::path& dir, std::string& error);
    void clear();
    bool empty() const { return images_.empty(); }
    int scale() const { return scale_; }
    std::size_t count() const { return images_.size(); }
    std::size_t skipped() const { return skipped_; }

    // The replacement for a tile in a palette, 8N x 8N XRGB pixels, or nullptr. A pixel of
    // kClear is transparent.
    static constexpr std::uint32_t kClear = 0xff000000u;
    const std::uint32_t* find(std::uint64_t tile, std::uint32_t colours) const;

    // The HD picture of a frame: w*N x h*N XRGB pixels in `out`, from its pens, its palette
    // (as the game set it: the names of the tiles come from these colours) and its tile
    // layout. Pixels with foreground ink, and tiles the pack lacks, keep their original
    // colour, enlarged.
    void compose(const std::uint16_t* pens, int w, int h, const std::uint32_t* palette, const TileSet& tiles,
                 const std::vector<TileSpan>& spans, const std::uint32_t* span_line,
                 std::vector<std::uint32_t>& out) const;
    // The same for a direct-colour frame (the SNES) from its per-pixel tile record: each
    // pixel that shows a tile the pack has is drawn from the pack, dimmed as its line is.
    void compose_pixels(const std::uint32_t* xrgb, int w, int h, const PixelTiles& tiles,
                        std::vector<std::uint32_t>& out) const;

private:
    int scale_ = 0;
    std::size_t skipped_ = 0;
    std::vector<std::vector<std::uint32_t>> images_;
    struct Key {
        std::uint64_t tile;
        std::uint32_t colours;
        bool any;  // matches every palette
        bool operator==(const Key& o) const { return tile == o.tile && colours == o.colours && any == o.any; }
    };
    struct KeyHash {
        std::size_t operator()(const Key& k) const {
            return std::size_t(k.tile ^ (std::uint64_t(k.colours) * 0x9e3779b97f4a7c15ull) ^ (k.any ? 1u : 0u));
        }
    };
    std::unordered_map<Key, int, KeyHash> index_;
};

// The hash of a tile's eight colours as the palette holds them (0x00RRGGBB), for file names.
std::uint32_t tile_colours_hash(const std::uint32_t* eight);
// "<tile>_<colours>.png", or "<tile>.png" for any colours.
std::string tile_file_name(std::uint64_t tile, std::uint32_t colours, bool any_colours = false);

// Writes each tile a frame shows, in each set of colours, once, as an 8x8 PNG in a folder.
class TileDumper {
public:
    explicit TileDumper(std::filesystem::path dir) : dir_(std::move(dir)) {}
    // Returns how many new tiles were written.
    int dump(const std::uint16_t* pens, const std::uint32_t* palette, const TileSet& tiles,
             const std::vector<TileSpan>& spans);
    // The same for a direct-colour frame's tile record; transparent pixels stay transparent.
    int dump_pixels(const PixelTiles& tiles);
    std::size_t written() const { return seen_.size(); }
    const std::filesystem::path& dir() const { return dir_; }

private:
    std::filesystem::path dir_;
    std::unordered_set<std::string> seen_;
    bool made_dir_ = false;
};

} // namespace offroad
