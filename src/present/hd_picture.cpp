#include "present/hd_picture.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>

#include "core/paths.h"

namespace offroad {

Picture load_picture(const std::filesystem::path& file) {
    Picture p;
    SDL_Surface* s = SDL_LoadPNG(path_to_utf8(file).c_str());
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
            for (int x = 0; x < b.w; ++x, p0 += 2, p1 += 2) {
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
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const std::uint32_t e = at(x, y), b = at(x, y - 1), d = at(x - 1, y), f = at(x + 1, y), g = at(x, y + 1);
            std::uint32_t* p = &out[std::size_t(y * 2) * std::size_t(w * 2) + std::size_t(x * 2)];
            const bool edge = b != g && d != f;
            p[0] = edge && d == b ? d : e;
            p[1] = edge && b == f ? f : e;
            p[w * 2] = edge && d == g ? d : e;
            p[w * 2 + 1] = edge && g == f ? f : e;
        }
}

SDL_Rect enlarge_text(const std::vector<std::uint32_t>& ink, std::vector<std::uint32_t>& out) {
    constexpr int kW = 320, kH = 240;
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

} // namespace offroad
