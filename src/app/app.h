#pragma once
#include <array>
#include <SDL3/SDL.h>

#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "app/achievements.h"
#include "audio/post.h"
#include "core/args.h"
#include "core/config.h"
#include "core/rewind.h"
#include "core/romset.h"
#include "core/sim_clock.h"
#include "input/input.h"
#include "machine/machine.h"
#include "machine/leland/offroad_ram.h"
#include "present/presenter.h"
#include "recomp/runtime.h"
#include "recomp/tcc.h"
#include "ui/overlay.h"

namespace offroad::leland { class OffroadMachine; }

namespace offroad {

class App {
public:
    App();
    ~App();
    int run(int argc, char** argv);

private:
    bool init_video();
    void init_audio();
    void open_audio_output();  // the chosen output device, or the default if it is gone
    void pump_audio();
    void load_romset_from(const std::filesystem::path& p);
    void open_romset_dialog();
    void handle(Action a);
    void tick();
    void render();
    void save();

    // Recompiled code: built on a background thread, switched to between frames.
    void start_recompile();
    void poll_recompile();
    void stop_recompile();
    void save_codemap();

    // What the game is doing, read from its RAM after each real frame: rumble, achievement
    // events and rich presence.
    void watch_game();
    void on_game_event(const leland::GameEvent& e);

    // Pause menu, Options and the title-screen buttons.
    enum class Page { Closed, Pause, Options, Display, Sound, Controls, Players, Gameplay, HowTo, Keys, Buttons };
    enum class Item { Resume, SaveState, LoadState, Options, ControllerTest, Exit,
                      ToDisplay, ToSound, ToControls, ToPlayers, ToGameplay, ToHowTo, Info, Hints,
                      View, Scale, Scanlines, Blend, Filter, Crt, Brightness, Contrast, Saturation, UiScale,
                      Border, FrameLimit, SoundChar, Stereo, Latency, Gamma, ColourBlind, AudioOut,
                      Vsync, Fullscreen, Speed, Volume, PauseUnfocused,
                      Rewind, RunAhead, Steering, SteerSens, SteerInvert, Rumble, Seat1, Seat2, Seat3,
                      GameVersion, Hud, Recompile, MouseSteer, ToKeys, ToButtons,
                      BindLeft, BindRight, BindGas, BindNitro, BindCoin, BindRewind, BindView, ResetBinds, Back };
    void open_menu(Page p, bool from_title = false);
    void close_menu();
    std::vector<std::pair<Item, MenuLine>> menu_items() const;
    void menu_move(int dir);
    void menu_activate(int dir);  // 0: confirm, -1/+1: left/right
    void menu_back();
    void set_recompile(bool on);
    std::filesystem::path slot_path(int slot) const;
    std::string slot_label(int slot) const;
    void save_slot(int slot);
    void load_slot(int slot);
    void show_toast(std::string msg);
    bool title_buttons_visible() const;
    void handle_mouse(const SDL_Event& e);

    // OFFROAD_UI_SCRIPT: timed UI steps for automated checks, "frame:step,frame:step,...".
    // Steps: menu back up down left right confirm quit, coin (held 10 game frames), nitro (6),
    // rewind=N (held for N displayed frames), click=X/Y, size=WxH (window size), key=NAME (a key press)
    // (render pixels), shot=FILE.bmp. Frames count displayed frames.
    void run_ui_script(std::vector<Action>& actions);
    void pace_frame(Uint64 frame_start);
    Uint64 next_frame_ns_ = 0;
    audio::Post post_;
    std::vector<float> stereo_buf_;
    bool ui_script_active() const { return !ui_script_.empty(); }
    void ui_script_shot();
    struct UiStep { long frame; std::string what; };
    std::vector<UiStep> ui_script_;
    long ui_frame_ = 0;
    std::string ui_shot_;
    int coin_frames_ = 0;
    int nitro_frames_ = 0;
    int rewind_ticks_ = 0;

    leland::GameWatcher watcher_;
    std::vector<leland::GameEvent> events_;
    std::array<Uint64, 3> last_knock_{};  // last wall or bump rumble, per player (SDL ticks)
    int race_track_ = -1;
    Achievements ach_;

    RewindBuffer rewind_{600};  // a snapshot every second frame: about 18 seconds
    std::vector<std::uint8_t> state_buf_, ahead_buf_;

    static void SDLCALL on_dialog(void* self, const char* const* files, int filter);

    Args args_;
    Settings settings_;
    std::filesystem::path data_dir_;
    std::filesystem::path game_dir_;  // the playing version's NVRAM, code map and states (rev 4: data_dir_)
    std::filesystem::path config_file_;

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_AudioStream* audio_ = nullptr;
    bool audio_ok_ = false;  // the audio subsystem started
    std::vector<float> audio_buf_;
    std::unique_ptr<Presenter> presenter_;
    std::unique_ptr<Overlay> overlay_;
    Input input_;
    SimClock clock_;

    Romset romset_;
    std::optional<RomsetReport> report_;
    std::unique_ptr<Machine> machine_;
    leland::OffroadMachine* offroad_ = nullptr;  // machine_, for the recompiler

    // The compiler outlives every runtime: compiled code belongs to its library.
    recomp::Compiler compiler_;
    bool compiler_tried_ = false;
    std::unique_ptr<recomp::Runtime> runtime_[2];
    std::unique_ptr<recomp::Runtime> pending_[2];
    std::thread recomp_thread_;
    std::atomic<bool> recomp_done_{false};
    std::string recomp_error_;
    std::string recomp_status_ = "interpreter";

    Page page_ = Page::Closed;
    bool options_from_title_ = false;
    int capture_bind_ = -1;  // the action waiting for a key or button (Bind), or -1
    bool mouse_captured_ = false;
    void update_mouse_capture();
    Page howto_from_ = Page::Options;  // where Back on How to Play returns (Closed: the title screen)
    Uint64 race_start_ns_ = 0;         // when the current race began, for the race hints
    std::string control_hint() const;
    int menu_sel_ = 0;
    int slot_ = 1;
    std::vector<SDL_FRect> menu_rects_, title_rects_;
    int title_hover_ = -1;
    std::string toast_;
    Uint64 toast_ns_ = 0;

    bool running_ = true;
    bool show_pads_ = false;
    Uint64 last_ns_ = 0;
    Uint64 view_toggled_ns_ = 0;
    Uint64 nvram_saved_ns_ = 0;

    // stats
    Uint64 stats_start_ns_ = 0;
    int stats_display_frames_ = 0, stats_sim_frames_ = 0;
    double display_fps_ = 0, sim_fps_ = 0;

    // file dialog result arrives on another thread
    std::mutex dialog_mutex_;
    std::optional<std::string> dialog_result_;
    bool dialog_open_ = false;
};

} // namespace offroad
