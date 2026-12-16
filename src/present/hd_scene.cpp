#include "present/hd_scene.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>

#include "core/paths.h"

namespace offroad {

namespace {

constexpr int kW = FrameBuffer::kWidth, kH = FrameBuffer::kHeight;

struct V3 { float x = 0, y = 0, z = 0; };
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
V3 operator*(V3 a, V3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 unit(V3 a) { return a * (1.0f / std::sqrt(std::max(dot(a, a), 1e-12f))); }
float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

struct M3 {
    V3 a{1, 0, 0}, b{0, 1, 0}, c{0, 0, 1};  // where x, y and z go
    V3 operator*(V3 v) const { return a * v.x + b * v.y + c * v.z; }
    V3 back(V3 v) const { return {dot(a, v), dot(b, v), dot(c, v)}; }
};
M3 operator*(const M3& p, const M3& q) { return {p * q.a, p * q.b, p * q.c}; }

// The game's projection: a point of the track to a pixel of its 320x240 screen. Of the points
// a pixel shows, the highest is the nearest.
constexpr float kDepthY = 0.6640625f, kShear = kDepthY / 2, kUp = 0.75f, kLeft = -71.0f, kBottom = 241.0f;
void project(V3 p, float& sx, float& sy) {
    sx = p.x + p.y * kShear + kLeft;
    sy = kBottom - p.y * kDepthY - p.z * kUp;
}
V3 unproject(float sx, float sy, float h) {
    const float y = (kBottom - sy - kUp * h) / kDepthY;
    return {sx - kLeft - y * kShear, y, h};
}
// The original's trucks are drawn this much lower than the height the physics gives.
constexpr float kSettle = 1.2f;
const V3 kToEye = unit({kUp * kShear / kDepthY, -kUp / kDepthY, 1.0f});

struct Picture {
    int w = 0, h = 0;
    std::vector<std::uint32_t> px;  // ARGB
    bool empty() const { return px.empty(); }
};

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

float to_linear(std::uint32_t v) {
    const float f = float(v & 0xff) / 255.0f;
    return f <= 0.04045f ? f / 12.92f : std::pow((f + 0.055f) / 1.055f, 2.4f);
}

// Display values of linear light, from 0 to 1 in 1024 steps.
const std::array<std::uint8_t, 1025>& display_table() {
    static const auto table = [] {
        std::array<std::uint8_t, 1025> t{};
        for (int i = 0; i <= 1024; ++i) {
            const float f = float(i) / 1024.0f;
            t[std::size_t(i)] = std::uint8_t((f <= 0.0031308f ? 12.92f * f : 1.055f * std::pow(f, 1 / 2.4f) - 0.055f) * 255.0f + 0.5f);
        }
        return t;
    }();
    return table;
}

struct Texel { V3 colour; float own = 1; };  // own: 0 takes the truck's colour, 1 keeps its own
struct Material {
    V3 colour{0.5f, 0.5f, 0.5f};
    float shine = 0, gloss = 10;
    bool team = false;
    int tw = 0, th = 0;
    std::vector<Texel> texels;
};
struct Point { V3 p, n; };
struct Corner { std::uint32_t point = 0; float u = 0, v = 0; };
struct Mesh {
    std::vector<Point> points;    // shared by the triangles that meet there
    std::vector<int> part;        // 1 a point: which wheel it belongs to, or -1
    std::vector<Corner> corners;  // 3 a triangle
    std::vector<int> material;    // 1 a triangle
    std::vector<V3> wheel;        // the wheels' centres
    std::vector<float> wheel_radius;
    std::vector<Material> materials;
    float radius = 0;
};

void load_materials(const std::filesystem::path& file, Mesh& m, std::map<std::string, int>& names) {
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        std::string key;
        ls >> key;
        if (key == "newmtl") {
            std::string name;
            ls >> name;
            names[name] = int(m.materials.size());
            m.materials.emplace_back();
            m.materials.back().team = name.rfind("team", 0) == 0;
        } else if (!m.materials.empty()) {
            Material& mat = m.materials.back();
            if (key == "Kd") ls >> mat.colour.x >> mat.colour.y >> mat.colour.z;
            else if (key == "Ks") ls >> mat.shine;
            else if (key == "Ns") ls >> mat.gloss;
            else if (key == "map_Kd") {
                std::string name;
                std::getline(ls >> std::ws, name);
                while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.pop_back();
                const Picture p = load_picture(file.parent_path() / path_from_utf8(name));
                mat.tw = p.w;
                mat.th = p.h;
                mat.texels.reserve(p.px.size());
                for (const std::uint32_t c : p.px)
                    mat.texels.push_back({{to_linear(c >> 16), to_linear(c >> 8), to_linear(c)}, float(c >> 24) / 255.0f});
            }
        }
    }
}

bool load_mesh(const std::filesystem::path& file, Mesh& m) {
    std::ifstream in(file);
    if (!in) return false;
    std::map<std::string, int> names;
    std::vector<V3> p, n;
    std::vector<std::pair<float, float>> t;
    std::map<std::array<std::size_t, 3>, std::uint32_t> seen;  // position, normal, part
    int material = 0, part = -1;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        std::string key;
        ls >> key;
        if (key == "v") {
            V3 v;
            ls >> v.x >> v.y >> v.z;
            p.push_back(v);
        } else if (key == "vn") {
            V3 v;
            ls >> v.x >> v.y >> v.z;
            n.push_back(v);
        } else if (key == "vt") {
            float u = 0, v = 0;
            ls >> u >> v;
            t.emplace_back(u, v);
        } else if (key == "mtllib") {
            std::string name;
            std::getline(ls >> std::ws, name);
            while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.pop_back();
            load_materials(file.parent_path() / path_from_utf8(name), m, names);
        } else if (key == "usemtl") {
            std::string name;
            ls >> name;
            const auto it = names.find(name);
            material = it == names.end() ? 0 : it->second;
        } else if (key == "o") {
            std::string name;
            ls >> name;
            part = -1;
            if (name.rfind("wheel", 0) == 0) {
                part = int(m.wheel.size());
                m.wheel.emplace_back();
            }
        } else if (key == "f") {
            struct Read { std::size_t v, n; float s, t; };
            std::vector<Read> face;
            std::string c;
            while (ls >> c) {
                int at[3] = {0, 0, 0};
                const char* s = c.c_str();
                for (int i = 0; i < 3; ++i) {
                    char* end = nullptr;
                    at[i] = int(std::strtol(s, &end, 10));
                    if (*end != '/') break;
                    s = end + 1;
                }
                auto pick = [](int i, std::size_t size) { return i > 0 ? std::size_t(i - 1) : size + std::size_t(std::ptrdiff_t(i)); };
                const std::size_t vi = pick(at[0], p.size()), ti = pick(at[1], t.size()), ni = pick(at[2], n.size());
                if (vi >= p.size()) return false;
                const bool uv = at[1] && ti < t.size();
                face.push_back({vi, at[2] && ni < n.size() ? ni : std::size_t(-1), uv ? t[ti].first : 0.0f, uv ? t[ti].second : 0.0f});
            }
            for (std::size_t i = 2; i < face.size(); ++i) {
                const Read q[3] = {face[0], face[i - 1], face[i]};
                std::size_t flat = std::size_t(-1);  // a normal for the corners that have none
                for (const Read& c3 : q) {
                    std::size_t ni = c3.n;
                    if (ni == std::size_t(-1)) {
                        if (flat == std::size_t(-1)) {
                            flat = n.size();
                            n.push_back(unit(cross(p[q[1].v] - p[q[0].v], p[q[2].v] - p[q[0].v])));
                        }
                        ni = flat;
                    }
                    const auto [it, added] = seen.try_emplace({c3.v, ni, std::size_t(part + 1)}, std::uint32_t(m.points.size()));
                    if (added) {
                        m.points.push_back({p[c3.v], n[ni]});
                        m.part.push_back(part);
                    }
                    m.corners.push_back({it->second, c3.s, c3.t});
                }
                m.material.push_back(material);
            }
        }
    }
    if (m.material.empty()) return false;
    if (m.materials.empty()) m.materials.emplace_back();
    for (int& q : m.material) q = std::clamp(q, 0, int(m.materials.size()) - 1);
    for (std::size_t w = 0; w < m.wheel.size(); ++w) {
        V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
        for (std::size_t i = 0; i < m.points.size(); ++i)
            if (m.part[i] == int(w)) {
                const V3 q = m.points[i].p;
                lo = {std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)};
                hi = {std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
            }
        m.wheel[w] = (lo + hi) * 0.5f;
        m.wheel_radius.push_back(std::max((hi.z - lo.z) * 0.5f, 0.1f));
    }
    for (const Point& c : m.points) m.radius = std::max(m.radius, std::sqrt(dot(c.p, c.p)));
    return true;
}

} // namespace

namespace {
struct Patch {  // straight-alpha ARGB pixels at a place in the output, each `step` output pixels wide
    int x = 0, y = 0, w = 0, h = 0, step = 1;
    std::vector<std::uint32_t> px;
};

struct Placed {  // a mesh in the world
    std::vector<Point> points;
    const Mesh* mesh = nullptr;
    V3 at, team;
    float sunlit = 1;
};

// A truck's shadow: how near the sun the nearest part of it is, seen from the sun.
struct ShadowMap {
    static constexpr int N = 128;
    V3 u, v, sun, at;
    float scale = 1;
    std::vector<float> depth;

    void build(const Placed& p, V3 to_sun) {
        sun = to_sun;
        at = p.at;
        u = unit(cross(sun, {0, 0, 1}));
        v = cross(sun, u);
        scale = float(N) / (p.mesh->radius * 2.0f + 2.0f);
        depth.assign(std::size_t(N) * N, -1e9f);
        std::vector<V3> seen(p.points.size());
        for (std::size_t i = 0; i < seen.size(); ++i) {
            const V3 q = p.points[i].p - at;
            seen[i] = {dot(q, u) * scale + N / 2.0f, dot(q, v) * scale + N / 2.0f, dot(q, sun)};
        }
        const std::vector<Corner>& corners = p.mesh->corners;
        for (std::size_t i = 0; i + 2 < corners.size(); i += 3) {
            float x[3], y[3], z[3];
            for (std::size_t k = 0; k < 3; ++k) {
                const V3& q = seen[corners[i + k].point];
                x[k] = q.x;
                y[k] = q.y;
                z[k] = q.z;
            }
            const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
            const int x0 = std::max(int(std::floor(std::min({x[0], x[1], x[2]}))), 0), x1 = std::min(int(std::ceil(std::max({x[0], x[1], x[2]}))), N - 1);
            const int y0 = std::max(int(std::floor(std::min({y[0], y[1], y[2]}))), 0), y1 = std::min(int(std::ceil(std::max({y[0], y[1], y[2]}))), N - 1);
            if (std::fabs(area) < 1e-6f) continue;
            const float inv = 1.0f / area;
            for (int yy = y0; yy <= y1; ++yy)
                for (int xx = x0; xx <= x1; ++xx) {
                    const float px = float(xx) + 0.5f, py = float(yy) + 0.5f;
                    const float b = ((px - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (py - y[0])) * inv;
                    const float c = ((x[1] - x[0]) * (py - y[0]) - (px - x[0]) * (y[1] - y[0])) * inv;
                    if (b < -0.02f || c < -0.02f || b + c > 1.02f) continue;
                    float& d = depth[std::size_t(yy) * N + std::size_t(xx)];
                    d = std::max(d, z[0] + b * (z[1] - z[0]) + c * (z[2] - z[0]));
                }
        }
    }
    // How much of the sun a point loses to this truck, 0-1.
    float at_point(V3 p, float bias) const {
        const V3 q = p - at;
        const float x = dot(q, u) * scale + N / 2.0f - 0.5f, y = dot(q, v) * scale + N / 2.0f - 0.5f, z = dot(q, sun) + bias;
        const int xi = int(std::floor(x)), yi = int(std::floor(y));
        if (xi < 0 || yi < 0 || xi >= N - 1 || yi >= N - 1) return 0;
        const float fx = x - float(xi), fy = y - float(yi);
        const float* d = &depth[std::size_t(yi) * N + std::size_t(xi)];
        auto hit = [&](float a) { return a > z ? 1.0f : 0.0f; };
        return (hit(d[0]) * (1 - fx) + hit(d[1]) * fx) * (1 - fy) + (hit(d[N]) * (1 - fx) + hit(d[N + 1]) * fx) * fy;
    }
};

} // namespace

std::uint64_t view_hash(const TileSet& tiles, const std::vector<TileSpan>& spans) {
    std::uint64_t h = 1469598103934665603ull;
    for (const TileSpan& s : spans) {
        const std::uint64_t t = s.tile < tiles.hashes.size() ? tiles.hashes[s.tile] : 0;
        h = (h ^ (t + std::uint64_t(s.fx | s.fy << 8))) * 1099511628211ull;
        h ^= h >> 31;
    }
    return h;
}

float palette_light(const std::uint16_t* pens, const std::uint32_t* palette) {
    std::array<int, 64> count{};
    int n = 0;
    for (int i = 0; i < kW * kH; i += 7, ++n) ++count[pens[i] & 0x3f];
    float sum = 0;
    for (std::size_t i = 0; i < 64; ++i) {
        const std::uint32_t c = palette[i];
        sum += float(count[i]) * (0.3f * float(c >> 16 & 255) + 0.59f * float(c >> 8 & 255) + 0.11f * float(c & 255));
    }
    return sum / float(n);
}

struct HdScenes::Scene {
    std::vector<Picture> back;  // the background, and halves of it down to about the original's size
    int dw = 0, dh = 0;
    std::vector<float> height;
    std::vector<std::uint8_t> sunlit;
    Mesh truck, money, nitro;
    Picture puff;
    std::array<V3, 4> team{V3{0.62f, 0.012f, 0.01f}, V3{0.8f, 0.5f, 0.02f}, V3{0.02f, 0.09f, 0.55f}, V3{0.42f, 0.44f, 0.47f}};
    V3 dust{0.55f, 0.36f, 0.2f}, smoke{0.85f, 0.85f, 0.85f}, splash{0.6f, 0.75f, 0.9f}, flag{0.03f, 0.12f, 0.6f};
    V3 sun = unit({0.62f, 0.3f, 0.6f}), sun_light{4.3f, 3.65f, 2.85f}, sky{0.62f, 0.74f, 0.98f}, bounce{0.5f, 0.27f, 0.13f};
    float exposure = 0.62f, saturation = 1.12f, light = 0;

    float height_at(float sx, float sy) const {
        const int x = std::clamp(int(sx * float(dw) / float(kW)), 0, dw - 1), y = std::clamp(int(sy * float(dh) / float(kH)), 0, dh - 1);
        return height[std::size_t(y) * std::size_t(dw) + std::size_t(x)];
    }
    float sun_at(float sx, float sy) const {
        const int x = std::clamp(int(sx * float(dw) / float(kW)), 0, dw - 1), y = std::clamp(int(sy * float(dh) / float(kH)), 0, dh - 1);
        return float(sunlit[std::size_t(y) * std::size_t(dw) + std::size_t(x)]) / 255.0f;
    }
    // Light to a display colour, as the background's renderer does it.
    std::uint32_t display(V3 c) const {
        auto curve = [](float x) { return clamp01((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f)); };
        c = {curve(c.x * exposure), curve(c.y * exposure), curve(c.z * exposure)};
        const float l = 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
        const auto& t = display_table();
        auto out = [&](float v) { return std::uint32_t(t[std::size_t(clamp01(l + (v - l) * saturation) * 1024.0f)]); };
        return out(c.x) << 16 | out(c.y) << 8 | out(c.z);
    }

    // Draws a mesh, k output pixels to one of the game's, hidden where the scene stands in
    // front of it; and its shadow on the ground.
    Patch draw_mesh(const Placed& p, const ShadowMap& shadow, float k, int out_w, int out_h) const;
    Patch draw_shadow(const ShadowMap& shadow, float ground, float contact, const M3& turn, float k, int out_w, int out_h) const;

    static std::shared_ptr<Scene> load(const std::filesystem::path& dir);
};

namespace {
std::map<std::string, std::string> read_values(const std::filesystem::path& file) {
    std::map<std::string, std::string> v;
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
        v[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    return v;
}
} // namespace

std::shared_ptr<HdScenes::Scene> HdScenes::Scene::load(const std::filesystem::path& dir) {
    const auto v = read_values(dir / "scene.txt");
    auto s = std::make_shared<Scene>();
    auto file = [&](const char* key) {
        const auto it = v.find(key);
        return it == v.end() ? std::filesystem::path() : dir / path_from_utf8(it->second);
    };
    auto colour = [&](const char* key, V3& c) {
        const auto it = v.find(key);
        if (it != v.end()) std::istringstream(it->second) >> c.x >> c.y >> c.z;
    };
    auto number = [&](const char* key, float& f) {
        const auto it = v.find(key);
        if (it != v.end()) std::istringstream(it->second) >> f;
    };
    colour("team_red", s->team[0]);
    colour("team_yellow", s->team[1]);
    colour("team_blue", s->team[2]);
    colour("team_grey", s->team[3]);
    colour("dust", s->dust);
    colour("smoke", s->smoke);
    colour("splash", s->splash);
    colour("flag", s->flag);
    colour("sun", s->sun);
    s->sun = unit(s->sun);
    if (s->sun.z < 0.1f) s->sun = unit({s->sun.x, s->sun.y, 0.1f});
    colour("sun_light", s->sun_light);
    colour("sky_light", s->sky);
    colour("bounce_light", s->bounce);
    number("exposure", s->exposure);
    number("saturation", s->saturation);
    number("light", s->light);

    Picture back = load_picture(file("background"));
    if (back.empty() || back.w < kW || back.h < kH) {
        SDL_Log("HD scene %s: no background picture", path_to_utf8(dir).c_str());
        return nullptr;
    }
    s->back.push_back(std::move(back));
    while (s->back.back().w >= kW * 4) {  // halves, so that a smaller window stays smooth
        const Picture& a = s->back.back();
        Picture b;
        b.w = a.w / 2;
        b.h = a.h / 2;
        b.px.resize(std::size_t(b.w) * std::size_t(b.h));
        for (int y = 0; y < b.h; ++y) {
            const std::uint32_t* p = &a.px[std::size_t(y * 2) * std::size_t(a.w)];
            const std::uint32_t* q = p + a.w;
            for (int x = 0; x < b.w; ++x, p += 2, q += 2) {
                std::uint32_t c = 0xff000000u;
                for (int sh = 0; sh <= 16; sh += 8)
                    c |= ((((p[0] >> sh) & 255) + ((p[1] >> sh) & 255) + ((q[0] >> sh) & 255) + ((q[1] >> sh) & 255) + 2) >> 2) << sh;
                b.px[std::size_t(y) * std::size_t(b.w) + std::size_t(x)] = c;
            }
        }
        s->back.push_back(std::move(b));
    }
    const Picture depth = load_picture(file("depth"));
    if (depth.empty()) {  // nothing hides a truck, and the sun is out everywhere
        s->dw = s->dh = 1;
        s->height = {-100.0f};
        s->sunlit = {255};
    } else {
        s->dw = depth.w;
        s->dh = depth.h;
        s->height.reserve(depth.px.size());
        s->sunlit.reserve(depth.px.size());
        for (const std::uint32_t c : depth.px) {
            s->height.push_back(float(c >> 8 & 0xffff) / 256.0f - 128.0f);
            s->sunlit.push_back(std::uint8_t(c));
        }
    }
    if (!load_mesh(file("truck"), s->truck)) SDL_Log("HD scene %s: no truck model: trucks stay as they are", path_to_utf8(dir).c_str());
    load_mesh(file("money"), s->money);
    load_mesh(file("nitro"), s->nitro);
    s->puff = load_picture(file("puff"));
    return s;
}

// --- drawing ---------------------------------------------------------------------------------

namespace {

enum class Kind { Keep, Hide, Truck, Flag, Money, Nitro, Dust, Smoke, Splash };

// What a sprite of the game is, from which picture it uses (rev 4's numbers): the low 4 bits
// are the ROM bank, and pictures are grouped by bank.
Kind kind_of(const FrameSprite& s) {
    const int bank = s.id & 15;
    if (s.posed) return Kind::Truck;
    if (bank == 0xd && s.id >= kTruckShadows && s.id < kTruckShadows + 32 * 16) return Kind::Hide;
    if (bank == 7 && s.id >= 0x4127 && s.id <= 0x4167) return Kind::Flag;
    if (bank == 7 && s.id >= 0x42a7 && s.id <= 0x4427) return Kind::Hide;  // the starter: he is in the scene
    if (s.id == 0x4007 && s.flags == 0x0a) return Kind::Money;
    if (s.id == 0x44f7 && s.flags == 0x0a) return Kind::Nitro;
    if (bank == 7 && s.id >= 0x4177 && s.id <= 0x41d7) return Kind::Dust;
    if (bank == 7 && s.id >= 0x41e7 && s.id <= 0x4287) return Kind::Smoke;
    if (bank == 6 && s.id >= 0x41d6 && s.id <= 0x43f6) return Kind::Splash;
    if ((s.flags & 0x0f) == 0x0a) return Kind::Hide;  // pieces of the scenery drawn over trucks
    return Kind::Keep;
}

} // namespace

Patch HdScenes::Scene::draw_mesh(const Placed& p, const ShadowMap& shadow, float k, int out_w, int out_h) const {
    Patch out;
    const std::vector<Corner>& corners = p.mesh->corners;
    const std::size_t n = p.points.size();
    const int ss = k < 2.5f ? 3 : 2;  // samples across an output pixel
    const float ks = k * float(ss);
    const V3 half = unit(sun + kToEye);
    std::vector<float> sx(n), sy(n);
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (std::size_t i = 0; i < n; ++i) {
        project(p.points[i].p, sx[i], sy[i]);
        x0 = std::min(x0, sx[i]);
        x1 = std::max(x1, sx[i]);
        y0 = std::min(y0, sy[i]);
        y1 = std::max(y1, sy[i]);
    }
    out.x = std::max(int(std::floor(x0 * k)) - 1, 0);
    out.y = std::max(int(std::floor(y0 * k)) - 1, 0);
    out.w = std::min(int(std::ceil(x1 * k)) + 1, out_w) - out.x;
    out.h = std::min(int(std::ceil(y1 * k)) + 1, out_h) - out.y;
    if (out.w <= 0 || out.h <= 0) return {};
    const int w = out.w * ss, h = out.h * ss;
    struct Sample { float z = -1e9f, b = 0, c = 0; int tri = -1; };
    std::vector<Sample> buf(std::size_t(w) * std::size_t(h));
    const float ox = float(out.x * ss), oy = float(out.y * ss);
    for (std::size_t i = 0; i + 2 < corners.size(); i += 3) {
        const std::uint32_t ia = corners[i].point, ib = corners[i + 1].point, ic = corners[i + 2].point;
        const float ax = sx[ia] * ks - ox, ay = sy[ia] * ks - oy, bx = sx[ib] * ks - ox, by = sy[ib] * ks - oy,
                    cx = sx[ic] * ks - ox, cy = sy[ic] * ks - oy;
        const float area = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay);
        if (std::fabs(area) < 1e-6f) continue;
        const int px0 = std::max(int(std::ceil(std::min({ax, bx, cx}) - 0.5f)), 0), px1 = std::min(int(std::floor(std::max({ax, bx, cx}) - 0.5f)), w - 1);
        const int py0 = std::max(int(std::ceil(std::min({ay, by, cy}) - 0.5f)), 0), py1 = std::min(int(std::floor(std::max({ay, by, cy}) - 0.5f)), h - 1);
        const float inv = 1.0f / area, za = p.points[ia].p.z, zb = p.points[ib].p.z - za, zc = p.points[ic].p.z - za;
        for (int y = py0; y <= py1; ++y)
            for (int x = px0; x <= px1; ++x) {
                const float qx = float(x) + 0.5f - ax, qy = float(y) + 0.5f - ay;
                const float b = (qx * (cy - ay) - (cx - ax) * qy) * inv, c = ((bx - ax) * qy - qx * (by - ay)) * inv;
                if (b < 0 || c < 0 || b + c > 1) continue;
                const float z = za + b * zb + c * zc;
                Sample& s = buf[std::size_t(y) * std::size_t(w) + std::size_t(x)];
                if (z > s.z) s = {z, b, c, int(i / 3)};
            }
    }
    out.px.assign(std::size_t(out.w) * std::size_t(out.h), 0);
    auto shade_rows = [&](int from, int to) {
        for (int y = from; y < to; ++y)
        for (int x = 0; x < out.w; ++x) {
            int hits = 0;
            std::uint32_t sum[3] = {0, 0, 0};
            for (int j = 0; j < ss; ++j)
                for (int i = 0; i < ss; ++i) {
                    const int px = x * ss + i, py = y * ss + j;
                    const Sample& s = buf[std::size_t(py) * std::size_t(w) + std::size_t(px)];
                    if (s.tri < 0) continue;
                    const float gx = (float(px) + 0.5f + ox) / ks, gy = (float(py) + 0.5f + oy) / ks;
                    if (height_at(gx, gy) > s.z + 1.2f + kSettle) continue;  // behind the scenery
                    ++hits;
                    const Corner* q = &corners[std::size_t(s.tri) * 3];
                    const float a = 1 - s.b - s.c;
                    V3 nrm = unit(p.points[q[0].point].n * a + p.points[q[1].point].n * s.b + p.points[q[2].point].n * s.c);
                    if (dot(nrm, kToEye) < 0) nrm = nrm * -1.0f;
                    const Material& m = p.mesh->materials[std::size_t(p.mesh->material[std::size_t(s.tri)])];
                    V3 base = m.colour;
                    float own = m.team ? 0.0f : 1.0f;
                    if (!m.texels.empty()) {
                        const float u = q[0].u * a + q[1].u * s.b + q[2].u * s.c, v = q[0].v * a + q[1].v * s.b + q[2].v * s.c;
                        const int tx = std::clamp(int(u * float(m.tw)), 0, m.tw - 1), ty = std::clamp(int((1 - v) * float(m.th)), 0, m.th - 1);
                        const Texel& t = m.texels[std::size_t(ty) * std::size_t(m.tw) + std::size_t(tx)];
                        base = base * t.colour;
                        if (m.team) own = t.own;
                    }
                    base = base * (p.team * (1 - own) + V3{own, own, own});
                    const V3 world = unproject(gx, gy, s.z);
                    const float ndl = std::max(dot(nrm, sun), 0.0f);
                    const float lit = ndl > 0 ? p.sunlit * (1 - shadow.at_point(world + nrm * 0.12f, 0.3f)) : 0.0f;
                    const float up = nrm.z * 0.5f + 0.5f;
                    const V3 around = sky * up + bounce * ((1 - up) * (0.35f + 0.65f * p.sunlit));
                    V3 seen_light = base * (sun_light * (ndl * lit) + around);
                    if (m.shine > 0) {
                        const float nv = std::max(dot(nrm, kToEye), 0.0f), g = 1 - nv, f = 0.04f + 0.96f * g * g * g * g * g;
                        const float gl = lit > 0 ? std::pow(std::max(dot(nrm, half), 0.0f), m.gloss) * (m.gloss + 8) / 25.0f : 0.0f;
                        const V3 mirror = nrm * (2 * dot(nrm, kToEye)) - kToEye;
                        const V3 seen = mirror.z > 0 ? sky * 1.25f : bounce;
                        seen_light = seen_light + (sun_light * (gl * lit * ndl) + seen) * (m.shine * f);
                        if (m.gloss < 100 && m.shine > 1) seen_light = seen_light + base * seen * 0.5f;
                    }
                    const std::uint32_t c = display(seen_light);
                    sum[0] += c >> 16;
                    sum[1] += c >> 8 & 255;
                    sum[2] += c & 255;
                }
            if (!hits) continue;
            const auto hn = std::uint32_t(hits);
            out.px[std::size_t(y) * std::size_t(out.w) + std::size_t(x)] =
                std::uint32_t(hits * 255 / (ss * ss)) << 24 | (sum[0] / hn) << 16 | (sum[1] / hn) << 8 | sum[2] / hn;
        }
    };
    // Large pictures in strips, on a thread each.
    const int strips = std::clamp(w * h / 60000, 1, 6);
    std::vector<std::future<void>> others;
    for (int i = 1; i < strips; ++i)
        others.push_back(std::async(std::launch::async, shade_rows, out.h * i / strips, out.h * (i + 1) / strips));
    shade_rows(0, out.h / strips);
    for (auto& o : others) o.get();
    return out;
}

Patch HdScenes::Scene::draw_shadow(const ShadowMap& shadow, float ground, float contact, const M3& turn, float k, int out_w, int out_h) const {
    Patch out;
    const float reach = float(ShadowMap::N) / shadow.scale * 0.5f;
    // Where the middle of the shadow falls, and as far around it as the mesh's size.
    const float drop = std::max(shadow.at.z - ground, 0.0f) / sun.z;
    const V3 mid = shadow.at - sun * drop;
    float cx, cy;
    project({mid.x, mid.y, ground}, cx, cy);
    const float stretch = 1.0f / sun.z;
    out.step = k < 3 ? 1 : 2;
    const float g = k / float(out.step);
    const float rx = reach * (1 + kShear * 0.5f) * stretch, ry = reach * kDepthY * stretch + 6;
    out.x = std::max(int((cx - rx) * g), 0);
    out.y = std::max(int((cy - ry) * g), 0);
    out.w = std::min(int((cx + rx) * g) + 2, out_w / out.step) - out.x;
    out.h = std::min(int((cy + ry) * g) + 2, out_h / out.step) - out.y;
    if (out.w <= 2 || out.h <= 2) return {};
    out.px.assign(std::size_t(out.w) * std::size_t(out.h), 0);
    for (int y = 1; y + 1 < out.h; ++y)
        for (int x = 1; x + 1 < out.w; ++x) {
            const float sx = (float(x + out.x) + 0.5f) / g, sy = (float(y + out.y) + 0.5f) / g;
            const V3 p = unproject(sx, sy, height_at(sx, sy));
            float a = 0;
            const float lit = clamp01(sun_at(sx, sy) * 2.0f - 0.3f);
            if (lit > 0) {
                const float e = 0.3f;
                a = 0.25f * (shadow.at_point({p.x - e, p.y - e, p.z}, 0.25f) + shadow.at_point({p.x + e, p.y - e, p.z}, 0.25f) +
                             shadow.at_point({p.x - e, p.y + e, p.z}, 0.25f) + shadow.at_point({p.x + e, p.y + e, p.z}, 0.25f));
                a *= 0.66f * lit;
            }
            if (contact > 0) {  // the light a truck near the ground keeps off it
                const V3 q = turn.back(p - shadow.at);
                const float far = std::max(std::fabs(q.x) / 8.5f, std::fabs(q.y) / 4.6f);
                a = 1 - (1 - a) * (1 - contact * clamp01((1.25f - far) / 0.6f));
            }
            out.px[std::size_t(y) * std::size_t(out.w) + std::size_t(x)] = std::uint32_t(a * 255.0f + 0.5f) << 24;
        }
    out.x *= out.step;
    out.y *= out.step;
    return out;
}

struct HdScenes::Layer {
    SDL_Texture* tex = nullptr;
    int tw = 0, th = 0;
    SDL_FRect src{}, dst{};
    float angle = 0;
    bool puff = false;
    V3 tint{1, 1, 1};
    float alpha = 1;
};

HdScenes::HdScenes() = default;
HdScenes::~HdScenes() { clear(); }

void HdScenes::release_textures() {
    for (SDL_Texture** t : {&back_, &puff_, &text_}) {
        if (*t) SDL_DestroyTexture(*t);
        *t = nullptr;
    }
    for (Layer& l : layers_)
        if (l.tex) SDL_DestroyTexture(l.tex);
    layers_.clear();
    layers_used_ = 0;
    for (SDL_Texture*& t : soft_) {
        if (t) SDL_DestroyTexture(t);
        t = nullptr;
    }
    soft_w_ = soft_h_ = 0;
    back_level_ = -1;
    back_scene_ = nullptr;
    drawn_serial_ = 0;
}

void HdScenes::clear() {
    release_textures();
    entries_.clear();  // waits for any still loading
    scene_.reset();
    scene_view_ = 0;
    lean_.clear();
}

int HdScenes::load(const std::filesystem::path& pack) {
    clear();
    std::error_code ec;
    std::vector<std::filesystem::path> dirs;
    for (const auto& e : std::filesystem::directory_iterator(pack / "scenes", ec))
        if (e.is_directory(ec)) dirs.push_back(e.path());
    std::sort(dirs.begin(), dirs.end());
    for (const auto& d : dirs) {
        const auto v = read_values(d / "scene.txt");
        const auto it = v.find("view");
        if (it == v.end()) continue;
        Entry e;
        e.view = std::strtoull(it->second.c_str(), nullptr, 16);
        e.dir = d;
        entries_.push_back(std::move(e));
    }
    return int(entries_.size());
}

HdScenes::Scene* HdScenes::scene_for(std::uint64_t view) {
    if (scene_ && scene_view_ == view) return scene_.get();
    for (Entry& e : entries_) {
        if (e.view != view || e.failed) continue;
        if (!e.loading.valid()) {
            e.loading = std::async(std::launch::async, [dir = e.dir] { return Scene::load(dir); });
            return nullptr;
        }
        if (e.loading.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return nullptr;
        std::shared_ptr<Scene> s = e.loading.get();
        if (!s) {
            e.failed = true;
            return nullptr;
        }
        scene_ = std::move(s);
        scene_view_ = view;
        release_textures();
        return scene_.get();
    }
    return nullptr;
}

bool HdScenes::wait(std::uint64_t view) {
    if (scene_for(view)) return true;
    for (Entry& e : entries_)
        if (e.view == view && e.loading.valid()) e.loading.wait();
    return scene_for(view) != nullptr;
}

namespace {

std::int16_t between(std::int16_t a, std::int16_t b, float t) { return std::int16_t(std::lround(float(a) + float(b - a) * t)); }
float turn_between(std::uint16_t a, std::uint16_t b, float t) {  // the short way round, in radians
    const float d = float(std::int16_t(std::uint16_t(b - a)));
    return (float(a) + d * t) * (6.2831853f / 65536.0f);
}

M3 about(int axis, float angle) {
    const float c = std::cos(angle), s = std::sin(angle);
    if (axis == 0) return {{1, 0, 0}, {0, c, s}, {0, -s, c}};
    if (axis == 1) return {{c, 0, -s}, {0, 1, 0}, {s, 0, c}};
    return {{c, s, 0}, {-s, c, 0}, {0, 0, 1}};
}

// The game leaves a few dots of its splashes and dust behind where they overlap, which no
// sprite of the picture accounts for: groups of a few pixels beside something replaced.
std::vector<std::uint8_t> find_specks(const HdScenes::Frame& f, const std::vector<bool>& replaced) {
    constexpr std::size_t kMost = 24;
    constexpr int kNear = 16;
    std::vector<std::uint8_t> specks(std::size_t(kW) * kH, 0), seen(specks.size(), 0);
    if (!f.sprite_at || !f.sprites) return specks;
    auto loose = [&](int x, int y) {
        const std::size_t i = std::size_t(y) * kW + std::size_t(x);
        return x >= 0 && y >= 0 && x < kW && y < kH && !seen[i] && (f.pens[i] >> 6) && !f.sprite_at[i];
    };
    std::vector<int> group;
    for (int i = 0; i < kW * kH; ++i) {
        if (!loose(i % kW, i / kW)) continue;
        group.assign(1, i);
        seen[std::size_t(i)] = 1;
        for (std::size_t n = 0; n < group.size(); ++n) {
            const int x = group[n] % kW, y = group[n] / kW;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if (loose(x + dx, y + dy)) {
                        group.push_back((y + dy) * kW + x + dx);
                        seen[std::size_t(group.back())] = 1;
                    }
        }
        if (group.size() > kMost) continue;
        const int x = i % kW, y = i / kW;
        for (std::size_t s = 0; s < f.sprites->size() && s < replaced.size(); ++s) {
            const FrameSprite& b = (*f.sprites)[s];
            if (!replaced[s] || x < b.left - kNear || x >= b.left + b.width + kNear || y < b.top - kNear || y >= b.top + b.height + kNear) continue;
            for (const int g : group) specks[std::size_t(g)] = 1;
            break;
        }
    }
    return specks;
}

// A flag on a pole, `t` seconds into its flutter, bent to the right by `lean` (-1 to 1), as
// the flags are when a truck runs into them.
Mesh make_flag(V3 colour, float height, float lean, float t) {
    Mesh m;
    m.materials.resize(2);
    m.materials[0].colour = {0.75f, 0.75f, 0.76f};
    m.materials[1].colour = colour;
    m.radius = height * 1.1f;
    auto quad = [&](const V3 (&p)[4], const V3 (&n)[4], int mat) {
        const auto first = std::uint32_t(m.points.size());
        for (int i = 0; i < 4; ++i) {
            m.points.push_back({p[i], n[i]});
            m.part.push_back(-1);
        }
        for (const std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) m.corners.push_back({first + i, 0, 0});
        m.material.insert(m.material.end(), 2, mat);
    };
    constexpr int kSides = 6;
    for (int i = 0; i < kSides; ++i) {
        const float a = 6.2831853f * float(i) / kSides, b = 6.2831853f * float(i + 1) / kSides, r = 0.26f;
        const V3 na{std::cos(a), std::sin(a), 0}, nb{std::cos(b), std::sin(b), 0};
        for (int j = 0; j < 5; ++j) {
            const V3 lo{0, 0, height * float(j) / 5}, hi{0, 0, height * float(j + 1) / 5};
            quad({na * r + lo, nb * r + lo, nb * r + hi, na * r + hi}, {na, nb, nb, na}, 0);
        }
    }
    constexpr int kAcross = 12, kDown = 4;
    const float wide = height * 0.30f, tall = height * 0.21f;
    auto at = [&](int i, int j) {
        const float u = float(i) / kAcross, v = float(j) / kDown;
        const float wave = std::sin(u * 7.5f - t * 9.0f + v * 0.8f) * (0.3f + u) * wide * 0.11f;
        return V3{u * wide * 0.97f, wave, height - 0.4f - v * tall - u * u * tall * 0.10f + std::sin(u * 6 - t * 9.0f) * u * 0.25f};
    };
    for (int i = 0; i < kAcross; ++i)
        for (int j = 0; j < kDown; ++j) {
            const V3 p[4] = {at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)};
            auto normal = [&](int a, int b) { return unit(cross(at(a + 1, b) - at(a, b), at(a, b + 1) - at(a, b))); };
            const V3 nrm[4] = {normal(i, j), normal(i + 1, j), normal(i + 1, j + 1), normal(i, j + 1)};
            quad(p, nrm, 1);
        }
    for (Point& c : m.points) {
        const float up = c.p.z / height;
        c.p.x += lean * 0.45f * height * up * up;
        c.p.z -= std::fabs(lean) * 0.10f * height * up * up;
    }
    return m;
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

} // namespace

void HdScenes::paint(SDL_Renderer* r, float x, float y, float w, float h) {
    const SDL_FRect whole{x, y, w, h};
    SDL_SetTextureColorModFloat(back_, fade_, fade_, fade_);
    SDL_RenderTexture(r, back_, nullptr, &whole);
    SDL_Rect old{};
    const bool clipped = SDL_RenderClipEnabled(r);
    if (clipped) SDL_GetRenderClipRect(r, &old);
    const SDL_Rect clip{int(x), int(y), int(w), int(h)};
    SDL_SetRenderClipRect(r, &clip);
    const auto& show = display_table();
    for (std::size_t i = 0; i < layers_used_; ++i) {
        Layer& l = layers_[i];
        const SDL_FRect at{x + l.dst.x, y + l.dst.y, l.dst.w, l.dst.h};
        if (l.puff) {
            auto mod = [&](float v) { return Uint8(float(show[std::size_t(clamp01(v) * 1024)]) * fade_); };
            SDL_SetTextureColorMod(puff_, mod(l.tint.x), mod(l.tint.y), mod(l.tint.z));
            SDL_SetTextureAlphaModFloat(puff_, l.alpha);
            SDL_RenderTextureRotated(r, puff_, &l.src, &at, double(l.angle), nullptr, SDL_FLIP_NONE);
        } else {
            SDL_SetTextureColorModFloat(l.tex, fade_, fade_, fade_);
            SDL_RenderTexture(r, l.tex, &l.src, &at);
        }
    }
    SDL_SetRenderClipRect(r, clipped ? &old : nullptr);
}

// What tilt-shift keeps in focus: the players' trucks, all of them, followed smoothly. With
// nobody playing, the middle of the screen.
void HdScenes::follow(const Frame& f, bool jump) {
    float lo = 1e9f, hi = -1e9f;
    for (const FrameSprite& s : *f.sprites) {
        if (!s.posed || s.gone || !s.human) continue;
        lo = std::min(lo, float(s.y));
        hi = std::max(hi, float(s.y));
    }
    const bool anyone = lo <= hi;
    const float want = anyone ? std::clamp((lo + hi) / 2, 30.0f, float(kH) - 30.0f) : float(kH) / 2, reach = anyone ? (hi - lo) / 2 : 0.0f;
    const float part = jump ? 1.0f : 0.07f;
    focus_ += (want - focus_) * part;
    focus_reach_ += (reach - focus_reach_) * part;
}

bool HdScenes::make_soft(SDL_Renderer* r, int w, int h) {
    if (soft_[0] && soft_w_ == w && soft_h_ == h) return true;
    static constexpr int kSmaller[] = {1, 2, 2, 4};
    for (std::size_t i = 0; i < soft_.size(); ++i) {
        if (soft_[i]) SDL_DestroyTexture(soft_[i]);
        soft_[i] = make_texture(r, (w + kSmaller[i] - 1) / kSmaller[i], (h + kSmaller[i] - 1) / kSmaller[i], SDL_TEXTUREACCESS_TARGET);
        if (!soft_[i]) {
            soft_[0] = nullptr;
            return false;
        }
    }
    soft_w_ = w;
    soft_h_ = h;
    return true;
}

// The picture like a photo of a model through a tilted lens: sharp in a band across it, and
// softer the farther above and below that. False when it can't be drawn here.
bool HdScenes::paint_tilted(SDL_Renderer* r, const SDL_FRect& dst, int strength) {
    const int w = int(dst.w), h = int(dst.h);
    if (!make_soft(r, w, h)) return false;
    SDL_Texture* const before = SDL_GetRenderTarget(r);
    if (!SDL_SetRenderTarget(r, soft_[0])) return false;
    paint(r, 0, 0, dst.w, dst.h);

    // Each softer copy is the one before it spread over a disc, as a lens spreads a point:
    // drawn at 20 places with weights that leave every one an equal share.
    const float most = (strength > 1 ? 3.4f : 1.8f) * dst.w / float(kW);  // the disc's radius at its largest
    static constexpr float kSpread[] = {0, 0.24f, 0.42f, 0.84f};
    for (std::size_t i = 1; i < soft_.size(); ++i) {
        SDL_SetRenderTarget(r, soft_[i]);
        float tw = 0, th = 0;
        SDL_GetTextureSize(soft_[i], &tw, &th);
        const float spread = most * kSpread[i] * tw / dst.w;
        constexpr int kPlaces = 20;
        for (int p = 0; p < kPlaces; ++p) {
            const float out = p == 0 ? 0.0f : spread * std::sqrt((float(p) + 0.5f) / float(kPlaces)), turn = float(p) * 2.3999632f;
            const SDL_FRect at{out * std::cos(turn), out * std::sin(turn), tw, th};
            SDL_SetTextureBlendMode(soft_[i - 1], p == 0 ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
            SDL_SetTextureAlphaModFloat(soft_[i - 1], 1.0f / float(p + 1));
            SDL_RenderTexture(r, soft_[i - 1], nullptr, &at);
        }
        SDL_SetTextureAlphaModFloat(soft_[i - 1], 1);
    }
    SDL_SetRenderTarget(r, before);

    SDL_SetTextureBlendMode(soft_[0], SDL_BLENDMODE_NONE);
    SDL_RenderTexture(r, soft_[0], nullptr, &dst);
    // Each softer copy over the sharper ones, coming in where the focus is farther away.
    constexpr int kRows = 60;
    const float sharp = focus_reach_ + (strength > 1 ? 17.0f : 24.0f), fall = strength > 1 ? 82.0f : 100.0f;
    std::array<SDL_Vertex, 2 * (kRows + 1)> corner{};
    std::array<int, 6 * kRows> index{};
    for (int y = 0; y < kRows; ++y) {
        const int a = y * 2, six[] = {a, a + 1, a + 2, a + 1, a + 3, a + 2};
        std::copy(std::begin(six), std::end(six), index.begin() + y * 6);
    }
    for (int i = 1; i <= kSofter; ++i) {
        for (int y = 0; y <= kRows; ++y) {
            const float v = float(y) / kRows, far = clamp01((std::fabs(v * float(kH) - focus_) - sharp) / fall);
            const float soft = far * (2 - far) * float(kSofter);
            for (int x = 0; x < 2; ++x) {
                SDL_Vertex& c = corner[std::size_t(y * 2 + x)];
                c.position = {dst.x + float(x) * dst.w, dst.y + v * dst.h};
                c.tex_coord = {float(x), v};
                c.color = {1, 1, 1, clamp01(soft - float(i - 1))};
            }
        }
        SDL_SetTextureBlendMode(soft_[std::size_t(i)], SDL_BLENDMODE_BLEND);
        SDL_RenderGeometry(r, soft_[std::size_t(i)], corner.data(), int(corner.size()), index.data(), int(index.size()));
    }
    return true;
}

bool HdScenes::draw(SDL_Renderer* r, const Frame& f, const SDL_FRect& dst, const std::uint32_t* adjust, std::uint64_t adjust_key) {
    if (entries_.empty() || dst.w < 8 || dst.h < 8) return false;
    if (r != renderer_) {
        release_textures();
        renderer_ = r;
    }
    Scene* scene = scene_for(f.view);
    if (!scene) return false;
    if (!adjust) adjust_key = 0;
    auto tune = [&](std::uint32_t c) {
        return adjust ? (c & 0xff000000u) | (adjust[(c >> 6 & 0x3f000) | (c >> 4 & 0xfc0) | (c >> 2 & 0x3f)] & 0xffffffu) : c;
    };

    // The background, from the smallest of its sizes that is no smaller than shown.
    int level = 0;
    while (level + 1 < int(scene->back.size()) && float(scene->back[std::size_t(level + 1)].w) >= dst.w - 1) ++level;
    if (!back_ || back_scene_ != scene || back_level_ != level || back_key_ != adjust_key) {
        if (back_) SDL_DestroyTexture(back_);
        const Picture& p = scene->back[std::size_t(level)];
        back_ = make_texture(r, p.w, p.h, SDL_TEXTUREACCESS_STATIC);
        if (!back_) return false;
        SDL_SetTextureBlendMode(back_, SDL_BLENDMODE_NONE);
        if (adjust) {
            std::vector<std::uint32_t> px(p.px.size());
            std::transform(p.px.begin(), p.px.end(), px.begin(), tune);
            SDL_UpdateTexture(back_, nullptr, px.data(), p.w * 4);
        } else {
            SDL_UpdateTexture(back_, nullptr, p.px.data(), p.w * 4);
        }
        back_scene_ = scene;
        back_level_ = level;
        back_key_ = adjust_key;
    }
    if (!puff_ && !scene->puff.empty()) {
        puff_ = make_texture(r, scene->puff.w, scene->puff.h, SDL_TEXTUREACCESS_STATIC);
        if (puff_) SDL_UpdateTexture(puff_, nullptr, scene->puff.px.data(), scene->puff.w * 4);
    }

    const int out_w = int(dst.w), out_h = int(dst.h);
    const float k = dst.w / float(kW);
    if (drawn_serial_ != f.serial || drawn_key_ != adjust_key || drawn_w_ != out_w || drawn_h_ != out_h) {
        const bool moved = drawn_serial_ != f.serial;
        if (moved) follow(f, f.serial - drawn_serial_ > 30);
        drawn_serial_ = f.serial;
        drawn_key_ = adjust_key;
        drawn_w_ = out_w;
        drawn_h_ = out_h;
        fade_ = scene->light > 0 ? clamp01(palette_light(f.pens, f.palette) / scene->light) : 1.0f;
        if (fade_ > 0.97f) fade_ = 1.0f;

        // Each truck and flag on a thread of its own: its shadow and its picture.
        struct Solid { Patch shadow, body; };
        std::vector<std::pair<const FrameSprite*, std::future<Solid>>> solids;
        std::vector<const FrameSprite*> order;
        std::vector<bool> replaced;
        const float t = f.period > 0 ? clamp01(float(f.age) / float(f.period)) : 0.0f;
        const float seconds = float(double(f.serial % 660000) / 65.96);
        for (const FrameSprite& s : *f.sprites) {
            const Kind kind = kind_of(s);
            const bool missing = (kind == Kind::Truck && scene->truck.corners.empty()) || (kind == Kind::Money && scene->money.corners.empty()) ||
                                 (kind == Kind::Nitro && scene->nitro.corners.empty());
            replaced.push_back(kind != Kind::Keep && !missing);
            if (!replaced.back() || kind == Kind::Hide || s.gone) continue;
            order.push_back(&s);
            if (kind == Kind::Truck) {
                const TruckPose& a = s.pose;
                const bool next = s.has_next && std::abs(s.next.x - a.x) < 32 * 40 && std::abs(s.next.y - a.y) < 32 * 40;
                const TruckPose& b = next ? s.next : a;
                const float facing = turn_between(a.facing, b.facing, t);
                const float pitch = float(between(a.pitch, b.pitch, t)) * (6.2831853f / 65536.0f), roll = float(between(a.roll, b.roll, t)) * (6.2831853f / 65536.0f);
                const V3 at = V3{float(a.x) + float(b.x - a.x) * t, float(a.y) + float(b.y - a.y) * t, float(a.h) + float(b.h - a.h) * t} * (1 / 32.0f);
                const float ground = float(between(a.ground, b.ground, t)) / 32.0f;
                const std::size_t colour = std::size_t(s.flags >> 4 & 7);
                Spin& spin = spin_[colour];
                if (moved) {
                    const float dx = at.x - spin.x, dy = at.y - spin.y;
                    if (spin.known && dx * dx + dy * dy < 900) spin.angle = std::fmod(spin.angle + dx * std::cos(facing) + dy * std::sin(facing), 10000.0f);
                    spin.x = at.x;
                    spin.y = at.y;
                    spin.known = true;
                }
                solids.emplace_back(&s, std::async(std::launch::async, [=, angle = spin.angle, this] {
                    (void)this;
                    Placed p;
                    const Mesh& m = scene->truck;
                    p.mesh = &m;
                    p.at = at - V3{0, 0, kSettle};
                    p.team = scene->team[colour % 4];
                    const M3 turn = about(2, facing) * about(1, -pitch) * about(0, -roll);
                    p.points.resize(m.points.size());
                    std::vector<M3> wheel(m.wheel.size());
                    for (std::size_t w = 0; w < wheel.size(); ++w) wheel[w] = about(1, angle / m.wheel_radius[w]);
                    for (std::size_t i = 0; i < m.points.size(); ++i) {
                        Point c = m.points[i];
                        if (const int w = m.part[i]; w >= 0) {
                            c.p = m.wheel[std::size_t(w)] + wheel[std::size_t(w)] * (c.p - m.wheel[std::size_t(w)]);
                            c.n = wheel[std::size_t(w)] * c.n;
                        }
                        c.p = p.at + turn * c.p;
                        c.n = turn * c.n;
                        p.points[i] = c;
                    }
                    float sx, sy;
                    project({at.x, at.y, ground}, sx, sy);
                    p.sunlit = (scene->sun_at(sx, sy) + scene->sun_at(sx - 4, sy) + scene->sun_at(sx + 4, sy) + scene->sun_at(sx, sy - 3) + scene->sun_at(sx, sy + 3)) / 5;
                    ShadowMap shadow;
                    shadow.build(p, scene->sun);
                    Solid out;
                    out.shadow = scene->draw_shadow(shadow, ground, 0.42f * std::exp(-std::max(at.z - ground, 0.0f) / 2.5f), turn, k, out_w, out_h);
                    out.body = scene->draw_mesh(p, shadow, k, out_w, out_h);
                    return out;
                }));
            } else if (kind == Kind::Flag) {
                // The original bends a flag in five pictures: here it swings between them.
                const int bend = s.id == 0x4167 ? 2 : s.id == 0x4157 ? 1 : s.id == 0x4127 ? -1 : s.id == 0x4137 ? -2 : 0;
                float& lean = lean_[s.y * 1000 + s.x];
                if (moved) lean += (float(bend) * 0.5f - lean) * 0.22f;
                solids.emplace_back(&s, std::async(std::launch::async, [=, sp = s, lean = lean] {
                    const Mesh m = make_flag(scene->flag, 28.0f, lean, seconds + float(sp.x) * 0.37f);
                    Placed p;
                    p.mesh = &m;
                    const float sx = float(sp.x) + 0.5f, sy = float(sp.y);
                    p.at = unproject(sx, sy, scene->height_at(sx, sy));
                    p.points = m.points;
                    for (Point& c : p.points) c.p = c.p + p.at;
                    ShadowMap shadow;
                    shadow.build(p, scene->sun);
                    Solid out;
                    out.shadow = scene->draw_shadow(shadow, p.at.z, 0, {}, k, out_w, out_h);
                    out.body = scene->draw_mesh(p, shadow, k, out_w, out_h);
                    return out;
                }));
            } else if (kind == Kind::Money || kind == Kind::Nitro) {
                solids.emplace_back(&s, std::async(std::launch::async, [=, sp = s] {
                    const Mesh& m = kind == Kind::Money ? scene->money : scene->nitro;
                    Placed p;
                    p.mesh = &m;
                    const float sx = float(sp.left) + float(sp.width) / 2, sy = float(sp.top + sp.height) - 1.5f;
                    p.at = unproject(sx, sy, scene->height_at(sx, sy));
                    p.sunlit = scene->sun_at(sx, sy);
                    p.points = m.points;
                    const M3 turn = about(2, seconds * 2.2f);
                    for (Point& c : p.points) {
                        c.p = p.at + turn * c.p + V3{0, 0, 1.0f + 0.8f * std::sin(seconds * 3.0f)};
                        c.n = turn * c.n;
                    }
                    ShadowMap shadow;
                    shadow.build(p, scene->sun);
                    Solid out;
                    out.shadow = scene->draw_shadow(shadow, p.at.z, 0, {}, k, out_w, out_h);
                    out.body = scene->draw_mesh(p, shadow, k, out_w, out_h);
                    return out;
                }));
            }
        }
        std::stable_sort(order.begin(), order.end(), [](const FrameSprite* a, const FrameSprite* b) { return a->depth < b->depth; });

        layers_used_ = 0;
        auto add_layer = [&]() -> Layer& {
            if (layers_used_ == layers_.size()) layers_.emplace_back();
            Layer& l = layers_[layers_used_++];
            l.puff = false;
            l.angle = 0;
            l.alpha = 1;
            l.tint = {1, 1, 1};
            return l;
        };
        auto add_patch = [&](Patch& p) {
            if (p.px.empty()) return;
            if (adjust)
                for (std::uint32_t& c : p.px) c = tune(c);
            Layer& l = add_layer();
            if (!l.tex || l.tw < p.w || l.th < p.h) {
                if (l.tex) SDL_DestroyTexture(l.tex);
                l.tw = std::max(l.tw, (p.w + 63) / 64 * 64);
                l.th = std::max(l.th, (p.h + 63) / 64 * 64);
                l.tex = make_texture(r, l.tw, l.th, SDL_TEXTUREACCESS_STREAMING);
                if (!l.tex) {
                    --layers_used_;
                    return;
                }
            }
            const SDL_Rect at{0, 0, p.w, p.h};
            SDL_UpdateTexture(l.tex, &at, p.px.data(), p.w * 4);
            l.src = {0, 0, float(p.w), float(p.h)};
            l.dst = {float(p.x), float(p.y), float(p.w * p.step), float(p.h * p.step)};
        };
        std::map<const FrameSprite*, Solid> done;
        for (auto& s : solids) done[s.first] = s.second.get();
        for (const FrameSprite* s : order)
            if (const auto it = done.find(s); it != done.end()) add_patch(it->second.shadow);
        for (const FrameSprite* s : order) {
            if (const auto it = done.find(s); it != done.end()) {
                add_patch(it->second.body);
                continue;
            }
            if (!puff_) continue;
            const Kind kind = kind_of(*s);
            const int count = std::max(scene->puff.w / std::max(scene->puff.h, 1), 1);
            const unsigned pick = unsigned(s->id >> 4) * 7u + unsigned(s->x * 3 + s->y * 5);
            Layer& l = add_layer();
            l.puff = true;
            const auto side = float(scene->puff.h);
            l.src = {float(int(pick % unsigned(count))) * side, 0, side, side};
            const float size = float(std::max(s->width, s->height)) * (kind == Kind::Dust ? 1.9f : 1.5f);
            l.dst = {(float(s->left) + float(s->width) / 2 - size / 2) * k, (float(s->top) + float(s->height) / 2 - size / 2) * k, size * k, size * k};
            l.angle = float(pick * 37 % 360);
            l.tint = kind == Kind::Dust ? scene->dust : kind == Kind::Smoke ? scene->smoke : scene->splash;
            l.alpha = kind == Kind::Dust ? 0.62f : 0.8f;
        }

        // What stays as the game draws it, over a soft dark edge to read it by.
        std::vector<std::uint32_t> ink(std::size_t(kW) * kH, 0);
        const std::vector<std::uint8_t> specks = find_specks(f, replaced);
        int x0 = kW, y0 = kH, x1 = -1, y1 = -1;
        for (int i = 0; i < kW * kH; ++i) {
            const std::uint16_t pen = f.pens[i];
            if (!(pen >> 6)) continue;
            const int owner = f.sprite_at ? f.sprite_at[i] : 0;
            if (owner && replaced[std::size_t(owner - 1)]) continue;
            if (specks[std::size_t(i)]) continue;
            ink[std::size_t(i)] = tune(0xff000000u | f.palette[pen & 0x3ff]);
            x0 = std::min(x0, i % kW);
            x1 = std::max(x1, i % kW);
            y0 = std::min(y0, i / kW);
            y1 = std::max(y1, i / kW);
        }
        has_text_ = x1 >= 0;
        if (has_text_ && (ink != ink_ || !text_)) {
            x0 = std::max(x0 - 2, 0);
            y0 = std::max(y0 - 2, 0);
            x1 = std::min(x1 + 2, kW - 1);
            y1 = std::min(y1 + 2, kH - 1);
            const int w = x1 - x0 + 1, h = y1 - y0 + 1;
            std::vector<std::uint32_t> shaded(std::size_t(w) * std::size_t(h)), big, bigger;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const int at = (y + y0) * kW + x + x0;
                    std::uint32_t c = ink[std::size_t(at)];
                    for (int dy = -1; dy <= 1 && !c; ++dy)
                        for (int dx = -1; dx <= 1 && !c; ++dx)
                            if (x + x0 + dx >= 0 && x + x0 + dx < kW && y + y0 + dy >= 0 && y + y0 + dy < kH && ink[std::size_t(at + dy * kW + dx)]) c = 0x90000000u;
                    shaded[std::size_t(y) * std::size_t(w) + std::size_t(x)] = c;
                }
            twice(shaded, w, h, big);
            twice(big, w * 2, h * 2, bigger);
            if (!text_) text_ = make_texture(r, kW * 4, kH * 4, SDL_TEXTUREACCESS_STREAMING);
            const SDL_Rect at{0, 0, w * 4, h * 4};
            if (text_) SDL_UpdateTexture(text_, &at, bigger.data(), w * 4 * 4);
            text_at_ = {x0, y0, w, h};
            ink_ = std::move(ink);
        }
    }

    if (!(f.tilt_shift > 0 && paint_tilted(r, dst, f.tilt_shift))) paint(r, dst.x, dst.y, dst.w, dst.h);
    if (has_text_ && text_) {
        const SDL_FRect src{0, 0, float(text_at_.w * 4), float(text_at_.h * 4)};
        const SDL_FRect at{dst.x + float(text_at_.x) * k, dst.y + float(text_at_.y) * k, float(text_at_.w) * k, float(text_at_.h) * k};
        SDL_RenderTexture(r, text_, &src, &at);
    }
    return true;
}

} // namespace offroad
