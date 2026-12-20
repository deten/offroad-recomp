#include "app/track_builder.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace offroad {

using track::Piece;
using track::Point;
using track::Ref;
using track::Setting;

namespace {

constexpr SDL_Color kChalk{244, 241, 234, 255}, kGold{255, 210, 31, 255}, kKerb{224, 36, 42, 255}, kBlack{0, 0, 0, 255},
    kSky{120, 200, 255, 255};
constexpr double kReach = 7;  // how near the pointer takes hold of a mark, in the picture's pixels
constexpr int kSharp = 4;     // the picture is drawn from one this many times as large

SDL_FColor fc(SDL_Color c) { return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f}; }

// The letters a name or a sign can have, in the order the controller goes through them.
constexpr const char* kLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789-!'.&";

} // namespace

TrackBuilder::TrackBuilder(SDL_Window* w, SDL_Renderer* r, Overlay& o) : window_(w), r_(r), ui_(o) {
    thread_ = std::thread([this] { work(); });
}

TrackBuilder::~TrackBuilder() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    wake_.notify_all();
    thread_.join();
    if (small_) SDL_DestroyTexture(small_);
    if (large_) SDL_DestroyTexture(large_);
    if (typing_ >= 0) SDL_StopTextInput(window_);
    SDL_ShowCursor();
}

void TrackBuilder::open(track::TrackDesc t, std::string from) {
    rest();
    file = std::move(from);
    const unsigned version = ed_ ? ed_->version() : 0;
    ed_ = std::make_unique<track::Editor>(std::move(t));
    if (ed_->version() <= version) asked_version_ = 0;
    piece_ = Piece::Move;
    row_ = 0;
    placed_ = false;
    show_marks_ = true;
    shown_ = make(ed_->track(), ed_->version());  // there from the first picture
    asked_version_ = ed_->version();
    fresh_ = true;
    note(piece_help(piece_));
}

TrackBuilder::Ask TrackBuilder::take_ask() {
    const Ask a = ask_;
    ask_ = Ask::None;
    return a;
}

void TrackBuilder::rest() {
    if (typing_ >= 0) finish_typing(true);
    if (ed_) ed_->drop();
    holding_ = false;
    held_dir_ = held_row_ = 0;
    last_ns_ = 0;
    SDL_ShowCursor();
}

// --- making the track, on the side -------------------------------------------------------------

std::shared_ptr<TrackBuilder::Made> TrackBuilder::make(const track::TrackDesc& t, unsigned version) {
    auto m = std::make_shared<Made>();
    m->version = version;
    m->built = std::make_shared<track::BuiltTrack>();
    m->where = {-1e9, 0};
    m->ok = track::build(t, *m->built, m->field, &m->problem, &m->where);
    m->has_where = m->where.x > -1e8;
    if (m->built->picture.empty()) {  // it can't be raced, but it can be seen
        const track::Road road = track::make_road(t);
        if (!road.c.empty()) {
            if (m->field.edge.empty()) m->field = track::make_field(t, road);
            std::vector<std::uint8_t> kind;
            track::draw_picture(t, road, m->field, m->built->picture, kind);
        } else {
            m->built->picture.assign(std::size_t(track::screen_width(t.world)) * 240, 0x924900);
        }
    }
    m->built->screen_w = track::screen_width(t.world);
    return m;
}

void TrackBuilder::work() {
    for (;;) {
        track::TrackDesc t;
        unsigned version = 0;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [&] { return quit_ || has_job_; });
            if (quit_) return;
            t = std::move(job_);
            version = job_version_;
            has_job_ = false;
        }
        auto m = make(t, version);
        std::lock_guard<std::mutex> lock(mutex_);
        done_ = std::move(m);
    }
}

void TrackBuilder::refresh() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (done_) {
        if (done_->version <= ed_->version() && (!shown_ || done_->version > shown_->version)) {
            shown_ = std::move(done_);
            fresh_ = true;
        }
        done_.reset();
    }
    if (asked_version_ != ed_->version()) {
        job_ = ed_->track();
        job_version_ = asked_version_ = ed_->version();
        has_job_ = true;
        wake_.notify_one();
    }
}

std::shared_ptr<const track::BuiltTrack> TrackBuilder::built(std::string* why) {
    if (!shown_ || shown_->version != ed_->version()) {
        shown_ = make(ed_->track(), ed_->version());
        fresh_ = true;
    }
    if (!shown_->ok) {
        if (why) *why = shown_->problem;
        return nullptr;
    }
    return shown_->built;
}

// --- where things are ----------------------------------------------------------------------------

SDL_FPoint TrackBuilder::to_window(double sx, double sy) const {
    const double k = map_.h / 240.0;
    return {float(map_.x + sx * k), float(map_.y + sy * k)};
}

Point TrackBuilder::world_at(SDL_FPoint p) const {
    const double k = std::max(1e-3, map_.h / 240.0), sx = (p.x - map_.x) / k, sy = (p.y - map_.y) / k;
    const double y = (241 - sy) / 5.3125;
    return {(sx + 71 - 2.65625 * y) / 8, y};
}

bool TrackBuilder::on_map(SDL_FPoint p) const {
    return p.x >= map_.x && p.y >= map_.y && p.x < map_.x + map_.w && p.y < map_.y + map_.h;
}

Ref TrackBuilder::under(SDL_FPoint p) const {
    if (!on_map(p)) return {};
    const double k = map_.h / 240.0;
    return ed_->pick(heights(), (p.x - map_.x) / k, (p.y - map_.y) / k, kReach, piece_ != Piece::Move);
}

// --- what the player does ---------------------------------------------------------------------------

void TrackBuilder::note(const std::string& s, bool bad) {
    note_ = s;
    note_bad_ = bad;
    note_ms_ = SDL_GetTicks();
}

void TrackBuilder::follow() {
    if (!ed_->dragging()) return;
    const Point a = world_at(taken_at_), b = world_at(at_);
    ed_->drag({b.x - a.x, b.y - a.y});
}

void TrackBuilder::press(bool hold) {
    if (ed_->dragging()) {  // the controller puts it down with the button that took it
        follow();
        ed_->drop();
        holding_ = false;
        return;
    }
    if (!on_map(at_)) return;
    Ref r = under(at_);
    if (!r && piece_ != Piece::Move) {
        Point p = world_at(at_);
        if (const track::Field* f = heights())  // the ground there may be raised
            for (int i = 0; i < 6; ++i) {
                const double h = f->get(f->edge, p.x, p.y) < 0 ? f->get(f->road, p.x, p.y) : f->get(f->land, p.x, p.y);
                const double k = map_.h / 240.0, sx = (at_.x - map_.x) / k, sy = (at_.y - map_.y) / k;
                p.y = (241 - sy - .75 * h) / 5.3125;
                p.x = (sx + 71 - 2.65625 * p.y) / 8;
            }
        r = ed_->add(piece_, p);
        if (!r) {
            note("Point at the road: that piece goes right across it", true);
            return;
        }
        row_ = 0;
        if (!hold) return;  // the controller: put down where it points, and on to the next
    }
    if (!r) {
        ed_->select({});
        row_ = 0;
        return;
    }
    if (!(r == ed_->selected())) row_ = 0;
    ed_->grab(r);
    taken_at_ = at_;
    holding_ = hold;
}

void TrackBuilder::release() {
    if (!holding_) return;
    holding_ = false;
    follow();
    ed_->drop();
}

void TrackBuilder::back(bool to_menu) {
    if (ed_->dragging()) {
        ed_->cancel();
        holding_ = false;
    } else if (piece_ != Piece::Move) {
        piece_ = Piece::Move;
        note(piece_help(piece_));
    } else if (ed_->selected()) {
        ed_->select({});
        row_ = 0;
    } else if (to_menu) {
        ask_ = Ask::Menu;
    }
}

void TrackBuilder::remove() {
    if (ed_->dragging()) return;
    Ref r = under(at_);
    if (!r || r.kind == Ref::Middle) r = ed_->selected();
    if (!r) return;
    const std::string name = ed_->name_of(r);
    if (ed_->remove(r)) note(name + " taken away");
    else if (r.kind == Ref::Start) note("Every track needs its start line", true);
    else if (r.kind == Ref::Corner) note("The road needs at least three corners", true);
    row_ = 0;
}

void TrackBuilder::step_piece(int dir) {
    if (ed_->dragging()) return;
    const int n = int(Piece::Count);
    piece_ = Piece((int(piece_) + dir + n) % n);
    note(piece_help(piece_));
}

void TrackBuilder::step_row(int dir) {
    const int n = int(ed_->settings().size());
    if (n > 0) row_ = (row_ + dir + n) % n;
}

void TrackBuilder::step_value(int row, int dir) {
    const auto s = ed_->settings();
    if (row < 0 || row >= int(s.size())) return;
    if (s[std::size_t(row)].words) start_typing(row);
    else ed_->change(s[std::size_t(row)].id, dir);
}

void TrackBuilder::start_typing(int row) {
    const auto s = ed_->settings();
    if (row < 0 || row >= int(s.size()) || !s[std::size_t(row)].words || ed_->dragging()) return;
    typing_ = row_ = row;
    words_ = s[std::size_t(row)].value;
    SDL_StartTextInput(window_);
}

void TrackBuilder::finish_typing(bool keep) {
    const auto s = ed_->settings();
    if (keep && typing_ >= 0 && typing_ < int(s.size())) ed_->set_words(s[std::size_t(typing_)].id, words_);
    typing_ = -1;
    SDL_StopTextInput(window_);
}

void TrackBuilder::typed(const std::string& text) {
    const auto s = ed_->settings();
    const bool name = typing_ < int(s.size()) && s[std::size_t(typing_)].id == Setting::Name;
    const std::size_t most = name ? track::kNameLetters : track::kSignLetters;
    for (const char c : text) {
        const char up = char(std::toupper(static_cast<unsigned char>(c)));
        if (words_.size() < most && std::string(kLetters).find(up) != std::string::npos) words_ += name ? c : up;
    }
}

// The controller's way to type: up and down go through the letters for the last place.
void TrackBuilder::pick_letter(int dir) {
    const std::string all = kLetters;
    if (words_.empty()) {
        words_ = "A";
        return;
    }
    const std::size_t at = all.find(char(std::toupper(static_cast<unsigned char>(words_.back()))));
    const int n = int(all.size());
    words_.back() = all[std::size_t(((at == std::string::npos ? 0 : int(at)) + dir + n) % n)];
}

void TrackBuilder::handle_event(const SDL_Event& e) {
    if (!ed_) return;
    auto pointer = [&](float x, float y) {
        SDL_RenderCoordinatesFromWindow(r_, x, y, &at_.x, &at_.y);
        pad_ = false;
        placed_ = true;
    };
    const bool typing = typing_ >= 0;
    switch (e.type) {
        case SDL_EVENT_MOUSE_MOTION:
            if (e.motion.xrel == 0.0f && e.motion.yrel == 0.0f) return;  // the window moved, not the mouse
            pointer(e.motion.x, e.motion.y);
            if (holding_) follow();
            return;
        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
            pointer(e.button.x, e.button.y);
            if (typing) finish_typing(true);
            if (e.button.button == SDL_BUTTON_RIGHT) {
                const Ref r = under(at_);
                if (!ed_->dragging() && r && r.kind != Ref::Middle) remove();
                else back(false);
                return;
            }
            if (e.button.button != SDL_BUTTON_LEFT) return;
            for (const EditorHit& h : hits_) {
                if (!SDL_PointInRectFloat(&at_, &h.area)) continue;
                switch (h.kind) {
                    case EditorHit::Piece:
                        piece_ = Piece(h.index);
                        note(piece_help(piece_));
                        break;
                    case EditorHit::Less: row_ = h.index; step_value(h.index, -1); break;
                    case EditorHit::More: row_ = h.index; step_value(h.index, 1); break;
                    case EditorHit::Row: row_ = h.index; start_typing(h.index); break;
                    case EditorHit::Undo: ed_->undo(); break;
                    case EditorHit::Redo: ed_->redo(); break;
                    case EditorHit::Save: ask_ = Ask::Save; break;
                    case EditorHit::Menu: ask_ = Ask::Menu; break;
                    case EditorHit::Drive: ask_ = Ask::Drive; break;
                    default: break;
                }
                return;
            }
            press(true);
            return;
        }
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.button != SDL_BUTTON_LEFT) return;
            pointer(e.button.x, e.button.y);
            release();
            return;
        case SDL_EVENT_MOUSE_WHEEL: {
            if (typing || ed_->dragging() || e.wheel.y == 0) return;
            const int dir = e.wheel.y > 0 ? 1 : -1;
            for (const EditorHit& h : hits_)
                if (h.kind == EditorHit::Row && SDL_PointInRectFloat(&at_, &h.area)) {
                    const auto s = ed_->settings();
                    if (h.index < int(s.size()) && !s[std::size_t(h.index)].words) step_value(h.index, dir);
                    return;
                }
            if (!on_map(at_)) return;
            if (const Ref r = under(at_); r && r.kind != Ref::Middle && r.kind != Ref::Start) ed_->select(r);
            if (!ed_->selected()) return;
            const auto s = ed_->settings();
            const std::size_t row = (SDL_GetModState() & SDL_KMOD_SHIFT) && s.size() > 1 ? 1 : 0;
            if (row < s.size() && !s[row].words) row_ = int(row), step_value(row_, dir);
            return;
        }
        case SDL_EVENT_TEXT_INPUT:
            if (typing && e.text.text) typed(e.text.text);
            return;
        case SDL_EVENT_KEY_DOWN: {
            const SDL_Keycode k = e.key.key;
            if (typing) {
                if (k == SDLK_RETURN || k == SDLK_KP_ENTER) finish_typing(true);
                else if (k == SDLK_ESCAPE) finish_typing(false);
                else if (k == SDLK_BACKSPACE && !words_.empty()) words_.pop_back();
                return;
            }
            const bool ctrl = (e.key.mod & SDL_KMOD_CTRL) != 0, shift = (e.key.mod & SDL_KMOD_SHIFT) != 0;
            const int across = k == SDLK_RIGHT ? 1 : k == SDLK_LEFT ? -1 : 0, up = k == SDLK_UP ? 1 : k == SDLK_DOWN ? -1 : 0;
            if (across || up) {  // the selected one a little that way; or the track's settings
                if (ed_->dragging()) return;
                if (ed_->selected()) ed_->nudge({across * .25 - up * .25 * .332, up * .25 * 1.5});
                else if (up) step_row(-up);
                else step_value(row_, across);
                return;
            }
            if (ctrl && k == SDLK_Z) { shift ? ed_->redo() : ed_->undo(); return; }
            if (ctrl && k == SDLK_Y) { ed_->redo(); return; }
            if (e.key.repeat) return;
            if (ctrl && k == SDLK_S) ask_ = Ask::Save;
            else if (ctrl) return;
            else if (k == SDLK_ESCAPE) back(true);
            else if (k == SDLK_DELETE || k == SDLK_BACKSPACE) remove();
            else if (k == SDLK_TAB) step_piece(shift ? -1 : 1);
            else if (k == SDLK_T || k == SDLK_F5) ask_ = Ask::Drive;
            else if (k == SDLK_H) show_marks_ = !show_marks_;
            else if (k == SDLK_RETURN && !(e.key.mod & SDL_KMOD_ALT)) start_typing(row_);
            return;
        }
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
            if (!pad_ && !placed_) at_ = {map_.x + map_.w / 2, map_.y + map_.h / 2};
            pad_ = placed_ = true;
            if (typing) {
                switch (e.gbutton.button) {
                    case SDL_GAMEPAD_BUTTON_SOUTH: case SDL_GAMEPAD_BUTTON_START: finish_typing(true); break;
                    case SDL_GAMEPAD_BUTTON_EAST: finish_typing(false); break;
                    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: typed("A"); break;
                    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: case SDL_GAMEPAD_BUTTON_WEST: if (!words_.empty()) words_.pop_back(); break;
                    default: break;
                }
                return;
            }
            switch (e.gbutton.button) {
                case SDL_GAMEPAD_BUTTON_SOUTH: press(false); break;
                case SDL_GAMEPAD_BUTTON_EAST: back(true); break;
                case SDL_GAMEPAD_BUTTON_WEST: remove(); break;
                case SDL_GAMEPAD_BUTTON_NORTH: ask_ = Ask::Drive; break;
                case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: step_piece(-1); break;
                case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: step_piece(1); break;
                case SDL_GAMEPAD_BUTTON_START: ask_ = Ask::Menu; break;
                case SDL_GAMEPAD_BUTTON_BACK: ask_ = Ask::Save; break;
                case SDL_GAMEPAD_BUTTON_RIGHT_STICK: show_marks_ = !show_marks_; break;
                default: break;
            }
            return;
        }
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            // The triggers: undo and redo, once a pull.
            for (int i = 0; i < 2; ++i)
                if (e.gaxis.axis == (i ? SDL_GAMEPAD_AXIS_RIGHT_TRIGGER : SDL_GAMEPAD_AXIS_LEFT_TRIGGER)) {
                    const bool down = e.gaxis.value > (trigger_[i] ? 8000 : 16000);
                    if (down && !trigger_[i] && !typing) i ? ed_->redo() : ed_->undo();
                    trigger_[i] = down;
                }
            return;
        default: return;
    }
}

void TrackBuilder::update(const std::vector<PadInfo>& pads) {
    if (!ed_) return;
    const Uint64 now = SDL_GetTicksNS();
    const double dt = last_ns_ ? std::min(.1, double(now - last_ns_) / 1e9) : 0;
    last_ns_ = now;
    double x = 0, y = 0;
    int dir = 0, row = 0;
    for (const PadInfo& p : pads) {
        auto axis = [&](SDL_GamepadAxis a) { return double(SDL_GetGamepadAxis(p.pad, a)) / 32767; };
        auto held = [&](SDL_GamepadButton b) { return int(SDL_GetGamepadButton(p.pad, b)); };
        const double px = axis(SDL_GAMEPAD_AXIS_LEFTX), py = axis(SDL_GAMEPAD_AXIS_LEFTY);
        if (std::hypot(px, py) > std::hypot(x, y)) x = px, y = py;
        if (!dir) dir = held(SDL_GAMEPAD_BUTTON_DPAD_RIGHT) - held(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        if (!row) row = held(SDL_GAMEPAD_BUTTON_DPAD_DOWN) - held(SDL_GAMEPAD_BUTTON_DPAD_UP);
    }
    // The stick moves the pointer: slowly near its middle, across the map in two seconds.
    constexpr double kDead = .15;
    if (const double m = std::hypot(x, y); m > kDead && typing_ < 0 && map_.w > 0) {
        if (!placed_) at_ = {map_.x + map_.w / 2, map_.y + map_.h / 2};
        if (holding_) release();  // the mouse let go of it somewhere else
        pad_ = placed_ = true;
        const double v = std::pow(std::min(1.0, (m - kDead) / (1 - kDead)), 2) * map_.h * .9 * dt / m;
        at_.x = std::clamp(at_.x + float(x * v), map_.x, map_.x + map_.w - 1);
        at_.y = std::clamp(at_.y + float(y * v), map_.y, map_.y + map_.h - 1);
        follow();
    }
    // The D-pad: the settings, again and again while held.
    if (dir != held_dir_ || row != held_row_) {
        held_dir_ = dir, held_row_ = row;
        repeat_ns_ = now + 350'000'000;
    } else if ((!dir && !row) || now < repeat_ns_) {
        dir = row = 0;
    } else {
        repeat_ns_ = now + 70'000'000;
    }
    if (!dir && !row) return;
    if (typing_ >= 0) {
        if (row) pick_letter(row);
        return;  // left and right, once a press, came as events
    }
    if (ed_->dragging()) return;
    if (row) step_row(row);
    else step_value(row_, dir);
}

// --- drawing -------------------------------------------------------------------------------------------

void TrackBuilder::line(const std::vector<SDL_FPoint>& p, float width, SDL_Color c, bool closed) {
    std::vector<SDL_Vertex> v;
    std::vector<int> idx;
    const std::size_t n = p.size();
    for (std::size_t i = 0; i + (closed ? 0 : 1) < n; ++i) {
        const SDL_FPoint a = p[i], b = p[(i + 1) % n];
        const float dx = b.x - a.x, dy = b.y - a.y, l = std::hypot(dx, dy);
        if (l < .01f) continue;
        const float nx = -dy / l * width / 2, ny = dx / l * width / 2;
        const int at = int(v.size());
        for (const SDL_FPoint q : {SDL_FPoint{a.x + nx, a.y + ny}, SDL_FPoint{b.x + nx, b.y + ny}, SDL_FPoint{b.x - nx, b.y - ny}, SDL_FPoint{a.x - nx, a.y - ny}})
            v.push_back({q, fc(c), {0, 0}});
        for (const int k : {0, 1, 2, 0, 2, 3}) idx.push_back(at + k);
    }
    if (!v.empty()) SDL_RenderGeometry(r_, nullptr, v.data(), int(v.size()), idx.data(), int(idx.size()));
}

void TrackBuilder::disc(SDL_FPoint p, float r, SDL_Color c) {
    constexpr int kN = 20;
    SDL_Vertex v[kN + 1];
    int idx[kN * 3];
    v[kN] = {p, fc(c), {0, 0}};
    for (int i = 0; i < kN; ++i) {
        const float a = float(i) * 6.2831853f / kN;
        v[i] = {{p.x + std::cos(a) * r, p.y + std::sin(a) * r}, fc(c), {0, 0}};
        idx[i * 3] = kN, idx[i * 3 + 1] = i, idx[i * 3 + 2] = (i + 1) % kN;
    }
    SDL_RenderGeometry(r_, nullptr, v, kN + 1, idx, kN * 3);
}

void TrackBuilder::mark(SDL_FPoint p, float r, SDL_Color fill) {
    disc({p.x + r * .25f, p.y + r * .25f}, r * 1.3f, {0, 0, 0, 150});
    disc(p, r * 1.3f, kBlack);
    disc(p, r, fill);
}

// A round on the ground, as the picture shows the ground.
void TrackBuilder::ring(Point at, double radius, double h, SDL_Color c) {
    std::vector<SDL_FPoint> p;
    for (int i = 0; i < 36; ++i) {
        double sx, sy;
        track::screen_of(at.x + std::cos(i * .1745329) * radius, at.y + std::sin(i * .1745329) * radius, h, sx, sy);
        p.push_back(to_window(sx, sy));
    }
    line(p, map_.h / 260, c, true);
}

void TrackBuilder::marks() {
    const float u = map_.h / 240;  // one of the picture's pixels
    const track::Field* f = heights();
    const Ref sel = ed_->selected();
    const Ref hover = placed_ && !ed_->dragging() && typing_ < 0 ? under(at_) : Ref{};
    const track::Road& road = ed_->road();
    auto height = [&](Point p) { return !f || f->nx != ed_->track().world * track::Field::kPer + 1 ? 0.0 : f->get(f->edge, p.x, p.y) < 0 ? f->get(f->road, p.x, p.y) : f->get(f->land, p.x, p.y); };
    auto place = [&](Point p, double h) {
        double sx, sy;
        track::screen_of(p.x, p.y, h, sx, sy);
        return to_window(sx, sy);
    };

    // While the picture is being made again, the road's edges show where it goes.
    const bool road_moves = ed_->dragging() && (sel.kind == Ref::Corner || sel.kind == Ref::Start);
    if (road_moves || (shown_ && shown_->version != ed_->version()))
        for (const double side : {1.0, -1.0}) {
            std::vector<SDL_FPoint> p;
            for (std::size_t i = 0; i < road.c.size(); i += 2) {
                const double w = road.half[i] * side;
                p.push_back(place({road.c[i].x + road.nor[i].x * w, road.c[i].y + road.nor[i].y * w}, 0));
            }
            line(p, u * .9f, {255, 210, 31, 200}, true);
        }

    // Where the game will put the lap board.
    if (show_marks_ && shown_ && shown_->ok && !ed_->dragging()) {
        const SDL_FPoint a = to_window(shown_->built->board_x, shown_->built->board_y), b = to_window(shown_->built->board_x + 71, shown_->built->board_y + 46);
        SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(r_, 10, 13, 38, 120);
        const SDL_FRect q{a.x, a.y, b.x - a.x, b.y - a.y};
        SDL_RenderFillRect(r_, &q);
        line({{a.x, a.y}, {b.x, a.y}, {b.x, b.y}, {a.x, b.y}}, u * .5f, {167, 172, 211, 160}, true);
        ui_.tag((a.x + b.x) / 2, (a.y + b.y) / 2 + 11 * u / 2, "Lap board", {167, 172, 211, 255}, map_);
    }

    const bool hand = piece_ == Piece::Move;
    if (show_marks_ && hand) {
        std::vector<SDL_FPoint> p;
        for (const Point& c : ed_->track().path) p.push_back(place(c, height(c)));
        line(p, u * .5f, {244, 241, 234, 90}, true);
    }

    // What the selected one covers.
    if (sel.kind == Ref::Thing) {
        const track::Object& o = ed_->track().objects[std::size_t(sel.index)];
        ring(o.at, o.radius, 0, kGold);
    } else if (sel.kind == Ref::Along && !road.c.empty()) {
        const track::Feature& q = ed_->track().features[std::size_t(sel.index)];
        const bool bump = q.kind == track::Feature::Bump;
        std::vector<SDL_FPoint> a, b;
        for (double s = bump ? q.from - q.to : q.from; s <= (bump ? q.from + q.to : q.to); s += road.ds) {
            const std::size_t i = std::size_t(std::max(0.0, s / road.ds)) % road.c.size();
            for (const double side : {1.0, -1.0}) {
                const double w = (road.half[i] - .4) * side;
                const Point c{road.c[i].x + road.nor[i].x * w, road.c[i].y + road.nor[i].y * w};
                (side > 0 ? a : b).push_back(place(c, height(c)));
            }
        }
        a.insert(a.end(), b.rbegin(), b.rend());
        line(a, u * .9f, kGold, true);
    }

    SDL_FPoint sel_at{}, hover_at{};
    for (const track::Handle& h : ed_->handles(f)) {
        const SDL_FPoint p = to_window(h.sx, h.sy);
        const bool on = h.ref == sel, over = h.ref == hover;
        if (on) sel_at = p;
        if (over) hover_at = p;
        const bool of_road = h.ref.kind == Ref::Corner || h.ref.kind == Ref::Middle || h.ref.kind == Ref::Start;
        if (!on && !over && (!show_marks_ || (!hand && of_road))) continue;
        const SDL_Color fill = on || over ? kGold
                             : h.ref.kind == Ref::Corner ? kChalk
                             : h.ref.kind == Ref::Along  ? kKerb
                             : h.ref.kind == Ref::Start  ? SDL_Color{70, 190, 90, 255} : kSky;
        if (h.ref.kind == Ref::Middle) {  // a small plus: pull the road out from here
            if (road_moves) continue;
            const float r = u * (over ? 3.4f : 2.0f);
            disc(p, r * 1.5f, {0, 0, 0, Uint8(over ? 230 : 110)});
            const SDL_Color c = over ? kGold : SDL_Color{244, 241, 234, 190};
            line({{p.x - r, p.y}, {p.x + r, p.y}}, u * .9f, c, false);
            line({{p.x, p.y - r}, {p.x, p.y + r}}, u * .9f, c, false);
            continue;
        }
        mark(p, u * (on || over ? 3.4f : 2.4f), fill);
        if (h.ref.kind == Ref::Start) {  // which way the race goes
            const float way = !road.tan.empty() && road.tan[0].x < 0 ? -1.0f : 1.0f;
            line({{p.x + way * 5 * u, p.y}, {p.x + way * 13 * u, p.y}}, u * 1.2f, fill, false);
            line({{p.x + way * 10 * u, p.y - 3 * u}, {p.x + way * 13 * u, p.y}, {p.x + way * 10 * u, p.y + 3 * u}}, u * 1.2f, fill, false);
        }
    }

    // The place that keeps it from being raced.
    if (shown_ && !shown_->ok && shown_->has_where && !ed_->dragging()) {
        const double t = double(SDL_GetTicks() % 1000) / 1000;
        ring(shown_->where, 1.5 + t * 1.8, 0, {224, 36, 42, Uint8(255 - t * 200)});
        ring(shown_->where, 1.2, 0, {255, 255, 255, 255});
    }

    // Words: what is held or under the pointer, and the piece about to be put down.
    if (ed_->dragging() || hover) {
        const SDL_FPoint p = hover ? hover_at : sel_at;
        ui_.tag(p.x, p.y - 6 * u, ed_->name_of(hover ? hover : sel), kGold, map_);
    } else if (!hand && placed_ && on_map(at_)) {
        static constexpr double kSize[int(Piece::Count)] = {0, 0, 0, 0, 0, 0, 1.6, 2, 2, 2, 7, 0};
        if (const double r = kSize[int(piece_)]; r > 0) ring(world_at(at_), r, 0, {255, 210, 31, 170});
        ui_.tag(at_.x, at_.y - 8 * u, std::string("Put ") + piece_name(piece_), kChalk, map_);
    }
    if (pad_ && placed_) {
        const float r = 7 * u;
        for (const auto& [w, c] : {std::pair{2.4f, kBlack}, std::pair{1.0f, kChalk}}) {
            for (const float s : {-1.0f, 1.0f}) {
                line({{at_.x + s * r * .35f, at_.y}, {at_.x + s * r, at_.y}}, u * w, c, false);
                line({{at_.x, at_.y + s * r * .35f}, {at_.x, at_.y + s * r}}, u * w, c, false);
            }
        }
    }
}

void TrackBuilder::draw(const Input::ButtonSymbols& b, SDL_GamepadType pad, const std::string& corner) {
    refresh();
    const track::TrackDesc& t = ed_->track();
    const int w = shown_->built->screen_w;
    map_ = ui_.editor_back(float(w) / 240);

    if (fresh_ || !small_) {
        fresh_ = false;
        if (!small_ || tex_w_ != w) {
            if (small_) SDL_DestroyTexture(small_);
            if (large_) SDL_DestroyTexture(large_);
            small_ = SDL_CreateTexture(r_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, w, 240);
            large_ = SDL_CreateTexture(r_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_TARGET, w * kSharp, 240 * kSharp);
            if (small_) SDL_SetTextureScaleMode(small_, SDL_SCALEMODE_NEAREST);
            if (large_) SDL_SetTextureScaleMode(large_, SDL_SCALEMODE_LINEAR);
            tex_w_ = w;
        }
        if (small_) SDL_UpdateTexture(small_, nullptr, shown_->built->picture.data(), w * 4);
        if (small_ && large_) {
            SDL_Texture* old = SDL_GetRenderTarget(r_);
            SDL_SetRenderTarget(r_, large_);
            SDL_RenderTexture(r_, small_, nullptr, nullptr);
            SDL_SetRenderTarget(r_, old);
        }
    }
    if (SDL_Texture* tex = large_ ? large_ : small_) SDL_RenderTexture(r_, tex, nullptr, &map_);

    const SDL_Rect clip{int(map_.x), int(map_.y), int(std::ceil(map_.w)), int(std::ceil(map_.h))};
    SDL_SetRenderClipRect(r_, &clip);
    SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_BLEND);
    marks();
    SDL_SetRenderClipRect(r_, nullptr);

    EditorView v;
    v.name = t.name;
    v.changed = ed_->changed() || file.empty();
    for (int i = 0; i < int(Piece::Count); ++i) v.pieces.push_back(piece_name(Piece(i)));
    v.piece = int(piece_);
    const Ref sel = ed_->selected();
    v.heading = sel && sel.kind != Ref::Start ? ed_->name_of(sel) : "The track";
    const auto settings = ed_->settings();
    row_ = std::clamp(row_, 0, std::max(0, int(settings.size()) - 1));
    for (std::size_t i = 0; i < settings.size(); ++i) {
        const bool typing = int(i) == typing_;
        v.rows.push_back({settings[i].label, typing ? words_ : settings[i].value, settings[i].words, typing});
    }
    v.row = pad_ || !sel ? row_ : -1;
    v.can_undo = ed_->can_undo();
    v.can_redo = ed_->can_redo();
    v.ready = shown_->ok;
    v.state = "Lap " + std::to_string(int(std::lround(ed_->road().length)));
    v.line = note_;
    v.line_bad = note_bad_;
    if (SDL_GetTicks() - note_ms_ > 5000 || note_.empty() || note_ == piece_help(piece_)) {
        v.line = piece_help(piece_);
        v.line_bad = false;
        if (!shown_->ok) v.line = shown_->problem, v.line_bad = true;
    }
    v.corner = corner;
    if (!pad_ && placed_) v.pointer = at_;

    const bool mouse = b.keyboard && !pad_;
    auto p = [&](const char* name) { return pad_symbol(name, pad); };
    auto k = [](SDL_Scancode c) { return key_symbol(c); };
    if (typing_ >= 0) {
        if (mouse) v.legend = {{"", "Type"}, {k(SDL_SCANCODE_RETURN), "Keep"}, {k(SDL_SCANCODE_ESCAPE), "Leave it"}};
        else v.legend = {{b.up_down, "Letter"}, {b.left_right, "Fewer or more"}, {b.confirm, "Keep"}, {b.back, "Leave it"}};
    } else if (mouse) {
        v.legend = {{"Drag", "Move"}, {"Right click", "Take away"}, {"Wheel", "Size"}, {k(SDL_SCANCODE_LSHIFT) + " Wheel", "Height"},
                    {k(SDL_SCANCODE_T), "Test drive"}, {k(SDL_SCANCODE_H), "Marks"}, {k(SDL_SCANCODE_ESCAPE), "Menu"}};
    } else {
        v.legend = {{b.stick, "Point"},
                    {b.confirm, ed_->dragging() ? "Put down" : piece_ != Piece::Move ? "Put" : "Take hold"},
                    {p("x"), "Take away"},
                    {p("leftshoulder") + p("rightshoulder"), "Piece"},
                    {b.arrows, "Settings"},
                    {p("lefttrigger") + p("righttrigger"), "Undo, redo"},
                    {p("y"), "Test drive"},
                    {b.menu, "Menu"}};
    }
    hits_ = ui_.editor(v);
    if (pad_) SDL_HideCursor();
    else SDL_ShowCursor();
}

} // namespace offroad
