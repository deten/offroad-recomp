#include "core/ghost.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <system_error>

#include "miniz.h"

namespace offroad {

namespace {
constexpr char kMagic[8] = {'O', 'F', 'R', 'G', 'H', 'O', 'S', 'T'};
constexpr std::uint32_t kVersion = 1;

std::uint64_t hash_look(const GhostLook& l) {
    std::uint64_t h = 1469598103934665603ull ^ std::uint64_t(l.w) ^ std::uint64_t(l.h) << 16;
    for (const std::uint32_t p : l.argb) h = (h ^ p) * 1099511628211ull;
    return h;
}

struct Writer {
    std::vector<std::uint8_t> b;
    void u16(std::uint32_t v) { b.push_back(std::uint8_t(v)); b.push_back(std::uint8_t(v >> 8)); }
    void u32(std::uint32_t v) { u16(v & 0xffff); u16(v >> 16); }
};

struct Reader {
    const std::uint8_t* p;
    std::size_t n, at = 0;
    bool ok = true;
    std::uint32_t u16() {
        if (at + 2 > n) { ok = false; return 0; }
        const std::uint32_t v = p[at] | std::uint32_t(p[at + 1]) << 8;
        at += 2;
        return v;
    }
    std::uint32_t u32() { const std::uint32_t lo = u16(); return lo | u16() << 16; }
};
} // namespace

void Ghost::clear() {
    looks_.clear();
    frames_.clear();
    index_.clear();
    time = 0;
}

void Ghost::add(int x, int y, const GhostLook& look) {
    if (frames_.size() >= kMaxFrames) return;
    Frame f;
    f.x = std::int16_t(x);
    f.y = std::int16_t(y);
    if (!look.empty() && look.argb.size() == std::size_t(look.w) * std::size_t(look.h)) {
        auto& same = index_[hash_look(look)];
        for (const std::uint16_t i : same)
            if (looks_[i].w == look.w && looks_[i].h == look.h && looks_[i].argb == look.argb) f.look = i;
        if (f.look == kNone && looks_.size() < kMaxLooks) {
            f.look = std::uint16_t(looks_.size());
            looks_.push_back(look);
            same.push_back(f.look);
        }
    }
    frames_.push_back(f);
}

void GhostRecorder::count_scenery(const std::uint16_t* pens, int w, int h, std::uint16_t mask) {
    if (w != scenery_w_ || h != scenery_h_) {
        scenery_.assign(std::size_t(w) * std::size_t(h), 0);
        scenery_w_ = w;
        scenery_h_ = h;
        scenery_frames_ = 0;
    }
    for (std::size_t i = 0; i < scenery_.size(); ++i) scenery_[i] += (pens[i] & mask) != 0;
    ++scenery_frames_;
}

void GhostRecorder::clear() {
    scenery_.clear();
    scenery_w_ = scenery_h_ = scenery_frames_ = 0;
    looks_.clear();
    pixels_.clear();
    frames_.clear();
    index_.clear();
}

void GhostRecorder::add(const GhostLook& look, int x, int y, int kind, double anchor_x, double anchor_y) {
    if (frames_.size() >= Ghost::kMaxFrames) return;
    Frame f{-1, x, y, kind, anchor_x, anchor_y};
    if (!look.empty() && look.argb.size() == std::size_t(look.w) * std::size_t(look.h)) {
        auto& same = index_[hash_look(look)];
        for (const int i : same)
            if (looks_[std::size_t(i)].w == look.w && looks_[std::size_t(i)].h == look.h && looks_[std::size_t(i)].argb == look.argb)
                f.look = i;
        if (f.look < 0 && looks_.size() < kMaxLooks) {
            f.look = int(looks_.size());
            looks_.push_back(look);
            int n = 0;
            for (const std::uint32_t p : look.argb) n += p != 0;
            pixels_.push_back(n);
            same.push_back(f.look);
        }
    }
    frames_.push_back(f);
}

Ghost GhostRecorder::finish(int time, int screen_w, int screen_h) const {
    // Scenery out of the looks cut from the screen: each such frame's look again, without
    // the pixels drawn in over half the frames.
    std::vector<GhostLook> looks = looks_;
    std::vector<int> pixels = pixels_;
    std::vector<Frame> frames = frames_;
    if (scenery_frames_ > 0) {
        std::unordered_map<std::uint64_t, std::vector<int>> index;
        std::vector<GhostLook> kept;
        std::vector<int> kept_pixels;
        for (Frame& f : frames) {
            if (f.kind < 0 || f.look < 0) continue;
            GhostLook l = looks_[std::size_t(f.look)];
            int n = 0;
            for (int y = 0; y < l.h; ++y)
                for (int x = 0; x < l.w; ++x) {
                    std::uint32_t& p = l.argb[std::size_t(y * l.w + x)];
                    const int sx = f.x + x, sy = f.y + y;
                    if (p && sx >= 0 && sy >= 0 && sx < scenery_w_ && sy < scenery_h_ &&
                        scenery_[std::size_t(sy * scenery_w_ + sx)] * 2 > std::uint32_t(scenery_frames_))
                        p = 0;
                    n += p != 0;
                }
            auto& same = index[hash_look(l)];
            int found = -1;
            for (const int i : same)
                if (kept[std::size_t(i)].w == l.w && kept[std::size_t(i)].h == l.h && kept[std::size_t(i)].argb == l.argb) found = i;
            if (found < 0) {
                found = int(kept.size());
                kept.push_back(std::move(l));
                kept_pixels.push_back(n);
                same.push_back(found);
            }
            f.look = found;
        }
        // Frames kept as they are (kind < 0) keep their own looks, after the cleaned ones.
        for (Frame& f : frames) {
            if (f.kind >= 0 || f.look < 0) continue;
            kept.push_back(looks_[std::size_t(f.look)]);
            kept_pixels.push_back(pixels_[std::size_t(f.look)]);
            f.look = int(kept.size()) - 1;
        }
        looks = std::move(kept);
        pixels = std::move(kept_pixels);
    }
    // For each facing: how often each look was seen with it.
    std::unordered_map<int, std::unordered_map<int, int>> seen;
    for (const Frame& f : frames)
        if (f.kind >= 0 && f.look >= 0 && pixels[std::size_t(f.look)] > 0) ++seen[f.kind][f.look];
    struct Choice {
        int look = -1;
        double dx = 0, dy = 0;
    };
    std::unordered_map<int, Choice> choice;
    for (const auto& [kind, counts] : seen) {
        int most = 0;
        for (const auto& [look, n] : counts) most = std::max(most, n);
        const int enough = std::min(3, most);
        Choice c;
        for (const auto& [look, n] : counts) {
            if (n < enough) continue;
            if (c.look < 0 || pixels[std::size_t(look)] < pixels[std::size_t(c.look)] ||
                (pixels[std::size_t(look)] == pixels[std::size_t(c.look)] && n > counts.at(c.look)))
                c.look = look;
        }
        // Its place: the average offset from the anchor over the frames that showed it.
        double sx = 0, sy = 0;
        int n = 0;
        for (const Frame& f : frames)
            if (f.kind == kind && f.look == c.look) {
                sx += f.x - f.ax;
                sy += f.y - f.ay;
                ++n;
            }
        c.dx = n ? sx / n : 0;
        c.dy = n ? sy / n : 0;
        choice[kind] = c;
    }
    Ghost g;
    g.time = time;
    g.screen_w = screen_w;
    g.screen_h = screen_h;
    for (const Frame& f : frames) {
        if (f.look < 0) {
            g.add(0, 0, GhostLook{});
        } else if (f.kind < 0) {
            g.add(f.x, f.y, looks[std::size_t(f.look)]);
        } else if (const auto it = choice.find(f.kind); it == choice.end() || it->second.look < 0) {
            g.add(0, 0, GhostLook{});
        } else {
            // Where the clean look shows in this frame's cut: tried around where its usual
            // offset puts it, nearest first; that guess when it shows nowhere (covered).
            const Choice& c = it->second;
            const GhostLook& clean = looks[std::size_t(c.look)];
            const GhostLook& cut = looks_[std::size_t(frames_[std::size_t(&f - frames.data())].look)];
            const int gx = int(std::lround(f.ax + c.dx)), gy = int(std::lround(f.ay + c.dy));
            int px = gx, py = gy, best = 1 << 30;
            for (int oy = -4; oy <= 4; ++oy)
                for (int ox = -4; ox <= 4; ++ox) {
                    if (ox * ox + oy * oy >= best) continue;
                    const int lx = gx + ox - f.x, ly = gy + oy - f.y;  // the clean look's corner in the cut
                    bool shows = lx >= 0 && ly >= 0 && lx + clean.w <= cut.w && ly + clean.h <= cut.h;
                    for (int y = 0; shows && y < clean.h; ++y)
                        for (int x = 0; shows && x < clean.w; ++x) {
                            const std::uint32_t p = clean.argb[std::size_t(y * clean.w + x)];
                            shows = !p || cut.argb[std::size_t((ly + y) * cut.w + lx + x)] == p;
                        }
                    if (shows) {
                        best = ox * ox + oy * oy;
                        px = gx + ox;
                        py = gy + oy;
                    }
                }
            g.add(px, py, clean);
        }
    }
    return g;
}

bool Ghost::save(const std::filesystem::path& file) const {
    Writer w;
    w.u32(std::uint32_t(time));
    w.u16(std::uint32_t(screen_w));
    w.u16(std::uint32_t(screen_h));
    w.u32(std::uint32_t(looks_.size()));
    for (const GhostLook& l : looks_) {
        w.u16(std::uint32_t(l.w));
        w.u16(std::uint32_t(l.h));
        for (const std::uint32_t p : l.argb) w.u32(p);
    }
    w.u32(std::uint32_t(frames_.size()));
    for (const Frame& f : frames_) {
        w.u16(std::uint16_t(f.x));
        w.u16(std::uint16_t(f.y));
        w.u16(f.look);
    }
    mz_ulong packed_size = mz_compressBound(mz_ulong(w.b.size()));
    std::vector<std::uint8_t> packed(packed_size);
    if (mz_compress2(packed.data(), &packed_size, w.b.data(), mz_ulong(w.b.size()), MZ_BEST_COMPRESSION) != MZ_OK)
        return false;
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::filesystem::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        Writer head;
        head.b.assign(kMagic, kMagic + 8);
        head.u32(kVersion);
        head.u32(std::uint32_t(w.b.size()));
        out.write(reinterpret_cast<const char*>(head.b.data()), std::streamsize(head.b.size()));
        out.write(reinterpret_cast<const char*>(packed.data()), std::streamsize(packed_size));
        if (!out) return false;
    }
    std::filesystem::rename(tmp, file, ec);
    return !ec;
}

bool Ghost::load(const std::filesystem::path& file) {
    clear();
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    const std::vector<std::uint8_t> all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (all.size() < 16 || std::memcmp(all.data(), kMagic, 8) != 0) return false;
    Reader head{all.data() + 8, 8};
    if (head.u32() != kVersion) return false;
    const std::uint32_t size = head.u32();
    if (size > (64u << 20)) return false;
    std::vector<std::uint8_t> raw(size);
    mz_ulong raw_size = size;
    if (mz_uncompress(raw.data(), &raw_size, all.data() + 16, mz_ulong(all.size() - 16)) != MZ_OK || raw_size != size)
        return false;
    Reader r{raw.data(), raw.size()};
    time = int(r.u32());
    screen_w = int(r.u16());
    screen_h = int(r.u16());
    const std::uint32_t looks = r.u32();
    if (looks > kMaxLooks) return false;
    for (std::uint32_t i = 0; i < looks && r.ok; ++i) {
        GhostLook l;
        l.w = int(r.u16());
        l.h = int(r.u16());
        if (l.w > 256 || l.h > 256) return false;
        l.argb.resize(std::size_t(l.w) * std::size_t(l.h));
        for (auto& p : l.argb) p = r.u32();
        looks_.push_back(std::move(l));
    }
    const std::uint32_t frames = r.u32();
    if (frames > kMaxFrames) return false;
    for (std::uint32_t i = 0; i < frames && r.ok; ++i) {
        Frame f;
        f.x = std::int16_t(r.u16());
        f.y = std::int16_t(r.u16());
        f.look = std::uint16_t(r.u16());
        if (f.look != kNone && f.look >= looks_.size()) return false;
        frames_.push_back(f);
    }
    if (!r.ok) {
        clear();
        return false;
    }
    return true;
}

} // namespace offroad
