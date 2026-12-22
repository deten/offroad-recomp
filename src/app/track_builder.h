#pragma once
// The track builder: the screen where a custom track is made. The track is drawn as the game
// will show it, made again on a thread of its own with every change; over it, the marks to
// take hold of. Everything works with the mouse and the keyboard, and with a controller.
#include <SDL3/SDL.h>

#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "input/input.h"
#include "input/pad_pointer.h"
#include "track/track_edit.h"
#include "ui/overlay.h"

namespace offroad {

class TrackBuilder {
public:
    TrackBuilder(SDL_Window* w, SDL_Renderer* r, Overlay& o);
    ~TrackBuilder();
    // Its picture is gone with the graphics device: made again with this renderer (nullptr: none yet).
    void set_renderer(SDL_Renderer* r);
    TrackBuilder(const TrackBuilder&) = delete;
    TrackBuilder& operator=(const TrackBuilder&) = delete;

    // `file`: the track file it came from; empty for one that has none yet.
    void open(track::TrackDesc t, std::string file);
    track::Editor& editor() { return *ed_; }
    const track::Editor& editor() const { return *ed_; }
    std::string file;

    // What the player asked for that isn't done here.
    enum class Ask { None, Menu, Save, Drive };
    Ask take_ask();
    bool asking() const { return ask_ != Ask::None; }

    void handle_event(const SDL_Event& e);
    // Once a picture: the controllers' sticks and held buttons.
    void update(const std::vector<PadInfo>& pads);
    void draw(const Input::ButtonSymbols& b, SDL_GamepadType pad, const std::string& corner);
    // Leaving the screen for a while (a test drive, a menu): let go of everything.
    void rest();
    // Words along the kerb for a few seconds; bad: something that can't be done.
    void note(const std::string& s, bool bad = false);

    // The track as it stands, ready to race; null, with the reason, when it can't be.
    std::shared_ptr<const track::BuiltTrack> built(std::string* why);

private:
    struct Made {  // what the thread makes of one version of the track
        unsigned version = 0;
        std::shared_ptr<track::BuiltTrack> built;
        track::Field field;
        bool ok = false, has_where = false;
        std::string problem;
        track::Point where;
    };
    static std::shared_ptr<Made> make(const track::TrackDesc& t, unsigned version);
    void work();
    void refresh();  // hand the thread a changed track, take what it has made

    SDL_FPoint to_window(double sx, double sy) const;
    track::Point world_at(SDL_FPoint window) const;  // on level ground
    bool on_map(SDL_FPoint p) const;
    track::Ref under(SDL_FPoint p) const;
    const track::Field* heights() const { return shown_ ? &shown_->field : nullptr; }

    void press(bool hold);  // the left button or A; hold: let go when the button is
    void release();
    // A: a tap takes hold and another puts down; held, it puts down when it is let go.
    void press_a();
    void release_a();
    void undo_redo(bool redo);
    void point(const std::vector<PadInfo>& pads, double dt);  // the sticks
    void back(bool to_menu);  // the right button, B, Esc: let go, put the piece away, deselect
    void remove();
    void step_piece(int dir);
    void step_row(int dir);
    void step_value(int row, int dir);
    void start_typing(int row);
    void finish_typing(bool keep);
    void typed(const std::string& s);
    void press_key(int key);  // of the keyboard on the screen
    int pad_click(const SDL_GamepadButtonEvent& b);  // the button, with the trackpad pressed as A
    void follow();  // what is held, to where the pointer is
    void marks();
    void line(const std::vector<SDL_FPoint>& p, float width, SDL_Color c, bool closed);
    void disc(SDL_FPoint p, float r, SDL_Color c);
    void mark(SDL_FPoint p, float r, SDL_Color fill);
    void ring(track::Point at, double radius, double h, SDL_Color c);

    SDL_Window* window_;
    SDL_Renderer* r_;
    Overlay& ui_;
    std::unique_ptr<track::Editor> ed_;
    Ask ask_ = Ask::None;

    track::Piece piece_ = track::Piece::Move;
    SDL_FPoint at_{0, 0};      // the pointer, in window pixels: the mouse, or the controller's cross
    SDL_FPoint taken_at_{0, 0};
    bool pad_ = false;         // a controller was used last
    bool placed_ = false;      // the pointer has been somewhere
    bool holding_ = false;     // the button that took hold is still down
    bool a_down_ = false, a_new_ = false;  // A is down since it took hold; of a piece it put there
    Uint64 a_ms_ = 0;
    SDL_FPoint a_at_{0, 0};
    bool fine_ = false;        // the right stick is moving the selected one
    bool fine_wait_ = false;   // and has to be let go first
    bool settle_ = false;      // the left stick moved the pointer last: it may settle on a mark
    PadSlide slide_;           // a thumb on the right trackpad (of a Steam Controller or Deck)
    bool slid_ = false;        // and it moved the pointer last
    SDL_JoystickID slide_pad_ = 0;
    bool view_down_ = false, view_held_ = false;  // the View button: undo, and redo when held
    Uint64 view_ms_ = 0;
    bool show_marks_ = true;
    int row_ = 0;
    int typing_ = -1;          // the row being typed in
    bool keys_ = false;        // with the keyboard on the screen
    int key_ = 0;
    std::string words_;
    std::string note_;
    bool note_bad_ = false;
    Uint64 note_ms_ = 0;
    Uint64 last_ns_ = 0;
    int held_dir_ = 0, held_row_ = 0;  // the D-pad, held
    Uint64 repeat_ns_ = 0;
    std::vector<EditorHit> hits_;
    SDL_FRect map_{};

    std::shared_ptr<Made> shown_;
    SDL_Texture* small_ = nullptr;  // the picture, pixel for pixel
    SDL_Texture* large_ = nullptr;  // and four times as large, to draw it from
    int tex_w_ = 0;
    bool fresh_ = false;  // shown_ isn't in the textures yet

    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool quit_ = false, has_job_ = false;
    track::TrackDesc job_;
    unsigned job_version_ = 0, asked_version_ = 0;
    std::shared_ptr<Made> done_;
};

} // namespace offroad
