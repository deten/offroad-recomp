#include "present/hd_pack.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <system_error>

#include "core/paths.h"

namespace offroad {

namespace {

bool parse_hex(const std::string& s, std::size_t at, std::size_t n, std::uint64_t& v) {
    if (at + n > s.size()) return false;
    v = 0;
    for (std::size_t i = at; i < at + n; ++i) {
        const char c = s[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        v = v << 4 | std::uint64_t(d);
    }
    return true;
}

// A PNG as XRGB pixels, HdPack::kClear where less than half opaque; empty when it can't be read.
std::vector<std::uint32_t> load_png(const std::filesystem::path& file, int& w, int& h) {
    std::vector<std::uint32_t> px;
    SDL_Surface* s = SDL_LoadPNG(path_to_utf8(file).c_str());
    if (!s) return px;
    SDL_Surface* c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_ARGB8888);
    SDL_DestroySurface(s);
    if (!c) return px;
    w = c->w;
    h = c->h;
    px.resize(std::size_t(w) * std::size_t(h));
    for (int y = 0; y < h; ++y) {
        const auto* row = reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(c->pixels) + std::size_t(y) * std::size_t(c->pitch));
        for (int x = 0; x < w; ++x)
            px[std::size_t(y) * std::size_t(w) + std::size_t(x)] = (row[x] >> 24) >= 0x80 ? row[x] & 0xffffff : HdPack::kClear;
    }
    SDL_DestroySurface(c);
    return px;
}

} // namespace

std::uint32_t tile_colours_hash(const std::uint32_t* eight) {
    std::uint32_t h = 2166136261u;  // FNV-1a over the 24 colour bytes
    for (int i = 0; i < 8; ++i)
        for (int b = 16; b >= 0; b -= 8) h = (h ^ ((eight[i] >> b) & 0xff)) * 16777619u;
    return h;
}

std::string tile_file_name(std::uint64_t tile, std::uint32_t colours, bool any_colours) {
    char buf[40];
    if (any_colours) std::snprintf(buf, sizeof buf, "%016llx.png", static_cast<unsigned long long>(tile));
    else std::snprintf(buf, sizeof buf, "%016llx_%08x.png", static_cast<unsigned long long>(tile), unsigned(colours));
    return buf;
}

void HdPack::clear() {
    scale_ = 0;
    skipped_ = 0;
    images_.clear();
    index_.clear();
}

bool HdPack::load(const std::filesystem::path& dir, std::string& error) {
    clear();
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::string ext = path_to_utf8(e.path().extension());
        for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (ext == ".png") files.push_back(e.path());
    }
    if (ec) {
        error = "can't read the folder";
        return false;
    }
    std::sort(files.begin(), files.end());
    for (const auto& f : files) {
        const std::string stem = path_to_utf8(f.stem());
        Key k{};
        std::uint64_t colours = 0;
        if (stem.size() == 16 && parse_hex(stem, 0, 16, k.tile)) {
            k.any = true;
        } else if (stem.size() == 25 && stem[16] == '_' && parse_hex(stem, 0, 16, k.tile) &&
                   parse_hex(stem, 17, 8, colours)) {
            k.colours = std::uint32_t(colours);
        } else {
            continue;  // not a tile: a read-me, a preview
        }
        int w = 0, h = 0;
        std::vector<std::uint32_t> px = load_png(f, w, h);
        const int n = w / 8;
        if (px.empty() || w != h || w % 8 != 0 || n < 1 || n > 8 || (scale_ != 0 && n != scale_)) {
            ++skipped_;
            continue;
        }
        if (scale_ == 0) scale_ = n;
        index_[k] = int(images_.size());
        images_.push_back(std::move(px));
    }
    if (images_.empty()) {
        error = skipped_ ? "its tiles aren't the same size" : "no tiles in it";
        clear();
        return false;
    }
    return true;
}

const std::uint32_t* HdPack::find(std::uint64_t tile, std::uint32_t colours) const {
    auto it = index_.find(Key{tile, colours, false});
    if (it == index_.end()) it = index_.find(Key{tile, 0, true});
    return it == index_.end() ? nullptr : images_[std::size_t(it->second)].data();
}

void HdPack::compose(const std::uint16_t* pens, int w, int h, const std::uint32_t* palette, const TileSet& tiles,
                     const std::vector<TileSpan>& spans, const std::uint32_t* span_line,
                     std::vector<std::uint32_t>& out) const {
    const int n = std::max(scale_, 1);
    const std::size_t ow = std::size_t(w) * std::size_t(n);
    out.resize(ow * std::size_t(h) * std::size_t(n));
    // The original picture, enlarged.
    for (int y = 0; y < h; ++y) {
        std::uint32_t* row = &out[std::size_t(y) * std::size_t(n) * ow];
        for (int x = 0; x < w; ++x) {
            const std::uint32_t c = palette[pens[std::size_t(y) * std::size_t(w) + std::size_t(x)] & 0x3ff];
            for (int i = 0; i < n; ++i) row[std::size_t(x) * std::size_t(n) + std::size_t(i)] = c;
        }
        for (int r = 1; r < n; ++r) std::copy(row, row + ow, row + std::size_t(r) * ow);
    }
    if (scale_ == 0) return;
    // The replaced tiles, under the foreground.
    const int tile_w = 8 * n;
    for (int y = 0; y < h; ++y) {
        const std::uint16_t* line = pens + std::size_t(y) * std::size_t(w);
        for (std::uint32_t si = span_line[y]; si < span_line[y + 1] && si < spans.size(); ++si) {
            const TileSpan& s = spans[si];
            if (s.tile >= tiles.count) continue;
            const std::uint32_t* img = find(tiles.hashes[s.tile], tile_colours_hash(palette + s.group * 8));
            if (!img) continue;
            for (int r = 0; r < n; ++r) {
                const std::uint32_t* src = img + std::size_t(s.fy * n + r) * std::size_t(tile_w);
                std::uint32_t* dst = &out[(std::size_t(y) * std::size_t(n) + std::size_t(r)) * ow];
                for (int i = 0; i < s.len; ++i) {
                    const int x = s.x + i;
                    if (line[x] >> 6) continue;  // foreground ink on top
                    const std::uint32_t* sp = src + std::size_t(s.fx + i) * std::size_t(n);
                    std::uint32_t* dp = dst + std::size_t(x) * std::size_t(n);
                    for (int k = 0; k < n; ++k)
                        if (sp[k] != kClear) dp[k] = sp[k];
                }
            }
        }
    }
}

void HdPack::compose_pixels(const std::uint32_t* xrgb, int w, int h, const PixelTiles& tiles,
                            std::vector<std::uint32_t>& out) const {
    const int n = std::max(scale_, 1);
    const std::size_t ow = std::size_t(w) * std::size_t(n);
    out.resize(ow * std::size_t(h) * std::size_t(n));
    for (int y = 0; y < h; ++y) {
        std::uint32_t* row = &out[std::size_t(y) * std::size_t(n) * ow];
        for (int x = 0; x < w; ++x) {
            const std::uint32_t c = xrgb[std::size_t(y) * std::size_t(w) + std::size_t(x)];
            for (int i = 0; i < n; ++i) row[std::size_t(x) * std::size_t(n) + std::size_t(i)] = c;
        }
        for (int r = 1; r < n; ++r) std::copy(row, row + ow, row + std::size_t(r) * ow);
    }
    if (scale_ == 0 || tiles.pixel.size() < std::size_t(w) * std::size_t(h)) return;
    std::vector<const std::uint32_t*> img(tiles.refs.size(), nullptr);
    for (std::size_t i = 1; i < tiles.refs.size(); ++i) img[i] = find(tiles.refs[i].tile, tiles.refs[i].colours);
    const int tile_w = 8 * n;
    for (int y = 0; y < h; ++y) {
        const int b = std::size_t(y) < tiles.bright.size() ? tiles.bright[std::size_t(y)] : 15;
        for (int x = 0; x < w; ++x) {
            const std::uint32_t p = tiles.pixel[std::size_t(y) * std::size_t(w) + std::size_t(x)];
            const std::uint32_t ref = p >> 8;
            if (!p || ref >= img.size() || !img[ref]) continue;
            const int tx = int(p & 7), ty = int((p >> 3) & 7);
            const bool hf = p & 0x80, vf = p & 0x40;
            for (int j = 0; j < n; ++j) {
                const std::uint32_t* src = img[ref] + std::size_t(ty * n + (vf ? n - 1 - j : j)) * std::size_t(tile_w);
                std::uint32_t* dst = &out[(std::size_t(y) * std::size_t(n) + std::size_t(j)) * ow + std::size_t(x) * std::size_t(n)];
                for (int i = 0; i < n; ++i) {
                    std::uint32_t v = src[tx * n + (hf ? n - 1 - i : i)];
                    if (v == kClear) continue;
                    if (b < 15) {
                        // Dimmed as the console dims: each channel at 5 bits, times (b + 1) / 16.
                        std::uint32_t d = 0;
                        for (int sh = 0; sh <= 16; sh += 8) {
                            const std::uint32_t c5 = b == 0 ? 0 : ((v >> (sh + 3)) & 31) * std::uint32_t(b + 1) / 16;
                            d |= (c5 << 3 | c5 >> 2) << sh;
                        }
                        v = d;
                    }
                    dst[i] = v;
                }
            }
        }
    }
}

int TileDumper::dump_pixels(const PixelTiles& tiles) {
    std::vector<bool> used(tiles.refs.size(), false);
    for (const std::uint32_t p : tiles.pixel)
        if (p && (p >> 8) < used.size()) used[p >> 8] = true;
    int added = 0;
    for (std::size_t i = 1; i < tiles.refs.size(); ++i) {
        if (!used[i]) continue;
        const auto& r = tiles.refs[i];
        const std::string name = tile_file_name(r.tile, r.colours);
        if (!seen_.insert(name).second) continue;
        if (!made_dir_) {
            std::error_code ec;
            std::filesystem::create_directories(dir_, ec);
            made_dir_ = true;
        }
        const std::filesystem::path file = dir_ / name;
        std::error_code ec;
        if (std::filesystem::exists(file, ec)) continue;
        SDL_Surface* surf = SDL_CreateSurface(8, 8, SDL_PIXELFORMAT_ARGB8888);
        if (!surf) continue;
        for (int y = 0; y < 8; ++y) {
            auto* row = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(surf->pixels) + std::size_t(y) * std::size_t(surf->pitch));
            for (int x = 0; x < 8; ++x) row[x] = r.argb[std::size_t(y * 8 + x)];
        }
        if (SDL_SavePNG(surf, path_to_utf8(file).c_str())) ++added;
        SDL_DestroySurface(surf);
    }
    return added;
}

int TileDumper::dump(const std::uint16_t* /*pens*/, const std::uint32_t* palette, const TileSet& tiles,
                     const std::vector<TileSpan>& spans) {
    int added = 0;
    for (const TileSpan& s : spans) {
        if (s.tile >= tiles.count) continue;
        const std::uint32_t colours = tile_colours_hash(palette + s.group * 8);
        const std::string name = tile_file_name(tiles.hashes[s.tile], colours);
        if (!seen_.insert(name).second) continue;
        if (!made_dir_) {
            std::error_code ec;
            std::filesystem::create_directories(dir_, ec);
            made_dir_ = true;
        }
        const std::filesystem::path file = dir_ / name;
        std::error_code ec;
        if (std::filesystem::exists(file, ec)) continue;  // from an earlier session
        SDL_Surface* surf = SDL_CreateSurface(8, 8, SDL_PIXELFORMAT_XRGB8888);
        if (!surf) continue;
        for (int y = 0; y < 8; ++y) {
            auto* row = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(surf->pixels) + std::size_t(y) * std::size_t(surf->pitch));
            for (int x = 0; x < 8; ++x)
                row[x] = 0xff000000u | palette[s.group * 8 + tiles.pixels[std::size_t(s.tile) * 64 + std::size_t(y) * 8 + std::size_t(x)]];
        }
        if (SDL_SavePNG(surf, path_to_utf8(file).c_str())) ++added;
        SDL_DestroySurface(surf);
    }
    return added;
}

} // namespace offroad
