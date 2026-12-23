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
#include "app/track_builder.h"
#include "core/sim_clock.h"
#include "input/input.h"
#include "input/touch_controls.h"
#include "machine/machine.h"
#include "core/best_times.h"
#include "core/ghost.h"
#include "core/hd_art.h"
#include "machine/leland/offroad_ram.h"
#include "machine/nes/nes_ram.h"
#include "machine/snes/snes_ram.h"
#include "core/mods.h"
#include "net/netplay.h"
#include "present/presenter.h"
#include "recomp/runtime.h"
#include "track/custom_track.h"
#include "recomp/m6502_runtime.h"
#include "recomp/w65816_runtime.h"
#include "recomp/tcc.h"
#include "ui/overlay.h"

namespace offroad::leland { class OffroadMachine; }
namespace offroad::snes { class SnesMachine; }
namespace offroad::nes { class NesMachine; }

namespace offroad {

class App {
public:
    App();
    ~App();
    int run(int argc, char** argv);

private:
    bool init_video();
    // Android may end an app in the background without another word: what is to be kept is
    // saved as it goes there.
    static bool SDLCALL on_app_event(void* self, SDL_Event* e);
    void save_everything();
    // The controls on a touch screen: Android, or OFFROAD_TOUCH=1 to try them with a mouse.
    TouchControls touch_;
    bool touch_enabled_ = false;
    void configure_input();  // the settings, to the controllers and the screen
    void touch_event(const SDL_Event& e);  // the screen or a controller: whichever was used last
    void update_touch();
    void init_audio();
    void open_audio_output();  // the chosen output device, or the default if it is gone
    void audio_devices_changed(const SDL_Event& e);
    void graphics_reset(bool lost);
    void shader_failed(const std::string& why);
    SDL_AudioDeviceID audio_chosen_ = 0;  // the chosen output, while the sound goes there
    void pump_audio();
    bool load_romset_from(const std::filesystem::path& p);
    // The SNES version: a cartridge dump (.sfc, .smc, or a zip holding one).
    bool load_snes_from(const std::filesystem::path& p);
    // The NES version: a cartridge dump (.nes, or a zip holding one).
    bool load_nes_from(const std::filesystem::path& p);
    // A file chosen or dropped: a console's dump or the arcade romset, whichever it is. The
    // version it holds is the one played next.
    void open_file(const std::filesystem::path& p);
    void open_romset_dialog();

    // Arcade, SNES and NES: all stay loaded, so switching between them is instant. Each
    // keeps its own save states and saves; settings are shared.
    enum class Edition { Arcade, Snes, Nes };
    static constexpr Edition kEditions[] = {Edition::Arcade, Edition::Snes, Edition::Nes};
    static const char* edition_name(Edition e);  // "Arcade", "SNES", "NES"
    Machine* edition_machine(Edition e) const;   // null until its file is there
    void set_edition(Edition e);
    void switch_edition(Edition e);      // as the player asks for it: with a word on screen, not online
    void next_edition(int dir);          // the next version that is loaded, or ask for a file
    void add_edition();                  // ask for the file of a version that isn't loaded
    std::string missing_editions() const;  // "SNES", "SNES or NES", ""
    std::string edition_label() const;   // for the menu: "Arcade", "SNES - add another to switch"...
    bool snes_playing() const;
    bool nes_playing() const;
    // A home console's version, steered with a D-pad and started with Start.
    bool console_playing() const { return snes_playing() || nes_playing(); }
    leland::OffroadMachine* arcade_playing() const;  // the arcade machine when it is the one playing
    bool attract_mode() const;           // the playing version's title and demo screens
    double effective_speed() const;      // the Game Speed setting for the playing machine's frame rate
    void handle(Action a);
    void tick();
    void render();
    void save();
    bool save_failed_ = false;  // said once
    bool in_game() const { return machine_ && !attract_mode(); }  // there is a game to lose
    // Loading files, mods and versions is for when nothing else holds the game: says so if not.
    bool game_is_held();
    void back_to_title();  // the playing version, from a reset into its attract mode

    // Recompiled code: built on a background thread, switched to between frames.
    void start_recompile();
    void recompile_playing();
    void poll_recompile();
    void finish_recompile();
    void stop_recompile(std::optional<Edition> loading = std::nullopt);
    void save_codemap();
    // Each cartridge release keeps its own: "snes-usa", "nes-europe".
    std::string snes_folder() const;
    std::string nes_folder() const;
    // The playing cartridge's release, as the corner of the menu shows it: "Super Off Road (Europe)".
    std::string cartridge_label() const;
    // The playing game's times and winnings count on the leaderboards: the arcade's, and those
    // of the USA cartridges.
    bool ranked() const;
    // Where the arcade version loaded keeps what the port reads; nullptr when not known.
    const leland::RamMap* arcade_map() const;
    // The cartridges Options > Gameplay can change to, the one playing first.
    struct Release {
        std::filesystem::path file;
        std::string region;  // "Europe"
    };
    std::vector<Release> releases_;
    void find_releases();
    // The SNES version's folder for saves and its code map: its own with mods on.
    std::filesystem::path snes_dir() const {
        return snes_mods_hash_ ? data_dir_ / "modded" / mod_folder_name(snes_folder().c_str(), snes_mods_hash_)
                               : data_dir_ / "versions" / snes_folder();
    }

    // Mods ({data}/mods): patches applied to the loaded game. A modded game keeps its saves,
    // code map and states in {data}/modded/<version>-<hash>, apart from the original's.
    std::vector<ModInfo> mods_found_;
    std::uint32_t arcade_mods_hash_ = 0, snes_mods_hash_ = 0, nes_mods_hash_ = 0;
    std::uint32_t edition_mods() const {  // the playing version's
        return edition_ == Edition::Snes ? snes_mods_hash_ : edition_ == Edition::Nes ? nes_mods_hash_ : arcade_mods_hash_;
    }
    std::filesystem::path mods_dir() const { return data_dir_ / "mods"; }
    static std::string mod_folder_name(const char* version, std::uint32_t hash);
    std::vector<ModInfo> enabled_mods() const;
    void log_mods(const char* what, const ModResult& r);
    // Add Mods: mods found on USB sticks, SD cards and in Downloads, to copy in. In Steam's
    // big-screen modes there is no file manager to open the mods folder with.
    std::vector<ModSource> mod_sources_;
    bool big_screen_ = false;  // Steam's Gaming Mode / Big Picture, or RecompLauncher's
    void rescan_mods();        // unpack zips dropped in the mods folder, then list the mods
    void toggle_mod(int index);
    std::vector<std::string> mod_errors_;  // from the last load, shown on the Mods page
    void drop_snes_runtime();
    void drop_nes_runtime();
    std::filesystem::path nes_dir() const {
        return nes_mods_hash_ ? data_dir_ / "modded" / mod_folder_name(nes_folder().c_str(), nes_mods_hash_)
                              : data_dir_ / "versions" / nes_folder();
    }

    // What the game is doing, read from its RAM after each real frame: rumble, achievement
    // events and rich presence.
    void watch_game();
    void on_game_event(const GameEvent& e);
    void log_race_result() const;
    bool result_logged_ = false;  // this race's, once however many players it has
    void resync_watchers() { watcher_.resync(); snes_watcher_.resync(); nes_watcher_.resync(); }

    // Pause menu, Options and the title-screen buttons.
    enum class Page { Closed, Pause, Options, Display, Sound, Controls, Players, Gameplay, HowTo, Keys, Buttons, Online, Mods, Ra, AddMods, TimeTrial, TrialDone, BestTimes, HdArt, HdOffer, Builder, BuildMenu, WheelSetup };
    enum class Item { Resume, ToMain, SaveState, LoadState, Options, ControllerTest, Exit,
                      ToDisplay, ToSound, ToControls, ToPlayers, ToGameplay, ToHowTo, Info, Hints,
                      View, Scale, Scanlines, Blend, Filter, Crt, Brightness, Contrast, Saturation, UiScale,
                      Border, FrameLimit, SoundChar, Stereo, Latency, Gamma, ColourBlind, AudioOut,
                      Vsync, Fullscreen, Speed, Volume, MusicVolume, EffectsVolume, PauseUnfocused,
                      Rewind, RunAhead, Steering, SteerSens, SteerInvert, Rumble, Seat1, Seat2, Seat3, Seat4,
                      GameVersion, Hud, Recompile, ToKeys, ToButtons, Edition, HdPack, DumpTiles, ShaderFolder, ShaderPreset, ToRa, RaEnable, RaUser, RaPassword, RaSignIn, RaSignOut,
                      ToOnline, NetHost, NetAddress, NetJoin, NetDelay, NetCode, NetInvite, NetLeave,
                      ToMods, Mod, OpenModsFolder, AddMods, AddModSource, RescanSources,
                      BindLeft, BindRight, BindGas, BindNitro, BindCoin, BindRewind, BindView, ResetBinds,
                      TrialTrack, TrialDirection, TrialGhost, TrialStart, ToBestTimes, TrialAgain, TrialNewTrack, TrialQuit,
                      ToHdArt, HdArtGet, HdArtLater, HdArtStop, HdArtUse, HdArtRemove,
                      BuildNew, BuildNewWide, BuildOpen, BuildDrive, BuildSave, BuildCopy, BuildDelete, BuildSaveLeave, BuildLeave, DriveEnd,
                      ToWheel, WheelAll, WheelSteer, WheelGas, WheelNitro, WheelCoin, WheelRewind, WheelView, WheelConfirm, WheelBack, WheelMenu,
                      WheelLock, WheelFeel, WheelForce, WheelPlayer, WheelReset, Back };
    // What can't be undone is asked for twice: the line says so after the first press.
    struct Sure { Item item; int row; };
    std::optional<Sure> sure_;
    bool sure(Item it);         // was this the second press?
    bool asked(Item it) const { return sure_ && sure_->item == it; }
    void select(Item it);       // the page's line for it, if there is one
    // Options > Gameplay: the revision or cartridge looked at, not started yet.
    std::string version_choice_;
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
    // The launch screen ("Pit Board"): in attract mode the game plays its title and demo in a
    // TV beside the main menu (Play, Online Play, How to Play, Options, Mods, the other
    // version, Exit), and the pages the menu opens keep that layout. After a minute untouched
    // it rests: the demo fills the screen until a press.
    bool launch_screen() const;     // attract mode, no menu, offline
    bool launch_visible() const;    // ... and not resting: the menu is shown
    bool board() const;             // the main menu or a page it opened is on screen
    enum class Launch { Play, TimeTrial, Builder, Online, HowTo, Options, Mods, ToArcade, ToSnes, ToNes, AddVersion, Exit };
    std::vector<Launch> launch_ids() const;  // the main menu's lines, in order
    void launch_press(int i);
    std::vector<MenuLine> launch_lines() const;

    // Time Trial (the arcade's rev 4, and the SNES): a new game's first race on a chosen
    // track, the player alone in a new player's stock truck, timed by the game's own race
    // clock. Starting runs the game unseen from a reset (joining, a name or the entry
    // screens, the SNES Speed Shop left) until the race loads, parks the computer trucks and
    // keeps a state of the start line for Race Again. The arcade's own player and track
    // records are set aside meanwhile. The finish opens the results; the five best times on
    // each track go in best-times.txt in each version's folder. A time is the arcade's
    // ticks (33 a second) or the SNES's milliseconds; a track is the layout, plus 8 (arcade)
    // or 16 (SNES) the other way round.
    enum class TrialStage { Off, Loading, Racing, Done };
    TrialStage trial_ = TrialStage::Off;
    int trial_layout_ = 4;  // the Time Trial page's choice: Fandango
    bool trial_reverse_ = false;
    int trial_frames_ = 0;   // frames run while loading
    int trial_ticks_ = 0;    // the finished run's time
    int trial_place_ = -1;   // its place among the best times; -1 when not among them
    std::vector<std::uint8_t> trial_start_;
    BestTimes best_times_;
    int trial_layouts() const;     // 8 on the arcade, 16 on the SNES
    bool trial_has_reverse() const;  // the chosen layout runs the other way (not the SNES Boulder Hill)
    int trial_track() const {
        if (drive_) return kDriveTrack;
        if (const CustomTrack* c = trial_custom()) return c->key;
        return trial_layout_ + (trial_reverse_ && trial_has_reverse() ? trial_layouts() : 0);
    }
    // Tracks of the player's own, after the eight on the arcade's Time Trial page (revision
    // 4): the samples, then the .track files in the tracks folder. Each is known by a
    // number from 1000 up for its best times and ghost, made from its text, so a changed
    // track starts a new list.
    struct CustomTrack {
        std::string file;  // empty for a sample
        track::TrackDesc desc;
        int key = 0;
        std::shared_ptr<const track::BuiltTrack> built;
    };
    std::vector<CustomTrack> custom_tracks_;
    std::filesystem::path tracks_dir() const { return data_dir_ / "tracks"; }
    void scan_custom_tracks();

    // The track builder (arcade revision 4), opened from the main menu on a new track, one of
    // the player's own or a copy of a sample. The game waits behind it. A test drive is a Time
    // Trial on the track as it stands, saved or not: it keeps no best times and no ghost, and
    // ends back in the builder.
    static constexpr int kDriveTrack = 999;  // its number among the Time Trial's tracks
    std::unique_ptr<TrackBuilder> builder_;
    bool drive_ = false;
    bool building() const { return builder_ && trial_ == TrialStage::Off; }
    bool builder_available() const { return edition_ == Edition::Arcade && !net_ && offroad_ && romset_.version == GameVersion::Rev4; }
    std::vector<int> builder_rows() const;  // custom_tracks_ as the builder's page lists them: the player's own first
    void open_builder(track::TrackDesc t, std::string file);
    void leave_builder();
    bool save_track(bool as_new);
    void start_drive();
    void builder_asks();
    int trial_choices() const;  // the eight, plus the custom tracks where they can be raced
    const CustomTrack* trial_custom() const;  // the chosen one, if it is a custom track
    const CustomTrack* custom_by_key(int key) const;
    std::string trial_layout_name(int layout) const;
    std::string trial_track_name(int track) const;
    std::string trial_time_text(int time) const;
    // The track's Time Trial leaderboard (docs/achievements.md): 100 + the track on the
    // arcade, 200 + the track on the SNES.
    int trial_board(int track) const { return (edition_ == Edition::Nes ? 300 : edition_ == Edition::Snes ? 200 : 100) + track; }
    bool trial_available() const;
    std::filesystem::path best_times_path() const { return game_dir_ / "best-times.txt"; }
    void start_trial(std::shared_ptr<const track::BuiltTrack> drive = nullptr);
    void restart_trial();
    void end_trial(Page then);
    void reset_playing();
    void drop_trial();  // before the version, the romset or the mods change, or going online
    void trial_loading();
    void trial_check_finish();
    // The ghost (9d): each real frame of a run adds the player's truck to ghost_rec_; a new
    // best time saves it as the track's ghost, in ghosts/ beside best-times.txt. While a run
    // is on, the ghost's frame of the same number since the start line is drawn faintly
    // over the game.
    Ghost ghost_;
    GhostRecorder ghost_rec_;
    int trial_run_frame_ = 0;  // real frames since the start line
    std::vector<SDL_Texture*> ghost_tex_;  // per look of ghost_, made when first drawn
    std::filesystem::path ghost_path(int track) const {
        return game_dir_ / "ghosts" / ("track-" + std::to_string(track) + ".ghost");
    }
    void trial_record_frame();
    void start_ghost_recording();
    void load_ghost();
    void drop_ghost();
    void draw_ghost();
    BoardView board_view(const std::vector<std::pair<Item, MenuLine>>& items) const;
    std::string item_help(Item it, int mod_index) const;
    float item_level(Item it) const;
    void handle_mouse(const SDL_Event& e);


    // OFFROAD_TRIAL_RIVAL=1: Time Trial leaves Ironman's truck racing (the arcade) or gives
    // the player's truck to the computer (the SNES), so a scripted check reaches the finish
    // and the results without anyone driving.
    // OFFROAD_UI_SCRIPT: timed UI steps for automated checks, "frame:step,frame:step,...".
    // Steps: menu back up down left right confirm quit, coin (held 10 game frames), nitro (6),
    // rewind=N (held for N displayed frames), click=X/Y (render pixels), size=WxH (window size),
    // key=NAME (a key press), text=TEXT (typed text, no commas), shot=FILE.bmp. Frames count
    // displayed frames. For the track builder: move=X/Y, down=X/Y, up=X/Y (the left button),
    // rclick=X/Y, wheel=N, and with pad=: button=NAME (as SDL names them), stick=X/Y (-100 to 100).
    void run_ui_script(std::vector<Action>& actions);
    void pace_frame(Uint64 frame_start);
    Uint64 next_frame_ns_ = 0;
    audio::Post post_;
    std::vector<float> stereo_buf_;
    bool ui_script_active() const { return !ui_script_.empty(); }
    void ui_script_shot();
    void script_pad(const std::string& kind);
    void script_wheel(const std::string& kind);
    SDL_JoystickID script_base_ = 0, script_pedals_ = 0;
    struct UiStep { long frame; std::string what; bool game = false; };  // game: by the machine's frame
    std::vector<UiStep> ui_script_;
    long ui_frame_ = 0;
    std::string ui_shot_;
    SDL_JoystickID script_pad_ = 0;
    static constexpr SDL_MouseID kScriptMouse = 777;  // tells scripted mouse events from the desk's
    int script_button_ = -1;  // the pretend controller's button being pressed
    long script_button_until_ = 0;
    std::string ui_text_;  // the text of a scripted text=... step, kept until SDL reads it
    int coin_frames_ = 0;
    // Play on the title screen: a coin (the SNES's Start) once a second until a game begins,
    // as the SNES ignores Start while its opening credits run. At most 30 seconds.
    int play_frames_ = 0;
    int nitro_frames_ = 0;
    int rewind_ticks_ = 0;

    leland::GameWatcher watcher_;
    // Up/Down on the arcade's menus: a cursor being walked to a place, one step a read.
    struct MenuSeek {
        bool active = false;
        leland::MenuJump jump;
        int sent_at = -1;  // the cursor when the last step was sent, until it moves
        int frames = 0;    // since then
    };
    MenuSeek menu_seek_[3];
    // seat: only that seat, steered by the first player's controls (online play); -1 all.
    // presses: false only goes on with walks already under way, reading no controls.
    void menu_vertical(MachineInputs& in, int seat = -1, bool presses = true);
    // The NES version's choice of players takes only Start: gas, nitro and Enter, which pick
    // everywhere else, press it there. One held since before the choice came up doesn't, and
    // the press that chose doesn't go on to type a letter on the next screen.
    void pick_players(MachineInputs& in);
    std::array<bool, kMaxPlayers> pick_ready_{};  // let go since the choice came up
    std::array<bool, kMaxPlayers> pick_spent_{};  // held since the choice: the game doesn't see it

    // Online play (rollback netplay, src/net). While a session is up the game can't pause,
    // rewind, run ahead, load states or change speed or version.
    std::unique_ptr<net::UdpLink> net_link_;
    std::string net_invite_;            // a friend's code, as the host types it
    std::uint64_t net_ticket_ = 0;      // the seat had last as a guest, to get it back
    std::string net_ticket_address_;    // and where
    std::size_t net_rows_ = 0;          // the Online page's lines, which come and go:
    Item net_item_ = Item::Back;        // the one chosen stays chosen
    std::unique_ptr<net::Session> net_;
    bool net_host_ = false;
    std::uint64_t net_running_ns_ = 0;  // when the session started running
    std::uint64_t net_started_ns_ = 0;  // when it was opened
    net::SessionState net_seen_ = net::SessionState::Connecting;
    unsigned net_present_ = 0;  // the seats with players, as last shown
    int net_late_ = -1;         // the seat the game stands waiting for, as last shown
    std::vector<std::uint8_t> net_resume_;  // a guest's own game from before it joined
    bool editing_address_ = false;          // typing into a text line: typing_into_ says which
    std::string* typing_into_ = nullptr;     // the join address, or a RetroAchievements sign-in field
    bool typing_secret_ = false;             // a password: not saved, shown as *
    Page typing_page_ = Page::Closed;        // the page it is on: leaving that ends it
    // The keyboard on the screen, for typing with a controller.
    bool typing_keys_ = false;
    int typing_key_ = 0;
    TextKeys typing_layer_ = TextKeys::Small;
    std::vector<SDL_FRect> typing_rects_;
    SDL_FPoint typing_pointer_{-1, -1};
    void stop_typing();
    // How to finish, beside what is typed with the keys; the keyboard on the screen has its own.
    std::string typing_end() const { return typing_keys_ ? "" : " (" + key_symbol(SDL_SCANCODE_RETURN) + " done)"; }
    void type_letter(char c);
    void press_text_key(int key);
    bool typing_action(Action a);
    // RetroAchievements sign-in, as typed; the password is cleared once it's sent.
    std::string ra_user_, ra_password_;
    std::string ra_loaded_sha1_;  // the dump RetroAchievements was given
    void start_typing(std::string* into, bool secret);
    void show_ra_notices();
    std::uint32_t net_game_id() const;
    void net_start(bool host, int port = 0);
    void net_update(std::uint64_t now_ns);
    std::string net_status() const;
    std::string net_player_line(int seat) const;
    static std::string net_seats_text(unsigned seats);
    bool online() const { return net_ != nullptr; }
    void handle_address_typing(const SDL_Event& e);
    snes::Watcher snes_watcher_;
    nes::Watcher nes_watcher_;
    std::vector<GameEvent> events_;
    std::array<Uint64, kMaxPlayers> last_knock_{};  // last wall or bump rumble, per player (SDL ticks)
    std::string race_track_;  // the track of the race on, or last run; empty when unknown
    bool race_reverse_ = false;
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
    // HD tile packs: the one loaded (settings_.hd_pack names it) and the tile dump.
    HdPack hd_pack_;
    HdScenes hd_scenes_;     // ...and its HD scenes, if it has any
    std::string hd_loaded_;   // the folder hd_pack_ holds ("" none)
    std::string hd_error_;    // why settings_.hd_pack didn't load
    std::unique_ptr<TileDumper> dumper_;
    std::filesystem::path hd_packs_dir() const { return data_dir_ / "hd-packs"; }
    std::vector<std::string> hd_pack_names() const;
    void apply_hd_pack();
    void unload_hd_pack();
    // The HD art: offered once before the first arcade game, and again when a new version of
    // the game has newer art for a player who uses it. Fetched while the game goes on; put in
    // place and switched on as soon as it's whole. Options has a page for it.
    HdArtInstaller hd_art_;
    HdArtState hd_art_state_;                  // as last looked up
    std::optional<Launch> hd_offer_then_;      // what the main menu was asked for before the offer
    std::string hd_art_error_;                 // why the last download failed
    void look_up_hd_art() { hd_art_state_ = hd_art_state(data_dir_, hd_art_set()); }
    bool hd_art_fetching() const { return hd_art_.progress().stage == HdArtInstaller::Stage::Working; }
    bool offer_hd_art(Launch then);
    bool hd_art_fits() const;  // the game being played has HD art: arcade revisions 4 and 3, the NES
    void fetch_hd_art();
    void poll_hd_art();
    void leave_hd_offer(bool go_on);
    // Slang shaders: the chain (settings_.shader names its preset) and the presets found.
    std::unique_ptr<ShaderChain> shader_;
    std::string shader_loaded_;  // the preset shader_ holds ("" none)
    std::string shader_error_;   // why settings_.shader didn't load
    std::vector<std::string> shader_presets_;  // every .slangp in {data}/shaders, as settings_.shader names them
    std::filesystem::path shaders_dir() const { return data_dir_ / "shaders"; }
    void scan_shaders();
    void apply_shader();
    std::unique_ptr<Overlay> overlay_;
    Input input_;
    SimClock clock_;

    Romset romset_;
    std::optional<RomsetReport> report_;
    std::unique_ptr<Machine> arcade_;               // the arcade board, once a romset loads
    std::unique_ptr<snes::SnesMachine> snes_;       // the SNES, once a cartridge loads
    std::unique_ptr<nes::NesMachine> nes_;          // the NES, the same
    Machine* machine_ = nullptr;                    // the one playing
    Edition edition_ = Edition::Arcade;
    std::filesystem::path arcade_dir_;              // the arcade version's NVRAM, code map and states
    std::string snes_error_, nes_error_;            // why the last SNES or NES file didn't load
    leland::OffroadMachine* offroad_ = nullptr;     // arcade_, for the recompiler

    // The compiler outlives every runtime: compiled code belongs to its library.
    recomp::Compiler compiler_;
    bool compiler_tried_ = false;
    std::unique_ptr<recomp::Runtime> runtime_[2];
    std::unique_ptr<recomp::Runtime> pending_[2];
    std::unique_ptr<recomp::w65::Runtime> snes_runtime_;
    std::unique_ptr<recomp::w65::Runtime> snes_pending_;
    std::unique_ptr<recomp::m65::Runtime> nes_runtime_;
    std::unique_ptr<recomp::m65::Runtime> nes_pending_;
    Edition building_ = Edition::Arcade;  // the version whose code recomp_thread_ is building
    std::string snes_recomp_status_ = "interpreter", nes_recomp_status_ = "interpreter";
    std::thread recomp_thread_;
    std::atomic<bool> recomp_done_{false};
    std::string recomp_error_;
    std::string recomp_status_ = "interpreter";

    Page page_ = Page::Closed;
    bool options_from_title_ = false;
    int capture_bind_ = -1;  // the action waiting for a key or button (Bind), or -1
    int capture_wheel_ = -1;       // the same for a wheel (WheelBind)
    bool wheel_all_ = false;       // ... and then the next one, to the last
    void ask_wheel(int bind);      // wait for the control of this action; past the last: done
    std::string wheel_question() const;
    Page howto_from_ = Page::Options;  // where Back on How to Play returns (Closed: the title screen)
    Uint64 race_start_ns_ = 0;         // when the current race began, for the race hints
    std::string control_hint() const;
    bool rewind_works() const { return settings_.rewind && !net_ && trial_ == TrialStage::Off; }
    int menu_sel_ = 0;
    int slot_ = 1;
    std::vector<SDL_FRect> menu_rects_, title_rects_;
    int title_hover_ = 0;           // the launch menu's selection
    bool launch_resting_ = false;   // untouched for a minute: the demo plays, menu hidden
    Uint64 launch_input_ns_ = 0;    // the last input on the launch screen
    Page launch_page_ = Page::Closed;  // a page the launch menu opened: Back returns there
    std::string toast_;
    Uint64 toast_ns_ = 0;

    bool running_ = true;
    bool show_pads_ = false;
    Uint64 last_ns_ = 0;
    Uint64 view_toggled_ns_ = 0;
    bool nvram_failed_ = false;  // the high scores couldn't be written: said once
    Uint64 nvram_saved_ns_ = 0;

    // stats
    Uint64 stats_start_ns_ = 0;
    int stats_display_frames_ = 0, stats_sim_frames_ = 0;
    double display_fps_ = 0, sim_fps_ = 0;

    // file dialog result arrives on another thread
    std::mutex dialog_mutex_;
    std::optional<std::string> dialog_result_;
    bool dialog_open_ = false;
    bool dialog_failed_ = false;
};

} // namespace offroad
