#include "present/hd_picture.h"

#if defined(__APPLE__) && defined(__aarch64__)
#include <arm_neon.h>
#endif
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <exception>
#include <fstream>
#include <sstream>

#include "core/paths.h"

namespace offroad {

Picture load_picture(const std::filesystem::path& file) {
    Picture p;
    if (file.empty()) return p;
    // Read here, not by SDL, which takes only names that are valid UTF-8.
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    const std::streamoff size = in ? std::streamoff(in.tellg()) : 0;
    if (size < 24 || size > (std::streamoff(1) << 28)) return p;
    std::vector<char> bytes(static_cast<std::size_t>(size));
    if (!in.seekg(0).read(bytes.data(), size)) return p;
    // The size is in the first piece of a PNG: a small file can ask for any amount of memory.
    auto word = [&](std::size_t at) {
        std::uint32_t v = 0;
        for (std::size_t i = 0; i < 4; ++i) v = v << 8 | std::uint8_t(bytes[at + i]);
        return v;
    };
    constexpr std::uint32_t kMostAcross = 16384;
    constexpr std::uint64_t kMostPixels = 64u << 20;
    const std::uint32_t across = word(16), down = word(20);
    if (across > kMostAcross || down > kMostAcross || std::uint64_t(across) * down > kMostPixels) {
        SDL_Log("HD picture %s: too large", path_text(file).c_str());
        return p;
    }
    SDL_IOStream* io = SDL_IOFromConstMem(bytes.data(), bytes.size());
    SDL_Surface* s = io ? SDL_LoadPNG_IO(io, true) : nullptr;
    if (!s) return p;
    SDL_Surface* c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_ARGB8888);
    SDL_DestroySurface(s);
    if (!c) return p;
    p.w = c->w;
    p.h = c->h;
    p.px.resize(std::size_t(p.w) * std::size_t(p.h));
    for (int y = 0; y < p.h; ++y)
        std::memcpy(&p.px[std::size_t(y) * std::size_t(p.w)], static_cast<const std::uint8_t*>(c->pixels) + std::size_t(y) * std::size_t(c->pitch),
                    std::size_t(p.w) * 4);
    SDL_DestroySurface(c);
    return p;
}

std::vector<Picture> with_halves(Picture p, int least) {
    std::vector<Picture> all;
    all.push_back(std::move(p));
    while (all.back().w >= least * 2 && all.back().h >= 2) {
        const Picture& a = all.back();
        Picture b;
        b.w = a.w / 2;
        b.h = a.h / 2;
        b.px.resize(std::size_t(b.w) * std::size_t(b.h));
        for (int y = 0; y < b.h; ++y) {
            const std::uint32_t* p0 = &a.px[std::size_t(y * 2) * std::size_t(a.w)];
            const std::uint32_t* p1 = p0 + a.w;
            int x = 0;
#if defined(__APPLE__) && defined(__aarch64__)
            // The common case is a fully opaque track. Equal alpha makes the
            // weighted formula exactly (sum + 2) / 4. Keep mixed rows scalar.
            auto* dst = b.px.data() + std::size_t(y) * b.w;
            for (; x + 8 <= b.w; x += 8, p0 += 16, p1 += 16) {
                const auto a0 = vld4q_u8(reinterpret_cast<const uint8_t*>(p0));
                const auto a1 = vld4q_u8(reinterpret_cast<const uint8_t*>(p1));
                if (vminvq_u8(vandq_u8(a0.val[3], a1.val[3])) != 255) break;
                uint8x8x4_t result;
                for (int c = 0; c < 3; ++c) {
                    const auto sum = vpadalq_u8(vpaddlq_u8(a0.val[c]), a1.val[c]);
                    result.val[c] = vrshrn_n_u16(sum, 2);
                }
                result.val[3] = vdup_n_u8(255);
                vst4_u8(reinterpret_cast<uint8_t*>(dst + x), result);
            }
#endif
            for (; x < b.w; ++x, p0 += 2, p1 += 2) {
                // By how solid each is, so that clear pixels lend no colour.
                const std::uint32_t four[4] = {p0[0], p0[1], p1[0], p1[1]};
                std::uint32_t solid = 0, sum[3] = {};
                for (const std::uint32_t c : four) {
                    const std::uint32_t k = c >> 24;
                    solid += k;
                    for (int i = 0; i < 3; ++i) sum[i] += (c >> (i * 8) & 255) * k;
                }
                std::uint32_t out = (solid + 2) / 4 << 24;
                for (int i = 0; i < 3 && solid; ++i) out |= (sum[i] + solid / 2) / solid << (i * 8);
                b.px[std::size_t(y) * std::size_t(b.w) + std::size_t(x)] = out;
            }
        }
        all.push_back(std::move(b));
    }
    return all;
}

// Twice the size, keeping edges (Scale2x).
void twice(const std::vector<std::uint32_t>& in, int w, int h, std::vector<std::uint32_t>& out) {
    out.resize(in.size() * 4);
    auto at = [&](int x, int y) { return in[std::size_t(std::clamp(y, 0, h - 1)) * std::size_t(w) + std::size_t(std::clamp(x, 0, w - 1))]; };
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
#if defined(__APPLE__) && defined(__aarch64__)
            // Keep the clamped first/last column and any tail in the reference path.
            if (x > 0 && x + 4 < w) {
                const auto* row = in.data() + std::size_t(y) * w + x;
                const auto e = vld1q_u32(row);
                const auto b = vld1q_u32(y ? row - w : row);
                const auto g = vld1q_u32(y + 1 < h ? row + w : row);
                const auto d = vld1q_u32(row - 1), f = vld1q_u32(row + 1);
                const auto edge = vmvnq_u32(vorrq_u32(vceqq_u32(b, g), vceqq_u32(d, f)));
                auto choose = [&](uint32x4_t l, uint32x4_t r) {
                    return vbslq_u32(vandq_u32(edge, vceqq_u32(l, r)), l, e);
                };
                auto* dst = out.data() + std::size_t(y) * w * 4 + x * 2;
                const uint32x4x2_t top = {{choose(d, b), choose(b, f)}};
                const uint32x4x2_t bottom = {{choose(d, g), choose(g, f)}};
                vst2q_u32(dst, top);
                vst2q_u32(dst + w * 2, bottom);
                x += 3;
                continue;
            }
#endif
            const std::uint32_t e = at(x, y), b = at(x, y - 1), d = at(x - 1, y), f = at(x + 1, y), g = at(x, y + 1);
            std::uint32_t* p = &out[std::size_t(y * 2) * std::size_t(w * 2) + std::size_t(x * 2)];
            const bool edge = b != g && d != f;
            p[0] = edge && d == b ? d : e;
            p[1] = edge && b == f ? f : e;
            p[w * 2] = edge && d == g ? d : e;
            p[w * 2 + 1] = edge && g == f ? f : e;
        }
    }
}

SDL_Rect enlarge_text(const std::vector<std::uint32_t>& ink, std::vector<std::uint32_t>& out, int kW, int kH) {
    int x0 = kW, y0 = kH, x1 = -1, y1 = -1;
    for (int i = 0; i < kW * kH; ++i) {
        if (!ink[std::size_t(i)]) continue;
        x0 = std::min(x0, i % kW);
        x1 = std::max(x1, i % kW);
        y0 = std::min(y0, i / kW);
        y1 = std::max(y1, i / kW);
    }
    if (x1 < 0) return {};
    x0 = std::max(x0 - 2, 0);
    y0 = std::max(y0 - 2, 0);
    x1 = std::min(x1 + 2, kW - 1);
    y1 = std::min(y1 + 2, kH - 1);
    const int w = x1 - x0 + 1, h = y1 - y0 + 1;
    std::vector<std::uint32_t> shaded(std::size_t(w) * std::size_t(h)), big;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int at = (y + y0) * kW + x + x0;
            std::uint32_t c = ink[std::size_t(at)];
            for (int dy = -1; dy <= 1 && !c; ++dy)
                for (int dx = -1; dx <= 1 && !c; ++dx)
                    if (x + x0 + dx >= 0 && x + x0 + dx < kW && y + y0 + dy >= 0 && y + y0 + dy < kH) {
                        const std::uint32_t n = ink[std::size_t(at + dy * kW + dx)];
                        const std::uint32_t light = (n >> 16 & 255) * 2 + (n >> 8 & 255) * 5 + (n & 255);
                        if (n) c = light < 64 * 8 ? 0x50ffffffu : 0x90000000u;  // dark letters: a pale edge
                    }
            shaded[std::size_t(y) * std::size_t(w) + std::size_t(x)] = c;
        }
    twice(shaded, w, h, big);
    twice(big, w * 2, h * 2, out);
    return {x0, y0, w, h};
}

SDL_Texture* make_texture(SDL_Renderer* r, int w, int h, SDL_TextureAccess access) {
    SDL_Texture* t = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, access, w, h);
    if (!t) {
        SDL_Log("HD scene: %s", SDL_GetError());
        return nullptr;
    }
    SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    return t;
}

std::vector<std::pair<std::string, std::string>> read_settings(const std::filesystem::path& file) {
    std::vector<std::pair<std::string, std::string>> v;
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        line = line.substr(0, line.find('#'));
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        auto trim = [](std::string s) {
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
            std::size_t i = 0;
            while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
            return s.substr(i);
        };
        v.emplace_back(trim(line.substr(0, eq)), trim(line.substr(eq + 1)));
    }
    return v;
}

std::string path_text(const std::filesystem::path& p) {
    try {
        return path_to_utf8(p);
    } catch (const std::exception&) {  // half a character, which Windows allows in a name
        return {};
    }
}

namespace {

bool valid_utf8(const std::string& s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const int more = c < 0x80 ? 0 : c >= 0xc2 && c < 0xe0 ? 1 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xf0 && c < 0xf5 ? 3 : -1;
        if (more < 0 || i + std::size_t(more) >= s.size()) return false;
        std::uint32_t v = more ? c & (0x3fu >> more) : c;
        for (int k = 1; k <= more; ++k) {
            const auto d = static_cast<unsigned char>(s[i + std::size_t(k)]);
            if ((d & 0xc0) != 0x80) return false;
            v = v << 6 | (d & 0x3f);
        }
        if ((more == 2 && (v < 0x800 || (v >= 0xd800 && v < 0xe000))) || (more == 3 && (v < 0x10000 || v > 0x10ffff))) return false;
        i += std::size_t(more) + 1;
    }
    return true;
}

// Names Windows takes for a device in any folder: opening one can wait for ever.
bool device_name(const std::string& part) {
    std::string s = part.substr(0, part.find('.'));
    while (!s.empty() && s.back() == ' ') s.pop_back();
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    if (s == "CON" || s == "PRN" || s == "AUX" || s == "NUL" || s == "CONIN$" || s == "CONOUT$") return true;
    return s.size() == 4 && (s.rfind("COM", 0) == 0 || s.rfind("LPT", 0) == 0) && std::isdigit(static_cast<unsigned char>(s[3]));
}

} // namespace

std::filesystem::path pack_file(const std::filesystem::path& pack, const std::filesystem::path& dir, const std::string& name) {
    const bool utf8 = valid_utf8(name);
    auto refuse = [&]() -> std::filesystem::path {
        SDL_Log("HD pack %s: \"%s\" is not a file of the pack's", path_text(pack).c_str(), utf8 ? name.c_str() : "?");
        return {};
    };
    if (name.empty() || !utf8) return refuse();
    std::string s = name;
    std::replace(s.begin(), s.end(), '\\', '/');
    if (s.front() == '/' || s.find(':') != std::string::npos ||
        std::any_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) < 32; }))
        return refuse();
    // The folders from the pack's own down to the file: ".." may go no higher than the pack.
    std::vector<std::filesystem::path> parts;
    for (const auto& part : dir.lexically_relative(pack))
        if (part == "..") return refuse();
        else if (part != ".") parts.push_back(part);
    std::istringstream in(s);
    std::string part;
    while (std::getline(in, part, '/')) {
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (parts.empty()) return refuse();
            parts.pop_back();
            continue;
        }
        if (device_name(part)) return refuse();
        parts.push_back(path_from_utf8(part));
    }
    if (parts.empty()) return refuse();
    std::filesystem::path file = pack;
    for (const auto& q : parts) file /= q;
    return file;
}

bool read_numbers(const std::string& text, float* out, int count, float low, float high) {
    std::istringstream in(text);
    std::vector<float> v;
    for (int i = 0; i < count; ++i) {
        double d = 0;
        if (!(in >> d) || !std::isfinite(d) || d < double(low) || d > double(high)) return false;
        v.push_back(float(d));
    }
    std::copy(v.begin(), v.end(), out);
    return true;
}

std::vector<std::filesystem::path> list_folder(const std::filesystem::path& dir, bool folders, std::error_code& ec) {
    std::vector<std::filesystem::path> all;
    std::filesystem::directory_iterator it(dir, ec);
    for (const std::filesystem::directory_iterator end; !ec && it != end; it.increment(ec)) {
        std::error_code why;
        if (folders ? it->is_directory(why) : it->is_regular_file(why)) all.push_back(it->path());
    }
    std::sort(all.begin(), all.end());
    return all;
}

} // namespace offroad
