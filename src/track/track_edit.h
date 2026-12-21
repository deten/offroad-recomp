#pragma once
// Changing a custom track by hand: what can be taken hold of, moving it, its settings, new
// pieces, and undo. No drawing and no input: the track builder's screen
// (src/app/track_builder.cpp) does those.
#include <string>
#include <vector>

#include "track/custom_track.h"
#include "track/track_field.h"

namespace offroad::track {

// Something on the track that can be taken hold of.
struct Ref {
    enum Kind { None, Corner, Middle, Start, Along, Thing, Board } kind = None;
    // Corner: of the path. Middle: between that corner and the next (moving it makes a new
    // corner). Along: of the features. Thing: of the objects. Board: of the signs.
    int index = 0;
    bool operator==(const Ref&) const = default;
    explicit operator bool() const { return kind != None; }
};

// What can be put on a track. Move: nothing, the hand.
enum class Piece { Move, Bump, Dip, Raised, Whoops, Ford, Mound, Rocks, Crater, Pool, Hill, Sign, Count };
const char* piece_name(Piece p);
const char* piece_help(Piece p);

struct Handle {
    Ref ref;
    double sx = 0, sy = 0;  // on the picture
};

// One thing about what is selected (or, with nothing selected, about the track).
struct Setting {
    enum Id { Name, Screen, RoadWidth, Curves, Direction, CornerWidth, Size, Length, Height, Words } id = Name;
    std::string label, value;
    bool words = false;  // typed, not stepped
};

inline constexpr std::size_t kNameLetters = 12, kSignLetters = 10;

// A road to begin with.
TrackDesc starter_track(bool wide);

class Editor {
public:
    explicit Editor(TrackDesc t);

    const TrackDesc& track() const { return t_; }
    const Road& road() const { return road_; }
    // Goes up with every change: a picture made from an older one is out of date.
    unsigned version() const { return version_; }

    Ref selected() const { return sel_; }
    void select(Ref r);
    bool has(Ref r) const;
    std::string name_of(Ref r) const;  // "Corner 3", "Mound"
    Point place_of(Ref r) const;

    // Everything that can be taken hold of, where it shows on the picture. `f` gives the
    // heights (it may be a little out of date); nullptr: flat.
    std::vector<Handle> handles(const Field* f) const;
    // The one within `reach` pixels of a place on the picture, the nearest first, or a thing
    // whose ground is there. `pieces`: only what was put on the track, not the road itself.
    Ref pick(const Field* f, double sx, double sy, double reach, bool pieces) const;

    // Moving: take hold, move by so much since then (in cells), and let go or put it back.
    // Taking hold of a Middle makes it a corner. All of it is one step to undo.
    Ref grab(Ref r);
    void drag(Point by);
    void drop();
    void cancel();
    bool nudge(Point by);  // the selected one, a little
    bool dragging() const { return bool(held_); }

    // A new piece at a place, selected. None when a piece that goes on the road has no road
    // near.
    Ref add(Piece p, Point at);
    // As many pieces as a track file may hold.
    bool full() const { return t_.features.size() + t_.objects.size() + t_.signs.size() >= kMostPieces; }
    bool remove(Ref r);

    std::vector<Setting> settings() const;
    bool change(Setting::Id id, int dir);  // a step up or down; false at its end
    void set_words(Setting::Id id, const std::string& text);

    bool undo();
    bool redo();
    bool can_undo() const { return !undo_.empty(); }
    bool can_redo() const { return !redo_.empty(); }
    bool changed() const { return write(t_) != saved_; }  // since mark_saved
    void mark_saved() { saved_ = write(t_); }
    void mark_unsaved() { saved_.clear(); }

    // How far along the lap the road nearest to `p` is; of two lanes as near, the one
    // nearer to `hint` along the lap (-1: none). `away`: how far it is from the road's middle.
    double along(Point p, double hint, double* away = nullptr) const;

private:
    struct State { TrackDesc t; Ref sel; };
    struct Anchor { Point at; double along; };  // a feature's middle, on the map and along the lap
    void begin(const std::string& step);  // a step to undo; one like the last goes on with it
    void touched() { ++version_; }
    void set_road() { road_ = make_road(t_); }
    std::vector<Anchor> anchors() const;
    // After the road changed: the features back to where they were on the map. `shift`: how
    // far along the old lap the start line moved; `flip`: the lap goes the other way.
    void refit(const std::vector<Anchor>& a, double old_length, double shift, bool flip);
    void place_feature(Feature& f, double middle) const;
    // The nearest road to `p` where a start line can be: on a straight across the screen.
    bool start_near(Point p, Point& out) const;
    void keep_start();

    TrackDesc t_;
    Road road_;
    unsigned version_ = 1;
    Ref sel_, held_;
    State before_;  // as it was when taken hold of
    Road road_before_;
    Point held_at_;
    bool moved_ = false, made_ = false;
    std::vector<State> undo_, redo_;
    std::string last_step_, saved_;
};

} // namespace offroad::track
