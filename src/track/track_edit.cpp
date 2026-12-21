#include "track/track_edit.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace offroad::track {

namespace {

double tidy(double v) { return std::round(v * 10) / 10; }

// A feature's middle and length along the lap, whichever way its kind keeps them.
double middle(const Feature& f) { return f.kind == Feature::Bump ? f.from : (f.from + f.to) / 2; }
double length_of(const Feature& f) { return f.kind == Feature::Bump ? 2 * f.to : f.to - f.from; }

struct Range { double low, high, step; };

Range length_range(Feature::Kind k) {
    switch (k) {
        case Feature::Bump: return {3, 10, .5};
        case Feature::Table: return {9, 60, 1};
        case Feature::Water: return {1.5, 12, .5};
        default: return {2, 24, 2};  // a log every two cells
    }
}
Range height_range(const Feature& f) {
    switch (f.kind) {
        case Feature::Bump: return f.height < 0 ? Range{2, 12, 1} : Range{3, std::min(20.0, f.to * 8), 1};
        case Feature::Table: return {6, 30, 2};
        default: return {3, 8, 1};
    }
}
Range size_range(Object::Kind k) {
    switch (k) {
        case Object::Hill: return {4, 12, .5};
        case Object::Crater: return {1.2, 4, .2};
        default: return {1, 4, .2};
    }
}
Range height_range(const Object& o) {
    switch (o.kind) {
        case Object::Hill: return {6, std::min(26.0, o.radius * 3), 1};
        case Object::Crater: return {3, std::min(10.0, o.radius * 4), 1};
        case Object::Rocks: return {3, 8, 1};
        default: return {3, std::min(20.0, o.radius * 7), 1};
    }
}
constexpr Range kHalfWidth{3, 5.5, .2}, kCurves{1.5, 8, .5};

bool step(double& v, const Range& r, int dir) {
    const double to = std::clamp(tidy(v + dir * r.step), r.low, std::max(r.low, std::floor(r.high * 10) / 10));
    if (std::abs(to - v) < 1e-6) return false;
    v = to;
    return true;
}

std::string shown(double v) {
    char b[32];
    std::snprintf(b, sizeof b, std::abs(v - std::round(v)) < .05 ? "%.0f" : "%.1f", v);
    return b;
}

// The game's letters, at most `most` of them.
std::string clean(const std::string& s, std::size_t most) {
    static const std::string kMarks = " -!'.&";
    std::string o;
    for (const char c : s)
        if (std::isalnum(static_cast<unsigned char>(c)) || kMarks.find(c) != std::string::npos) o += c;
    const auto b = o.find_first_not_of(' ');
    if (b == std::string::npos) return {};
    o = o.substr(b, most);
    return o.substr(0, o.find_last_not_of(' ') + 1);
}

constexpr double kAfterStart = 3, kBeforeStart = 5.5;  // the level piece of road the trucks wait on

} // namespace

const char* piece_name(Piece p) {
    static const char* const kNames[] = {"Move", "Jump", "Dip", "Raised", "Whoops", "Water", "Mound", "Rocks", "Crater", "Pool", "Hill", "Sign"};
    return kNames[int(p)];
}

const char* piece_help(Piece p) {
    static const char* const kHelp[] = {
        "Drag the road and the pieces where you want them",
        "A ramp across the road that trucks fly off",
        "A trench across the road",
        "A stretch of road raised up on walls",
        "A row of logs that shakes trucks about",
        "Water right across the road",
        "A heap of dirt",
        "Stones strewn about",
        "A hole with a rim round it",
        "A puddle for trucks to splash through",
        "A wide hill, level on top: good where the road crosses itself",
        "A billboard, with words of your own"};
    return kHelp[int(p)];
}

TrackDesc starter_track(bool wide) {
    TrackDesc t;
    parse(wide ? "name = New Track\nworld = 62\nwidth = 3.6\nround = 3.5\nstart = 24 5.4\n"
                 "path = 12.6 5.4, 52 5.4, 49 17, 36 18, 37 28, 47 31, 42 37.2, 24 37.2, 23 22, 14 22, 11 34, 5.4 30\n"
                 "bump = 14 2 10\nmound = 45 5 1.6 9\nsign = 15 14 GO!\n"
               : "name = New Track\nwidth = 3.5\nround = 3.5\nstart = 20 5.3\n"
                 "path = 12.8 5.3, 40 5.3, 37 16, 26 18, 34 29, 29 37.2, 18 37.2, 14 25, 5.8 22\n"
                 "bump = 12 2 10\nmound = 34 33 1.6 9\nsign = 20 14 GO!\n",
          t, nullptr);
    return t;
}

// --- the road, and where things are on it -----------------------------------------------------

Editor::Editor(TrackDesc t) : t_(std::move(t)) {
    t_.widths.resize(t_.path.size(), 0);
    set_road();
    mark_saved();
}

double Editor::along(Point p, double hint, double* away) const {
    double best = 1e18, at = 0;
    for (std::size_t i = 0; i < road_.c.size(); ++i) {
        const double s = double(i) * road_.ds, d = std::hypot(road_.c[i].x - p.x, road_.c[i].y - p.y);
        double off = std::abs(s - hint);
        off = std::min(off, road_.length - off);
        const double score = d + (hint >= 0 ? off * .02 : 0);
        if (score < best) {
            best = score, at = s;
            if (away) *away = d;
        }
    }
    return at;
}

void Editor::place_feature(Feature& f, double mid) const {
    const double half = std::min(length_of(f) / 2, (road_.length - kAfterStart - kBeforeStart) / 2);
    mid = std::clamp(mid, kAfterStart + half, road_.length - kBeforeStart - half);
    if (f.kind == Feature::Bump) f.from = tidy(mid), f.to = half;
    else f.from = tidy(mid - half), f.to = f.from + 2 * half;
}

std::vector<Editor::Anchor> Editor::anchors() const {
    std::vector<Anchor> a;
    for (std::size_t i = 0; i < t_.features.size(); ++i) a.push_back({place_of({Ref::Along, int(i)}), middle(t_.features[i])});
    return a;
}

void Editor::refit(const std::vector<Anchor>& a, double old_length, double shift, bool flip) {
    if (road_.c.empty() || old_length <= 0) return;
    for (std::size_t i = 0; i < a.size() && i < t_.features.size(); ++i) {
        double was = std::fmod(a[i].along - shift + 2 * old_length, old_length);
        if (flip) was = old_length - was;
        place_feature(t_.features[i], along(a[i].at, was * road_.length / old_length));
    }
}

bool Editor::start_near(Point p, Point& out) const {
    const int n = int(road_.c.size());
    double best = 1e18;
    for (int i = 0; i < n; ++i) {
        const double d = std::hypot(road_.c[std::size_t(i)].x - p.x, road_.c[std::size_t(i)].y - p.y);
        if (d >= best) continue;
        bool level = true;
        for (int k = -16; k <= 6 && level; ++k) level = std::abs(road_.tan[std::size_t((i + k + n) % n)].y) < .12;
        if (level) best = d, out = road_.c[std::size_t(i)];
    }
    return best < 1e17;
}

// The road moved: the start line goes with it, to the nearest straight.
void Editor::keep_start() {
    if (road_.c.empty()) return;
    Point p;
    if (!start_near(t_.start, p)) p = road_.c[std::size_t(along(t_.start, -1) / road_.ds + .5) % road_.c.size()];
    t_.start = {std::round(p.x * 100) / 100, std::round(p.y * 100) / 100};
    set_road();
}

// --- what can be taken hold of ------------------------------------------------------------------

bool Editor::has(Ref r) const {
    if (r.index < 0) return false;
    const std::size_t i = std::size_t(r.index);
    switch (r.kind) {
        case Ref::Corner: case Ref::Middle: return i < t_.path.size();
        case Ref::Start: return true;
        case Ref::Along: return i < t_.features.size();
        case Ref::Thing: return i < t_.objects.size();
        case Ref::Board: return i < t_.signs.size();
        default: return false;
    }
}

void Editor::select(Ref r) {
    if (!has(r) || r.kind == Ref::Middle) r = {};
    if (!(r == sel_)) last_step_.clear();
    sel_ = r;
}

std::string Editor::name_of(Ref r) const {
    if (!has(r)) return {};
    switch (r.kind) {
        case Ref::Corner: return "Corner " + std::to_string(r.index + 1);
        case Ref::Middle: return "New corner";
        case Ref::Start: return "Start line";
        case Ref::Along: {
            const Feature& f = t_.features[std::size_t(r.index)];
            return piece_name(f.kind == Feature::Bump    ? f.height < 0 ? Piece::Dip : Piece::Bump
                              : f.kind == Feature::Table ? Piece::Raised
                              : f.kind == Feature::Water ? Piece::Ford : Piece::Whoops);
        }
        case Ref::Thing: {
            static constexpr Piece kOf[] = {Piece::Mound, Piece::Rocks, Piece::Crater, Piece::Pool, Piece::Hill};
            return piece_name(kOf[t_.objects[std::size_t(r.index)].kind]);
        }
        default: return piece_name(Piece::Sign);
    }
}

Point Editor::place_of(Ref r) const {
    if (!has(r)) return {};
    const std::size_t i = std::size_t(r.index);
    switch (r.kind) {
        case Ref::Corner: return t_.path[i];
        case Ref::Middle: {
            const Point a = t_.path[i], b = t_.path[(i + 1) % t_.path.size()];
            return {(a.x + b.x) / 2, (a.y + b.y) / 2};
        }
        case Ref::Start: return road_.c.empty() ? t_.start : road_.c[0];
        case Ref::Along:
            if (road_.c.empty()) return {};
            return road_.c[std::size_t(std::max(0.0, middle(t_.features[i]) / road_.ds)) % road_.c.size()];
        case Ref::Thing: return t_.objects[i].at;
        default: return t_.signs[i].at;
    }
}

std::vector<Handle> Editor::handles(const Field* f) const {
    std::vector<Handle> out;
    const bool heights = f && f->nx == t_.world * Field::kPer + 1;
    auto put = [&](Ref r) {
        const Point p = place_of(r);
        double h = 0;
        if (heights) h = f->get(f->edge, p.x, p.y) < 0 ? f->get(f->road, p.x, p.y) : f->get(f->land, p.x, p.y);
        Handle q{r};
        screen_of(p.x, p.y, h, q.sx, q.sy);
        if (r.kind == Ref::Board) q.sy -= 10;  // the middle of the board, not its foot
        out.push_back(q);
    };
    const int n = int(t_.path.size());
    for (int i = 0; i < n; ++i) put({Ref::Middle, i});
    for (int i = 0; i < n; ++i) put({Ref::Corner, i});
    put({Ref::Start, 0});
    for (int i = 0; i < int(t_.features.size()); ++i) put({Ref::Along, i});
    for (int i = 0; i < int(t_.objects.size()); ++i) put({Ref::Thing, i});
    for (int i = 0; i < int(t_.signs.size()); ++i) put({Ref::Board, i});
    return out;
}

Ref Editor::pick(const Field* f, double sx, double sy, double reach, bool pieces) const {
    const std::vector<Handle> all = handles(f);
    Ref got;
    double best = reach;
    for (const Handle& h : all) {
        if (pieces && (h.ref.kind == Ref::Corner || h.ref.kind == Ref::Middle || h.ref.kind == Ref::Start)) continue;
        double d = std::hypot(h.sx - sx, h.sy - sy);
        if (h.ref.kind == Ref::Middle) d += 1.5;  // what is there already comes first
        if (h.ref == sel_) d -= 1.5;
        if (d < best) best = d, got = h.ref;
    }
    if (got) return got;
    // Or a board, or the ground a thing covers.
    best = 1;
    for (const Handle& h : all) {
        if (h.ref.kind == Ref::Thing) {
            const double r = t_.objects[std::size_t(h.ref.index)].radius * .75;
            const double d = std::hypot((h.sx - sx) / (8 * r), (h.sy - sy) / (5.3 * r));
            if (d < best) best = d, got = h.ref;
        } else if (h.ref.kind == Ref::Board) {
            const double w = double(t_.signs[std::size_t(h.ref.index)].text.size()) * 3 + 4;
            if (std::abs(h.sx - sx) < w && std::abs(h.sy - sy) < 7) return h.ref;
        }
    }
    return got;
}

// --- moving -----------------------------------------------------------------------------------

Ref Editor::grab(Ref r) {
    if (!has(r) || held_ || (r.kind == Ref::Middle && t_.path.size() >= kMostCorners)) return {};
    before_ = {t_, sel_};
    road_before_ = road_;
    moved_ = made_ = false;
    last_step_.clear();
    if (r.kind == Ref::Middle) {
        const Point p = place_of(r);
        t_.path.insert(t_.path.begin() + r.index + 1, {tidy(p.x), tidy(p.y)});
        t_.widths.insert(t_.widths.begin() + r.index + 1, 0);
        r = {Ref::Corner, r.index + 1};
        made_ = true;
    }
    held_ = sel_ = r;
    held_at_ = place_of(r);
    return r;
}

void Editor::drag(Point by) {
    if (!held_ || (!moved_ && std::hypot(by.x, by.y) < .05)) return;
    moved_ = true;
    const Point to{std::clamp(tidy(held_at_.x + by.x), 0.0, double(t_.world)), std::clamp(tidy(held_at_.y + by.y), 0.0, double(kCells))};
    const std::size_t i = std::size_t(held_.index);
    if ((held_.kind == Ref::Corner || held_.kind == Ref::Start) && !road_before_.c.empty()) {
        // The features stay where they are on the map while the road moves: always worked out
        // from how it was, so moving back puts everything back.
        std::vector<Anchor> a;
        for (const Feature& f : before_.t.features)
            a.push_back({road_before_.c[std::size_t(std::max(0.0, middle(f) / road_before_.ds)) % road_before_.c.size()], middle(f)});
        double shift = 0;
        if (held_.kind == Ref::Corner) {
            t_.path[i] = to;
            t_.start = before_.t.start;
            set_road();
            keep_start();
        } else {
            road_ = road_before_;
            Point p;
            if (start_near(to, p)) t_.start = p;
            shift = along(t_.start, -1);
            set_road();
        }
        t_.features = before_.t.features;
        refit(a, road_before_.length, shift, false);
    } else if (held_.kind == Ref::Along) {
        Feature& f = t_.features[i];
        place_feature(f, along(to, middle(f)));
    } else if (held_.kind == Ref::Thing) {
        t_.objects[i].at = to;
    } else if (held_.kind == Ref::Board) {
        t_.signs[i].at = to;
    }
    touched();
}

void Editor::drop() {
    if (!held_) return;
    held_ = {};
    if (moved_) {
        undo_.push_back(std::move(before_));
        redo_.clear();
    } else if (made_) {  // only a press on the road: no corner from that
        t_ = std::move(before_.t);
        sel_ = {};
        set_road();
        touched();
    }
}

bool Editor::nudge(Point by) {
    const std::string step = "nudge " + std::to_string(int(sel_.kind)) + " " + std::to_string(sel_.index);
    const bool more = step == last_step_ && !undo_.empty();
    if (!grab(sel_)) return false;
    drag(by);
    const bool moved = moved_;
    drop();
    if (moved && more) undo_.pop_back();  // a row of them is one step to undo
    if (moved) last_step_ = step;
    return moved;
}

void Editor::cancel() {
    if (!held_) return;
    held_ = {};
    t_ = std::move(before_.t);
    sel_ = before_.sel;
    set_road();
    touched();
}

// --- new pieces, and their settings --------------------------------------------------------------

void Editor::begin(const std::string& step) {
    if (!step.empty() && step == last_step_ && !undo_.empty()) return;
    undo_.push_back({t_, sel_});
    if (undo_.size() > 300) undo_.erase(undo_.begin());
    redo_.clear();
    last_step_ = step;
}

Ref Editor::add(Piece p, Point at) {
    if (held_ || full()) return {};
    at = {std::clamp(tidy(at.x), 0.0, double(t_.world)), std::clamp(tidy(at.y), 0.0, double(kCells))};
    Ref made;
    auto feature = [&](Feature f) {
        double away = 1e9;
        const double s = along(at, -1, &away);
        if (away > t_.half_width + 1.5) return;
        begin({});
        place_feature(f, s);
        t_.features.push_back(f);
        made = {Ref::Along, int(t_.features.size()) - 1};
    };
    auto thing = [&](Object::Kind k, double radius, double height) {
        begin({});
        t_.objects.push_back({k, at, radius, height});
        made = {Ref::Thing, int(t_.objects.size()) - 1};
    };
    switch (p) {
        case Piece::Bump: feature({Feature::Bump, 0, 2, 10}); break;
        case Piece::Dip: feature({Feature::Bump, 0, 2.5, -7}); break;
        case Piece::Raised: feature({Feature::Table, 0, 18, 18}); break;
        case Piece::Whoops: feature({Feature::Whoops, 0, 8, 6}); break;
        case Piece::Ford: feature({Feature::Water, 0, 3, 0}); break;
        case Piece::Mound: thing(Object::Mound, 1.6, 9); break;
        case Piece::Rocks: thing(Object::Rocks, 2, 5); break;
        case Piece::Crater: thing(Object::Crater, 2, 6); break;
        case Piece::Pool: thing(Object::Pool, 2, 0); break;
        case Piece::Hill: thing(Object::Hill, 7, 16); break;
        case Piece::Sign: {
            static constexpr const char* kWords[] = {"NITRO", "TURBO", "MUD KING", "GO! GO!", "JUMP!", "DIG IN"};
            begin({});
            t_.signs.push_back({at, kWords[t_.signs.size() % std::size(kWords)]});
            made = {Ref::Board, int(t_.signs.size()) - 1};
            break;
        }
        default: break;
    }
    if (made) {
        sel_ = made;
        touched();
    }
    return made;
}

bool Editor::remove(Ref r) {
    if (held_ || !has(r) || r.kind == Ref::Start || r.kind == Ref::Middle) return false;
    if (r.kind == Ref::Corner && t_.path.size() <= 3) return false;
    begin({});
    const auto i = std::ptrdiff_t(r.index);
    if (r.kind == Ref::Corner) {
        const auto a = anchors();
        const double was = road_.length;
        t_.path.erase(t_.path.begin() + i);
        t_.widths.erase(t_.widths.begin() + i);
        set_road();
        keep_start();
        refit(a, was, 0, false);
    } else if (r.kind == Ref::Along) {
        t_.features.erase(t_.features.begin() + i);
    } else if (r.kind == Ref::Thing) {
        t_.objects.erase(t_.objects.begin() + i);
    } else {
        t_.signs.erase(t_.signs.begin() + i);
    }
    sel_ = {};
    touched();
    return true;
}

std::vector<Setting> Editor::settings() const {
    std::vector<Setting> v;
    const std::size_t i = std::size_t(std::max(0, sel_.index));
    if (!has(sel_) || sel_.kind == Ref::Start) {
        v.push_back({Setting::Name, "Name", t_.name, true});
        v.push_back({Setting::Screen, "Screen", t_.world > kCells ? "Wide" : "Classic"});
        v.push_back({Setting::RoadWidth, "Road width", shown(t_.half_width * 2)});
        v.push_back({Setting::Curves, "Curves", shown(t_.round)});
        v.push_back({Setting::Direction, "Direction", !road_.tan.empty() && road_.tan[0].x < 0 ? "Left" : "Right"});
    } else if (sel_.kind == Ref::Corner) {
        const double w = t_.widths[i];
        v.push_back({Setting::CornerWidth, "Width here", w > 0 ? shown(w * 2) : "Same"});
    } else if (sel_.kind == Ref::Along) {
        const Feature& f = t_.features[i];
        v.push_back({Setting::Length, "Length", shown(length_of(f))});
        if (f.kind != Feature::Water) v.push_back({Setting::Height, f.height < 0 ? "Depth" : "Height", shown(std::abs(f.height))});
    } else if (sel_.kind == Ref::Thing) {
        const Object& o = t_.objects[i];
        v.push_back({Setting::Size, "Size", shown(o.radius * 2)});
        if (o.kind != Object::Pool) v.push_back({Setting::Height, o.kind == Object::Crater ? "Depth" : "Height", shown(o.height)});
    } else {
        v.push_back({Setting::Words, "Words", t_.signs[i].text, true});
    }
    return v;
}

bool Editor::change(Setting::Id id, int dir) {
    if (held_) return false;
    const auto list = settings();
    if (std::none_of(list.begin(), list.end(), [&](const Setting& s) { return s.id == id; })) return false;
    TrackDesc was = t_;
    const std::size_t i = std::size_t(std::max(0, sel_.index));
    const auto a = anchors();
    const double length = road_.length;
    bool ok = false, road = false, flip = false;
    switch (id) {
        case Setting::Screen: t_.world = t_.world > kCells ? kCells : kWideCells, ok = true; break;
        case Setting::RoadWidth: ok = step(t_.half_width, kHalfWidth, dir); break;
        case Setting::Curves: ok = road = step(t_.round, kCurves, dir); break;
        case Setting::Direction:
            std::reverse(t_.path.begin(), t_.path.end());
            std::reverse(t_.widths.begin(), t_.widths.end());
            ok = road = flip = true;
            break;
        case Setting::CornerWidth: {
            double& w = t_.widths[i];
            double v = w > 0 ? w : t_.half_width;
            ok = step(v, kHalfWidth, dir);
            if (ok) w = std::abs(v - t_.half_width) < .05 ? 0 : v;
            break;
        }
        case Setting::Size: {
            Object& o = t_.objects[i];
            ok = step(o.radius, size_range(o.kind), dir);
            if (o.kind != Object::Pool) o.height = std::min(o.height, std::floor(height_range(o).high));
            break;
        }
        case Setting::Length: {
            Feature& f = t_.features[i];
            const double mid = middle(f);
            double l = length_of(f);
            ok = step(l, length_range(f.kind), dir);
            if (f.kind == Feature::Bump) {
                f.to = l / 2;
                if (f.height > 0) f.height = std::min(f.height, std::floor(height_range(f).high));
            } else {
                f.from = mid - l / 2, f.to = mid + l / 2;
            }
            place_feature(f, mid);
            break;
        }
        case Setting::Height:
            if (sel_.kind == Ref::Along) {
                Feature& f = t_.features[i];
                double h = std::abs(f.height);
                ok = step(h, height_range(f), dir);
                f.height = f.height < 0 ? -h : h;
            } else {
                ok = step(t_.objects[i].height, height_range(t_.objects[i]), dir);
            }
            break;
        default: break;
    }
    if (!ok) {
        t_ = std::move(was);
        return false;
    }
    std::swap(t_, was);  // the step to undo keeps how it was
    begin("change " + std::to_string(int(id)) + " " + std::to_string(int(sel_.kind)) + " " + std::to_string(sel_.index));
    std::swap(t_, was);
    set_road();
    if (road) {
        keep_start();
        refit(a, length, 0, flip);
    }
    touched();
    return true;
}

void Editor::set_words(Setting::Id id, const std::string& text) {
    if (held_) return;
    if (id == Setting::Name) {
        const std::string s = clean(text, kNameLetters);
        if (s.empty() || s == t_.name) return;
        begin({});
        t_.name = s;
    } else if (id == Setting::Words && sel_.kind == Ref::Board && has(sel_)) {
        std::string s = clean(text, kSignLetters);
        for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
        std::string& now = t_.signs[std::size_t(sel_.index)].text;
        if (s.empty() || s == now) return;
        begin({});
        now = s;
    } else {
        return;
    }
    touched();
}

bool Editor::undo() {
    if (held_ || undo_.empty()) return false;
    redo_.push_back({std::move(t_), sel_});
    t_ = std::move(undo_.back().t);
    sel_ = undo_.back().sel;
    undo_.pop_back();
    last_step_.clear();
    set_road();
    touched();
    return true;
}

bool Editor::redo() {
    if (held_ || redo_.empty()) return false;
    undo_.push_back({std::move(t_), sel_});
    t_ = std::move(redo_.back().t);
    sel_ = redo_.back().sel;
    redo_.pop_back();
    last_step_.clear();
    set_road();
    touched();
    return true;
}

} // namespace offroad::track
