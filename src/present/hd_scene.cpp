#include "present/hd_scene.h"
#include "present/arcade_hd.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <system_error>
#include <thread>

#include "present/hd_picture.h"

namespace offroad {

namespace {

constexpr int kW = FrameBuffer::kWidth, kH = FrameBuffer::kHeight;
// The largest trucks are drawn: output pixels to one of the game's. A 4K screen has 9.
constexpr float kMostDrawn = 6.0f;

struct V3 {
    float x = 0, y = 0, z = 0;
    bool operator==(const V3&) const = default;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
V3 operator*(V3 a, V3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 unit(V3 a) { return a * (1.0f / std::sqrt(std::max(dot(a, a), 1e-12f))); }
float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

// std::floor and std::ceil for numbers an int holds: those are calls, and this is done for
// every triangle.
inline int down(float v) {
    const int i = int(v);
    return i - int(float(i) > v);
}
inline int up(float v) {
    const int i = int(v);
    return i + int(float(i) < v);
}

struct M3 {
    V3 a{1, 0, 0}, b{0, 1, 0}, c{0, 0, 1};  // where x, y and z go
    V3 operator*(V3 v) const { return a * v.x + b * v.y + c * v.z; }
    V3 back(V3 v) const { return {dot(a, v), dot(b, v), dot(c, v)}; }
};
M3 operator*(const M3& p, const M3& q) { return {p * q.a, p * q.b, p * q.c}; }

// How the game's screen shows its track: a point of the track to a pixel of the screen. The
// arcade's is 320x240; x and y are in pixels as tall as the game's, so as wide as `aspect` of
// them. Of the points a pixel shows, the highest is the nearest. Tracks sit higher or lower on
// the screen: bottom is the line that shows the point 0, 0 at height 0.
struct Camera {
    int w = kW, h = kH;
    float aspect = 1;
    float scale = 1;  // the game's pixels across for a unit of x
    float depth = 0.6640625f, shear = 0.6640625f / 2, up = 0.75f, left = -71.0f, bottom = 241.0f;
    float width() const { return float(w) * aspect; }
    void project(V3 p, float& sx, float& sy) const {
        sx = (p.x * scale + p.y * shear + left) * aspect;
        sy = bottom - p.y * depth - p.z * up;
    }
    V3 unproject(float sx, float sy, float height) const {
        const float y = (bottom - sy - up * height) / depth;
        return {(sx / aspect - left - y * shear) / scale, y, height};
    }
    V3 to_eye() const { return unit({up * shear / (depth * scale), -up / depth, 1.0f}); }
};
// The NES's: straight up the track, 45 degrees down, on a TV's 8/7 wide pixels.
Camera nes_camera() {
    Camera c;
    c.w = 256;
    c.h = 240;
    c.aspect = 8.0f / 7.0f;
    c.depth = 1;
    c.shear = 0;
    c.up = 1;
    c.left = 0;
    c.bottom = 271;
    return c;
}
// The SNES's: the arcade's track, the same way round, squeezed onto its narrower screen
// (x 103/128 of the arcade's) with heights at half a pixel each, on a TV's 8/7 wide pixels.
// Its heights are the arcade's plus 64. Each track sets its own scale, depth, left and bottom
// (the game keeps them at $2F-$34), so its scene.txt gives them.
Camera snes_camera() {
    Camera c;
    c.w = 256;
    c.h = 224;
    c.aspect = 8.0f / 7.0f;
    c.scale = 103.0f / 128.0f;
    c.shear = 34.0f / 128.0f;
    c.depth = 69.0f / 128.0f;
    c.up = 0.5f;
    c.left = -58.0f;
    c.bottom = 205.0f;
    return c;
}
// The arcade's trucks are drawn this much lower than the height the physics gives.
constexpr float kSettle = 1.2f;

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

bool read_colour(const std::string& text, V3& c, float most) {
    float v[3];
    if (!read_numbers(text, v, 3, 0, most)) return false;
    c = {v[0], v[1], v[2]};
    return true;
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
    // The places alone, however many normals meet there: a third as many as the points.
    std::vector<std::uint32_t> places;  // a point at each
    std::vector<std::uint32_t> place;   // 1 a corner: which of them
    std::vector<int> material;    // 1 a triangle
    std::vector<V3> wheel;        // the wheels' centres
    std::vector<float> wheel_radius;
    std::vector<Material> materials;
    float radius = 0;
};

// The rest of a line, without the space round it.
std::string rest_of(std::istream& in) {
    std::string s;
    std::getline(in >> std::ws, s);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

void find_places(Mesh& m) {
    std::map<std::array<float, 3>, std::vector<std::uint32_t>> known;  // the places at a position: one a wheel
    std::vector<std::uint32_t> of(m.points.size());
    for (std::size_t i = 0; i < m.points.size(); ++i) {
        const V3 p = m.points[i].p;
        auto& here = known[{p.x, p.y, p.z}];
        const auto it = std::find_if(here.begin(), here.end(), [&](std::uint32_t q) { return m.part[m.places[q]] == m.part[i]; });
        if (it == here.end()) {
            here.push_back(std::uint32_t(m.places.size()));
            m.places.push_back(std::uint32_t(i));
            of[i] = here.back();
        } else {
            of[i] = *it;
        }
    }
    m.place.clear();
    for (const Corner& c : m.corners) m.place.push_back(of[c.point]);
}

void load_materials(const std::filesystem::path& pack, const std::filesystem::path& file, Mesh& m, std::map<std::string, int>& names) {
    if (file.empty()) return;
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
            bool good = true;
            if (key == "Kd") good = read_colour(rest_of(ls), mat.colour, 100);
            else if (key == "Ks") good = read_numbers(rest_of(ls), &mat.shine, 1, 0, 100);
            else if (key == "Ns") good = read_numbers(rest_of(ls), &mat.gloss, 1, 0, 10000);
            else if (key == "map_Kd") {
                const Picture p = load_picture(pack_file(pack, file.parent_path(), rest_of(ls)));
                mat.tw = p.w;
                mat.th = p.h;
                mat.texels.reserve(p.px.size());
                for (const std::uint32_t c : p.px)
                    mat.texels.push_back({{to_linear(c >> 16), to_linear(c >> 8), to_linear(c)}, float(c >> 24) / 255.0f});
            }
            if (!good) SDL_Log("HD model %s: can't use \"%s\"", path_text(file).c_str(), line.c_str());
        }
    }
}

bool load_mesh(const std::filesystem::path& pack, const std::filesystem::path& file, Mesh& m) {
    if (file.empty()) return false;
    std::ifstream in(file);
    if (!in) return false;
    constexpr std::size_t kMostCorners = 3000000;  // a million triangles: far more than can be drawn
    constexpr float kMostUnits = 10000;            // a model is about 20 units long
    auto wrong = [&](const std::string& line) {
        SDL_Log("HD model %s: can't use \"%s\"", path_text(file).c_str(), line.c_str());
        m = {};
        return false;
    };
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
        if (key == "v" || key == "vn") {
            float v[3];
            if (!read_numbers(rest_of(ls), v, 3, -kMostUnits, kMostUnits)) return wrong(line);
            (key == "v" ? p : n).push_back({v[0], v[1], v[2]});
        } else if (key == "vt") {
            float v[2];
            if (!read_numbers(rest_of(ls), v, 2, -1000, 1000)) return wrong(line);
            t.emplace_back(v[0], v[1]);
        } else if (key == "mtllib") {
            load_materials(pack, pack_file(pack, file.parent_path(), rest_of(ls)), m, names);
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
                if (vi >= p.size()) return wrong(line);
                const bool uv = at[1] && ti < t.size();
                face.push_back({vi, at[2] && ni < n.size() ? ni : std::size_t(-1), uv ? t[ti].first : 0.0f, uv ? t[ti].second : 0.0f});
            }
            if (m.corners.size() + face.size() * 3 > kMostCorners) return wrong(line);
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
    find_places(m);
    for (const Point& c : m.points) m.radius = std::max(m.radius, std::sqrt(dot(c.p, c.p)));
    return true;
}

} // namespace

namespace {
struct Patch {  // straight-alpha ARGB pixels, each `step` output pixels wide, as x and y are
    int x = 0, y = 0, w = 0, h = 0, step = 1;
    std::vector<std::uint32_t> px;
};

// Which part of a truck the game hides, from the machine: below an edge, on the screen.
struct Cover {
    bool known = false;
    float left = 0, top = 0, nearer = 0;
    std::array<float, 24> edge{};  // from the top, for each column from the left; 99: none
    bool operator==(const Cover&) const = default;
};

struct Placed {  // a mesh in the world
    std::vector<V3> places;  // the mesh's
    const Mesh* mesh = nullptr;
    M3 turn;                 // how its normals turn...
    std::vector<M3> wheel;   // ...after those of its wheels
    V3 at, team;
    float sunlit = 1;
    Cover cover;

    V3 normal(std::uint32_t point) const {
        const V3 n = mesh->points[point].n;
        const int w = mesh->part[point];
        return turn * (w >= 0 && !wheel.empty() ? wheel[std::size_t(w)] * n : n);
    }
};

// The triangles each thread has to draw, when some share a picture's rows: one that lies across
// two shares is in both.
struct Shares {
    static constexpr int kMost = 4;
    int parts = 1, rows = 0;
    std::array<std::vector<std::uint32_t>, kMost> triangles;
    int from(int part) const { return rows * part / parts; }
    void begin(int of, std::size_t count) {
        rows = of;
        parts = count > 4000 ? kMost : 1;
        for (auto& t : triangles) t.clear();
    }
    void add(std::uint32_t triangle, int first, int last) {
        for (int i = 0; i < parts; ++i)
            if (last >= from(i) && first < from(i + 1)) triangles[std::size_t(i)].push_back(triangle);
    }
};

// A mesh as it lies on the screen: for each sample, of which there are ss by ss in an output
// pixel, the nearest triangle there.
struct Raster {
    struct Sample { float z = -1e9f, b = 0, c = 0; int tri = -1; };
    int x = 0, y = 0, w = 0, h = 0, ss = 2;  // the box in output pixels
    std::vector<V3> at;                      // the mesh's places: the sample they fall on, and their height
    std::vector<Sample> buf;
    Shares shares;                           // of its rows of samples
};

// A truck's shadow: how near the sun the nearest part of it is, seen from the sun.
struct ShadowMap {
    static constexpr int N = 128;
    static constexpr float kPast = 0.05f;  // how far past a triangle's edges it can be drawn, of its size
    V3 u, v, sun, at;
    float scale = 1;
    std::vector<float> depth;
    std::vector<V3> seen;  // the mesh's places, from the sun
    float left = 0, right = 0, top = 0, bottom = 0;  // the box they are in
    Shares shares;

    // In two steps: where the points are, then a share of the rows.
    void begin(const Placed& p, V3 to_sun) {
        sun = to_sun;
        at = p.at;
        u = unit(cross(sun, {0, 0, 1}));
        v = cross(sun, u);
        scale = float(N) / (p.mesh->radius * 2.0f + 2.0f);
        depth.assign(std::size_t(N) * N, -1e9f);
        const std::vector<std::uint32_t>& place = p.mesh->place;
        seen.resize(p.mesh->places.size());
        for (std::size_t i = 0; i < seen.size(); ++i) {
            const V3 q = p.places[i] - at;
            seen[i] = {dot(q, u) * scale + N / 2.0f, dot(q, v) * scale + N / 2.0f, dot(q, sun)};
        }
        left = top = 1e9f;
        right = bottom = -1e9f;
        for (const V3& q : seen) {
            left = std::min(left, q.x);
            right = std::max(right, q.x);
            top = std::min(top, q.y);
            bottom = std::max(bottom, q.y);
        }
        shares.begin(N, place.size() / 3);
        for (std::size_t i = 0; i + 2 < place.size(); i += 3) {
            const float a = seen[place[i]].y, b = seen[place[i + 1]].y, c = seen[place[i + 2]].y;
            shares.add(std::uint32_t(i), down(std::min(std::min(a, b), c)) - 1, up(std::max(std::max(a, b), c)) + 1);
        }
    }
    void build(const std::vector<std::uint32_t>& place, int part) {
        const int from = shares.from(part), to = shares.from(part + 1);
        for (const std::size_t i : shares.triangles[std::size_t(part)]) {
            const V3 &q0 = seen[place[i]], &q1 = seen[place[i + 1]], &q2 = seen[place[i + 2]];
            // A little past its edges is still drawn: a cell is in when its middle is.
            const float lx = std::min(std::min(q0.x, q1.x), q2.x), hx = std::max(std::max(q0.x, q1.x), q2.x), ex = (hx - lx) * kPast - 0.5f;
            const float ly = std::min(std::min(q0.y, q1.y), q2.y), hy = std::max(std::max(q0.y, q1.y), q2.y), ey = (hy - ly) * kPast - 0.5f;
            const int y0 = std::max(up(ly - ey - 1), from), y1 = std::min(down(hy + ey), to - 1);
            const int x0 = std::max(up(lx - ex - 1), 0), x1 = std::min(down(hx + ex), N - 1);
            if (y0 > y1 || x0 > x1) continue;
            const float x[3] = {q0.x, q1.x, q2.x}, y[3] = {q0.y, q1.y, q2.y}, z[3] = {q0.z, q1.z, q2.z};
            const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
            if (std::fabs(area) < 1e-6f) continue;
            // No part of it is nearer than this.
            const float high = std::max(std::max(z[0], z[1]), z[2]), nearest = high + (high - std::min(std::min(z[0], z[1]), z[2])) * kPast;
            const float inv = 1.0f / area;
            for (int yy = y0; yy <= y1; ++yy)
                for (int xx = x0; xx <= x1; ++xx) {
                    float& d = depth[std::size_t(yy) * N + std::size_t(xx)];
                    if (d >= nearest) continue;
                    const float px = float(xx) + 0.5f, py = float(yy) + 0.5f;
                    const float b = ((px - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (py - y[0])) * inv;
                    const float c = ((x[1] - x[0]) * (py - y[0]) - (px - x[0]) * (y[1] - y[0])) * inv;
                    if (b < -0.02f || c < -0.02f || b + c > 1.02f) continue;
                    d = std::max(d, z[0] + b * (z[1] - z[0]) + c * (z[2] - z[0]));
                }
        }
    }
    // Whether anything within `far` of a point can lose sun to it at all.
    bool near(V3 p, float far) const {
        const V3 q = p - at;
        const float x = dot(q, u) * scale + N / 2.0f, y = dot(q, v) * scale + N / 2.0f, room = far * scale + 2;
        return x > left - room && x < right + room && y > top - room && y < bottom + room;
    }
    // How much of the sun a point loses to this truck, 0-1.
    float at_point(V3 p, float bias) const {
        const V3 q = p - at;
        const float x = dot(q, u) * scale + N / 2.0f - 0.5f, y = dot(q, v) * scale + N / 2.0f - 0.5f, z = dot(q, sun) + bias;
        if (!(x > -2 && y > -2 && x < N && y < N)) return 0;
        const int xi = down(x), yi = down(y);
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

std::uint64_t scene_view(std::uint64_t view) {
    if (view == 0x587e8a46729b926dull) return 0x05c365e92dfd5451ull;  // Big Dukes
    if (view == 0x9a41235fe98274c0ull) return 0x951c0f8381eb1f8bull;  // Wipeout
    return view;
}

std::uint64_t track_view(int layout, bool track_pak) {
    // The Track-Pak's: the same both ways round but Pig Bog's, whose 2 and 4 swap places.
    static constexpr std::uint64_t kPakViews[8] = {
        0xfad9fc459ad47829ull, 0x5050b6ed2dc55804ull, 0x549dac0927587ebaull, 0xfd9062ab8f9711a5ull,  // Cutoff Pass, Boulder Hill, Redoubt-about, Rio Trio
        0x059f1748a906d12cull, 0xb5889f857170d0c9ull, 0xd787bfa42b939e2full, 0x0b3c97439da35ef7ull,  // Leapin' Lizards, Shortcut, Pig Bog, Volcano Valley
    };
    if (track_pak) return layout < 0 ? 0 : (layout & 15) == 14 ? 0x3e79cdf9e85945feull : kPakViews[layout & 7];
    static constexpr std::uint64_t kViews[8] = {
        0x83b54af741c5130bull, 0x05c365e92dfd5451ull, 0xe702dbf5a97be3c6ull, 0x368e7b85e81a8658ull,  // Blaster, Big Dukes, Sidewinder, Cliffhanger
        0xb14c883e32b8bc08ull, 0x49d44c2cf85b8614ull, 0x7878c054d477c23aull, 0x951c0f8381eb1f8bull,  // Fandango, Hurricane Gulch, Huevos Grande, Wipeout
    };
    return layout < 0 ? 0 : kViews[layout & 7];
}

float palette_light(const std::uint16_t* pens, const std::uint32_t* palette, int pixels) {
    std::array<int, 64> count{};
    int n = 0;
    for (int i = 0; i < pixels; i += 7, ++n) ++count[pens[i] & 0x3f];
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
    Camera cam;
    float settle = kSettle;

    float height_at(float sx, float sy) const {
        const int x = std::clamp(int(sx * float(dw) / cam.width()), 0, dw - 1), y = std::clamp(int(sy * float(dh) / float(cam.h)), 0, dh - 1);
        return height[std::size_t(y) * std::size_t(dw) + std::size_t(x)];
    }
    // Where the game says which part of a truck it hides, the scene hides the same.
    Cover cover(const FrameSprite& s, V3 at) const {
        Cover c;
        int shown = 0, hidden = 0;
        std::vector<std::pair<float, bool>> pixels;  // how far the scene stands over it, and whether it is hidden
        std::array<bool, 24> has{};
        c.edge.fill(99);
        for (int x = 0; x < 24; ++x)
            for (int y = 0; y < 24; ++y) {
                const bool out = s.hidden[std::size_t(y)] >> x & 1;
                if (!out && !(s.shown[std::size_t(y)] >> x & 1)) continue;
                ++(out ? hidden : shown);
                has[std::size_t(x)] = true;
                float& edge = c.edge[std::size_t(x)];
                if (!out) edge = 99;
                else if (edge == 99) edge = float(y);
                const float sx = (float(s.left + x - 4) + 0.5f) * cam.aspect, sy = float(s.top + y - 4) + 0.5f;
                const float z = std::max((cam.bottom - at.y * cam.depth - sy) / cam.up, at.z);
                pixels.emplace_back(height_at(sx, sy) - z - 1.2f, out);
            }
        if (shown + hidden == 0) return c;
        c.known = true;
        c.left = float(s.left - 4);
        c.top = float(s.top - 4);
        // Beside the picture, which is smaller than the model, as at its nearest column.
        for (int x = 0; x < 24; ++x)
            for (int d = 1; d < 24 && !has[std::size_t(x)]; ++d) {
                const int q = x - d >= 0 && has[std::size_t(x - d)] ? x - d : x + d < 24 && has[std::size_t(x + d)] ? x + d : -1;
                if (q < 0) continue;
                c.edge[std::size_t(x)] = c.edge[std::size_t(q)];
                break;
            }
        // How much nearer or further to take the truck to be, for the scene to do that itself.
        float least = 1e9f;
        for (const float by : {0.0f, -2.0f, 2.0f, -4.0f, 4.0f, -7.0f, 7.0f, -11.0f, 11.0f, -16.0f, 16.0f, -24.0f, 24.0f, -34.0f, 34.0f}) {
            float wrong = std::abs(by) * 0.02f;
            for (const auto& [over, out] : pixels) wrong += (over > by) != out;
            if (wrong < least) {
                least = wrong;
                c.nearer = by;
            }
        }
        return c;
    }
    bool hides(const Cover& c, float sx, float sy, float z) const {
        if (!c.known) return height_at(sx, sy) > z + 1.2f + settle;
        // The game's edge is as coarse as its pixels: near it, the scene's own decides.
        const float x = std::clamp(sx / cam.aspect - c.left - 0.5f, 0.0f, 22.999f);
        const float a = c.edge[std::size_t(x)], b = c.edge[std::size_t(x) + 1], part = x - std::floor(x);
        const float edge = std::abs(a - b) <= 4 ? a + (b - a) * part : part < 0.5f ? a : b;
        const float below = sy - c.top - edge;
        if (std::abs(below) > 2.5f) return below > 0;
        return height_at(sx, sy) > z + 1.2f + settle + c.nearer;
    }
    float sun_at(float sx, float sy) const {
        const int x = std::clamp(int(sx * float(dw) / cam.width()), 0, dw - 1), y = std::clamp(int(sy * float(dh) / float(cam.h)), 0, dh - 1);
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

    // A mesh is drawn in steps, k output pixels to one of the game's: where it is on the screen;
    // its triangles; and rows of its picture, hidden where the scene stands in front of it.
    void place_mesh(const Placed& p, Raster& r, Patch& out, float k, int out_w, int out_h) const;
    static void draw_triangles(const Mesh& m, Raster& r, int part);
    void draw_mesh(const Placed& p, const Raster& r, const ShadowMap& shadow, Patch& out, float k, int from, int to) const;
    // Its shadow on the ground, likewise.
    void place_shadow(const ShadowMap& shadow, float ground, Patch& out, float k, int out_w, int out_h) const;
    void draw_shadow(const ShadowMap& shadow, float contact, const M3& turn, Patch& out, float k, int from, int to) const;

    // Without its pictures: nothing hides a truck, and the sun is out everywhere.
    static std::shared_ptr<Scene> load(const std::filesystem::path& pack, const std::filesystem::path& dir, bool pictures = true);
};

std::shared_ptr<HdScenes::Scene> HdScenes::Scene::load(const std::filesystem::path& pack, const std::filesystem::path& dir, bool pictures) {
    std::map<std::string, std::string> v;
    for (auto& [name, value] : read_settings(dir / "scene.txt")) v[name] = value;
    auto s = std::make_shared<Scene>();
    auto file = [&](const char* key) {
        const auto it = v.find(key);
        return it == v.end() ? std::filesystem::path() : pack_file(pack, dir, it->second);
    };
    auto numbers = [&](const char* key, float* out, int count, float low, float high) {
        const auto it = v.find(key);
        if (it != v.end() && !read_numbers(it->second, out, count, low, high))
            SDL_Log("HD scene %s: can't use \"%s = %s\"", path_text(dir).c_str(), key, it->second.c_str());
    };
    auto number = [&](const char* key, float& f, float low, float high) { numbers(key, &f, 1, low, high); };
    auto colour = [&](const char* key, V3& c, float low = 0, float high = 100) {
        float q[3] = {c.x, c.y, c.z};
        numbers(key, q, 3, low, high);
        c = {q[0], q[1], q[2]};
    };
    colour("team_red", s->team[0]);
    colour("team_yellow", s->team[1]);
    colour("team_blue", s->team[2]);
    colour("team_grey", s->team[3]);
    colour("dust", s->dust);
    colour("smoke", s->smoke);
    colour("splash", s->splash);
    colour("flag", s->flag);
    colour("sun", s->sun, -1000, 1000);
    s->sun = unit(s->sun);
    if (s->sun.z < 0.1f) s->sun = unit({s->sun.x, s->sun.y, 0.1f});
    colour("sun_light", s->sun_light);
    colour("sky_light", s->sky);
    colour("bounce_light", s->bounce);
    number("exposure", s->exposure, 0, 100);
    number("saturation", s->saturation, 0, 100);
    number("light", s->light, 0, 255);
    if (const auto it = v.find("camera"); it != v.end() && it->second == "nes") {
        s->cam = nes_camera();
        s->settle = 0;
    } else if (it != v.end() && it->second == "snes") {
        s->cam = snes_camera();
        s->settle = 0;
    }
    number("left", s->cam.left, -2000, 2000);
    number("bottom", s->cam.bottom, -2000, 2000);
    number("x_scale", s->cam.scale, 0.05f, 20);
    number("y_scale", s->cam.depth, 0.05f, 20);
    number("settle", s->settle, -100, 100);

    Picture back = pictures ? load_picture(file("background")) : Picture{};
    if (pictures && (back.empty() || back.w < s->cam.w || back.h < s->cam.h)) {
        SDL_Log("HD scene %s: no background picture", path_text(dir).c_str());
        return nullptr;
    }
    if (pictures) s->back = with_halves(std::move(back), int(s->cam.width()) * 2);
    const Picture depth = pictures ? load_picture(file("depth")) : Picture{};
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
    if (!load_mesh(pack, file("truck"), s->truck)) SDL_Log("HD scene %s: no truck model: trucks stay as they are", path_text(dir).c_str());
    load_mesh(pack, file("money"), s->money);
    load_mesh(pack, file("nitro"), s->nitro);
    s->puff = load_picture(file("puff"));
    return s;
}

// --- drawing ---------------------------------------------------------------------------------

namespace {

enum class Kind { Keep, Hide, Truck, Flag, Money, Nitro, Dust, Smoke, Splash, Board, Name };

// What a sprite of the game is, from which picture it uses (rev 4's numbers,
// which are rev 3's too, but for the names: two earlier there; the machine gives
// the Track-Pak's in rev 4's terms): the low 4 bits are the ROM bank, and
// pictures are grouped by bank.
Kind kind_of(const FrameSprite& s) {
    if (s.truck) return Kind::Truck;
    const int bank = s.id & 15;
    if (s.posed) return Kind::Truck;
    if (bank == 0xd && s.id >= kTruckShadows && s.id < kTruckShadows + 32 * 16) return Kind::Hide;
    if (bank == 7 && s.id >= 0x4127 && s.id <= 0x4167) return Kind::Flag;
    if (bank == 7 && s.id >= 0x42a7 && s.id <= 0x4427) return Kind::Hide;  // the starter: he is in the scene
    if (bank == 7 && s.id >= 0x4037 && s.id <= 0x4117) return Kind::Hide;  // strings of pennants: likewise
    if (s.id == 0x4007 && s.flags == 0x0a) return Kind::Money;
    if (s.id == 0x44f7 && s.flags == 0x0a) return Kind::Nitro;
    if (bank == 7 && s.id >= 0x4177 && s.id <= 0x41d7) return Kind::Dust;
    if (bank == 7 && s.id >= 0x41e7 && s.id <= 0x4287) return Kind::Smoke;
    if (bank == 6 && s.id >= 0x41d6 && s.id <= 0x43f6) return Kind::Splash;
    if (s.id == 0x44d7 || s.id == 0x44e7) return Kind::Board;  // the lap board, painted afresh now and then
    if (bank == 4 && s.id >= 0x4084 && s.id <= 0x4174) return Kind::Name;  // the track's name with it
    if ((s.flags & 0x0f) == 0x0a) return Kind::Hide;  // pieces of the scenery drawn over trucks
    return Kind::Keep;
}

} // namespace

void HdScenes::Scene::place_mesh(const Placed& p, Raster& r, Patch& out, float k, int out_w, int out_h) const {
    r.ss = k < 2.5f ? 3 : 2;  // samples across an output pixel
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    r.at.resize(p.places.size());
    for (std::size_t i = 0; i < p.places.size(); ++i) {
        float sx, sy;
        cam.project(p.places[i], sx, sy);
        r.at[i] = {sx, sy, p.places[i].z};
        x0 = std::min(x0, sx);
        x1 = std::max(x1, sx);
        y0 = std::min(y0, sy);
        y1 = std::max(y1, sy);
    }
    // Far off the screen it is as good as at its edge, and the numbers stay small enough.
    auto pixel = [&](float v, int most) { return int(std::clamp(std::floor(v * k), -4.0f, float(most) + 4.0f)); };
    out.x = std::max(pixel(x0, out_w) - 1, 0);
    out.y = std::max(pixel(y0, out_h) - 1, 0);
    out.w = std::min(pixel(x1, out_w) + 2, out_w) - out.x;
    out.h = std::min(pixel(y1, out_h) + 2, out_h) - out.y;
    out.step = 1;
    if (out.w <= 0 || out.h <= 0) out.w = out.h = 0;
    out.px.assign(std::size_t(out.w) * std::size_t(out.h), 0);
    r.x = out.x;
    r.y = out.y;
    r.w = out.w;
    r.h = out.h;
    const float ks = k * float(r.ss), ox = float(r.x * r.ss), oy = float(r.y * r.ss);
    for (V3& q : r.at) q = {q.x * ks - ox, q.y * ks - oy, q.z};
    // Most triangles lie between the samples, and are left out here.
    const std::vector<std::uint32_t>& place = p.mesh->place;
    const int rows = r.h * r.ss;
    r.shares.begin(rows, place.size() / 3);
    for (std::size_t i = 0; i + 2 < place.size() && rows; i += 3) {
        const V3 &a = r.at[place[i]], &b = r.at[place[i + 1]], &c = r.at[place[i + 2]];
        const int first = up(std::min(std::min(a.y, b.y), c.y) - 0.5f), last = down(std::max(std::max(a.y, b.y), c.y) - 0.5f);
        if (first > last || up(std::min(std::min(a.x, b.x), c.x) - 0.5f) > down(std::max(std::max(a.x, b.x), c.x) - 0.5f)) continue;
        r.shares.add(std::uint32_t(i), first, last);
    }
    r.buf.assign(std::size_t(r.w * r.ss) * std::size_t(r.h * r.ss), Raster::Sample{});
}

void HdScenes::Scene::draw_triangles(const Mesh& m, Raster& r, int part) {
    const int w = r.w * r.ss, from = r.shares.from(part), to = r.shares.from(part + 1);
    for (const std::size_t i : r.shares.triangles[std::size_t(part)]) {
        const V3 &q0 = r.at[m.place[i]], &q1 = r.at[m.place[i + 1]], &q2 = r.at[m.place[i + 2]];
        const float ay = q0.y, by = q1.y, cy = q2.y;
        const int py0 = std::max(up(std::min(std::min(ay, by), cy) - 0.5f), from), py1 = std::min(down(std::max(std::max(ay, by), cy) - 0.5f), to - 1);
        const float ax = q0.x, bx = q1.x, cx = q2.x;
        const int px0 = std::max(up(std::min(std::min(ax, bx), cx) - 0.5f), 0), px1 = std::min(down(std::max(std::max(ax, bx), cx) - 0.5f), w - 1);
        const float area = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay);
        if (std::fabs(area) < 1e-6f) continue;
        const float inv = 1.0f / area, za = q0.z, zb = q1.z - za, zc = q2.z - za;
        const float high = std::max(std::max(q0.z, q1.z), q2.z);
        for (int y = py0; y <= py1; ++y)
            for (int x = px0; x <= px1; ++x) {
                Raster::Sample& s = r.buf[std::size_t(y) * std::size_t(w) + std::size_t(x)];
                if (s.z >= high) continue;
                const float qx = float(x) + 0.5f - ax, qy = float(y) + 0.5f - ay;
                const float b = (qx * (cy - ay) - (cx - ax) * qy) * inv, c = ((bx - ax) * qy - qx * (by - ay)) * inv;
                if (b < 0 || c < 0 || b + c > 1) continue;
                const float z = za + b * zb + c * zc;
                if (z > s.z) s = {z, b, c, int(i / 3)};
            }
    }
}

void HdScenes::Scene::draw_mesh(const Placed& p, const Raster& r, const ShadowMap& shadow, Patch& out, float k, int from, int to) const {
    const std::vector<Corner>& corners = p.mesh->corners;
    const int ss = r.ss, w = out.w * ss;
    const float ks = k * float(ss), ox = float(out.x * ss), oy = float(out.y * ss);
    const V3 eye = cam.to_eye(), half = unit(sun + eye);
    for (int y = from; y < to; ++y)
        for (int x = 0; x < out.w; ++x) {
            int hits = 0;
            std::uint32_t sum[3] = {0, 0, 0};
            for (int j = 0; j < ss; ++j)
                for (int i = 0; i < ss; ++i) {
                    const int px = x * ss + i, py = y * ss + j;
                    const Raster::Sample& s = r.buf[std::size_t(py) * std::size_t(w) + std::size_t(px)];
                    if (s.tri < 0) continue;
                    const float gx = (float(px) + 0.5f + ox) / ks, gy = (float(py) + 0.5f + oy) / ks;
                    if (hides(p.cover, gx, gy, s.z)) continue;  // behind the scenery
                    ++hits;
                    const Corner* q = &corners[std::size_t(s.tri) * 3];
                    const float a = 1 - s.b - s.c;
                    V3 nrm = unit(p.normal(q[0].point) * a + p.normal(q[1].point) * s.b + p.normal(q[2].point) * s.c);
                    if (dot(nrm, eye) < 0) nrm = nrm * -1.0f;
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
                    const V3 world = cam.unproject(gx, gy, s.z);
                    const float ndl = std::max(dot(nrm, sun), 0.0f);
                    const float lit = ndl > 0 ? p.sunlit * (1 - shadow.at_point(world + nrm * 0.12f, 0.3f)) : 0.0f;
                    const float upward = nrm.z * 0.5f + 0.5f;
                    const V3 around = sky * upward + bounce * ((1 - upward) * (0.35f + 0.65f * p.sunlit));
                    V3 seen_light = base * (sun_light * (ndl * lit) + around);
                    if (m.shine > 0) {
                        const float nv = std::max(dot(nrm, eye), 0.0f), g = 1 - nv, f = 0.04f + 0.96f * g * g * g * g * g;
                        const float nh = std::max(dot(nrm, half), 0.0f);
                        const float gl = lit > 0 && nh > 0 ? std::pow(nh, m.gloss) * (m.gloss + 8) / 25.0f : 0.0f;
                        const V3 mirror = nrm * (2 * dot(nrm, eye)) - eye;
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
}

void HdScenes::Scene::place_shadow(const ShadowMap& shadow, float ground, Patch& out, float k, int out_w, int out_h) const {
    const float reach = float(ShadowMap::N) / shadow.scale * 0.5f;
    // Where the middle of the shadow falls, and as far around it as the mesh's size.
    const float drop = std::max(shadow.at.z - ground, 0.0f) / sun.z;
    const V3 mid = shadow.at - sun * drop;
    float cx, cy;
    cam.project({mid.x, mid.y, ground}, cx, cy);
    const float stretch = 1.0f / sun.z;
    out.step = k < 3 ? 1 : 2;
    const float g = k / float(out.step);
    const float rx = reach * (cam.scale + cam.shear * 0.5f) * cam.aspect * stretch, ry = reach * cam.depth * stretch + 6;
    auto pixel = [&](float v, int most) { return int(std::clamp(v * g, -4.0f, float(most) + 4.0f)); };
    out.x = std::max(pixel(cx - rx, out_w), 0);
    out.y = std::max(pixel(cy - ry, out_h), 0);
    out.w = std::min(pixel(cx + rx, out_w) + 2, out_w / out.step) - out.x;
    out.h = std::min(pixel(cy + ry, out_h) + 2, out_h / out.step) - out.y;
    if (out.w <= 2 || out.h <= 2) out.w = out.h = 0;
    out.px.assign(std::size_t(out.w) * std::size_t(out.h), 0);
}

void HdScenes::Scene::draw_shadow(const ShadowMap& shadow, float contact, const M3& turn, Patch& out, float k, int from, int to) const {
    const float g = k / float(out.step);
    for (int y = std::max(from, 1); y < std::min(to, out.h - 1); ++y)
        for (int x = 1; x + 1 < out.w; ++x) {
            const float sx = (float(x + out.x) + 0.5f) / g, sy = (float(y + out.y) + 0.5f) / g;
            const V3 p = cam.unproject(sx, sy, height_at(sx, sy));
            float a = 0;
            const float lit = shadow.near(p, 0.5f) ? clamp01(sun_at(sx, sy) * 2.0f - 0.3f) : 0.0f;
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
}

// A few threads that share out work with the one that asks for it, and wait in between: they
// are started once, and end with the scenes.
class HdScenes::Crew {
public:
    Crew() {
        // One is left for the sound and the rest of the computer.
        const int all = std::clamp(int(std::thread::hardware_concurrency()) - 1, 1, 8);
        for (int i = 1; i < all; ++i) {
            try {
                threads_.emplace_back([this] { work(); });
            } catch (const std::system_error&) {  // no more to be had: fewer will do
                break;
            }
        }
    }
    ~Crew() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            quit_ = true;
        }
        wake_.notify_all();
        for (std::thread& t : threads_) t.join();
    }
    Crew(const Crew&) = delete;
    Crew& operator=(const Crew&) = delete;

    // Calls job(i) for every i below n, and returns when all are done.
    void share(int n, const std::function<void(int)>& job) {
        if (n <= 1 || threads_.empty()) {
            for (int i = 0; i < n; ++i) job(i);
            return;
        }
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            job_ = &job;
            count_ = n;
            next_ = 0;
            ++turn_;
        }
        wake_.notify_all();
        take(job, n);
        std::unique_lock<std::mutex> lock(mutex_);
        job_ = nullptr;  // whoever wakes only now has nothing to do
        done_.wait(lock, [this] { return busy_ == 0; });
    }

private:
    void take(const std::function<void(int)>& job, int n) {
        for (int i; (i = next_.fetch_add(1)) < n;) {
            try {
                job(i);
            } catch (const std::exception& e) {  // out of memory: a piece is missing from one frame
                SDL_Log("HD scene: %s", e.what());
            }
        }
    }
    void work() {
        std::uint64_t seen = 0;
        std::unique_lock<std::mutex> lock(mutex_);
        for (;;) {
            wake_.wait(lock, [&] { return quit_ || turn_ != seen; });
            if (quit_) return;
            seen = turn_;
            if (!job_) continue;
            const std::function<void(int)>& job = *job_;
            const int n = count_;
            ++busy_;
            lock.unlock();
            take(job, n);
            lock.lock();
            if (--busy_ == 0) done_.notify_one();
        }
    }

    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable wake_, done_;
    const std::function<void(int)>* job_ = nullptr;
    int count_ = 0, busy_ = 0;
    std::atomic<int> next_{0};
    std::uint64_t turn_ = 0;
    bool quit_ = false;
};

// Something drawn in 3D: a truck, a flag or a pickup, and the pictures last made of it.
struct HdScenes::Thing {
    struct Piece {  // a picture made on the CPU, and its texture
        Patch patch;
        SDL_Texture* tex = nullptr;
        int tw = 0, th = 0;
        SDL_FRect src{}, dst{};
        void release() {
            if (tex) SDL_DestroyTexture(tex);
            tex = nullptr;
            tw = th = 0;
        }
    };
    Piece shade, body;

    std::uint64_t key = 0;  // which one it is
    bool taken = false;     // in this frame
    bool drawn = false;     // its pictures are of this scene, at this size and in these colours
    int age = 0;            // frames since they were made
    std::vector<float> pose;  // what they were made from: only a change is drawn again
    Cover cover;

    // How it stands.
    Placed p;
    ShadowMap shadow;
    Raster raster;
    Mesh own;  // a flag's
    M3 turn;
    float ground = 0, contact = 0;
    std::function<void(Thing&)> place;
};

// The pictures over the background, from the back to the front.
struct HdScenes::Layer {
    const Thing::Piece* piece = nullptr;  // or, with none, a puff:
    SDL_FRect src{};
    float x = 0, y = 0, size = 0;  // its middle and its width, on the game's screen as the camera has it
    float angle = 0, alpha = 1;
    V3 tint{1, 1, 1};
};

HdScenes::HdScenes() = default;
HdScenes::~HdScenes() { clear(); }

void HdScenes::release_textures() {
    for (SDL_Texture** t : {&back_, &puff_, &text_, &board_tex_, &name_tex_}) {
        if (*t) SDL_DestroyTexture(*t);
        *t = nullptr;
    }
    for (auto& t : things_) {
        t->shade.release();
        t->body.release();
    }
    things_.clear();
    layers_.clear();
    shadows_ = 0;
    back_level_ = -1;
    back_scene_ = nullptr;
    drawn_serial_ = 0;
}

void HdScenes::remake(SDL_Renderer* r) {
    release_textures();
    screens_.release_textures();
    renderer_ = r;
}

void HdScenes::clear() {
    release_textures();
    for (Entry& e : entries_)
        if (e.stop) *e.stop = true;
    entries_.clear();  // waits for any still loading
    retired_.clear();  // and for those let go before
    screens_.clear();
    scene_.reset();
    scene_view_ = 0;
    lean_.clear();
}

int HdScenes::load(const std::filesystem::path& pack) {
    clear();
    pack_ = pack;
    std::error_code ec;
    for (const auto& d : list_folder(pack / "scenes", true, ec)) {
        if (screens_.add(pack, d)) continue;
        for (const auto& [name, value] : read_settings(d / "scene.txt")) {
            if (name != "view") continue;
            Entry e;
            e.view = std::strtoull(value.c_str(), nullptr, 16);
            e.dir = d;
            entries_.push_back(std::move(e));
            break;
        }
    }
    screens_.preload();
    return int(entries_.size() + screens_.size());
}

void HdScenes::start(Entry& e) {
    if (!e.scene && !e.failed && !e.loading.valid())
        e.loading = std::async(std::launch::async, [pack = pack_, dir = e.dir]() -> std::shared_ptr<Scene> {
            try {
                return Scene::load(pack, dir);
            } catch (const std::exception& why) {
                SDL_Log("HD scene %s: %s", path_text(dir).c_str(), why.what());
                return nullptr;
            }
        });
}

void HdScenes::reap() {
    std::erase_if(retired_, [](const auto& f) { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
}

bool HdScenes::collect(Entry& e) {
    if (e.scene) return true;
    if (e.failed || !e.loading.valid() || e.loading.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    e.scene = e.loading.get();
    e.failed = !e.scene;
    return !e.failed;
}

HdScenes::Scene* HdScenes::scene_for(std::uint64_t view) {
    if (scene_ && scene_view_ == view) return scene_.get();
    for (Entry& e : entries_) {
        if (e.view != view || e.failed) continue;
        start(e);
        if (!collect(e)) return nullptr;
        scene_ = e.scene;
        scene_view_ = view;
        release_textures();
        return scene_.get();
    }
    return nullptr;
}

void HdScenes::expect(const std::array<std::uint64_t, 3>& views) {
    reap();
    for (Entry& e : entries_) {
        if (e.made) continue;
        if (std::find(views.begin(), views.end(), e.view) != views.end()) {
            start(e);
            collect(e);
        } else if (collect(e)) {
            e.scene.reset();  // scene_ keeps it while it is on screen
        }
    }
}

bool HdScenes::make(std::uint64_t view, std::uint64_t like, std::function<bool(Made&)> draw) {
    std::filesystem::path dir;
    for (const Entry& e : entries_)
        if (e.view == like && !e.made) dir = e.dir;
    if (dir.empty()) return false;
    // One still being made is told to stop, and left to end by itself: waiting for it would hold
    // up the game.
    reap();
    for (Entry& e : entries_)
        if (e.made && e.loading.valid()) {
            *e.stop = true;
            retired_.push_back(std::move(e.loading));
        }
    std::erase_if(entries_, [](const Entry& e) { return e.made; });
    Entry e;
    e.view = view;
    e.dir = dir;
    e.made = true;
    e.stop = std::make_shared<std::atomic<bool>>(false);
    e.loading = std::async(std::launch::async, [pack = pack_, dir, stop = e.stop, draw = std::move(draw)]() -> std::shared_ptr<Scene> {
        try {
            Made m;
            m.stop = stop.get();
            if (!draw(m) || *stop || m.back.empty() || m.dw < 1 || m.dh < 1 || m.height.size() != std::size_t(m.dw) * std::size_t(m.dh) ||
                m.sunlit.size() != m.height.size())
                return nullptr;
            auto s = Scene::load(pack, dir, false);
            if (!s) return nullptr;
            s->cam = Camera{};
            s->cam.w = m.width;
            s->settle = kSettle;
            s->light = 0;  // the picture is the port's, not the palette's: it doesn't fade with it
            s->back = with_halves(std::move(m.back), int(s->cam.width()) * 2);
            s->dw = m.dw;
            s->dh = m.dh;
            s->height = std::move(m.height);
            s->sunlit = std::move(m.sunlit);
            return s;
        } catch (const std::exception& why) {
            SDL_Log("HD picture: %s", why.what());
            return nullptr;
        }
    });
    entries_.push_back(std::move(e));
    return true;
}

bool HdScenes::has(std::uint64_t view) const {
    return std::any_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.view == view; });
}

bool HdScenes::ready(std::uint64_t view) {
    if (scene_ && scene_view_ == view) return true;
    for (Entry& e : entries_)
        if (e.view == view && collect(e)) return true;
    return false;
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
    const int sw = f.width, sh = f.height;
    std::vector<std::uint8_t> specks(std::size_t(sw) * std::size_t(sh), 0), seen(specks.size(), 0);
    if (!f.sprite_at || !f.sprites || sw != FrameBuffer::kWidth) return specks;  // the arcade's
    auto loose = [&](int x, int y) {
        const std::size_t i = std::size_t(y) * sw + std::size_t(x);
        return x >= 0 && y >= 0 && x < sw && y < sh && !seen[i] && (f.pens[i] >> 6) && !f.sprite_at[i];
    };
    std::vector<int> group;
    for (int i = 0; i < sw * sh; ++i) {
        if (!loose(i % sw, i / sw)) continue;
        group.assign(1, i);
        seen[std::size_t(i)] = 1;
        for (std::size_t n = 0; n < group.size(); ++n) {
            const int x = group[n] % sw, y = group[n] / sw;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if (loose(x + dx, y + dy)) {
                        group.push_back((y + dy) * sw + x + dx);
                        seen[std::size_t(group.back())] = 1;
                    }
        }
        if (group.size() > kMost) continue;
        const int x = i % sw, y = i / sw;
        for (std::size_t s = 0; s < f.sprites->size() && s < replaced.size(); ++s) {
            const FrameSprite& b = (*f.sprites)[s];
            if (!replaced[s] || x < b.left - kNear || x >= b.left + b.width + kNear || y < b.top - kNear || y >= b.top + b.height + kNear) continue;
            for (const int g : group) specks[std::size_t(g)] = 1;
            break;
        }
    }
    return specks;
}

// Gives the clear pixels beside a picture its colour, clear as they stay: enlarged, its edge
// would be mixed with theirs, which is black.
void spread_colour(std::vector<std::uint32_t>& px, int w, int h) {
    const std::vector<std::uint32_t> from = px;
    auto solid = [&](int x, int y) {
        const std::uint32_t c = x < 0 || y < 0 || x >= w || y >= h ? 0 : from[std::size_t(y) * std::size_t(w) + std::size_t(x)];
        return c >> 24 ? c : 0;
    };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            std::uint32_t& c = px[std::size_t(y) * std::size_t(w) + std::size_t(x)];
            if (c >> 24) continue;
            std::uint32_t n = 0, sum[3] = {};
            for (const std::uint32_t q : {solid(x - 1, y), solid(x + 1, y), solid(x, y - 1), solid(x, y + 1), solid(x - 1, y - 1),
                                          solid(x + 1, y - 1), solid(x - 1, y + 1), solid(x + 1, y + 1)}) {
                if (!q) continue;
                ++n;
                for (int i = 0; i < 3; ++i) sum[i] += q >> (i * 8) & 255;
            }
            if (n) c = (sum[2] / n) << 16 | (sum[1] / n) << 8 | sum[0] / n;
        }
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
    for (std::uint32_t i = 0; i < m.points.size(); ++i) m.places.push_back(i);
    for (const Corner& c : m.corners) m.place.push_back(c.point);
    return m;
}

} // namespace

// When the winner crosses the line the game starts its list of sprites afresh without wiping
// those on the screen: the flags and pickups stay there as they were, in no list. Pixels that
// were a sprite's and have not changed, though no sprite has them now, are still that sprite.
void HdScenes::keep_left_sprites(const Frame& f) {
    std::vector<FrameSprite> now = *f.sprites;
    std::vector<std::uint8_t> owner(std::size_t(f.width) * std::size_t(f.height), 0);
    if (f.sprite_at) std::copy(f.sprite_at, f.sprite_at + owner.size(), owner.begin());
    if (sprites_view_ == f.view && !owner_.empty()) {
        std::array<int, 256> open{}, same{}, becomes{};
        auto stays = [&](std::size_t i) { return !owner[i] && f.pens[i] == pens_[i] && f.pens[i] >> 6; };
        for (std::size_t i = 0; i < owner.size(); ++i)
            if (const int o = owner_[i]; o && !owner[i]) {
                ++open[std::size_t(o)];
                same[std::size_t(o)] += stays(i);
            }
        for (std::size_t o = 1; o <= sprites_.size() && now.size() < 255; ++o) {
            if (same[o] < 4 || same[o] * 5 < open[o] * 4) continue;
            FrameSprite s = sprites_[o - 1];
            const Kind kind = kind_of(s);
            if (kind == Kind::Keep || kind == Kind::Truck || kind == Kind::Board || kind == Kind::Name) continue;
            // The machine may list it still, or again: then once is enough.
            if (std::any_of(now.begin(), now.end(), [&](const FrameSprite& n) { return n.x == s.x && n.y == s.y && kind_of(n) == kind; })) continue;
            s.gone = kind != Kind::Flag && kind != Kind::Money && kind != Kind::Nitro;  // a puff just goes
            now.push_back(s);
            becomes[o] = int(now.size());
        }
        for (std::size_t i = 0; i < owner.size(); ++i)
            if (const int o = owner_[i]; o && becomes[std::size_t(o)] && stays(i)) owner[i] = std::uint8_t(becomes[std::size_t(o)]);
    }
    sprites_ = std::move(now);
    owner_ = std::move(owner);
    pens_.assign(f.pens, f.pens + owner_.size());
    sprites_view_ = f.view;
}

// The game paints its next picture while this one shows, and so pieces of trucks can be on the
// screen a moment before the sprites they belong to are known. They are gone, or known, a frame
// or two later, while text stays: ink no sprite has, beside a truck, is shown once it has been
// there for longer than that. (The numbers over trucks are sprites, and known at once.)
std::vector<std::uint8_t> HdScenes::find_fresh_ink(const Frame& f, bool arcade) {
    constexpr std::uint64_t kFresh = 2;
    constexpr int kNear = 12;
    std::vector<std::uint8_t> fresh;
    if (!arcade || !f.sprite_at || !f.sprites) return fresh;
    const std::size_t size = std::size_t(f.width) * std::size_t(f.height);
    const bool began = loose_ink_.size() != size || loose_view_ != f.view || f.serial < loose_serial_ || f.serial - loose_serial_ > 30;
    loose_view_ = f.view;
    loose_serial_ = f.serial;
    if (began) {
        loose_ink_.assign(size, 0);
        loose_since_.assign(size, 0);
    }
    fresh.assign(size, 0);
    for (std::size_t i = 0; i < size; ++i) {
        const auto ink = std::uint8_t(f.sprite_at[i] ? 0 : f.pens[i] >> 6);
        if (ink == loose_ink_[i]) continue;
        loose_ink_[i] = ink;
        loose_since_[i] = began ? 0 : f.serial;
    }
    for (const FrameSprite& s : *f.sprites) {
        if (!s.posed) continue;
        for (int y = std::max(s.top - kNear, 0); y < std::min(s.top + s.height + kNear, f.height); ++y)
            for (int x = std::max(s.left - kNear, 0); x < std::min(s.left + s.width + kNear, f.width); ++x) {
                const std::size_t i = std::size_t(y) * std::size_t(f.width) + std::size_t(x);
                fresh[i] = loose_ink_[i] && loose_since_[i] && f.serial - loose_since_[i] < kFresh;
            }
    }
    return fresh;
}

// The lap board and the name as they are to be seen now: the board again when it says something
// else, both when the size or the colours change.
template <typename Tune>
void HdScenes::make_board(SDL_Renderer* r, const RaceBoard& b, float k, std::uint64_t key, const Tune& tune) {
    if (board_k_ != k || board_key_ != key) {
        for (SDL_Texture** t : {&board_tex_, &name_tex_}) {
            if (*t) SDL_DestroyTexture(*t);
            *t = nullptr;
        }
        if (board_k_ != k) board_blank_ = {};
        board_k_ = k;
        board_key_ = key;
    }
    auto show = [&](SDL_Texture*& t, Picture& p) {
        for (std::uint32_t& c : p.px) c = tune(c);
        if (!t) t = make_texture(r, p.w, p.h, SDL_TEXTUREACCESS_STATIC);
        if (t) SDL_UpdateTexture(t, nullptr, p.px.data(), p.w * 4);
    };
    if (found_.board() >= 0 && (!board_tex_ || !(b == board_says_))) {
        if (board_blank_.empty()) board_blank_ = draw_board(k);
        Picture p = board_blank_;
        draw_board_numbers(p, k, b);
        show(board_tex_, p);
        board_says_ = b;
    }
    if (found_.name() >= 0 && (!name_tex_ || name_of_ != found_.name())) {
        if (name_tex_) SDL_DestroyTexture(name_tex_);
        name_tex_ = nullptr;
        name_of_ = found_.name();
        Picture p = draw_track_name(name_of_, k);
        show(name_tex_, p);
    }
}

bool HdScenes::draw(SDL_Renderer* r, const Frame& shown, const SDL_FRect& dst, const std::uint32_t* adjust, std::uint64_t adjust_key) {
    Frame f = shown;
    if (empty() || dst.w < 8 || dst.h < 8) return false;
    if (r != renderer_) {
        release_textures();
        screens_.release_textures();
        renderer_ = r;
    }
    const int sw = f.width, sh = f.height;
    if (sw == FrameBuffer::kWidth && sh == FrameBuffer::kHeight && screens_.draw(r, {f.pens, f.palette, f.view, f.serial, adjust, adjust ? adjust_key : 0}, dst)) return true;
    Scene* scene = scene_for(scene_view(f.view));
    if (!scene || scene->cam.w != sw || scene->cam.h != sh) return false;
    static const bool arcade = [] {
        const auto* env = SDL_getenv("OFFROAD_ARCADE_HD");
        return env && SDL_strcmp(env, "1") == 0;
    }();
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
        if (adjust || arcade) {
            std::vector<std::uint32_t> px(p.px.size());
            if (arcade) {
                const auto soil = arcade_hd::sample(f.pens, f.palette, sw * sh);
                SDL_Log("Arcade HD: terrain %d/%d/%d (%s), %dx%d", soil.red, soil.green, soil.blue, soil.sampled ? "palette" : "default", p.w, p.h);
                if (!crew_) crew_ = std::make_unique<Crew>();
                crew_->share((p.h + 15) / 16, [&](int block) {
                    const auto end = std::size_t(std::min(p.h, block * 16 + 16)) * p.w;
                    for (auto i = std::size_t(block * 16) * p.w; i < end; ++i) px[i] = tune(arcade_hd::terrain(p.px[i], soil));
                });
            } else std::transform(p.px.begin(), p.px.end(), px.begin(), tune);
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
    // Output pixels to the camera's, across and down. They are the same but for a picture
    // stretched to the window; a difference that comes to less than a pixel is only rounding.
    const float kx = dst.w / scene->cam.width(), ky = dst.h / float(sh);
    const bool even = std::fabs(kx - ky) * float(sh) < 1.0f;
    // Trucks are drawn at the size they are shown, up to a limit: on a very large picture the
    // graphics card enlarges them. A stretched picture stretches them too.
    const float full = even ? kx : std::max(kx, ky), k = std::min(full, kMostDrawn);
    const bool scaled = !even || k < full;
    const int draw_w = scaled ? int(std::ceil(scene->cam.width() * k)) : out_w, draw_h = scaled ? int(std::ceil(float(sh) * k)) : out_h;
    if (drawn_serial_ != f.serial || drawn_key_ != adjust_key || drawn_w_ != out_w || drawn_h_ != out_h) {
        const bool moved = drawn_serial_ != f.serial;
        if (moved || sprites_view_ != f.view) keep_left_sprites(f);
        f.sprites = &sprites_;
        f.sprite_at = owner_.data();
        if (drawn_key_ != adjust_key || drawn_w_ != out_w || drawn_h_ != out_h)
            for (auto& t : things_) t->drawn = false;
        drawn_serial_ = f.serial;
        drawn_key_ = adjust_key;
        drawn_w_ = out_w;
        drawn_h_ = out_h;
        fade_ = scene->light > 0 ? clamp01(palette_light(f.pens, f.palette, sw * sh) / scene->light) : f.light >= 0 ? clamp01(f.light) : 1.0f;
        if (fade_ > 0.97f) fade_ = 1.0f;

        std::vector<const FrameSprite*> order;
        std::vector<bool> replaced;
        for (const FrameSprite& s : *f.sprites) {
            const Kind kind = kind_of(s);
            const bool missing = (kind == Kind::Truck && scene->truck.corners.empty()) || (kind == Kind::Money && scene->money.corners.empty()) ||
                                 (kind == Kind::Nitro && scene->nitro.corners.empty());
            replaced.push_back(kind != Kind::Keep && kind != Kind::Board && kind != Kind::Name && !missing);
            if (replaced.back() && kind != Kind::Hide && !s.gone) order.push_back(&s);
        }

        // Which thing each sprite is: the one it was in the last frame, if there.
        auto solid = [](const FrameSprite& s) {
            const Kind kind = kind_of(s);
            return kind == Kind::Truck || kind == Kind::Flag || kind == Kind::Money || kind == Kind::Nitro;
        };
        auto key_of = [](const FrameSprite& s) {
            const Kind kind = kind_of(s);
            const std::uint64_t which = kind == Kind::Truck ? std::uint64_t(s.flags >> 4 & 7)
                                                            : std::uint64_t(std::uint16_t(s.x)) << 16 | std::uint64_t(std::uint16_t(s.y));
            return std::uint64_t(kind) << 32 | which;
        };
        for (auto& t : things_) t->taken = false;
        std::vector<Thing*> thing(order.size(), nullptr);
        for (const bool known : {true, false})
            for (std::size_t i = 0; i < order.size(); ++i) {
                if (thing[i] || !solid(*order[i])) continue;
                const std::uint64_t key = key_of(*order[i]);
                auto it = std::find_if(things_.begin(), things_.end(), [&](const auto& t) { return !t->taken && (!known || t->key == key); });
                if (it == things_.end()) {
                    if (known) continue;
                    it = things_.insert(it, std::make_unique<Thing>());
                }
                thing[i] = it->get();
                thing[i]->taken = true;
                if (thing[i]->key != key) {
                    thing[i]->key = key;
                    thing[i]->drawn = false;
                }
            }

        // How each stands now, and which have to be drawn again.
        const float t = f.period > 0 ? clamp01(float(f.age) / float(f.period)) : 0.0f;
        const float seconds = float(double(f.serial % 660000) / 65.96);
        std::vector<Thing*> todo;
        for (std::size_t i = 0; i < order.size(); ++i) {
            if (!thing[i]) continue;
            Thing& th = *thing[i];
            const FrameSprite& s = *order[i];
            const Kind kind = kind_of(s);
            if (moved) ++th.age;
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
                std::vector<float> pose{at.x, at.y, at.z, facing, pitch, roll, ground, spin.angle, float(colour)};
                Cover cover = scene->cover(s, at);
                if (th.drawn && th.pose == pose && th.cover == cover) continue;
                th.pose = std::move(pose);
                th.cover = cover;
                th.place = [scene, at, facing, pitch, roll, ground, colour, angle = spin.angle](Thing& o) {
                    Placed& p = o.p;
                    const Mesh& m = scene->truck;
                    p.mesh = &m;
                    p.at = at - V3{0, 0, scene->settle};
                    p.team = scene->team[colour % 4];
                    p.cover = o.cover;
                    o.turn = about(2, facing) * about(1, -pitch) * about(0, -roll);
                    o.ground = ground;
                    o.contact = (arcade ? 0.52f : 0.42f) * std::exp(-std::max(at.z - ground, 0.0f) / 2.5f);
                    p.turn = o.turn;
                    p.wheel.resize(m.wheel.size());
                    for (std::size_t w = 0; w < p.wheel.size(); ++w) p.wheel[w] = about(1, angle / m.wheel_radius[w]);
                    p.places.resize(m.places.size());
                    for (std::size_t q = 0; q < p.places.size(); ++q) {
                        V3 c = m.points[m.places[q]].p;
                        if (const int w = m.part[m.places[q]]; w >= 0) c = m.wheel[std::size_t(w)] + p.wheel[std::size_t(w)] * (c - m.wheel[std::size_t(w)]);
                        p.places[q] = p.at + o.turn * c;
                    }
                    float sx, sy;
                    scene->cam.project({at.x, at.y, ground}, sx, sy);
                    p.sunlit = (scene->sun_at(sx, sy) + scene->sun_at(sx - 4, sy) + scene->sun_at(sx + 4, sy) + scene->sun_at(sx, sy - 3) + scene->sun_at(sx, sy + 3)) / 5;
                };
            } else if (kind == Kind::Flag) {
                // The original bends a flag in five pictures: here it swings between them.
                const int bend = s.id == 0x4167 ? 2 : s.id == 0x4157 ? 1 : s.id == 0x4127 ? -1 : s.id == 0x4137 ? -2 : 0;
                float& lean = lean_[s.y * 1000 + s.x];
                if (moved) lean += (float(bend) * 0.5f - lean) * 0.22f;
                // Its flutter is slow: every other frame is enough, but not while it swings.
                if (th.drawn && th.age < 2 && std::fabs(th.pose[0] - lean) < 0.02f) continue;
                th.pose.assign(1, lean);
                th.place = [scene, seconds, lean, x = s.x, y = s.y](Thing& o) {
                    o.own = make_flag(scene->flag, 28.0f, lean, seconds + float(x) * 0.37f);
                    Placed& p = o.p;
                    p = {};
                    p.mesh = &o.own;
                    const float sx = (float(x) + 0.5f) * scene->cam.aspect, sy = float(y);
                    p.at = scene->cam.unproject(sx, sy, scene->height_at(sx, sy));
                    for (const Point& c : o.own.points) p.places.push_back(c.p + p.at);
                    o.turn = {};
                    o.ground = p.at.z;
                    o.contact = 0;
                };
            } else {
                if (th.drawn && th.age < 2) continue;  // they turn slowly, too
                th.place = [scene, seconds, kind, sp = s](Thing& o) {
                    const Mesh& m = kind == Kind::Money ? scene->money : scene->nitro;
                    Placed& p = o.p;
                    p = {};
                    p.mesh = &m;
                    const float sx = (float(sp.left) + float(sp.width) / 2) * scene->cam.aspect, sy = float(sp.top + sp.height) - 1.5f;
                    p.at = scene->cam.unproject(sx, sy, scene->height_at(sx, sy));
                    p.sunlit = scene->sun_at(sx, sy);
                    if (arcade && kind == Kind::Nitro)
                        p.sunlit = std::max(p.sunlit, 0.68f + 0.08f * std::sin(seconds * 5.0f));
                    p.turn = about(2, seconds * 2.2f);
                    const float size = sp.height <= 8 ? 0.65f : 1.0f;  // the NES's are half the arcade's
                    const V3 at = p.at + V3{0, 0, 1.0f + 0.8f * std::sin(seconds * 3.0f)};
                    for (const std::uint32_t q : m.places) p.places.push_back(at + p.turn * m.points[q].p * size);
                    o.turn = {};
                    o.ground = p.at.z;
                    o.contact = 0;
                };
            }
            th.age = th.drawn ? 0 : int(i & 1);  // so that not all flags are drawn in the same frame
            th.drawn = true;
            todo.push_back(&th);
        }

        // The drawing, shared between the threads: first the points of each, then the triangles
        // and the shadow's, then the pictures, a few rows at a time.
        if (!todo.empty()) {
            if (!crew_) crew_ = std::make_unique<Crew>();
            crew_->share(int(todo.size()), [&](int i) { todo[std::size_t(i)]->place(*todo[std::size_t(i)]); });
            crew_->share(int(todo.size()) * 2, [&](int i) {
                Thing& o = *todo[std::size_t(i / 2)];
                if (i & 1) {
                    scene->place_mesh(o.p, o.raster, o.body.patch, k, draw_w, draw_h);
                } else {
                    o.shadow.begin(o.p, scene->sun);
                    scene->place_shadow(o.shadow, o.ground, o.shade.patch, k, draw_w, draw_h);
                }
            });
            struct Share { Thing* of; bool shadow; int part; };
            std::vector<Share> shares;
            for (Thing* o : todo) {
                for (int i = 0; i < o->raster.shares.parts; ++i) shares.push_back({o, false, i});
                for (int i = 0; i < o->shadow.shares.parts; ++i) shares.push_back({o, true, i});
            }
            crew_->share(int(shares.size()), [&](int i) {
                const Share& q = shares[std::size_t(i)];
                if (q.shadow) q.of->shadow.build(q.of->p.mesh->place, q.part);
                else Scene::draw_triangles(*q.of->p.mesh, q.of->raster, q.part);
            });
            struct Rows { Thing* of; bool shade; int from, to; };
            std::vector<Rows> rows;
            constexpr int kRows = 12;
            for (Thing* o : todo)
                for (const bool shade : {true, false}) {
                    const int h = (shade ? o->shade : o->body).patch.h;
                    for (int y = 0; y < h; y += kRows) rows.push_back({o, shade, y, std::min(y + kRows, h)});
                }
            crew_->share(int(rows.size()), [&](int i) {
                const Rows& q = rows[std::size_t(i)];
                Thing& o = *q.of;
                if (q.shade) scene->draw_shadow(o.shadow, o.contact, o.turn, o.shade.patch, k, q.from, q.to);
                else scene->draw_mesh(o.p, o.raster, o.shadow, o.body.patch, k, q.from, q.to);
            });
        }
        // Enlarged, a picture takes a little from the pixels just past its edges: a clear one
        // beside the truck needs its colour, and one past the picture its edge again.
        auto finish = [&](Thing::Piece& q) {
            Patch& p = q.patch;
            if (p.px.empty()) return;
            if (adjust)
                for (std::uint32_t& c : p.px) c = tune(c);
            if (scaled) spread_colour(p.px, p.w, p.h);
        };
        if (!todo.empty() && (scaled || adjust || arcade))
            crew_->share(int(todo.size()) * 2, [&](int i) {
                Thing& o = *todo[std::size_t(i / 2)];
                if (arcade && !(i & 1) && o.p.mesh == &scene->truck) {
                    auto& body = o.body.patch;
                    arcade_hd::truck(body.px.data(),body.w,body.h);
                }
                finish(i & 1 ? o.shade : o.body);
            });
        auto upload = [&](Thing::Piece& q) {
            Patch& p = q.patch;
            q.dst = {};
            if (p.px.empty()) return;
            const bool pad = scaled || p.step > 1;
            const int w = p.w + pad, h = p.h + pad;
            if (!q.tex || q.tw < w || q.th < h) {
                q.release();
                q.tw = (w + 63) / 64 * 64;
                q.th = (h + 63) / 64 * 64;
                q.tex = make_texture(r, q.tw, q.th, SDL_TEXTUREACCESS_STREAMING);
                if (!q.tex) return;
            }
            const SDL_Rect at{0, 0, w, h};
            if (pad) {
                std::vector<std::uint32_t> px(std::size_t(w) * std::size_t(h));
                for (int y = 0; y < h; ++y) {
                    const std::uint32_t* from = &p.px[std::size_t(std::min(y, p.h - 1)) * std::size_t(p.w)];
                    std::uint32_t* to = &px[std::size_t(y) * std::size_t(w)];
                    std::copy(from, from + p.w, to);
                    to[p.w] = from[p.w - 1];
                }
                SDL_UpdateTexture(q.tex, &at, px.data(), w * 4);
            } else {
                SDL_UpdateTexture(q.tex, &at, p.px.data(), w * 4);
            }
            const float ox = scaled ? kx / k : 1.0f, oy = scaled ? ky / k : 1.0f;
            q.src = {0, 0, float(p.w), float(p.h)};
            q.dst = {float(p.x * p.step) * ox, float(p.y * p.step) * oy, float(p.w * p.step) * ox, float(p.h * p.step) * oy};
        };
        for (Thing* o : todo) {
            upload(o->shade);
            upload(o->body);
            if ((!o->shade.patch.px.empty() && !o->shade.tex) || (!o->body.patch.px.empty() && !o->body.tex)) o->drawn = false;  // again next time
        }

        // From the back to the front: the shadows, then the rest.
        std::vector<std::size_t> depth(order.size());
        for (std::size_t i = 0; i < depth.size(); ++i) depth[i] = i;
        std::stable_sort(depth.begin(), depth.end(), [&](std::size_t a, std::size_t b) { return order[a]->depth < order[b]->depth; });
        layers_.clear();
        auto lay_down = [&](const Thing::Piece& q) {
            if (!q.tex || q.dst.w <= 0) return;
            Layer& l = layers_.emplace_back();
            l.piece = &q;
        };
        for (const std::size_t i : depth)
            if (thing[i]) lay_down(thing[i]->shade);
        shadows_ = layers_.size();
        for (const std::size_t i : depth) {
            if (thing[i]) {
                lay_down(thing[i]->body);
                continue;
            }
            if (!puff_) continue;
            const FrameSprite* s = order[i];
            const Kind kind = kind_of(*s);
            const int count = std::max(scene->puff.w / std::max(scene->puff.h, 1), 1);
            const unsigned pick = unsigned(s->id >> 4) * 7u + unsigned(s->x * 3 + s->y * 5);
            Layer& l = layers_.emplace_back();
            const auto side = float(scene->puff.h);
            l.src = {float(int(pick % unsigned(count))) * side, 0, side, side};
            l.size = float(std::max(s->width, s->height)) * (kind == Kind::Dust ? 1.9f : 1.5f);
            l.x = (float(s->left) + float(s->width) / 2) * scene->cam.aspect;
            l.y = float(s->top) + float(s->height) / 2;
            l.angle = float(pick * 37 % 360);
            l.tint = kind == Kind::Dust ? scene->dust : kind == Kind::Smoke ? scene->smoke : scene->splash;
            l.alpha = kind == Kind::Dust ? 0.62f : 0.8f;
            if (arcade && kind == Kind::Dust) {
                l.tint = l.tint * V3{0.90f, 0.68f, 0.48f};
                l.size *= 0.92f;
                l.alpha = 0.54f;
            } else if (arcade && kind == Kind::Splash) {
                l.tint = l.tint * V3{0.85f, 1.04f, 1.16f};
                l.alpha = 0.88f;
            }
        }

        if (f.board) {
            found_.update(f.pens, f.width, f.board_at);
            make_board(r, *f.board, full, adjust_key, tune);
        } else {
            found_.reset();
        }

        // What stays as the game draws it, over a soft dark edge to read it by.
        const int board = board_tex_ ? found_.board() : -1, name = name_tex_ ? found_.name() : -1;
        auto redrawn = [&](int i, int colour, int owner) {
            if (owner) {
                const Kind kind = kind_of((*f.sprites)[std::size_t(owner - 1)]);
                return (kind == Kind::Board && board >= 0) || (kind == Kind::Name && name >= 0);
            }
            const int x = i % sw, y = i / sw;
            if (board >= 0) {
                const BoardPlace& p = found_.place(board);
                if (x >= p.x && x < p.x + kBoardW && y >= p.y && y < p.y + kBoardH) return true;
            }
            if (name >= 0 && (colour == 1 || colour == 9)) {
                const BoardPlace& p = found_.place(name);
                if (x >= p.name_x && x < p.name_x + p.name_w && y >= p.name_y && y < p.name_y + p.name_h) return true;
            }
            return false;
        };
        std::vector<std::uint32_t> ink(std::size_t(sw) * std::size_t(sh), 0);
        const std::vector<std::uint8_t> specks = find_specks(f, replaced);
        const std::vector<std::uint8_t> fresh = find_fresh_ink(f, scene->cam.aspect == 1);
        has_text_ = false;
        for (int i = 0; i < sw * sh; ++i) {
            const std::uint16_t pen = f.pens[i];
            if (!(pen >> 6)) continue;
            const int owner = f.sprite_at ? f.sprite_at[i] : 0;
            if (owner && replaced[std::size_t(owner - 1)]) continue;
            if (specks[std::size_t(i)] || (!fresh.empty() && fresh[std::size_t(i)]) || redrawn(i, pen >> 6, owner)) continue;
            ink[std::size_t(i)] = tune(0xff000000u | f.palette[pen & 0x3ff]);
            has_text_ = true;
        }
        if (has_text_ && (ink != ink_ || !text_)) {
            std::vector<std::uint32_t> big;
            text_at_ = enlarge_text(ink, big, sw, sh);
            if (!text_) text_ = make_texture(r, sw * 4, sh * 4, SDL_TEXTUREACCESS_STREAMING);
            const SDL_Rect at{0, 0, text_at_.w * 4, text_at_.h * 4};
            if (text_) SDL_UpdateTexture(text_, &at, big.data(), at.w * 4);
            ink_ = std::move(ink);
        }
    }

    SDL_SetTextureColorModFloat(back_, fade_, fade_, fade_);
    SDL_RenderTexture(r, back_, nullptr, &dst);
    SDL_Rect old{};
    const bool clipped = SDL_RenderClipEnabled(r);
    if (clipped) SDL_GetRenderClipRect(r, &old);
    const SDL_Rect clip{int(dst.x), int(dst.y), out_w, out_h};
    SDL_SetRenderClipRect(r, &clip);
    // The lap board and the name: trucks drive over them, and no shadow falls on them, as they
    // would take the shape of the ground behind. Put down pixel on pixel.
    auto lay = [&](SDL_Texture* t, int x, int y) {
        float w = 0, h = 0;
        SDL_GetTextureSize(t, &w, &h);
        SDL_SetTextureColorModFloat(t, fade_, fade_, fade_);
        const SDL_FRect at = even ? SDL_FRect{std::round(dst.x + float(x - kBoardEdge) * kx), std::round(dst.y + float(y - kBoardEdge) * kx), w, h}
                                  : SDL_FRect{dst.x + float(x - kBoardEdge) * kx, dst.y + float(y - kBoardEdge) * ky, w * kx / full, h * ky / full};
        SDL_RenderTexture(r, t, nullptr, &at);
    };
    const auto& show = display_table();
    for (std::size_t i = 0; i <= layers_.size(); ++i) {
        if (i == shadows_) {
            if (board_tex_ && found_.board() >= 0) lay(board_tex_, found_.place(found_.board()).x, found_.place(found_.board()).y);
            if (name_tex_ && found_.name() >= 0) lay(name_tex_, found_.place(found_.name()).name_x, found_.place(found_.name()).name_y);
        }
        if (i == layers_.size()) break;
        const Layer& l = layers_[i];
        if (l.piece) {
            const SDL_FRect at{dst.x + l.piece->dst.x, dst.y + l.piece->dst.y, l.piece->dst.w, l.piece->dst.h};
            SDL_SetTextureColorModFloat(l.piece->tex, fade_, fade_, fade_);
            SDL_RenderTexture(r, l.piece->tex, &l.piece->src, &at);
            continue;
        }
        auto mod = [&](float v) { return Uint8(float(show[std::size_t(clamp01(v) * 1024)]) * fade_); };
        SDL_SetTextureColorMod(puff_, mod(l.tint.x), mod(l.tint.y), mod(l.tint.z));
        SDL_SetTextureAlphaModFloat(puff_, l.alpha);
        const float x = dst.x + l.x * kx, y = dst.y + l.y * ky, half = l.size / 2;
        if (even) {
            const SDL_FRect at{x - half * kx, y - half * kx, l.size * kx, l.size * kx};
            SDL_RenderTextureRotated(r, puff_, &l.src, &at, double(l.angle), nullptr, SDL_FLIP_NONE);
        } else {  // turned first, then stretched with the picture
            const float c = std::cos(l.angle * 0.01745329f) * half, sn = std::sin(l.angle * 0.01745329f) * half;
            const SDL_FPoint corner{x + (sn - c) * kx, y - (sn + c) * ky}, right{x + (c + sn) * kx, y + (sn - c) * ky}, below{x - (c + sn) * kx, y + (c - sn) * ky};
            SDL_RenderTextureAffine(r, puff_, &l.src, &corner, &right, &below);
        }
    }
    SDL_SetRenderClipRect(r, clipped ? &old : nullptr);
    if (has_text_ && text_) {
        const float gx = dst.w / float(sw);  // the text is in the game's own pixels
        const SDL_FRect src{0, 0, float(text_at_.w * 4), float(text_at_.h * 4)};
        const SDL_FRect at{dst.x + float(text_at_.x) * gx, dst.y + float(text_at_.y) * ky, float(text_at_.w) * gx, float(text_at_.h) * ky};
        SDL_RenderTexture(r, text_, &src, &at);
    }
    return true;
}

} // namespace offroad
