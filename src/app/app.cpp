#include "app/app.h"

#include "core/machine_timing.h"
#include "platform/android.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

#include <rl_retroachievements.h>

#include "core/paths.h"
#include "machine/leland/offroad_machine.h"
#include "machine/nes/nes_machine.h"
#include "machine/snes/snes_machine.h"
#include "track/track_hd.h"

namespace offroad {

namespace {

std::ofstream g_log;
std::string g_home;  // without its last separator
SDL_LogOutputFunction g_default_log = nullptr;
void* g_default_log_userdata = nullptr;

void SDLCALL log_to_file(void* userdata, int category, SDL_LogPriority priority, const char* message) {
    (void)userdata;
    if (g_log) {
        // Players send this file in: their home folder, which has their name in it, is just "~".
        std::string line = message;
        for (const char from : {'/', '\\'}) {  // Windows writes paths both ways
            std::string home = g_home;
            std::replace(home.begin(), home.end(), from == '/' ? '\\' : '/', from);
            for (std::size_t at = 0; !home.empty() && (at = line.find(home, at)) != std::string::npos;) line.replace(at, home.size(), "~");
        }
        g_log << line << "\n" << std::flush;
    }
    if (g_default_log) g_default_log(g_default_log_userdata, category, priority, message);
}

// Names of the audio outputs the system lists now.
std::vector<std::string> audio_output_names() {
    std::vector<std::string> out;
    int n = 0;
    if (SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&n)) {
        for (int i = 0; i < n; ++i)
            if (const char* name = SDL_GetAudioDeviceName(ids[i])) out.emplace_back(name);
        SDL_free(ids);
    }
    return out;
}

bool env_set(const char* name) {
    const char* v = std::getenv(name);
    return v && *v && std::string(v) != "0";
}

// Logs go to <data>/logs/offroad-recomp.log; the previous four runs are kept as
// offroad-recomp-1.log (newest) to offroad-recomp-4.log.
void open_log(const std::filesystem::path& data_dir) {
    constexpr int kKeep = 4;
    const auto dir = data_dir / "logs";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    auto name = [&](int n) { return dir / (n ? "offroad-recomp-" + std::to_string(n) + ".log" : std::string("offroad-recomp.log")); };
    std::filesystem::remove(name(kKeep), ec);
    for (int n = kKeep - 1; n >= 0; --n)
        if (std::filesystem::exists(name(n), ec)) std::filesystem::rename(name(n), name(n + 1), ec);
    if (const char* home = SDL_GetUserFolder(SDL_FOLDER_HOME)) g_home = home;
    while (!g_home.empty() && (g_home.back() == '/' || g_home.back() == '\\')) g_home.pop_back();
    if (g_home.size() < 4) g_home.clear();
    g_log.open(name(0), std::ios::trunc);
}

#ifdef __ANDROID__
constexpr bool kAndroid = true;
#else
constexpr bool kAndroid = false;
#endif

constexpr double k60HzLockPercent = 60.0 / timing::kFrameRateHz * 100.0;

} // namespace

App::App() = default;

namespace {
// How good a dump of the game a file holds, going by its contents: 0 when it isn't one, then
// an unlisted one, a listed one, one the port was checked on, and best the USA release.
int dump_rank(bool ranked, bool checked, bool listed) { return ranked ? 4 : checked ? 3 : listed ? 2 : 1; }
int snes_dump_rank(const std::filesystem::path& p) {
    snes::Cartridge cart;
    std::string err;
    if (!snes::load_cart(p, &cart, &err) || cart.id == snes::CartId::Other) return 0;
    return dump_rank(cart.ranked, cart.checked, cart.id == snes::CartId::Known);
}
int nes_dump_rank(const std::filesystem::path& p) {
    nes::Cartridge cart;
    std::string err;
    if (!nes::load_cart(p, &cart, &err) || cart.id == nes::CartId::Other) return 0;
    return dump_rank(cart.ranked, cart.checked, cart.id == nes::CartId::Known);
}
bool is_snes_dump(const std::filesystem::path& p) { return snes_dump_rank(p) > 0; }
bool is_nes_dump(const std::filesystem::path& p) { return nes_dump_rank(p) > 0; }

// The part of a release's title in brackets: "Europe" of "Super Off Road (Europe)".
std::string region_of(const std::string& title) {
    const std::size_t at = title.rfind('('), end = title.find(')', at == std::string::npos ? 0 : at);
    return at == std::string::npos || end == std::string::npos ? std::string() : title.substr(at + 1, end - at - 1);
}

// What --game names: an arcade romset, a cartridge dump, or a folder of either. Returns the
// cartridge dumps (at most one for each console: one of `played`, the files played last, else
// the USA release, else the best there is), and leaves anything else to the romset loader, in
// `arcade`.
std::vector<std::filesystem::path> console_dumps_in(const std::filesystem::path& p, std::optional<std::filesystem::path>* arcade,
                                                    std::initializer_list<std::string> played) {
    std::error_code ec;
    if (!std::filesystem::is_directory(p, ec)) {
        if (is_snes_dump(p) || is_nes_dump(p)) return {p};
        *arcade = p;
        return {};
    }
    FolderScan scan;
    const std::vector<std::filesystem::path> files = game_files_in(p, 3, &scan);
    SDL_Log("Folder of games: %d files that could be one, %d of them passed over by name", scan.found, scan.skipped);
    std::vector<std::filesystem::path> zips, out;
    for (const auto& f : files) {
        std::string ext = path_to_utf8(f.extension());
        for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (ext == ".zip") zips.push_back(f);
    }
    std::filesystem::path best[2];
    int rank[2] = {0, 0};
    for (const auto& f : files) {
        int r = snes_dump_rank(f), i = 0;
        if (r == 0) r = nes_dump_rank(f), i = 1;
        if (r == 0) continue;
        for (const std::string& last : played)
            if (std::error_code sec; !last.empty() && std::filesystem::equivalent(f, path_from_utf8(last), sec)) r = 5;
        if (r > rank[i]) rank[i] = r, best[i] = f;
        zips.erase(std::remove(zips.begin(), zips.end(), f), zips.end());
    }
    for (const auto& b : best)
        if (!b.empty()) {
            SDL_Log("Folder of games: found %s", path_to_utf8(b.filename()).c_str());
            out.push_back(b);
        }
    // The arcade's: a zip under one of MAME's names, else another that holds it, else loose files.
    for (int v = 0; v < int(GameVersion::Count); ++v) {
        const auto named = p / (std::string(game_set(GameVersion(v)).id) + ".zip");
        if (std::filesystem::exists(named, ec) && load_romset(named, nullptr).ok()) {
            *arcade = named;
            return out;
        }
    }
    for (const auto& z : zips)
        if (load_romset(z, nullptr).ok()) {
            *arcade = z;
            return out;
        }
    if (out.empty() || load_romset(p, nullptr).ok()) *arcade = p;
    return out;
}

// A file from an earlier run that is still there.
bool remembered(const std::string& file) {
    std::error_code ec;
    return !file.empty() && std::filesystem::exists(path_from_utf8(file), ec);
}

std::string cartridge_report(const std::filesystem::path& p) {
    snes::Cartridge s;
    nes::Cartridge n;
    std::string err, name, sha1;
    bool checked = false, pal = false, known = false;
    if (snes::load_cart(p, &s, &err) && s.id != snes::CartId::Other) {
        name = "SNES: " + s.name, sha1 = s.sha1, checked = s.checked;
        pal = s.header.pal();
        known = snes::SnesMachine(std::move(s)).map_known();
    } else if (nes::load_cart(p, &n, &err)) {
        name = "NES: " + (n.name.empty() ? n.source : n.name), sha1 = n.sha1, checked = n.checked, pal = n.pal;
        known = nes::NesMachine(std::move(n)).map_known();
    }
    return name + "\n  SHA-1 " + sha1 + "\n  " + (pal ? "50" : "60") + " frames a second\n  " +
           (checked ? "checked with this port" : "not tried with this port yet") + "\n  " +
           (known ? "every feature available" : "its code differs: no rumble, achievements or Time Trial") + "\n";
}
} // namespace

App::~App() {
    builder_.reset();
    drop_ghost();
    if (net_) {
        net_->leave();
        if (!net_host_ && !net_resume_.empty()) machine_->load_state(net_resume_.data(), net_resume_.size());
        net_.reset();
        net_link_.reset();
    }
    net::finish_net(1000);  // the router's port is closed again
    ach_.stop();
    stop_recompile();
    save_codemap();
    if (machine_) machine_->save_nvram(game_dir_);
    if (arcade_ && machine_ != arcade_.get()) arcade_->save_nvram(arcade_dir_);
    if (offroad_) { offroad_->set_runtime(0, nullptr); offroad_->set_runtime(1, nullptr); }
    runtime_[0].reset();
    runtime_[1].reset();
    drop_snes_runtime();
    drop_nes_runtime();
    if (audio_) SDL_DestroyAudioStream(audio_);
    shader_.reset();
    presenter_.reset();
    hd_scenes_.clear();  // its textures belong to the renderer
    overlay_.reset();
    SDL_RemoveEventWatch(on_app_event, this);
    touch_.close();
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    SDL_Quit();
}

int App::run(int argc, char** argv) {
    args_ = parse_args(argc, argv);
    SDL_SetAppMetadata("Offroad Recomp", OFFROAD_VERSION, "io.github.offroadrecomp");

    if (args_.version && args_.errors.empty()) {  // needs no display: packaging checks use it
        std::printf("Offroad Recomp %s\n", OFFROAD_VERSION);
        return 0;
    }
    if (args_.help || !args_.errors.empty()) {
        std::string msg;
        for (auto& e : args_.errors) msg += e + "\n";
        msg += usage_text();
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Offroad Recomp", msg.c_str(), nullptr);
        return args_.errors.empty() ? 0 : 2;
    }

    data_dir_ = resolve_data_dir(args_.data_dir);
    game_dir_ = arcade_dir_ = data_dir_;
    config_file_ = data_dir_ / "config.ini";
    open_log(data_dir_);
    SDL_GetLogOutputFunction(&g_default_log, &g_default_log_userdata);
    SDL_SetLogOutputFunction(log_to_file, nullptr);
    SDL_Log("Offroad Recomp %s", OFFROAD_VERSION);
    SDL_Log("Data folder: %s", path_to_utf8(data_dir_).c_str());
    if (env_set("RECOMPLAUNCHER")) SDL_Log("Started by RecompLauncher");

    load_settings(config_file_, &settings_);
    for (const auto& line : settings_summary(settings_)) SDL_Log("%s", line.c_str());
    {
        std::error_code ec;
        std::filesystem::create_directories(mods_dir(), ec);  // there for the player to find
        std::filesystem::create_directories(hd_packs_dir(), ec);
        rescan_mods();
        if (!mods_found_.empty()) SDL_Log("Mods found: %zu, on: %zu", mods_found_.size(), enabled_mods().size());
    }

    // Romset: --romset, then the remembered one, then next to the executable.
    std::optional<std::filesystem::path> rom_path;
    std::vector<std::filesystem::path> picked;  // what --game named, when it isn't just an arcade romset
    if (args_.romset) picked = console_dumps_in(path_from_utf8(*args_.romset), &rom_path, {settings_.snes_file, settings_.nes_file});
    if (args_.arcade && !args_.arcade->empty()) rom_path = path_from_utf8(*args_.arcade);
    if (rom_path || (args_.verify_only && !picked.empty())) {}  // only what was named is checked
    else if (remembered(settings_.romset)) rom_path = path_from_utf8(settings_.romset);
    else rom_path = find_romset_nearby();
    const bool arcade_moved = !rom_path && !settings_.romset.empty();

    if (args_.verify_only) {
        RomsetReport rep = rom_path ? load_romset(*rom_path, nullptr) : RomsetReport{};
        if (!rom_path) rep.open_error = "no romset given (use --game)";
        std::string text = picked.empty() || rom_path ? rep.details() : std::string();
        for (const auto& p : picked) text += cartridge_report(p);
        std::ofstream(data_dir_ / "romset-report.txt") << text;
        SDL_Log("%s", text.c_str());
        return rep.ok() || !picked.empty() ? 0 : 1;
    }

    Wheel::add_known_wheels();
    if (kAndroid) {
        SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
        SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");  // comes as a key: a page back, not out of the app
    }
    touch_enabled_ = kAndroid || env_set("OFFROAD_TOUCH");
    if (touch_enabled_ && !kAndroid) SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }
    init_audio();  // optional: the game runs silently if there is no audio device
    if (!init_video()) return 1;
    SDL_AddEventWatch(on_app_event, this);

    configure_input();
    // RetroAchievements reads the SNES's work RAM, at addresses 0 to 0x1ffff as it numbers it,
    // whenever a dump is loaded: it checks every address when the set loads, and one it can't
    // read turns its achievement off. While the arcade runs, ra_hold keeps the rules still.
    ach_.start(OFFROAD_VERSION, settings_.retroachievements, path_to_utf8(data_dir_),
               [this](std::uint32_t address, std::uint8_t* out, std::uint32_t n) -> std::uint32_t {
                   if (!snes_) return 0;
                   const auto& wram = snes_->console().wram();
                   if (address >= wram.size()) return 0;
                   n = std::min<std::uint32_t>(n, std::uint32_t(wram.size()) - address);
                   std::memcpy(out, wram.data() + address, n);
                   return n;
               });
    if (rom_path) load_romset_from(*rom_path);

    // The SNES version: --snes, then the remembered one, then one next to the executable.
    std::optional<std::filesystem::path> snes_path, nes_path;
    for (const auto& p : picked) (is_snes_dump(p) ? snes_path : nes_path) = p;
    if (args_.snes && !args_.snes->empty()) snes_path = path_from_utf8(*args_.snes);
    else if (snes_path) {}
    else if (remembered(settings_.snes_file)) snes_path = path_from_utf8(settings_.snes_file);
    else snes_path = find_dump_nearby({".sfc", ".smc"}, snes_dump_rank);
    if (snes_path) load_snes_from(*snes_path);
    // The NES version: the same, with --nes.
    if (args_.nes && !args_.nes->empty()) nes_path = path_from_utf8(*args_.nes);
    else if (nes_path) {}
    else if (remembered(settings_.nes_file)) nes_path = path_from_utf8(settings_.nes_file);
    else nes_path = find_dump_nearby({".nes"}, nes_dump_rank);
    if (nes_path) load_nes_from(*nes_path);
    {
        std::string moved;
        for (const auto& [gone, name] : {std::pair{arcade_moved, "arcade"}, std::pair{!snes_path && !settings_.snes_file.empty(), "SNES"},
                                         std::pair{!nes_path && !settings_.nes_file.empty(), "NES"}})
            if (gone) moved += (moved.empty() ? "" : " and ") + std::string(name);
        if (!moved.empty()) {
            SDL_Log("The %s file is no longer where it was", moved.c_str());
            show_toast("Your " + moved + " file isn't where it was: drop it onto this window to add it again");
        }
    }
    // The arcade version starts unless --edition asks for another, --game named a cartridge,
    // or it isn't there.
    Edition first = Edition::Arcade;
    if (args_.romset && picked.size() == 1 && picked[0] == path_from_utf8(*args_.romset))
        first = is_snes_dump(picked[0]) ? Edition::Snes : Edition::Nes;
    if (args_.edition) first = *args_.edition == "snes" ? Edition::Snes : *args_.edition == "nes" ? Edition::Nes : first;
    for (const Edition e : {first, Edition::Arcade, Edition::Snes, Edition::Nes})
        if (edition_machine(e)) {
            set_edition(e);
            break;
        }
    // --host / --join: straight into online play.
    if (args_.join) {
        settings_.net_address = *args_.join;
        net_start(false);
    } else if (args_.host_port) {
        net_start(true, *args_.host_port);
        if (net_) {  // the page with the code to read out
            open_menu(Page::Online);
            menu_sel_ = -1;
            menu_move(1);
        }
    }

    look_up_hd_art();
    if (settings_.hd_art_fetching) fetch_hd_art();  // the player asked for it, and closed the game before it was done

    last_ns_ = stats_start_ns_ = SDL_GetTicksNS();
    while (running_) tick();
    if (builder_ && builder_->editor().changed()) save_track(true);  // closed in the middle of it: nothing is lost

    hd_art_.stop();
    save();
    return 0;
}

bool App::init_video() {
    // Steam's Gaming Mode / Big Picture sets SteamTenfoot, and RecompLauncher's Big
    // Picture mode sets RECOMPLAUNCHER_MODE=bigpicture: start fullscreen there.
    const char* rl_mode = std::getenv("RECOMPLAUNCHER_MODE");
    const bool big_picture = env_set("SteamTenfoot") || (rl_mode && std::string(rl_mode) == "bigpicture");
    big_screen_ = big_picture;
    const bool fullscreen = kAndroid || args_.fullscreen.value_or(big_picture || settings_.fullscreen);
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (fullscreen) flags |= SDL_WINDOW_FULLSCREEN;
    window_ = SDL_CreateWindow("Offroad Recomp", 1280, 960, flags);
    if (!window_) { SDL_Log("SDL_CreateWindow failed: %s", SDL_GetError()); return false; }
    renderer_ = SDL_CreateRenderer(window_, nullptr);
    if (!renderer_) { SDL_Log("SDL_CreateRenderer failed: %s", SDL_GetError()); return false; }
    SDL_SetRenderVSync(renderer_, settings_.vsync ? 1 : 0);
    SDL_Log("Renderer: %s", SDL_GetRendererName(renderer_));
    presenter_ = std::make_unique<Presenter>(renderer_);
    apply_hd_pack();
    shader_ = std::make_unique<ShaderChain>(renderer_);
    presenter_->set_shader(shader_.get());
    apply_shader();
    overlay_ = std::make_unique<Overlay>(renderer_);
    overlay_->set_ui_scale(float(settings_.ui_scale) / 100.0f);
    return true;
}

// A driver update, a crash of the graphics driver or a laptop changing graphics cards takes
// every texture away. `lost`: the renderer too, so a new one is made. The game goes on.
void App::graphics_reset(bool lost) {
    SDL_Log("Graphics %s: drawing everything again", lost ? "device lost" : "reset");
    auto forget = [&](SDL_Renderer* r) {
        presenter_->remake(r);
        hd_scenes_.remake(r);
        overlay_->set_renderer(r);
        if (builder_) builder_->set_renderer(r);
        for (SDL_Texture*& t : ghost_tex_) {
            if (t) SDL_DestroyTexture(t);
            t = nullptr;
        }
        std::string error;
        const bool shaded = !shader_loaded_.empty();
        if (!shader_->remake(r, error) && r && shaded) shader_failed(error);
    };
    if (lost) {
        forget(nullptr);
        SDL_DestroyRenderer(renderer_);
        renderer_ = SDL_CreateRenderer(window_, nullptr);
        if (!renderer_) throw std::runtime_error(std::string("The graphics device was lost and can't be started again: ") + SDL_GetError());
        SDL_SetRenderVSync(renderer_, settings_.vsync ? 1 : 0);
    }
    forget(renderer_);
}

// The picture goes on without the shader.
void App::shader_failed(const std::string& why) {
    shader_error_ = why.empty() ? "unknown error" : why;
    shader_loaded_.clear();
    std::string brief = shader_error_.substr(0, shader_error_.find('\n'));
    if (brief.size() > 70) brief = brief.substr(0, 67) + "...";
    show_toast("The shader stopped working: " + brief);
}

bool SDLCALL App::on_app_event(void* self, SDL_Event* e) {
    // Sent while the main thread waits for events or shows a picture: between game frames.
    if (e->type == SDL_EVENT_WILL_ENTER_BACKGROUND) static_cast<App*>(self)->save_everything();
    return true;
}

void App::save_everything() {
    if (machine_ && !(net_ && !net_host_)) machine_->save_nvram(game_dir_);
    save_codemap();
    save();
}

void App::configure_input() {
    input_.configure(settings_);
    touch_.configure(settings_);
}

void App::touch_event(const SDL_Event& e) {
    if (!touch_enabled_) return;
    if (e.type == SDL_EVENT_FINGER_DOWN && !touch_.pad()) {
        touch_.plug_in();
        input_.set_touch_pad(touch_.pad());
    } else if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && touch_.pad() && e.gbutton.which != touch_.pad()) {
        touch_.unplug();
    }
}

void App::update_touch() {
    if (!touch_enabled_) return;
    if (!touch_.pad() && !input_.any_pad()) {
        int n = 0;
        SDL_free(SDL_GetTouchDevices(&n));
        if (n > 0 || !kAndroid) {  // not on a TV
            touch_.plug_in();
            input_.set_touch_pad(touch_.pad());
        }
    }
    touch_.show(machine_ && page_ == Page::Closed && !show_pads_ && !building() && !launch_screen() &&
                trial_ != TrialStage::Loading);
    if (!touch_.shown()) return;
    touch_.place(window_, renderer_);
    SDL_UpdateGamepads();  // what the fingers hold now, for the frame about to run
}

void App::init_audio() {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        SDL_Log("Audio unavailable: %s", SDL_GetError());
        return;
    }
    audio_ok_ = true;
    open_audio_output();
}

void App::open_audio_output() {
    if (!audio_ok_) return;
    if (audio_) SDL_DestroyAudioStream(audio_);
    audio_ = nullptr;
    audio_chosen_ = 0;
    SDL_AudioDeviceID dev = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    if (!settings_.audio_device.empty()) {
        int n = 0;
        if (SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&n)) {
            for (int i = 0; i < n; ++i) {
                const char* name = SDL_GetAudioDeviceName(ids[i]);
                if (name && settings_.audio_device == name) dev = ids[i];
            }
            SDL_free(ids);
        }
        if (dev == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)
            SDL_Log("Audio output \"%s\" not found: using the default", settings_.audio_device.c_str());
    }
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, Machine::kAudioRate};
    audio_ = SDL_OpenAudioDeviceStream(dev, &spec, nullptr, nullptr);
    if (!audio_ && dev != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)
        audio_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    else if (audio_ && dev != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)
        audio_chosen_ = dev;
    if (!audio_) {
        SDL_Log("Audio unavailable: %s", SDL_GetError());
        return;
    }
    SDL_ResumeAudioStreamDevice(audio_);
    SDL_Log("Audio: %d Hz, %s", Machine::kAudioRate,
            settings_.audio_device.empty() ? "system default output" : settings_.audio_device.c_str());
}

// The system default moves to another output by itself; one the player chose doesn't. Unplugged,
// the default takes over, and back in, it is used again.
void App::audio_devices_changed(const SDL_Event& e) {
    if (!audio_ok_ || e.adevice.recording) return;
    if (e.type == SDL_EVENT_AUDIO_DEVICE_REMOVED) {
        if (audio_ && (!audio_chosen_ || e.adevice.which != audio_chosen_)) return;
        open_audio_output();
        if (audio_) show_toast(settings_.audio_device + " was unplugged: the sound is on the system's output");
    } else if (!audio_ || (!settings_.audio_device.empty() && !audio_chosen_)) {
        const char* name = SDL_GetAudioDeviceName(e.adevice.which);
        if (!audio_ || (name && settings_.audio_device == name)) open_audio_output();
    }
}

// Game audio is produced in emulated time. Keep the latency setting's worth queued
// (40, 60 or 100 ms): nudge the playback
// rate by at most 0.5% to absorb drift between the system clock and the sound card,
// and follow the game-speed setting.
void App::pump_audio() {
    if (!machine_) return;
    const float music = float(settings_.music_volume) / 100.0f, effects = float(settings_.effects_volume) / 100.0f;
    machine_->set_sound_mix(music * music, effects * effects);
    audio_buf_.clear();
    if (net_ && net_->running()) net_->take_audio(audio_buf_);  // replays make no sound
    else machine_->drain_audio(audio_buf_);
    if (!audio_ || audio_buf_.empty()) return;

    const float v = float(settings_.volume) / 100.0f;
    const float gain = v * v;
    for (float& s : audio_buf_) s *= gain;
    stereo_buf_.clear();
    if (machine_->audio_channels() == 2) {
        // The SNES mixes its own stereo; Mono folds it to the middle. The cabinet character
        // is the arcade's speaker and isn't used here.
        if (!settings_.stereo_wide)
            for (std::size_t i = 0; i + 1 < audio_buf_.size(); i += 2)
                audio_buf_[i] = audio_buf_[i + 1] = 0.5f * (audio_buf_[i] + audio_buf_[i + 1]);
        stereo_buf_.swap(audio_buf_);
    } else {
        // The cabinet character is the arcade's: the NES plays clean, through the same Stereo setting.
        post_.configure(settings_.sound == SoundCharacter::Cabinet && !console_playing(), settings_.stereo_wide, Machine::kAudioRate);
        post_.process(audio_buf_.data(), audio_buf_.size(), stereo_buf_);
    }

    static constexpr int kLatencyMs[] = {40, 60, 100};
    const int kTarget = Machine::kAudioRate * kLatencyMs[std::clamp(settings_.audio_latency, 0, 2)] / 1000;
    const int kTooMuch = kTarget + Machine::kAudioRate * 190 / 1000;
    int queued = SDL_GetAudioStreamQueued(audio_) / int(2 * sizeof(float));  // stereo frames
    if (queued > kTooMuch) {
        SDL_ClearAudioStream(audio_);  // fell far behind (window drag, breakpoint): resync
        queued = 0;
    }
    if (queued == 0) {  // starting, or run dry: the latency's worth of quiet first, or it would crackle until it had caught up
        const std::vector<float> quiet(std::size_t(kTarget) * 2, 0.0f);
        SDL_PutAudioStreamData(audio_, quiet.data(), int(quiet.size() * sizeof(float)));
        queued = kTarget;
    }
    SDL_PutAudioStreamData(audio_, stereo_buf_.data(), int(stereo_buf_.size() * sizeof(float)));
    double trim = 1.0 + 0.005 * double(queued - kTarget) / double(kTarget);
    trim = trim < 0.995 ? 0.995 : trim > 1.005 ? 1.005 : trim;
    SDL_SetAudioStreamFrequencyRatio(audio_, float(clock_.speed_percent() / 100.0 * trim));
}

bool App::load_romset_from(const std::filesystem::path& p) {
    Romset loaded;
    std::optional<GameVersion> want;
    if (const GameSet* g = find_game_set(settings_.game_version)) want = g->version;
    RomsetReport rep = load_romset(p, &loaded, want);
    SDL_Log("%s", rep.details().c_str());
    // A file that isn't a romset doesn't replace the report of the one that is loaded.
    if (rep.ok() || !arcade_) report_ = rep;
    if (!rep.ok()) return false;

    drop_trial();
    const bool playing = machine_ && machine_ == arcade_.get();
    if (arcade_) arcade_->save_nvram(arcade_dir_);
    stop_recompile(Edition::Arcade);
    save_codemap();
    if (playing) machine_ = nullptr;
    romset_ = std::move(loaded);
    mod_errors_.clear();
    const ModResult mods = apply_arcade_mods(enabled_mods(), romset_);
    log_mods("Arcade", mods);
    arcade_mods_hash_ = mods.hash;
    // Rev 4 keeps its files in the data folder itself (as before other versions were
    // supported); every other version gets its own folder for NVRAM, code map and states,
    // and so does a modded game.
    if (arcade_mods_hash_) arcade_dir_ = data_dir_ / "modded" / mod_folder_name(game_set(romset_.version).id, arcade_mods_hash_);
    else arcade_dir_ = romset_.version == GameVersion::Rev4 ? data_dir_ : data_dir_ / "versions" / game_set(romset_.version).id;
    std::error_code ec;
    std::filesystem::create_directories(arcade_dir_, ec);
    settings_.romset = path_to_utf8(std::filesystem::absolute(p));
    save();
    auto m = std::make_unique<leland::OffroadMachine>(romset_);
    offroad_ = m.get();
    arcade_ = std::move(m);
    if (arcade_map()) watcher_.set_map(*arcade_map());
    runtime_[0].reset();
    runtime_[1].reset();
    recomp_status_ = "interpreter";
    arcade_->load_nvram(arcade_dir_);
    if (playing || !machine_) set_edition(Edition::Arcade);
    recompile_playing();
    return true;
}

namespace {
// What a cartridge the port hasn't been checked on gets: for the log, and for bug reports.
void log_map(const char* what, bool known, double hz) {
    SDL_Log("%s: %.2f frames a second; %s", what, hz,
            known ? "its code uses the addresses the port knows: every feature is on"
                  : "its code differs: no rumble, achievements or Time Trial");
}
} // namespace

bool App::load_snes_from(const std::filesystem::path& p) {
    snes::Cartridge cart;
    std::string err;
    if (!snes::load_cart(p, &cart, &err)) {
        snes_error_ = err;
        SDL_Log("SNES: %s: %s", path_to_utf8(p).c_str(), err.c_str());
        return false;
    }
    if (cart.id == snes::CartId::Other) {
        snes_error_ = "\"" + cart.header.title + "\" is not Super Off Road";
        SDL_Log("SNES: %s: %s", path_to_utf8(p).c_str(), snes_error_.c_str());
        return false;
    }
    SDL_Log("SNES: %s (%s%s)", cart.name.empty() ? cart.header.title.c_str() : cart.name.c_str(), cart.sha1.c_str(),
            cart.checked ? "" : cart.id == snes::CartId::Known ? ", not tried with this port yet" : ", not a listed dump");
    snes_error_.clear();
    const bool playing = snes_playing();
    stop_recompile(Edition::Snes);
    save_codemap();  // to the folder of the game being replaced
    drop_snes_runtime();
    if (playing) machine_ = nullptr;
    if (ach_.ra_running() && cart.sha1 != ra_loaded_sha1_) {
        ach_.ra_load_game(cart.rom);  // the dump as it is: RetroAchievements knows it by its hash
        ra_loaded_sha1_ = cart.sha1;
    }
    const ModResult mods = apply_snes_mods(enabled_mods(), cart.rom);
    log_mods("SNES", mods);
    snes_mods_hash_ = mods.hash;
    const bool checked = cart.checked;
    snes_ = std::make_unique<snes::SnesMachine>(std::move(cart));
    if (!checked) log_map("SNES", snes_->map_known(), snes_->frame_rate_hz());
    settings_.snes_file = path_to_utf8(std::filesystem::absolute(p));
    save();
    if (playing || !machine_) set_edition(Edition::Snes);
    recompile_playing();
    return true;
}

bool App::load_nes_from(const std::filesystem::path& p) {
    nes::Cartridge cart;
    std::string err;
    const bool read = nes::load_cart(p, &cart, &err);
    if (!read || cart.id == nes::CartId::Other) {
        nes_error_ = read ? "a NES game, but not Super Off Road" : err;
        SDL_Log("NES: %s: %s", path_to_utf8(p).c_str(), nes_error_.c_str());
        return false;
    }
    SDL_Log("NES: %s (%s%s)", (cart.name.empty() ? cart.source : cart.name).c_str(), cart.sha1.c_str(),
            cart.checked ? "" : cart.id == nes::CartId::Known ? ", not tried with this port yet" : ", not a listed dump");
    nes_error_.clear();
    const bool playing = nes_playing();
    stop_recompile(Edition::Nes);
    save_codemap();
    drop_nes_runtime();
    if (playing) machine_ = nullptr;
    std::vector<std::uint8_t> file = cart.file_header;
    file.insert(file.end(), cart.prg.begin(), cart.prg.end());
    ModResult mods = apply_nes_mods(enabled_mods(), file);
    if (mods.hash) {
        nes::Cartridge patched;
        if (nes::parse_cart(file, &patched, &err)) {
            patched.name = cart.name;
            patched.folder = cart.folder;
            patched.checked = cart.checked;
            patched.ranked = cart.ranked;
            patched.pal = cart.pal;
            patched.source = cart.source;
            cart = std::move(patched);
        } else {  // too short, or for another kind of cartridge board
            for (const auto& a : mods.applied) mods.errors.push_back(a + ": " + err);
            mods.applied.clear();
            mods.hash = 0;
        }
    }
    log_mods("NES", mods);
    nes_mods_hash_ = mods.hash;
    const bool checked = cart.checked;
    nes_ = std::make_unique<nes::NesMachine>(std::move(cart));
    nes_watcher_.set_screens(nes_->screens());
    if (!checked) log_map("NES", nes_->map_known(), nes_->frame_rate_hz());
    settings_.nes_file = path_to_utf8(std::filesystem::absolute(p));
    save();
    if (playing || !machine_) set_edition(Edition::Nes);
    recompile_playing();
    return true;
}

void App::drop_snes_runtime() {
    if (snes_) snes_->set_runtime(nullptr);
    snes_runtime_.reset();
    snes_recomp_status_ = "interpreter";
}

void App::drop_nes_runtime() {
    if (nes_) nes_->set_runtime(nullptr);
    nes_runtime_.reset();
    nes_recomp_status_ = "interpreter";
}

bool App::game_is_held() {
    if (online()) show_toast("Leave online play first");
    else if (builder_) show_toast("Leave the track builder first");
    else return false;
    return true;
}

void App::open_file(const std::filesystem::path& p) {
    if (game_is_held()) return;
    std::error_code ec;
    if (std::filesystem::is_directory(p, ec)) {  // a folder of the player's games: every version in it
        std::optional<std::filesystem::path> arcade;
        const auto dumps = console_dumps_in(p, &arcade, {settings_.snes_file, settings_.nes_file});
        if (dumps.empty()) {  // an arcade romset's loose files, or nothing
            if (load_romset_from(p)) set_edition(Edition::Arcade);
            else if (machine_) show_toast("No version of this game in that folder. Try dropping the game's own file");
            return;
        }
        std::string added;
        auto add = [&](bool ok, Edition e) {
            if (ok) added += (added.empty() ? "" : ", ") + std::string(edition_name(e));
        };
        if (arcade) add(load_romset_from(*arcade), Edition::Arcade);
        for (const auto& d : dumps) is_snes_dump(d) ? add(load_snes_from(d), Edition::Snes) : add(load_nes_from(d), Edition::Nes);
        if (!added.empty()) show_toast("Added: " + added);
        return;
    }
    std::string ext = path_to_utf8(p.extension());
    for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
    // A console's dump, bare or zipped (an arcade romset holds none), else the arcade romset.
    if (ext == ".sfc" || ext == ".smc" || (ext == ".zip" && is_snes_dump(p))) {
        if (load_snes_from(p)) {
            set_edition(Edition::Snes);
            show_toast("SNES version added");
        } else {
            show_toast("Not the SNES version: " + snes_error_);
        }
        return;
    }
    if (ext == ".nes" || (ext == ".zip" && is_nes_dump(p))) {
        if (load_nes_from(p)) {
            set_edition(Edition::Nes);
            show_toast("NES version added");
        } else {
            show_toast("Not the NES version: " + nes_error_);
        }
        return;
    }
    if (load_romset_from(p)) {
        set_edition(Edition::Arcade);
        if (snes_ || nes_) show_toast("Arcade version added");
    } else if (machine_) {
        show_toast("Not a romset for this game: see the log for details");
    }
}

bool App::snes_playing() const { return snes_ && machine_ == snes_.get(); }
bool App::nes_playing() const { return nes_ && machine_ == nes_.get(); }

const char* App::edition_name(Edition e) {
    return e == Edition::Snes ? "SNES" : e == Edition::Nes ? "NES" : "Arcade";
}

Machine* App::edition_machine(Edition e) const {
    if (e == Edition::Snes) return snes_.get();
    if (e == Edition::Nes) return nes_.get();
    return arcade_.get();
}

leland::OffroadMachine* App::arcade_playing() const {
    return machine_ && machine_ == arcade_.get() ? offroad_ : nullptr;
}

bool App::attract_mode() const {
    if (auto* a = arcade_playing()) return a->attract_mode();
    if (nes_playing()) return nes_->attract_mode();
    return snes_playing() && snes_->attract_mode();
}

double App::effective_speed() const {
    if (trial_ != TrialStage::Off || net_) return 100.0;  // times are only fair at the game's own speed
    const double s = settings_.speed_percent;
    // 60 Hz Lock runs the playing machine at 60 frames a second, whatever its own rate.
    if (s > 60.0 && s < 100.0 && machine_) return 60.0 / machine_->frame_rate_hz() * 100.0;
    return s;
}

void App::set_edition(Edition e) {
    Machine* next = edition_machine(e);
    if (!next) return;
    if (machine_ != next) drop_trial();
    if (machine_ && machine_ != next) machine_->save_nvram(game_dir_);
    const bool changed = machine_ != next;
    edition_ = e;
    machine_ = next;
    game_dir_ = e == Edition::Snes ? snes_dir() : e == Edition::Nes ? nes_dir() : arcade_dir_;
    std::error_code ec;
    std::filesystem::create_directories(game_dir_, ec);
    clock_.set_rate(machine_->clock_hz(), machine_->frame_ticks());
    clock_.set_speed_percent(effective_speed());
    input_.set_dpad(e != Edition::Arcade);
    input_.set_menu_steering(false);
    presenter_->submit(machine_->frame());
    if (changed) {
        rewind_.clear();
        // Sound the other version made before it stopped isn't played now.
        audio_buf_.clear();
        machine_->drain_audio(audio_buf_);
        audio_buf_.clear();
        if (audio_) SDL_ClearAudioStream(audio_);
        resync_watchers();
        SDL_Log("Playing the %s version", e == Edition::Arcade ? "arcade" : edition_name(e));
        if (edition_mods() != 0) ach_.casual("mods");
        // Each version's code is compiled when it is first played.
        recompile_playing();
    }
}

void App::switch_edition(Edition e) {
    if (game_is_held()) return;
    if (e == edition_ || !edition_machine(e)) return;
    set_edition(e);
    show_toast(std::string(edition_name(e)) + " version");
}

void App::next_edition(int dir) {
    const int n = int(std::size(kEditions));
    for (int k = 1; k < n; ++k) {
        const Edition e = kEditions[(int(edition_) + (dir < 0 ? n - k : k)) % n];
        if (edition_machine(e)) { switch_edition(e); return; }
    }
    add_edition();
}

void App::add_edition() {
    if (game_is_held()) return;
    show_toast("Choose the " + missing_editions() + " version's file: " +
               (arcade_ ? "a Super Off Road cartridge dump" : "offroad.zip, or a cartridge dump"));
    open_romset_dialog();
}

std::string App::missing_editions() const {
    std::string out;
    for (const Edition e : kEditions)
        if (!edition_machine(e)) out += (out.empty() ? "" : " or ") + std::string(edition_name(e));
    return out;
}

std::string App::snes_folder() const { return snes_ && !snes_->folder().empty() ? snes_->folder() : "snes-usa"; }
std::string App::nes_folder() const { return nes_ && !nes_->folder().empty() ? nes_->folder() : "nes-usa"; }

bool App::ranked() const {
    if (offroad_ && offroad_->custom_track()) return false;  // the leaderboards are for the game's own tracks
    return snes_playing() ? snes_->ranked() : nes_playing() ? nes_->ranked() : romset_.version == GameVersion::Rev4;
}

const leland::RamMap* App::arcade_map() const { return offroad_ ? offroad_->map() : nullptr; }

std::string App::cartridge_label() const {
    const std::string region = region_of(snes_playing() ? snes_->title() : nes_->title());
    return "Super Off Road (" + (region.empty() ? "unlisted dump" : region) + ")";
}

// The releases of the playing cartridge's game in its folder, the same one only once.
void App::find_releases() {
    releases_.clear();
    if (!console_playing()) return;
    const std::filesystem::path playing = path_from_utf8(snes_playing() ? settings_.snes_file : settings_.nes_file);
    std::vector<std::filesystem::path> files = game_files_in(playing.parent_path());
    files.insert(files.begin(), playing);
    std::vector<std::string> seen;
    for (const auto& f : files) {
        std::string err, sha1, title;
        if (snes_playing()) {
            snes::Cartridge c;
            if (!snes::load_cart(f, &c, &err) || c.id != snes::CartId::Known) continue;
            sha1 = c.sha1, title = c.name;
        } else {
            nes::Cartridge c;
            if (!nes::load_cart(f, &c, &err) || c.id != nes::CartId::Known) continue;
            sha1 = c.sha1, title = c.name;
        }
        if (std::find(seen.begin(), seen.end(), sha1) != seen.end()) continue;
        seen.push_back(sha1);
        releases_.push_back({f, region_of(title)});
    }
}

std::string App::edition_label() const {
    for (const Edition e : kEditions)
        if (e != edition_ && edition_machine(e)) return edition_name(edition_);
    return std::string(edition_name(edition_)) + " - add another to switch";
}

// --- recompiled code ---------------------------------------------------------------------
// Entry points met while playing are kept in a codemap.txt beside each version's saves: the
// arcade's ("m" master, "s" slave), the SNES's ("offset mode" lines) and the NES's (offsets),
// so each start compiles more of the game up front. One build runs at a time, for the version playing.

namespace {
void split_codemap(const std::string& text, std::string out[2]) {
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(pos, end - pos);
        if (line.size() > 2 && (line[0] == 'm' || line[0] == 's')) out[line[0] == 's' ? 1 : 0] += line.substr(2) + "\n";
        pos = end + 1;
    }
}

std::string read_text(const std::filesystem::path& file) {
    std::ifstream f(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

} // namespace

void App::start_recompile() {
    if (!settings_.recompile || recomp_thread_.joinable()) return;
    if (!console_playing() && !offroad_) return;
    if (!compiler_tried_) {
        compiler_tried_ = true;
        if (!compiler_.load()) SDL_Log("Recompiled code unavailable, using the interpreter: %s", compiler_.error().c_str());
    }
    if (!compiler_.loaded()) return;

    recomp_done_ = false;
    building_ = edition_;
    if (snes_playing()) {
        std::string entries = read_text(snes_dir() / "codemap.txt");
        if (snes_runtime_) entries += snes_runtime_->entries_text();
        snes_pending_ = std::make_unique<recomp::w65::Runtime>(snes_->rom().data(), snes_->rom().size());
        recomp_thread_ = std::thread([this, e = std::move(entries)] {
            const Uint64 t0 = SDL_GetTicksNS();
            std::string err;
            const bool ok = snes_pending_->build(compiler_, e, &err);
            recomp_error_ = ok ? std::string() : err;
            SDL_Log("Recompiled SNES code: %zu instructions, built in %.0f ms%s%s", snes_pending_->instruction_count(),
                    double(SDL_GetTicksNS() - t0) / 1e6, ok ? "" : ", failed: ", ok ? "" : err.substr(0, 400).c_str());
            recomp_done_ = true;
        });
        return;
    }

    if (nes_playing()) {
        std::string entries = read_text(nes_dir() / "codemap.txt");
        if (nes_runtime_) entries += nes_runtime_->entries_text();
        nes_pending_ = std::make_unique<recomp::m65::Runtime>(nes_->prg().data(), nes_->prg().size());
        recomp_thread_ = std::thread([this, e = std::move(entries)] {
            const Uint64 t0 = SDL_GetTicksNS();
            std::string err;
            const bool ok = nes_pending_->build(compiler_, e, &err);
            recomp_error_ = ok ? std::string() : err;
            SDL_Log("Recompiled NES code: %zu instructions, built in %.0f ms%s%s", nes_pending_->instruction_count(),
                    double(SDL_GetTicksNS() - t0) / 1e6, ok ? "" : ", failed: ", ok ? "" : err.substr(0, 400).c_str());
            recomp_done_ = true;
        });
        return;
    }

    std::string entries[2];
    split_codemap(read_text(arcade_dir_ / "codemap.txt"), entries);
    for (int n = 0; n < 2; ++n)
        if (runtime_[n]) entries[n] += runtime_[n]->entries_text();
    for (int n = 0; n < 2; ++n) pending_[n] = std::make_unique<recomp::Runtime>(offroad_->code_layout(n));
    recomp_thread_ = std::thread([this, e0 = std::move(entries[0]), e1 = std::move(entries[1])] {
        const Uint64 t0 = SDL_GetTicksNS();
        std::string err;
        const bool ok = pending_[0]->build(compiler_, e0, &err) && pending_[1]->build(compiler_, e1, &err);
        recomp_error_ = ok ? std::string() : err;
        SDL_Log("Recompiled code: %zu + %zu instructions, built in %.0f ms%s%s", pending_[0]->instruction_count(),
                pending_[1]->instruction_count(), double(SDL_GetTicksNS() - t0) / 1e6, ok ? "" : ", failed: ",
                ok ? "" : err.substr(0, 400).c_str());
        recomp_done_ = true;
    });
}

// Starts a build if the version playing has no recompiled code yet.
void App::recompile_playing() {
    if (snes_playing() ? !snes_runtime_ : nes_playing() ? !nes_runtime_ : !runtime_[0]) start_recompile();
}

void App::poll_recompile() {
    if (!recomp_thread_.joinable() || !recomp_done_) return;
    recomp_thread_.join();
    finish_recompile();
    // The player may have switched versions meanwhile.
    if (building_ != edition_) recompile_playing();
}

void App::finish_recompile() {
    if (building_ == Edition::Nes) {
        if (!recomp_error_.empty() || !nes_) {
            nes_pending_.reset();
            if (!nes_runtime_) nes_recomp_status_ = "interpreter (recompile failed)";
            return;
        }
        nes_->set_runtime(nes_pending_.get());
        nes_runtime_ = std::move(nes_pending_);
        nes_recomp_status_ = "recompiled";
        return;
    }
    if (building_ == Edition::Snes) {
        if (!recomp_error_.empty() || !snes_) {
            snes_pending_.reset();
            if (!snes_runtime_) snes_recomp_status_ = "interpreter (recompile failed)";
            return;
        }
        snes_->set_runtime(snes_pending_.get());
        snes_runtime_ = std::move(snes_pending_);
        snes_recomp_status_ = "recompiled";
        return;
    }
    if (!recomp_error_.empty() || !offroad_) {
        pending_[0].reset();
        pending_[1].reset();
        if (!runtime_[0]) recomp_status_ = "interpreter (recompile failed)";
        return;
    }
    for (int n = 0; n < 2; ++n) {
        offroad_->set_runtime(n, pending_[n].get());
        runtime_[n] = std::move(pending_[n]);
    }
    recomp_status_ = "recompiled";
}

// Waits for a build and drops it. With the version about to be loaded, only that version's build
// is dropped: another's is still good, and is put to use.
void App::stop_recompile(std::optional<Edition> loading) {
    if (recomp_thread_.joinable()) {
        recomp_thread_.join();
        if (loading && building_ != *loading) finish_recompile();
    }
    pending_[0].reset();
    pending_[1].reset();
    snes_pending_.reset();
    nes_pending_.reset();
}

void App::save_codemap() {
    if (runtime_[0] && (runtime_[0]->has_new_entries() || runtime_[1]->has_new_entries())) {
        std::string out;
        for (int n = 0; n < 2; ++n) {
            const std::string text = runtime_[n]->entries_text();
            std::size_t pos = 0;
            while (pos < text.size()) {
                std::size_t end = text.find('\n', pos);
                if (end == std::string::npos) end = text.size();
                if (end > pos) out += (n ? "s " : "m ") + text.substr(pos, end - pos) + "\n";
                pos = end + 1;
            }
        }
        write_whole(arcade_dir_ / "codemap.txt", out);
    }
    if (snes_runtime_ && snes_runtime_->has_new_entries()) {
        write_whole(snes_dir() / "codemap.txt", snes_runtime_->entries_text());
    }
    if (nes_runtime_ && nes_runtime_->has_new_entries()) {
        write_whole(nes_dir() / "codemap.txt", nes_runtime_->entries_text());
    }
}

void SDLCALL App::on_dialog(void* self, const char* const* files, int) {
    auto* app = static_cast<App*>(self);
    std::lock_guard<std::mutex> lock(app->dialog_mutex_);
    app->dialog_open_ = false;
    if (files && files[0]) app->dialog_result_ = std::string(files[0]);
    if (!files) {
        SDL_Log("The file window didn't open: %s", SDL_GetError());
        app->dialog_failed_ = true;
    }
}

void App::open_romset_dialog() {
#ifdef __ANDROID__
    android::pick_games();  // what is chosen arrives as if it were dropped on the window
#else
    {
        std::lock_guard<std::mutex> lock(dialog_mutex_);
        if (dialog_open_) return;
        dialog_open_ = true;
    }
    static const SDL_DialogFileFilter filters[] = {
        {"Arcade romset (offroad.zip), SNES or NES dump", "zip;sfc;smc;nes"},
        {"Arcade romset (offroad.zip)", "zip"},
        {"SNES dump (USA, Europe or Japan)", "sfc;smc;zip"},
        {"NES dump (USA or Europe)", "nes;zip"}};
    if (std::getenv("OFFROAD_UI_SCRIPT")) return;  // a scripted check opens no windows on the desk it runs on
    SDL_ShowOpenFileDialog(on_dialog, this, window_, filters, int(std::size(filters)), nullptr, false);
#endif
}

void App::save() {
    if (config_file_.empty()) return;
    const bool ok = save_settings(config_file_, settings_);
    if (!ok && !save_failed_) {
        SDL_Log("Settings can't be saved to %s", path_to_utf8(config_file_).c_str());
        show_toast("Your settings can't be saved: is the disk full?");
    }
    save_failed_ = !ok;
}

void App::handle(Action a) {
    launch_input_ns_ = SDL_GetTicksNS();
    if (editing_address_ && typing_action(a)) return;
    if (show_pads_ && a != Action::Menu && a != Action::Back && a != Action::ToggleControllerTest && a != Action::CycleSteerMode &&
        a != Action::ToggleFullscreen)
        return;  // being tried out, not used
    // Resting on the launch screen: the first press only brings the menu back.
    if (launch_resting_ && launch_screen() &&
        (a == Action::Confirm || a == Action::Back || a == Action::Up || a == Action::Down ||
         a == Action::Left || a == Action::Right || a == Action::Menu || a == Action::SystemBack)) {
        launch_resting_ = false;
        return;
    }
    switch (a) {
        case Action::ToggleView:
            settings_.original_view = !settings_.original_view;
            view_toggled_ns_ = SDL_GetTicksNS();
            save();
            break;
        case Action::ToggleHud: settings_.show_hud = !settings_.show_hud; save(); break;
        case Action::ToggleControllerTest: show_pads_ = !show_pads_; break;
        case Action::CycleSteerMode:
            settings_.steer_mode = SteerMode((int(settings_.steer_mode) + 1) % 3);
            configure_input();
            save();
            break;
        case Action::CycleScale:
            settings_.enhanced.scale = ScaleMode((int(settings_.enhanced.scale) + 1) % 3);
            save();
            break;
        case Action::CycleScanlines:
            settings_.enhanced.scanlines = settings_.enhanced.scanlines == 0 ? 35 : settings_.enhanced.scanlines < 70 ? 70 : 0;
            save();
            break;
        case Action::ToggleBlend: settings_.enhanced.frame_blend = !settings_.enhanced.frame_blend; save(); break;
        case Action::ToggleVsync:
            settings_.vsync = !settings_.vsync;
            SDL_SetRenderVSync(renderer_, settings_.vsync ? 1 : 0);
            save();
            break;
        case Action::CycleSpeed: {
            if (online()) { show_toast("Not during online play"); break; }
            const double s = settings_.speed_percent;
            settings_.speed_percent = s == 100.0 ? k60HzLockPercent : (s > 60.0 && s < 100.0) ? 50.0 : 100.0;
            clock_.set_speed_percent(effective_speed());
            save();
            break;
        }
        case Action::CycleVolume:
            settings_.volume = settings_.volume >= 100 ? 0 : std::min(100, (settings_.volume / 25 + 1) * 25);
            save();
            break;
        case Action::ToggleFullscreen: {
            const bool fs = (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
            SDL_SetWindowFullscreen(window_, !fs);
            settings_.fullscreen = !fs;
            save();
            break;
        }
        case Action::Confirm:
            if (page_ != Page::Closed) menu_activate(0);
            else if (launch_visible()) launch_press(title_hover_);
            else if (!machine_) open_romset_dialog();
            break;
        case Action::Menu:
            if (trial_ == TrialStage::Loading) break;
            if (show_pads_) show_pads_ = false;  // back to the page it was opened from
            else if (page_ == Page::TrialDone) menu_back();  // the finished race doesn't go on
            else if (page_ != Page::Closed) close_menu();
            else if (launch_visible()) title_hover_ = int(launch_ids().size()) - 1;  // the main menu has no pause: on to Exit
            else if (building()) {  // closed and opened again within a frame
                builder_->rest();
                open_menu(Page::BuildMenu);
            } else if (net_ && !net_->running()) {  // waiting: that page says for what
                open_menu(Page::Online);
                menu_sel_ = -1;
                menu_move(1);
            } else if (machine_) open_menu(Page::Pause);
            else running_ = false;  // nothing to pause on the romset screen
            break;
        case Action::Back:
            if (show_pads_) show_pads_ = false;
            else if (page_ != Page::Closed) menu_back();
            else if (launch_visible()) title_hover_ = int(launch_ids().size()) - 1;
            break;
        case Action::SystemBack:
            handle(page_ != Page::Closed || launch_visible() ? Action::Back : Action::Menu);
            break;
        case Action::Up:
            if (page_ != Page::Closed) menu_move(-1);
            else if (launch_visible()) title_hover_ = std::max(0, title_hover_ - 1);
            break;
        case Action::Down:
            if (page_ != Page::Closed) menu_move(1);
            else if (launch_visible()) title_hover_ = std::min(int(launch_ids().size()) - 1, title_hover_ + 1);
            break;
        case Action::Left: if (page_ != Page::Closed) menu_activate(-1); break;
        case Action::Right: if (page_ != Page::Closed) menu_activate(1); break;
    }
}

// --- menus -------------------------------------------------------------------------------

namespace {
const char* on_off(bool b) { return b ? "On" : "Off"; }

// The keyboard's gas keys on the consoles: the binding without the Up and Down arrows, which
// are the D-pad there ("Up,Z" -> "Z").
std::string snes_gas_keys(const Settings& st) {
    const std::string& all = st.keys[std::size_t(Bind::Gas)];
    std::string out;
    for (std::size_t pos = 0; pos <= all.size();) {
        const std::size_t end = std::min(all.find(',', pos), all.size());
        const std::string k = all.substr(pos, end - pos);
        if (!k.empty() && k != "Up" && k != "Down") out += (out.empty() ? "" : ",") + k;
        pos = end + 1;
    }
    return out;
}
} // namespace

bool App::sure(Item it) {
    const bool again = sure_ && sure_->item == it && sure_->row == menu_sel_;
    if (again) sure_.reset();
    else sure_ = Sure{it, menu_sel_};
    return again;
}

void App::select(Item it) {
    const auto items = menu_items();
    for (std::size_t i = 0; i < items.size(); ++i)
        if (items[i].first == it) menu_sel_ = int(i);
}

void App::open_menu(Page p, bool from_title) {
    sure_.reset();
    page_ = p;
    options_from_title_ = from_title;
    menu_sel_ = 0;
    show_pads_ = false;
}

void App::close_menu() {
    page_ = Page::Closed;
    launch_page_ = Page::Closed;
    sure_.reset();
    stop_typing();
    clock_.reset();  // no catching up on the time spent in the menu
}

std::vector<std::pair<App::Item, MenuLine>> App::menu_items() const {
    std::vector<std::pair<Item, MenuLine>> v;
    if (page_ == Page::Pause && drive_) {
        v.push_back({Item::Resume, {"Resume"}});
        v.push_back({Item::TrialAgain, {"Start Again"}});
        v.push_back({Item::DriveEnd, {"Back to the Track Builder"}});
        v.push_back({Item::Options, {"Options"}});
        v.push_back({Item::ToHowTo, {"How to Play"}});
        v.push_back({Item::Exit, {"Exit Game"}});
    } else if (page_ == Page::Builder) {
        v.push_back({Item::BuildNew, {"New Track"}});
        v.push_back({Item::BuildNewWide, {"New Widescreen Track"}});
        for (const int i : builder_rows()) {
            const CustomTrack& c = custom_tracks_[std::size_t(i)];
            v.push_back({Item::BuildOpen, {c.desc.name, c.file.empty() ? "Example" : "Yours"}});
        }
        v.push_back({Item::Back, {"Back"}});
        for (const char* t : {"Draw a road, put jumps, water and rocks on it, and drive it at once.", "",
                              "Your tracks are raced in Time Trial, after the game's own eight. Opening an example makes a copy."}) {
            MenuLine l{t};
            l.info = true;
            v.push_back({Item::Info, l});
        }
    } else if (page_ == Page::BuildMenu && builder_) {
        const bool changed = builder_->editor().changed() || builder_->file.empty();
        v.push_back({Item::Resume, {"Back to the Track"}});
        v.push_back({Item::BuildDrive, {"Test Drive"}});
        v.push_back({Item::BuildSave, {"Save", changed ? "" : "Saved"}});
        if (!builder_->file.empty()) {
            v.push_back({Item::BuildCopy, {"Save as Another Track"}});
            v.push_back({Item::BuildDelete, {asked(Item::BuildDelete) ? "Delete It for Good? Press Again" : "Delete This Track"}});
        }
        if (changed) v.push_back({Item::BuildSaveLeave, {"Save and Leave"}});
        v.push_back({Item::BuildLeave, {changed ? "Leave without Saving" : "Leave the Track Builder"}});
    } else if (page_ == Page::Pause && trial_ != TrialStage::Off) {
        v.push_back({Item::Resume, {"Resume"}});
        v.push_back({Item::TrialAgain, {"Restart Run"}});
        v.push_back({Item::Options, {"Options"}});
        v.push_back({Item::ToHowTo, {"How to Play"}});
        v.push_back({Item::TrialNewTrack, {"Choose Another Track"}});
        v.push_back({Item::TrialQuit, {"End Time Trial"}});
        v.push_back({Item::Exit, {"Exit Game"}});
    } else if (page_ == Page::TimeTrial) {
        const auto& times = best_times_.list(trial_track());
        auto note = [&](const std::string& text) {
            MenuLine l{text};
            l.info = true;
            v.push_back({Item::Info, l});
        };
        v.push_back({Item::TrialTrack, {"Track", trial_layout_name(trial_layout_), true}});
        v.push_back({Item::TrialDirection,
                     {"Direction", !trial_has_reverse() ? "Forward only" : trial_reverse_ ? "Reverse" : "Forward", true}});
        v.push_back({Item::TrialGhost, {"Ghost", settings_.trial_ghost ? "On" : "Off", true}});
        v.push_back({Item::TrialStart, {"Start"}});
        v.push_back({Item::ToBestTimes, {"Best Times"}});
        v.push_back({Item::Back, {"Back"}});
        std::error_code ec;
        const bool has_ghost = std::filesystem::exists(ghost_path(trial_track()), ec);
        if (times.empty()) {
            note("No times on " + trial_track_name(trial_track()) + " yet.");
            note("Four laps alone in a new player's stock truck,");
            note("so times can be compared.");
        } else {
            note("Best on " + trial_track_name(trial_track()) + ":");
            for (std::size_t i = 0; i < times.size(); ++i)
                note(std::to_string(i + 1) + ".  " + trial_time_text(times[i].ticks) + "   " + times[i].date);
            if (has_ghost && settings_.trial_ghost) note("The ghost of your best run races with you.");
        }
    } else if (page_ == Page::TrialDone) {
        auto info = [&](const std::string& label, const std::string& value) {
            MenuLine l{label, value};
            l.info = true;
            v.push_back({Item::Info, l});
        };
        const auto& times = best_times_.list(trial_track());  // none for a test drive
        info(trial_track_name(trial_track()), trial_time_text(trial_ticks_));
        if (trial_place_ == 0) info("A new best time!", settings_.trial_ghost ? "Ghost saved" : "");
        else if (!times.empty()) info("Best", trial_time_text(times.front().ticks));
        if (drive_) {
            v.push_back({Item::DriveEnd, {"Back to the Track Builder"}});
            v.push_back({Item::TrialAgain, {"Drive Again"}});
            return v;
        }
        if (trial_place_ > 0) info("Among your best times:", std::to_string(trial_place_ + 1) + " of " + std::to_string(times.size()));
        v.push_back({Item::TrialAgain, {"Race Again"}});
        v.push_back({Item::TrialNewTrack, {"Choose Another Track"}});
        v.push_back({Item::TrialQuit, {"Main Menu"}});
    } else if (page_ == Page::BestTimes) {
        const int n = trial_layouts();
        const bool snes = edition_ == Edition::Snes;
        for (int layout = 0; layout < n; ++layout) {
            auto best = [&](int track) {
                const auto& t = best_times_.list(track);
                return t.empty() ? std::string("--:--.--") : trial_time_text(t.front().ticks);
            };
            const bool reverse = !snes || !snes_ || snes_->race_for(layout, true) >= 0;
            MenuLine l{trial_layout_name(layout), best(layout) + "   R " + (reverse ? best(layout + n) : std::string("        "))};
            l.info = true;
            v.push_back({Item::Info, l});
        }
        int own = 0;  // the player's own tracks that have a time
        for (const CustomTrack& c : custom_tracks_)
            if (const auto& t = best_times_.list(c.key); !t.empty() && edition_ == Edition::Arcade && own++ < 8) {
                MenuLine l{c.desc.name, trial_time_text(t.front().ticks) + "   R " + "        "};
                l.info = true;
                v.push_back({Item::Info, l});
            }
        v.push_back({Item::Back, {"Back"}});
    } else if (page_ == Page::Pause) {
        v.push_back({Item::Resume, {"Resume"}});
        if (net_) {
            v.push_back({Item::ToOnline, {"Online Play"}});
        } else {
            std::error_code ec;
            const bool have = std::filesystem::exists(slot_path(slot_), ec);
            v.push_back({Item::SaveState, {asked(Item::SaveState) ? "Press Again to Replace" : "Save State", "Slot " + std::to_string(slot_), true}});
            v.push_back({Item::LoadState, {"Load State", slot_label(slot_), true, have}});
        }
        v.push_back({Item::Options, {"Options"}});
        v.push_back({Item::ToHowTo, {"How to Play"}});
        if (!net_) v.push_back({Item::Edition, {"Version", edition_label(), true}});
        v.push_back({Item::ControllerTest, {"Controller Test"}});
        if (!net_ && in_game()) v.push_back({Item::ToMain, {asked(Item::ToMain) ? "Press Again to End It" : "Main Menu"}});
        v.push_back({Item::Exit, {asked(Item::Exit) ? "Press Again to End It" : "Exit Game"}});
    } else if (page_ == Page::Options) {
        v.push_back({Item::ToDisplay, {"Display"}});
        if (arcade_ || hd_art_fits()) v.push_back({Item::ToHdArt, {"HD Art"}});
        v.push_back({Item::ToSound, {"Sound"}});
        v.push_back({Item::ToControls, {"Controls"}});
        v.push_back({Item::ToPlayers, {"Players"}});
        v.push_back({Item::ToGameplay, {"Gameplay"}});
        v.push_back({Item::ToOnline, {"Online Play"}});
        v.push_back({Item::ToMods, {"Mods"}});
        v.push_back({Item::ToRa, {"RetroAchievements"}});
        v.push_back({Item::ToHowTo, {"How to Play"}});
        v.push_back({Item::Back, {"Back"}});
    } else if (page_ == Page::Display) {
        const auto& e = settings_.enhanced;
        static const char* scales[] = {"Integer", "Fit", "Stretch"};
        static const char* filters[] = {"Nearest", "Sharp", "Smooth"};
        auto pct = [](int v) { return std::to_string(v) + "%"; };
        v.push_back({Item::View, {"View", settings_.original_view ? "Original" : "Enhanced", true}});
        v.push_back({Item::Scale, {"Scale (Enhanced)", scales[int(e.scale)], true}});
        v.push_back({Item::Filter, {"Pixel Filter (Enhanced)", filters[int(e.filter)], true}});
        v.push_back({Item::Crt, {"CRT Look (Enhanced)", on_off(e.crt), true}});
        v.push_back({Item::Scanlines, {"Scanlines (Enhanced)", e.scanlines ? pct(e.scanlines) : "Off", true}});
        v.push_back({Item::Brightness, {"Brightness (Enhanced)", (e.brightness > 0 ? "+" : "") + std::to_string(e.brightness), true}});
        v.push_back({Item::Contrast, {"Contrast (Enhanced)", pct(e.contrast), true}});
        v.push_back({Item::Saturation, {"Colour (Enhanced)", pct(e.saturation), true}});
        {
            char g[16];
            std::snprintf(g, sizeof g, "%.1f", double(e.gamma) / 100.0);
            v.push_back({Item::Gamma, {"Gamma (Enhanced)", g, true}});
        }
        static const char* cvd[] = {"Off", "Protan (red-weak)", "Deutan (green-weak)", "Tritan (blue-weak)"};
        v.push_back({Item::ColourBlind, {"Colour-Blind Filter", cvd[int(settings_.colour_filter)], true}});
        v.push_back({Item::Blend, {"Frame Blending (Enhanced)", on_off(e.frame_blend), true}});
        v.push_back({Item::Border, {"Border (Enhanced)", e.blur_border ? "Blurred" : "Black", true}});
        {
            std::string pack = settings_.hd_pack.empty() ? "Off" : settings_.hd_pack;
            if (!settings_.hd_pack.empty() && !hd_error_.empty()) pack += " (not loaded)";
            v.push_back({Item::HdPack, {"HD Pack (Enhanced)", pack, true}});
            v.push_back({Item::DumpTiles, {"Dump Tiles for Packs", on_off(dumper_ != nullptr), true}});
        }
        if (!kAndroid) {  // no librashader there
            // A folder of presets, then a preset in it.
            const std::string& sh = settings_.shader;
            const std::size_t slash = sh.rfind('/');
            std::string folder = sh.empty() ? "Off" : slash == std::string::npos ? "(top)" : sh.substr(0, slash);
            if (!sh.empty() && !shader_error_.empty()) folder += " (not loaded)";
            v.push_back({Item::ShaderFolder, {"Shader (Enhanced)", folder, true}});
            if (!sh.empty()) {
                std::string name = slash == std::string::npos ? sh : sh.substr(slash + 1);
                if (name.size() > 7 && name.compare(name.size() - 7, 7, ".slangp") == 0) name.resize(name.size() - 7);
                v.push_back({Item::ShaderPreset, {"Shader Preset", name, true}});
            }
        }
        v.push_back({Item::Vsync, {"VSync", on_off(settings_.vsync), true}});
        const std::string game_rate = "Game Rate (" + std::to_string(int(std::lround(machine_ ? machine_->frame_rate_hz() : timing::kFrameRateHz))) + " Hz)";
        const std::string limits[] = {"Screen Rate", game_rate, "Off"};
        v.push_back({Item::FrameLimit, {"Frame Limit", limits[int(settings_.frame_limit)], true}});
        if (!kAndroid) v.push_back({Item::Fullscreen, {"Fullscreen", on_off((SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0), true}});
        v.push_back({Item::UiScale, {"Menu Size", pct(settings_.ui_scale), true}});
        v.push_back({Item::Hud, {"Stats Overlay", on_off(settings_.show_hud), true}});
        v.push_back({Item::Back, {"Back"}});
    } else if (page_ == Page::Sound) {
        v.push_back({Item::Volume, {"Volume", settings_.volume ? std::to_string(settings_.volume) + "%" : "Muted", true}});
        if (machine_ && machine_->splits_sound()) {
            v.push_back({Item::MusicVolume, {"Music", settings_.music_volume ? std::to_string(settings_.music_volume) + "%" : "Off", true}});
            v.push_back({Item::EffectsVolume, {"Effects", settings_.effects_volume ? std::to_string(settings_.effects_volume) + "%" : "Off", true}});
        }
        // The cabinet character is the arcade speaker's; the SNES has its own stereo.
        if (!snes_playing()) {
            if (!nes_playing()) v.push_back({Item::SoundChar, {"Sound", settings_.sound == SoundCharacter::Cabinet ? "Cabinet" : "Clean", true}});
            v.push_back({Item::Stereo, {"Stereo", settings_.stereo_wide ? "Wide" : "Mono", true}});
        } else {
            v.push_back({Item::Stereo, {"Stereo", settings_.stereo_wide ? "Stereo" : "Mono", true}});
        }
        static const char* lat[] = {"Low (40 ms)", "Normal (60 ms)", "Safe (100 ms)"};
        v.push_back({Item::Latency, {"Audio Latency", lat[std::clamp(settings_.audio_latency, 0, 2)], true}});
        std::string out = settings_.audio_device.empty() ? "System Default" : settings_.audio_device;
        if (out.size() > 28) out = out.substr(0, 26) + "..";
        v.push_back({Item::AudioOut, {"Output", out, true}});
        v.push_back({Item::Back, {"Back"}});
    } else if (page_ == Page::Controls) {
        // The consoles steer with the D-pad (or the stick, as one): gyro, trackpad and
        // sensitivity are the arcade's dial.
        if (!console_playing()) {
            static const char* steer[] = {"Stick", "Gyro", "Trackpad"};
            v.push_back({Item::Steering, {"Steering", steer[int(settings_.steer_mode) % 3], true}});
            v.push_back({Item::SteerSens, {"Steering Sensitivity", std::to_string(settings_.steer_sensitivity) + "%", true}});
            v.push_back({Item::SteerInvert, {"Invert Gyro Steering", on_off(settings_.steer_invert), true}});
        }
        v.push_back({Item::Rumble, {"Rumble", settings_.rumble ? std::to_string(settings_.rumble) + "%" : "Off", true}});
        v.push_back({Item::ToKeys, {"Keyboard Keys"}});
        v.push_back({Item::ToButtons, {"Controller Buttons"}});
        v.push_back({Item::ToWheel, {"Wheel and Pedals"}});
        v.push_back({Item::ControllerTest, {"Controller Test"}});
        v.push_back({Item::Back, {"Back"}});
    } else if (page_ == Page::Keys || page_ == Page::Buttons) {
        const bool pad = page_ == Page::Buttons;
        const SDL_GamepadType type = input_.first_pad_type();
        for (int i = 0; i < kBindCount; ++i) {
            const Bind b = Bind(i);
            if (pad ? !bind_on_pad(b) : !bind_on_keyboard(b)) continue;
            std::string value = pad ? pad_symbol(settings_.pad_buttons[std::size_t(i)], type)
                                    : keys_symbols(settings_.keys[std::size_t(i)]);
            if (capture_bind_ == i) value = pad ? "Press a button..." : "Press a key...";
            v.push_back({Item(int(Item::BindLeft) + i), {bind_title(b), value}});
        }
        v.push_back({Item::ResetBinds, {"Reset to Defaults"}});
        v.push_back({Item::Back, {"Back"}});
    } else if (page_ == Page::WheelSetup) {
        const Wheel& wheel = input_.wheel();
        v.push_back({Item::WheelAll, {"Set Up Every Control"}});
        for (int i = 0; i < kWheelBindCount; ++i) {
            const WheelBind b = WheelBind(i);
            v.push_back({Item(int(Item::WheelSteer) + i), {wheel_bind_title(b), capture_wheel_ == i ? "Waiting..." : wheel.control_text(b)}});
        }
        if (!console_playing()) v.push_back({Item::WheelFeel, {"Steers Like", settings_.wheel_free_spin ? "The Cabinet" : "A Car", true}});
        if (console_playing() || !settings_.wheel_free_spin)
            v.push_back({Item::WheelLock, {"Full Steering At", std::to_string(settings_.wheel_lock) + "%", true}});
        v.push_back({Item::WheelForce, {"Force Feedback", settings_.wheel_force ? std::to_string(settings_.wheel_force) + "%" : "Off", true}});
        v.push_back({Item::WheelPlayer, {"Drives For", "Player " + std::to_string(settings_.wheel_player + 1), true}});
        v.push_back({Item::WheelReset, {"Reset to Defaults"}});
        v.push_back({Item::Back, {"Back"}});
    } else if (page_ == Page::Players) {
        const auto& pads = input_.pads();
        const int seats = machine_ ? machine_->players() : 3;
        for (int p = 0; p < seats; ++p) {
            const PadInfo* pad = p < int(pads.size()) && pads[std::size_t(p)].pad ? &pads[std::size_t(p)] : nullptr;
            std::string who = pad ? pad->name : p == 0 ? "Keyboard" : p < int(pads.size()) && pads[std::size_t(p)].left ? "Unplugged" : "No controller";
            if (p == 0 && pad) who += " + keyboard";
            if (input_.wheel().connected() && input_.wheel().player() == p) who += " + wheel";
            if (input_.claiming_seat() == p) who = "Press a button...";
            const Item seat = Item(int(Item::Seat1) + p);
            v.push_back({seat, {"Player " + std::to_string(p + 1), who, true}});
        }
        v.push_back({Item::Back, {"Back"}});
    } else if (page_ == Page::Gameplay) {
        const double sp = settings_.speed_percent;
        const char* speed = sp == 100.0 ? (console_playing() ? "Normal" : "Arcade") : (sp > 60.0 && sp < 100.0) ? "60 Hz Lock" : "Half";
        v.push_back({Item::Speed, {"Game Speed", speed, true}});
        v.push_back({Item::Rewind, {"Rewind", on_off(settings_.rewind), true}});
        static const char* ahead[] = {"Off", "1 Frame", "2 Frames"};
        v.push_back({Item::RunAhead, {"Run-Ahead", ahead[std::clamp(settings_.run_ahead, 0, 2)], true}});
        v.push_back({Item::PauseUnfocused, {"Pause in Background", on_off(settings_.pause_unfocused), true}});
        v.push_back({Item::Hints, {"Control Hints", on_off(settings_.control_hints), true}});
        const bool arcade = !console_playing() && report_ && report_->available.size() > 1;
        if (arcade || (console_playing() && releases_.size() > 1)) {
            const std::string now = arcade ? game_set(romset_.version).title : releases_[0].region;
            const bool other = !version_choice_.empty() && version_choice_ != now;
            v.push_back({Item::GameVersion, {asked(Item::GameVersion) ? "Press Again to End It" : other ? "Press to Restart as" : arcade ? "Arcade Revision" : "Cartridge",
                                             other ? version_choice_ : now, true}});
        }
        v.push_back({Item::Recompile, {"Recompiled Code", on_off(settings_.recompile), true}});
        v.push_back({Item::Back, {"Back"}});
    } else if (page_ == Page::Ra) {
        auto info = [&](const std::string& text) {
            MenuLine l{text};
            l.info = true;
            v.push_back({Item::Info, l});
        };
        info("Powered by RetroAchievements (retroachievements.org)");
        info("Its achievements for the SNES version, in casual mode.");
        v.push_back({Item::RaEnable, {"RetroAchievements", on_off(settings_.retroachievements), true}});
        if (settings_.retroachievements != ach_.ra_running()) {
            info(settings_.retroachievements ? "On from the next time the game starts." : "Off from the next start.");
        } else if (ach_.ra_running()) {
            const int st = ach_.ra_status();
            if (st == RL_RA_SIGNED_OUT || st == RL_RA_SIGNING_IN) {
                const bool typing_user = editing_address_ && typing_into_ == &ra_user_;
                const bool typing_pass = editing_address_ && typing_into_ == &ra_password_;
                v.push_back({Item::RaUser, {typing_user ? "User Name" + typing_end() : "User Name",
                                            ra_user_.empty() && !typing_user ? "(type it)" : ra_user_ + (typing_user ? "_" : "")}});
                v.push_back({Item::RaPassword, {typing_pass ? "Password" + typing_end() : "Password",
                                                ra_password_.empty() && !typing_pass ? "(type it)"
                                                    : std::string(ra_password_.size(), '*') + (typing_pass ? "_" : "")}});
                v.push_back({Item::RaSignIn, {st == RL_RA_SIGNING_IN ? "Signing In..." : "Sign In", "", false,
                                              st == RL_RA_SIGNED_OUT && !ra_user_.empty() && !ra_password_.empty()}});
                info("The password is sent once; only RetroAchievements' token is kept.");
            } else {
                info("Signed in as " + ach_.ra_user());
                if (st == RL_RA_ACTIVE) info(ach_.ra_game() + ": " + ach_.ra_progress());
                else if (st == RL_RA_LOADING) info("Looking up the game...");
                else if (st == RL_RA_NO_GAME) info("RetroAchievements doesn't know this copy of the game.");
                else info(snes_ ? "Play the SNES version to start." : "Add the SNES version to play for them.");
                v.push_back({Item::RaSignOut, {"Sign Out"}});
            }
        }
        v.push_back({Item::Back, {"Back"}});
    } else if (page_ == Page::Mods) {
        auto info = [&](const std::string& text) {
            MenuLine l{text};
            l.info = true;
            v.push_back({Item::Info, l});
        };
        const auto on = split_mod_list(settings_.mods);
        if (mods_found_.empty()) {
            info("No mods yet. Put each mod in its own folder in the mods folder:");
            info(path_to_utf8(mods_dir()));
        } else {
            info("Switching a mod restarts the game.");
            info("Modded games keep their own saves; achievements count as Casual.");
            for (const auto& m : mods_found_) {
                const bool enabled = std::find(on.begin(), on.end(), m.id) != on.end();
                std::string label = m.title;
                if (!m.version.empty()) label += " " + m.version;
                std::string which;
                if (!m.arcade_patches.empty()) which = "arcade";
                if (!m.snes_patches.empty()) which += which.empty() ? "SNES" : ", SNES";
                if (!m.nes_patches.empty()) which += which.empty() ? "NES" : ", NES";
                label += " (" + which + ")";
                if (asked(Item::Mod) && sure_->row == int(v.size())) label = "Press Again to Restart";
                v.push_back({Item::Mod, {label, on_off(enabled), true, !online()}});
            }
        }
        for (std::size_t i = 0; i < mod_errors_.size() && i < 3; ++i) info("Not applied: " + mod_errors_[i]);
        if (!kAndroid) v.push_back({Item::AddMods, {"Add Mods...", "", false, !online()}});
        // In Steam's big-screen modes there's no file manager to open the folder in.
        if (!big_screen_ && !kAndroid) v.push_back({Item::OpenModsFolder, {"Open Mods Folder"}});
        v.push_back({Item::Back, {"Back"}});
    } else if (page_ == Page::AddMods) {
        auto info = [&](const std::string& text) {
            MenuLine l{text};
            l.info = true;
            v.push_back({Item::Info, l});
        };
        if (mod_sources_.empty()) {
            info("No mods found in Downloads or on a USB stick or SD card.");
            info("A mod is a folder with a mod.ini or patches, a .zip of one, or a lone .ips or .bps patch.");
        } else {
            info("Pick a mod to copy it into the game. Then switch it on in Mods.");
        }
        for (const auto& m : mod_sources_) {
            const char* kind = m.kind == ModSource::Kind::Zip ? " (zip)" : m.kind == ModSource::Kind::Patch ? " (patch)" : "";
            v.push_back({Item::AddModSource, {m.name + kind, m.place}});
        }
        v.push_back({Item::RescanSources, {"Look Again"}});
        v.push_back({Item::Back, {"Back"}});
    } else if (page_ == Page::HdOffer || page_ == Page::HdArt) {
        auto info = [&](const std::string& text, const std::string& value = {}) {
            MenuLine l{text, value};
            l.info = true;
            v.push_back({Item::Info, l});
        };
        auto mb = [](std::uint64_t n) { return std::to_string(std::max<std::uint64_t>(1, (n + 500'000) / 1'000'000)) + " MB"; };
        const HdArtState& s = hd_art_state_;
        const auto p = hd_art_.progress();
        const bool update = s.installed && !s.current;
        if (page_ == Page::HdOffer) {
            if (update) {
                info("There is newer HD art for this version of the game.");
                info("It downloads while you play.");
            } else {
                info("New art for every track and truck, on all three versions.");
                info("The game plays the same, and " + input_.button_symbols().view + " shows the original picture.");
                info("It comes from GitHub.");
            }
            v.push_back({Item::HdArtGet, {(update ? "Update: " : "Install: ") + mb(s.to_fetch) + " download"}});
            v.push_back({Item::HdArtLater, {"Not Now"}});
        } else {
            if (p.stage == HdArtInstaller::Stage::Working) {
                const int pct = p.total ? int(p.done * 100 / p.total) : 0;
                info("Downloading", std::to_string(pct) + "% of " + mb(p.total));
                info("You can play on. HD switches on by itself when it is done.");
                v.push_back({Item::HdArtStop, {"Stop"}});
            } else {
                if (s.current) info("Installed", mb(s.installed_size));
                else if (update) info("Newer art is ready", mb(s.to_fetch));
                else if (s.fetched > 0) info("Partly downloaded", mb(s.to_fetch) + " to go");
                else info("New art for the tracks and trucks of the arcade, SNES and NES versions.");
                if (!hd_art_error_.empty()) {
                    info("The download stopped: " + hd_art_error_ + ".");
                    if (s.fetched > 0) info("What has downloaded so far is kept.");
                } else if (!net::http_available()) {
                    info("Downloading needs libcurl, which this system doesn't have.");
                }
                if (!s.current)
                    v.push_back({Item::HdArtGet, {(!hd_art_error_.empty() ? "Try Again" : s.fetched > 0 ? "Continue" : update ? "Update" : "Install") +
                                                      (": " + mb(s.to_fetch) + " download"), "", false, net::http_available()}});
                if (s.installed) v.push_back({Item::HdArtUse, {"HD Art", on_off(settings_.hd_pack == kHdArtFolder), true}});
                if (s.installed || s.fetched > 0)
                    v.push_back({Item::HdArtRemove, {asked(Item::HdArtRemove) ? "Remove: press again to be sure" : "Remove"}});
            }
            v.push_back({Item::Back, {"Back"}});
        }
    } else if (page_ == Page::Online) {
        auto info = [&](const std::string& text) {
            MenuLine l{text};
            l.info = true;
            v.push_back({Item::Info, l});
        };
        if (!net_) {
            info(std::string(machine_ && machine_->players() > 3 ? "Race up to three friends" : machine_ && machine_->players() > 2 ? "Race one or two friends" : "Race a friend") +
                 " over the internet or a home network.");
            info(machine_ && machine_->players() > 2 ? "One hosts and reads out a code; the others type it here and join."
                                                    : "One hosts and reads out a code; the other types it here and joins.");
            v.push_back({Item::NetHost, {"Host a Game"}});
            std::string addr = settings_.net_address.empty() ? std::string("(type it)") : settings_.net_address;
            if (editing_address_ && typing_into_ == &settings_.net_address) addr = settings_.net_address + "_";
            v.push_back({Item::NetAddress, {editing_address_ && typing_into_ == &settings_.net_address ? std::string("Code") + typing_end() : "Code or Address", addr}});
            v.push_back({Item::NetJoin, {"Join", "", false, !settings_.net_address.empty()}});
            v.push_back({Item::NetDelay, {"Input Delay (host)", std::to_string(settings_.net_delay) + (settings_.net_delay == 1 ? " frame" : " frames"), true}});
        } else {
            info(net_status());
            if (net_->running())
                for (int seat = 0; seat < net_->seats(); ++seat)
                    if (net_->present() >> seat & 1) info(net_player_line(seat));
            // The host's address, while there is room for another player.
            const unsigned full = (1u << net_->seats()) - 1;
            const net::Reach& reach = net_link_->reach();
            auto code = [&](const char* label) {
                const bool looking = reach.state == net::Reach::State::Looking && reach.code.empty();
                v.push_back({Item::NetCode, {label, looking ? "Looking..." : reach.code.empty() ? "None" : reach.code, false, !reach.code.empty()}});
            };
            if (net_host_ && net_->state() != net::SessionState::Syncing && (net_->present() & full) != full) {
                if (net_->running()) info("Room for another player, at any time.");
                if (!reach.text.empty()) info(reach.text);
                if (!reach.local_address.empty()) info("On your home network: " + reach.local_address);
                code("Your Code");
                const bool typing = editing_address_ && typing_into_ == &net_invite_;
                v.push_back({Item::NetInvite, {typing ? std::string("Friend's Code") + typing_end() : "Enter a Friend's Code",
                                               typing ? net_invite_ + "_" : net_link_->inviting() ? "Calling..." : ""}});
            } else if (!net_host_ && net_->state() == net::SessionState::Connecting) {
                if (!reach.text.empty()) info(reach.text);
                code("Your Code");
            }
            v.push_back({Item::NetLeave, {"Leave"}});
        }
        v.push_back({Item::Back, {"Back"}});
    } else if (page_ == Page::HowTo) {
        // The controls for the device used last: the keyboard, or that controller's buttons.
        const auto b = input_.button_symbols();
        auto info = [&](const char* what, const std::string& how) {
            MenuLine l{what, how};
            l.info = true;
            v.push_back({Item::Info, l});
        };
        auto keys = [&](Bind k) { return keys_symbols(settings_.keys[std::size_t(k)]); };
        if (console_playing()) {
            const std::string gas_keys = snes_gas_keys(settings_);
            const char* start = nes_playing() ? "Start" : "Start, and join on the driver screen";
            if (b.keyboard) {
                info(start, keys(Bind::Coin));
                info("Steer", keys(Bind::Left) + keys(Bind::Right));
                info("Move in menus", b.arrows);
                info("Gas", keys(Bind::Gas));
                info("Pick in menus", keys_symbols(gas_keys));
                info("Nitro (also picks)", keys(Bind::Nitro));
                if (rewind_works()) info("Rewind (hold)", keys(Bind::Rewind));
                info("Original / Enhanced view", b.view);
                info("Menu", b.menu);
            } else {
                info(start, b.coin);
                info("Steer, and move in menus", b.arrows + " or " + b.stick);
                info("Gas, and pick in menus", b.gas);
                info("Nitro (also picks)", b.nitro);
                if (rewind_works()) info("Rewind (hold)", b.rewind);
                info("Original / Enhanced view", b.view);
                info("Menu", b.menu);
            }
        } else if (b.keyboard) {
            info("Insert a coin and join", keys(Bind::Coin));
            info("Steer", keys(Bind::Left) + keys(Bind::Right));
            info("Gas", keys(Bind::Gas));
            info("Nitro", keys(Bind::Nitro));
            info("Pick (initials, Speed Shop)", b.arrows + " then " + b.nitro);
            info("Birth year 2000 or later", "Up past 30: 00-29");
            if (rewind_works()) info("Rewind (hold)", keys(Bind::Rewind));
            info("Original / Enhanced view", b.view);
            info("Menu", b.menu);
            info("Fullscreen", key_symbol(SDL_SCANCODE_F11) + " or " + key_symbol(SDL_SCANCODE_LALT) + key_symbol(SDL_SCANCODE_RETURN));
        } else {
            info("Insert a coin and join", b.coin);
            info("Steer", b.stick + " or " + b.left_right);
            info("Gas", b.gas);
            info("Nitro", b.nitro);
            info("Pick (initials, Speed Shop)", b.arrows + " or " + b.stick + " then " + b.nitro);
            info("Birth year 2000 or later", "Up past 30: 00-29");
            if (rewind_works()) info("Rewind (hold)", b.rewind);
            info("Original / Enhanced view", b.view);
            if (!b.steer_mode.empty()) info("Steering: stick, gyro, pad", b.steer_mode);
            info("Menu", b.menu);
        }
        v.push_back({Item::Back, {"Back"}});
    }
    return v;
}

void App::menu_move(int dir) {
    const auto items = menu_items();
    const int n = int(items.size());
    if (n == 0) return;
    sure_.reset();
    for (int i = 0; i < n; ++i) {
        menu_sel_ = (menu_sel_ + dir + n) % n;
        const MenuLine& l = items[std::size_t(menu_sel_)].second;
        if (l.enabled && !l.info) return;  // text-only lines are read, not picked
    }
}

void App::menu_back() {
    sure_.reset();
    input_.claim_seat(-1);
    if (page_ == Page::HdOffer) {  // not an answer to Play: back to the main menu
        leave_hd_offer(false);
        return;
    }
    if (launch_page_ != Page::Closed && page_ == launch_page_) {  // opened from the launch menu
        stop_typing();
        close_menu();
        return;
    }
    if (page_ == Page::TrialDone) {
        end_trial(drive_ ? Page::Closed : Page::TimeTrial);
        return;
    }
    if (page_ == Page::BestTimes) {
        page_ = Page::TimeTrial;
        menu_sel_ = 3;  // Best Times
        return;
    }
    if (page_ == Page::AddMods) {
        page_ = Page::Mods;
        menu_sel_ = 0;
        const auto items = menu_items();
        for (std::size_t i = 0; i < items.size(); ++i)
            if (items[i].first == Item::AddMods) menu_sel_ = int(i);
        return;
    }
    if (page_ == Page::HowTo && howto_from_ != Page::Options) {
        if (howto_from_ == Page::Pause) {
            page_ = Page::Pause;
            select(Item::ToHowTo);
        } else {
            close_menu();  // opened from the title screen
        }
    } else if (page_ == Page::Keys || page_ == Page::Buttons || page_ == Page::WheelSetup) {
        // Back on the entry just left, in Controls.
        const Item from = page_ == Page::Keys ? Item::ToKeys : page_ == Page::Buttons ? Item::ToButtons : Item::ToWheel;
        page_ = Page::Controls;
        const auto items = menu_items();
        for (std::size_t i = 0; i < items.size(); ++i)
            if (items[i].first == from) menu_sel_ = int(i);
    } else if (page_ == Page::Display || page_ == Page::Sound || page_ == Page::Controls || page_ == Page::Players ||
               page_ == Page::Gameplay || page_ == Page::Online || page_ == Page::Mods || page_ == Page::Ra ||
               page_ == Page::HowTo || page_ == Page::HdArt) {
        // Back on the Options page, with the page just left selected.
        stop_typing();
        const Item from = page_ == Page::Display ? Item::ToDisplay : page_ == Page::Sound ? Item::ToSound
                        : page_ == Page::Controls ? Item::ToControls : page_ == Page::Players ? Item::ToPlayers
                        : page_ == Page::Gameplay ? Item::ToGameplay : page_ == Page::Online ? Item::ToOnline
                        : page_ == Page::Mods ? Item::ToMods : page_ == Page::Ra ? Item::ToRa
                        : page_ == Page::HdArt ? Item::ToHdArt : Item::ToHowTo;
        page_ = Page::Options;
        menu_sel_ = 0;
        const auto items = menu_items();
        for (std::size_t i = 0; i < items.size(); ++i)
            if (items[i].first == from) menu_sel_ = int(i);
    } else if (page_ == Page::Options && !options_from_title_) {
        page_ = builder_ && !drive_ ? Page::BuildMenu : Page::Pause;
        select(Item::Options);
    } else {
        close_menu();
    }
}

void App::menu_activate(int dir) {
    const auto items = menu_items();
    if (menu_sel_ < 0 || menu_sel_ >= int(items.size())) return;
    const auto& [item, line] = items[std::size_t(menu_sel_)];
    if (!line.enabled) return;
    if (sure_ && (sure_->item != item || sure_->row != menu_sel_ || dir != 0)) sure_.reset();
    const int step = dir == 0 ? 1 : dir;
    auto cycle = [&](int v, int n) { return ((v + step) % n + n) % n; };
    switch (item) {
        case Item::Resume: if (dir == 0) close_menu(); return;
        case Item::TrialTrack:
            trial_layout_ = (trial_layout_ + (dir < 0 ? -1 : 1) + trial_choices()) % trial_choices();
            return;
        case Item::TrialDirection:
            if (trial_has_reverse()) trial_reverse_ = !trial_reverse_;
            return;
        case Item::TrialGhost: settings_.trial_ghost = !settings_.trial_ghost; break;
        case Item::TrialStart: if (dir == 0) start_trial(); return;
        case Item::ToBestTimes:
            if (dir == 0) {
                page_ = Page::BestTimes;
                menu_sel_ = int(menu_items().size()) - 1;
            }
            return;
        case Item::TrialAgain: if (dir == 0) restart_trial(); return;
        case Item::DriveEnd: if (dir == 0) end_trial(Page::Closed); return;
        case Item::BuildNew: if (dir == 0) open_builder(track::starter_track(false), {}); return;
        case Item::BuildNewWide: if (dir == 0) open_builder(track::starter_track(true), {}); return;
        case Item::BuildOpen:
            if (dir == 0) {
                const auto rows = builder_rows();
                const int i = menu_sel_ - 2;  // after the two new ones
                if (i >= 0 && i < int(rows.size())) {
                    const CustomTrack c = custom_tracks_[std::size_t(rows[std::size_t(i)])];
                    open_builder(c.desc, c.file);
                }
            }
            return;
        case Item::BuildDrive: if (dir == 0) { close_menu(); start_drive(); } return;
        case Item::BuildSave: if (dir == 0 && save_track(false)) close_menu(); return;
        case Item::BuildCopy: if (dir == 0 && save_track(true)) close_menu(); return;
        case Item::BuildDelete:
            if (dir != 0) return;
            if (!sure(Item::BuildDelete)) return;
            {
                std::error_code ec;
                const std::string name = builder_->editor().track().name;
                std::filesystem::remove(tracks_dir() / path_from_utf8(builder_->file), ec);
                show_toast(ec ? "Couldn't delete the track" : name + " deleted");
                if (!ec) leave_builder();
            }
            return;
        case Item::BuildSaveLeave: if (dir == 0 && save_track(false)) leave_builder(); return;
        case Item::BuildLeave: if (dir == 0) leave_builder(); return;
        case Item::TrialNewTrack: if (dir == 0) end_trial(Page::TimeTrial); return;
        case Item::TrialQuit: if (dir == 0) end_trial(Page::Closed); return;
        case Item::SaveState:
            if (dir != 0) slot_ = cycle(slot_ - 1, 4) + 1;
            else if (std::error_code ec; !std::filesystem::exists(slot_path(slot_), ec) || sure(Item::SaveState)) save_slot(slot_);
            return;
        case Item::ToMain:
            if (dir == 0 && sure(Item::ToMain)) {
                back_to_title();
                close_menu();
            }
            return;
        case Item::LoadState:
            if (dir == 0) load_slot(slot_); else slot_ = cycle(slot_ - 1, 4) + 1;
            return;
        case Item::Options: if (dir == 0) { page_ = Page::Options; menu_sel_ = 0; } return;
        case Item::ControllerTest: if (dir == 0) show_pads_ = true; return;
        case Item::Exit: if (dir == 0 && (!in_game() || page_ != Page::Pause || trial_ != TrialStage::Off || sure(Item::Exit))) running_ = false; return;
        case Item::Edition: {
            const Edition before = edition_;
            next_edition(dir);
            if (edition_ != before) close_menu();  // straight into the other version
            return;
        }
        case Item::Back: if (dir == 0) menu_back(); return;
        case Item::ToDisplay:
            if (dir == 0) {
                page_ = Page::Display;
                menu_sel_ = 0;
                scan_shaders();
            }
            return;
        case Item::ToHdArt:
            if (dir == 0) {
                look_up_hd_art();
                page_ = Page::HdArt;
                menu_sel_ = -1;
                menu_move(1);
            }
            return;
        case Item::HdArtGet:
            if (dir != 0) return;
            fetch_hd_art();
            if (page_ == Page::HdOffer) {
                leave_hd_offer(true);
            } else {
                menu_sel_ = -1;
                menu_move(1);
            }
            return;
        case Item::HdArtLater: if (dir == 0) leave_hd_offer(true); return;
        case Item::HdArtStop:
            if (dir == 0) {
                hd_art_.stop();
                settings_.hd_art_fetching = false;
                look_up_hd_art();
                save();
                menu_sel_ = -1;
                menu_move(1);
            }
            return;
        case Item::HdArtUse:
            settings_.hd_pack = settings_.hd_pack == kHdArtFolder ? "" : kHdArtFolder;
            apply_hd_pack();
            break;
        case Item::HdArtRemove: {
            if (dir != 0) return;
            if (!sure(Item::HdArtRemove)) return;
            if (settings_.hd_pack == kHdArtFolder) settings_.hd_pack.clear();
            unload_hd_pack();
            const bool gone = remove_hd_art(data_dir_);
            apply_hd_pack();  // another pack, if one was on
            look_up_hd_art();
            hd_art_error_.clear();
            save();
            show_toast(gone ? "HD art removed" : "Some HD art files are in use: try again after a restart");
            menu_sel_ = -1;
            menu_move(1);
            return;
        }
        case Item::ToSound: if (dir == 0) { page_ = Page::Sound; menu_sel_ = 0; } return;
        case Item::ToControls: if (dir == 0) { page_ = Page::Controls; menu_sel_ = 0; } return;
        case Item::ToPlayers: if (dir == 0) { page_ = Page::Players; menu_sel_ = 0; } return;
        case Item::ToGameplay: if (dir == 0) { page_ = Page::Gameplay; menu_sel_ = 0; version_choice_.clear(); find_releases(); } return;
        case Item::ToRa:
            if (dir == 0) {
                page_ = Page::Ra;
                menu_sel_ = -1;
                menu_move(1);
            }
            return;
        case Item::RaEnable:
            settings_.retroachievements = !settings_.retroachievements;
            break;
        case Item::RaUser:
            if (dir == 0) start_typing(&ra_user_, false);
            return;
        case Item::RaPassword:
            if (dir == 0) start_typing(&ra_password_, true);
            return;
        case Item::RaSignIn:
            if (dir == 0) {
                ach_.ra_login(ra_user_, ra_password_);
                std::fill(ra_password_.begin(), ra_password_.end(), '\0');
                ra_password_.clear();
            }
            return;
        case Item::RaSignOut:
            if (dir == 0) {
                ach_.ra_logout();
                show_toast("Signed out of RetroAchievements");
            }
            return;
        case Item::ToMods:
            if (dir == 0) {
                rescan_mods();  // pick up folders added since
                page_ = Page::Mods;
                menu_sel_ = -1;
                menu_move(1);
            }
            return;
        case Item::Mod: {
            int index = 0;  // which mod: the Mod lines before this one
            for (int i = 0; i < menu_sel_; ++i)
                if (items[std::size_t(i)].first == Item::Mod) ++index;
            if (!game_is_held() && (!in_game() || sure(Item::Mod))) toggle_mod(index);
            return;
        }
        case Item::AddMods:
            if (dir == 0) {
                mod_sources_ = find_mod_sources(mod_search_places());
                page_ = Page::AddMods;
                menu_sel_ = -1;
                menu_move(1);
            }
            return;
        case Item::RescanSources:
            if (dir == 0) {
                mod_sources_ = find_mod_sources(mod_search_places());
                show_toast(mod_sources_.empty() ? "No mods found" : "Found " + std::to_string(mod_sources_.size()) +
                                                                      (mod_sources_.size() == 1 ? " mod" : " mods"));
            }
            return;
        case Item::AddModSource: {
            if (dir != 0) return;
            int index = 0;  // which source: the source lines before this one
            for (int i = 0; i < menu_sel_; ++i)
                if (items[std::size_t(i)].first == Item::AddModSource) ++index;
            if (index >= int(mod_sources_.size())) return;
            std::string folder, error;
            if (install_mod(mod_sources_[std::size_t(index)], mods_dir(), &folder, &error, nes_playing())) {
                SDL_Log("Mods: added %s as %s", path_to_utf8(mod_sources_[std::size_t(index)].path).c_str(), folder.c_str());
                rescan_mods();
                show_toast("Added " + folder + ": switch it on here");
                page_ = Page::Mods;
                menu_sel_ = 0;
                const auto now = menu_items();  // on the new mod's line
                for (std::size_t i = 0, k = 0; i < now.size(); ++i)
                    if (now[i].first == Item::Mod) {
                        if (k < mods_found_.size() && mods_found_[k].id == folder) menu_sel_ = int(i);
                        ++k;
                    }
            } else {
                show_toast("Can't add " + mod_sources_[std::size_t(index)].name + ": " + error);
            }
            return;
        }
        case Item::OpenModsFolder:
            if (dir == 0) {
                std::error_code ec;
                std::filesystem::create_directories(mods_dir(), ec);
                const std::string url = "file:///" + path_to_utf8(mods_dir());
                // A scripted check opens no windows on the desk it runs on.
                if (std::getenv("OFFROAD_UI_SCRIPT") || !SDL_OpenURL(url.c_str())) show_toast("Mods folder: " + path_to_utf8(mods_dir()));
            }
            return;
        case Item::ToOnline:
            if (dir == 0) {
                page_ = Page::Online;
                menu_sel_ = -1;
                menu_move(1);  // past the lines to read
            }
            return;
        case Item::NetHost: if (dir == 0) net_start(true); return;
        case Item::NetJoin: if (dir == 0) net_start(false); return;
        case Item::NetCode:
            if (dir == 0 && net_link_ && !net_link_->reach().code.empty() && SDL_SetClipboardText(net_link_->reach().code.c_str()))
                show_toast("Copied: paste it to your friend");
            return;
        case Item::NetInvite:
            if (dir == 0 && net_ && net_host_) {
                if (editing_address_) stop_typing();
                else {
                    net_invite_.clear();
                    start_typing(&net_invite_, false);
                }
            }
            return;
        case Item::NetLeave:
            if (dir == 0 && net_) net_->leave();
            return;
        case Item::NetAddress:
            if (dir == 0) {
                if (!editing_address_) start_typing(&settings_.net_address, false);
                else stop_typing();
            }
            return;
        case Item::NetDelay: settings_.net_delay = std::clamp(settings_.net_delay + step, 0, 6); break;
        case Item::ToHowTo:
            if (dir == 0) {
                howto_from_ = page_;
                page_ = Page::HowTo;
                menu_sel_ = int(menu_items().size()) - 1;  // on Back: the rest is to read
            }
            return;
        case Item::Info: return;
        case Item::Hints: settings_.control_hints = !settings_.control_hints; break;
        case Item::Seat1:
        case Item::Seat2:
        case Item::Seat3:
        case Item::Seat4: {
            const int seat = int(item) - int(Item::Seat1);
            if (dir == 0) input_.claim_seat(seat);
            else input_.swap_seats(seat, dir);
            return;
        }
        case Item::View: handle(Action::ToggleView); return;
        case Item::Scale:
            settings_.enhanced.scale = ScaleMode(cycle(int(settings_.enhanced.scale), 3));
            break;
        case Item::Scanlines: {
            static const int levels[] = {0, 35, 70};
            int i = 0;
            while (i < 2 && levels[i] < settings_.enhanced.scanlines) ++i;
            settings_.enhanced.scanlines = levels[cycle(i, 3)];
            break;
        }
        case Item::Blend: settings_.enhanced.frame_blend = !settings_.enhanced.frame_blend; break;
        case Item::Filter: settings_.enhanced.filter = FilterMode(cycle(int(settings_.enhanced.filter), 3)); break;
        case Item::Crt: settings_.enhanced.crt = !settings_.enhanced.crt; break;
        case Item::Border: settings_.enhanced.blur_border = !settings_.enhanced.blur_border; break;
        case Item::FrameLimit: settings_.frame_limit = ::offroad::FrameLimit(cycle(int(settings_.frame_limit), 3)); break;
        case Item::SoundChar:
            settings_.sound = settings_.sound == SoundCharacter::Cabinet ? SoundCharacter::Clean : SoundCharacter::Cabinet;
            break;
        case Item::Stereo: settings_.stereo_wide = !settings_.stereo_wide; break;
        case Item::Latency: settings_.audio_latency = cycle(settings_.audio_latency, 3); break;
        case Item::Brightness: settings_.enhanced.brightness = std::clamp(settings_.enhanced.brightness + step * 5, -50, 50); break;
        case Item::Contrast: settings_.enhanced.contrast = std::clamp(settings_.enhanced.contrast + step * 5, 50, 150); break;
        case Item::Saturation: settings_.enhanced.saturation = std::clamp(settings_.enhanced.saturation + step * 10, 0, 200); break;
        case Item::Gamma: settings_.enhanced.gamma = std::clamp(settings_.enhanced.gamma + step * 10, 50, 200); break;
        case Item::ColourBlind: settings_.colour_filter = ColourFilter(cycle(int(settings_.colour_filter), 4)); break;
        case Item::AudioOut: {
            // "" (the system default) first, then every output the system lists now.
            std::vector<std::string> names{""};
            for (auto& n : audio_output_names()) names.push_back(n);
            int i = 0;
            for (int k = 0; k < int(names.size()); ++k)
                if (names[size_t(k)] == settings_.audio_device) i = k;
            settings_.audio_device = names[size_t(cycle(i, int(names.size())))];
            open_audio_output();
            break;
        }
        case Item::UiScale:
            settings_.ui_scale = std::clamp(settings_.ui_scale + step * 25, 75, 200);
            overlay_->set_ui_scale(float(settings_.ui_scale) / 100.0f);
            break;
        case Item::PauseUnfocused: settings_.pause_unfocused = !settings_.pause_unfocused; break;
        case Item::Vsync: handle(Action::ToggleVsync); return;
        case Item::Fullscreen: handle(Action::ToggleFullscreen); return;
        case Item::Speed: {
            if (online()) { show_toast("Not during online play"); return; }
            static const double speeds[] = {100.0, k60HzLockPercent, 50.0};
            const double s = settings_.speed_percent;
            const int i = s == 100.0 ? 0 : (s > 60.0 && s < 100.0) ? 1 : 2;
            settings_.speed_percent = speeds[cycle(i, 3)];
            clock_.set_speed_percent(effective_speed());
            break;
        }
        case Item::Volume: settings_.volume = std::clamp(settings_.volume + step * 10, 0, 100); break;
        case Item::MusicVolume: settings_.music_volume = std::clamp(settings_.music_volume + step * 10, 0, 100); break;
        case Item::EffectsVolume: settings_.effects_volume = std::clamp(settings_.effects_volume + step * 10, 0, 100); break;
        case Item::Steering:
            settings_.steer_mode = SteerMode(cycle(int(settings_.steer_mode), 3));
            configure_input();
            break;
        case Item::SteerSens:
            settings_.steer_sensitivity = std::clamp(settings_.steer_sensitivity + step * 10, 50, 200);
            configure_input();
            break;
        case Item::SteerInvert:
            settings_.steer_invert = !settings_.steer_invert;
            configure_input();
            break;
        case Item::Hud: settings_.show_hud = !settings_.show_hud; break;
        case Item::HdPack: {
            // Off, then each folder in {data}/hd-packs.
            std::vector<std::string> names = hd_pack_names();
            names.insert(names.begin(), std::string());
            int i = 0;
            for (int k = 0; k < int(names.size()); ++k)
                if (names[std::size_t(k)] == settings_.hd_pack) i = k;
            settings_.hd_pack = names[std::size_t(cycle(i, int(names.size())))];
            if (names.size() == 1)
                show_toast("No HD packs: put one in " + path_to_utf8(hd_packs_dir()));
            apply_hd_pack();
            break;
        }
        case Item::ShaderFolder:
        case Item::ShaderPreset: {
            auto folder_of = [](const std::string& p) {
                const std::size_t slash = p.rfind('/');
                return slash == std::string::npos ? std::string() : p.substr(0, slash);
            };
            if (shader_presets_.empty()) {
                std::string why;
                show_toast(ShaderChain::library_found(why)
                               ? "No shaders: put slang shaders in " + path_to_utf8(shaders_dir())
                               : "Shaders need librashader: " + why);
                if (item == Item::ShaderFolder && !settings_.shader.empty()) {
                    settings_.shader.clear();
                    apply_shader();
                }
                break;
            }
            if (item == Item::ShaderFolder) {
                // Off, then each folder that has presets; a folder starts at its first preset.
                std::vector<std::string> firsts{std::string()};
                for (const auto& p : shader_presets_)
                    if (firsts.size() == 1 || folder_of(p) != folder_of(firsts.back())) firsts.push_back(p);
                int i = 0;
                const std::string cur = settings_.shader.empty() ? std::string("\x01") : folder_of(settings_.shader);
                for (int k = 1; k < int(firsts.size()); ++k)
                    if (folder_of(firsts[std::size_t(k)]) == cur) i = k;
                settings_.shader = firsts[std::size_t(cycle(i, int(firsts.size())))];
            } else {
                std::vector<std::string> same;
                const std::string folder = folder_of(settings_.shader);
                for (const auto& p : shader_presets_)
                    if (folder_of(p) == folder) same.push_back(p);
                if (same.empty()) break;
                int i = 0;
                for (int k = 0; k < int(same.size()); ++k)
                    if (same[std::size_t(k)] == settings_.shader) i = k;
                settings_.shader = same[std::size_t(cycle(i, int(same.size())))];
            }
            apply_shader();
            break;
        }
        case Item::DumpTiles:
            if (dumper_) {
                show_toast(std::to_string(dumper_->written()) + " tiles in " + path_to_utf8(dumper_->dir()));
                dumper_.reset();
            } else {
                dumper_ = std::make_unique<TileDumper>(data_dir_ / "hd-dump");
                show_toast("Writing each new tile to " + path_to_utf8(data_dir_ / "hd-dump"));
            }
            break;
        case Item::ToKeys: if (dir == 0) { page_ = Page::Keys; menu_sel_ = 0; } return;
        case Item::ToButtons: if (dir == 0) { page_ = Page::Buttons; menu_sel_ = 0; } return;
        case Item::ToWheel: if (dir == 0) { page_ = Page::WheelSetup; menu_sel_ = 0; } return;
        case Item::WheelAll:
        case Item::WheelSteer: case Item::WheelGas: case Item::WheelNitro: case Item::WheelCoin: case Item::WheelRewind:
        case Item::WheelView: case Item::WheelConfirm: case Item::WheelBack: case Item::WheelMenu:
            if (dir != 0) return;
            if (input_.wheel().devices().empty()) { show_toast("No wheel or pedals found: plug them in first"); return; }
            wheel_all_ = item == Item::WheelAll;
            ask_wheel(wheel_all_ ? 0 : int(item) - int(Item::WheelSteer));
            return;
        case Item::WheelLock:
            settings_.wheel_lock = std::clamp(settings_.wheel_lock + step * 5, 5, 100);
            configure_input();
            break;
        case Item::WheelFeel:
            settings_.wheel_free_spin = !settings_.wheel_free_spin;
            configure_input();
            break;
        case Item::WheelForce:
            settings_.wheel_force = std::clamp(settings_.wheel_force + step * 10, 0, 100);
            configure_input();
            input_.wheel().shake(0.6f, 0.4f, 250);  // feel the new strength
            break;
        case Item::WheelPlayer:
            settings_.wheel_player = cycle(settings_.wheel_player, machine_ ? machine_->players() : 3);
            configure_input();
            break;
        case Item::WheelReset: {
            if (dir != 0) return;
            const Settings fresh;
            settings_.wheel = fresh.wheel;
            settings_.wheel_lock = fresh.wheel_lock;
            settings_.wheel_free_spin = fresh.wheel_free_spin;
            settings_.wheel_force = fresh.wheel_force;
            settings_.wheel_player = fresh.wheel_player;
            configure_input();
            show_toast("Wheel and pedals reset");
            break;
        }
        case Item::BindLeft: case Item::BindRight: case Item::BindGas: case Item::BindNitro:
        case Item::BindCoin: case Item::BindRewind: case Item::BindView:
            if (dir == 0) {
                capture_bind_ = int(item) - int(Item::BindLeft);
                input_.begin_capture(page_ == Page::Buttons);
            }
            return;
        case Item::ResetBinds:
            if (dir != 0) return;
            if (page_ == Page::Buttons) settings_.pad_buttons = default_pad_buttons();
            else settings_.keys = default_keys();
            configure_input();
            show_toast(page_ == Page::Buttons ? "Controller buttons reset" : "Keyboard keys reset");
            break;
        case Item::Rumble:
            settings_.rumble = cycle(settings_.rumble / 25, 5) * 25;
            configure_input();
            input_.rumble(0, 0.6f, 0.6f, 250);  // feel the new strength
            break;
        case Item::Rewind:
            settings_.rewind = !settings_.rewind;
            if (!settings_.rewind) rewind_.clear();
            break;
        case Item::RunAhead: settings_.run_ahead = cycle(settings_.run_ahead, 3); break;
        case Item::Recompile: set_recompile(!settings_.recompile); break;
        case Item::GameVersion: {
            // Left and right only look; choosing it restarts the game.
            std::vector<std::string> names;
            const std::string now = console_playing() ? (releases_.empty() ? "" : releases_[0].region) : game_set(romset_.version).title;
            if (console_playing()) for (const auto& r : releases_) names.push_back(r.region);
            else if (report_) for (const auto v : report_->available) names.push_back(game_set(v).title);
            if (names.size() < 2) return;
            if (console_playing()) std::sort(names.begin(), names.end());
            const std::string chosen = version_choice_.empty() ? now : version_choice_;
            if (dir != 0) {
                const auto at = std::find(names.begin(), names.end(), chosen);
                version_choice_ = names[std::size_t(cycle(at == names.end() ? 0 : int(at - names.begin()), int(names.size())))];
                return;
            }
            if (chosen == now) {
                show_toast("That is the one playing: left and right show the others");
                return;
            }
            if (game_is_held() || (in_game() && !sure(Item::GameVersion))) return;
            version_choice_.clear();
            if (console_playing()) {
                std::filesystem::path next;
                for (const auto& r : releases_)
                    if (r.region == chosen) next = r.file;
                drop_trial();
                if (snes_playing() ? load_snes_from(next) : load_nes_from(next)) show_toast("Playing " + cartridge_label());
                close_menu();
                return;
            }
            for (const auto v : report_->available)
                if (chosen == game_set(v).title) settings_.game_version = game_set(v).id;
            save();
            load_romset_from(path_from_utf8(settings_.romset));
            close_menu();
            return;
        }
    }
    save();
}

void App::set_recompile(bool on) {
    settings_.recompile = on;
    if (on) {
        start_recompile();
        return;
    }
    stop_recompile();
    save_codemap();
    if (offroad_) { offroad_->set_runtime(0, nullptr); offroad_->set_runtime(1, nullptr); }
    runtime_[0].reset();
    runtime_[1].reset();
    recomp_status_ = "interpreter";
    drop_snes_runtime();
    drop_nes_runtime();
}

// --- the game's own state: rumble, achievements, presence ------------------------------

void App::watch_game() {
    // RetroAchievements' rules are for the SNES game as it is: paused for the arcade and for mods.
    ach_.ra_hold(!snes_playing() || snes_mods_hash_ != 0);
    ach_.frame();
    show_ra_notices();
    if ((nes_playing() && !nes_->map_known()) || (snes_playing() && !snes_->map_known())) {
        ach_.presence("Playing " + cartridge_label());
        return;
    }
    if (nes_playing()) {
        if (effective_speed() != 100.0) ach_.casual("game_speed");
        events_.clear();
        nes_watcher_.update(nes_->console().ram().data(), events_);
        for (const auto& e : events_) on_game_event(e);
        if (!hd_scenes_.empty()) {  // as for the arcade below
            const auto t = nes_->coming_tracks();
            auto view = [](int track) { return track < 0 ? 0 : nes::NesMachine::kSceneView + std::uint64_t(track); };
            hd_scenes_.expect({view(t[0]), view(t[1]), view(t[2])});
        }
        ach_.presence(nes::presence_text(nes_watcher_));
        return;
    }
    if (snes_playing()) {
        if (effective_speed() != 100.0) ach_.casual("game_speed");
        events_.clear();
        snes_watcher_.update(snes_->console().wram().data(), events_);
        for (const auto& e : events_) on_game_event(e);
        if (!hd_scenes_.empty()) {  // as for the arcade below
            const auto t = snes_->coming_tracks();
            auto view = [](int track) { return track < 0 ? 0 : snes::SnesMachine::kSceneView + std::uint64_t(track); };
            hd_scenes_.expect({view(t[0]), view(t[1]), view(t[2])});
        }
        ach_.presence(snes::presence_text(snes_watcher_.view()));
        return;
    }
    leland::OffroadMachine* arcade = arcade_playing();
    if (!arcade) return;
    // A version nobody has mapped gets presence by name only: no rumble or achievement events
    // read from the wrong place.
    if (!arcade_map()) {
        ach_.presence(std::string("Playing ") + game_set(romset_.version).title);
        return;
    }
    if (effective_speed() != 100.0) ach_.casual("game_speed");
    events_.clear();
    watcher_.update(arcade->master_ram(), events_);
    for (const auto& e : events_) on_game_event(e);
    if (!hd_scenes_.empty()) {
        // The HD scenes of the track now and of those that can come next load ahead, so a race
        // starts in HD rather than catching up a moment later.
        const auto next = leland::coming_layouts(arcade->master_ram(), arcade->master_rom(), *arcade_map());
        const bool pak = romset_.version == GameVersion::TrackPak;
        const track::BuiltTrack* custom = arcade->custom_track();
        if (custom) hd_scenes_.expect({0, 0, 0});  // it is in layout 7's place, all the while
        else hd_scenes_.expect({track_view(arcade->master_ram()[leland::ram::kLayout], pak), track_view(next[0], pak), track_view(next[1], pak)});
        // No pack has a custom track's picture: it is drawn here, as soon as the track is in,
        // with the trucks of the scene of the layout it stands in for.
        if (const std::uint64_t view = custom ? leland::OffroadMachine::kCustomView | custom->id : 0; view && !hd_scenes_.has(view))
            hd_scenes_.make(view, track_view(track::kSlot), [desc = custom->desc](HdScenes::Made& m) {
                const std::uint64_t start = SDL_GetTicks();
                track::HdTrack t;
                if (!track::draw_hd(desc, 6, t, {}, m.stop)) return false;
                m.width = track::screen_width(desc.world);
                m.back = {t.w, t.h, std::move(t.back)};
                // The depth at half the size: the highest of each four, and their sun.
                m.dw = t.w / 2;
                m.dh = t.h / 2;
                m.height.resize(std::size_t(m.dw) * std::size_t(m.dh));
                m.sunlit.resize(m.height.size());
                for (int y = 0; y < m.dh; ++y)
                    for (int x = 0; x < m.dw; ++x) {
                        const std::size_t a = std::size_t(y * 2) * std::size_t(t.w) + std::size_t(x * 2), b = a + std::size_t(t.w), o = std::size_t(y * m.dw + x);
                        m.height[o] = std::max({t.height[a], t.height[a + 1], t.height[b], t.height[b + 1]});
                        m.sunlit[o] = std::uint8_t((t.sunlit[a] + t.sunlit[a + 1] + t.sunlit[b] + t.sunlit[b + 1] + 2) / 4);
                    }
                SDL_Log("HD picture of %s: %dx%d in %d ms", desc.name.c_str(), t.w, t.h, int(SDL_GetTicks() - start));
                return true;
            });
    }
    if (trial_ != TrialStage::Off) ach_.presence("Time Trial on " + trial_track_name(trial_track()));
    else ach_.presence(leland::presence_text(watcher_.view()));
}

void App::pick_players(MachineInputs& in) {
    const bool choosing = nes_playing() && nes_->choosing_players();
    for (std::size_t p = 0; p < pick_ready_.size(); ++p) {
        PlayerInput& pl = in.player[p];
        const bool pressed = pl.pedal >= 128 || pl.nitro;
        if (choosing) {
            const bool held = pressed || (p == 0 && input_.enter_held());
            if (!held) pick_ready_[p] = true;
            else if (pick_ready_[p]) in.coin[p] = true;
            pick_spent_[p] = pressed;
        } else {
            pick_ready_[p] = false;
            pick_spent_[p] = pick_spent_[p] && pressed;
        }
        if (pick_spent_[p]) {
            pl.pedal = 0;
            pl.nitro = false;
        }
    }
}

// Up and Down on the arcade's menus, which the game itself steers only left and right: a
// press walks the cursor a row on the letter and date grids, a place on the country list
// and up or down a column in the Speed Shop. Steps go one at a time, each sent only once the
// cursor has moved for the last: the game reads the spinner partway through a frame, so
// counts sent while it is about to arrive would carry it a place too far.
void App::menu_vertical(MachineInputs& in, int seat, bool presses) {
    leland::OffroadMachine* arcade = arcade_playing();
    const leland::RamMap* map = arcade_map();
    for (int p = 0; p < 3; ++p) {
        MenuSeek& s = menu_seek_[p];
        if (seat >= 0 && p != seat) {
            s.active = false;
            continue;
        }
        if (!arcade || !map || !input_.menu_steering()) {
            s.active = false;
            continue;
        }
        const std::uint8_t* ram = arcade->master_ram();
        // The Track-Pak's choice of truck takes more steering to a step than the other screens.
        if (map->vehicle != 0 && leland::menu_task(ram, p) == map->vehicle) in.player[p].dial_counts *= leland::kVehiclePushes;
        if (const int v = presses ? input_.menu_vertical(seat >= 0 ? 0 : p) : 0) {
            // A press while walking goes on from where the walk is headed.
            if (auto j = leland::menu_jump(ram, p, v, s.active ? s.jump.target : -1, *map)) {
                const int sent_at = s.active ? s.sent_at : -1, frames = s.frames;
                s = {true, *j, sent_at, frames};
            }
        }
        if (!s.active) continue;
        const int at = ram[s.jump.addr];
        const std::uint16_t task = leland::menu_task(ram, p);
        // Past 30 or 69 the year list scrolls: the screen is redrawn by another task for
        // about 30 frames. Wait for it, then go on to the place the walk was headed.
        if (s.jump.task == map->year && task == map->year_redraw) continue;
        if (task != s.jump.task || at == s.jump.target) {
            s.active = false;
            continue;
        }
        if (s.sent_at == at) {
            if (++s.frames > 20) s.active = false;  // the step was not taken: give up
            continue;
        }
        in.player[p].dial_counts = float(s.jump.dir * s.jump.pushes) * StepRepeat::kCountsPerStep;
        s.sent_at = at;
        s.frames = 0;
    }
}

// --- Mods ----------------------------------------------------------------------------------

std::string App::mod_folder_name(const char* version, std::uint32_t hash) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%08x", unsigned(hash));
    return std::string(version) + "-" + buf;
}

// The mods switched on that are still there, in folder order.
std::vector<ModInfo> App::enabled_mods() const {
    const auto on = split_mod_list(settings_.mods);
    std::vector<ModInfo> v;
    for (const auto& m : mods_found_)
        if (std::find(on.begin(), on.end(), m.id) != on.end()) v.push_back(m);
    return v;
}

void App::rescan_mods() {
    if (const int n = unpack_dropped_mods(mods_dir())) SDL_Log("Mods: unpacked %d zip%s found in the mods folder", n, n == 1 ? "" : "s");
    mods_found_ = find_mods(mods_dir());
}

void App::log_mods(const char* what, const ModResult& r) {
    for (const auto& a : r.applied) SDL_Log("%s mod: applied %s", what, a.c_str());
    for (const auto& e : r.errors) {
        SDL_Log("%s mod: NOT applied: %s", what, e.c_str());
        mod_errors_.push_back(e);
    }
    if (!r.errors.empty()) show_toast("A mod couldn't be applied: see Options, Mods");
}

// Switches a mod on or off and loads every version again with the mods now on.
void App::toggle_mod(int index) {
    if (game_is_held()) return;
    if (index < 0 || index >= int(mods_found_.size())) return;
    auto on = split_mod_list(settings_.mods);
    const std::string& id = mods_found_[std::size_t(index)].id;
    const auto it = std::find(on.begin(), on.end(), id);
    const bool now_on = it == on.end();
    if (now_on) on.push_back(id);
    else on.erase(it);
    settings_.mods = join_mod_list(on);
    save();
    mod_errors_.clear();
    const int sel = menu_sel_;
    const Page page = page_;
    if (arcade_ && !settings_.romset.empty()) load_romset_from(path_from_utf8(settings_.romset));
    if (snes_ && !settings_.snes_file.empty()) load_snes_from(path_from_utf8(settings_.snes_file));
    if (nes_ && !settings_.nes_file.empty()) load_nes_from(path_from_utf8(settings_.nes_file));
    page_ = page;  // stay on the page, on the same line
    menu_sel_ = sel;
    SDL_Log("Mod %s: %s", now_on ? "on" : "off", id.c_str());
    if (mod_errors_.empty()) show_toast(mods_found_[std::size_t(index)].title + (now_on ? " on: game restarted" : " off: game restarted"));
}

// --- Online play ---------------------------------------------------------------------------

// What both sides must be playing: the version and, for the arcade, the romset revision.
std::uint32_t App::net_game_id() const {
    std::string what = snes_playing() ? "snes" : nes_playing() ? "nes4" : std::string("arcade:") + game_set(romset_.version).id;
    // Cartridges of other regions run other code. The USA ones add nothing, as before there were others.
    if (snes_playing() && snes_folder() != "snes-usa") what += ":" + snes_folder();
    if (nes_playing() && nes_folder() != "nes-usa") what += ":" + nes_folder();
    // The same release: another may run the game a little differently, and the two would part.
    what += std::string("@") + OFFROAD_VERSION;
    // Both must play the same mods, too.
    what += ":" + std::to_string(edition_mods());
    std::uint32_t h = 2166136261u;
    for (const char c : what) h = (h ^ std::uint8_t(c)) * 16777619u;
    return h;
}

// Hosts (port 0: the saved one) or joins the saved address.
void App::net_start(bool host, int port) {
    if (net_ || !machine_) return;
    if (game_is_held()) return;
    drop_trial();
    if (!host && settings_.net_address.empty()) {
        show_toast("Type the host's code or address first");
        return;
    }
    stop_typing();
    auto link = std::make_unique<net::UdpLink>();
    std::string error;
    const std::uint16_t p = std::uint16_t(port > 0 ? port : settings_.net_port);
    // OFFROAD_NET_LOCAL: two copies on one computer, for checks; nothing outside can connect.
    const bool local = std::getenv("OFFROAD_NET_LOCAL") != nullptr;
    const bool ok = host ? link->host(p, error, local)
                         : link->join(settings_.net_address, std::uint16_t(settings_.net_port), error, local);
    if (!ok) {
        show_toast((host ? "Can't host: " : "Can't join: ") + error);
        SDL_Log("Online: %s", error.c_str());
        return;
    }
    net_resume_.clear();
    if (!host) machine_->save_state(net_resume_);  // back to this after the session
    net_host_ = host;
    net_link_ = std::move(link);
    net_ = std::make_unique<net::Session>(*machine_, *net_link_, host, net_game_id(), settings_.net_delay);
    // Dropped out of this host's game a moment ago: the same seat, if it is still free.
    net_rows_ = 0;
    net_item_ = Item::NetCode;
    if (!host && net_ticket_ && net_ticket_address_ == settings_.net_address) net_->use_ticket(net_ticket_);
    net_seen_ = net::SessionState::Connecting;
    net_present_ = 0;
    net_late_ = -1;
    net_started_ns_ = SDL_GetTicksNS();
    clock_.set_speed_percent(effective_speed());
    ach_.casual("netplay");
    if (host) SDL_Log("Online: hosting on port %u", unsigned(net_link_->port()));
    else SDL_Log("Online: joining a friend");  // the address stays out of a file that gets sent around
    save();
    if (page_ == Page::Online) {
        menu_sel_ = -1;
        menu_move(1);
    }
}

// Network work every tick, and what to do when the session starts or ends.
void App::net_update(std::uint64_t now_ns) {
    net_->poll(now_ns);
    const net::SessionState st = net_->state();
    if (st == net::SessionState::Syncing && net_seen_ == net::SessionState::Connecting)
        SDL_Log("Online: connected after %.1f s, sending the game", double(now_ns - net_started_ns_) / 1e9);
    if (st != net_seen_ && st == net::SessionState::Running) {
        // Both sides now hold the same game. A guest's is the host's, just loaded.
        resync_watchers();
        rewind_.clear();
        presenter_->submit(machine_->frame());
        const std::string me = std::to_string(net_->local_seat() + 1);
        const unsigned joined = net_->present() & ~net_present_ & ~(1u << net_->local_seat());
        if (net_running_ns_ && joined) show_toast(net_seats_text(joined) + " joined");
        else if (!net_running_ns_)
            show_toast(net_host_ ? net_seats_text(joined) + " joined: you are player 1" : "Joined: you are player " + me);
        SDL_Log("Online: running after %.1f s as player %s of %d, input delay %d",
                double(now_ns - net_started_ns_) / 1e9, me.c_str(), std::popcount(net_->present()), net_->input_delay());
        net_present_ = net_->present();
        if (!net_running_ns_) {  // the first time; later on, another player has joined
            net_running_ns_ = now_ns;
            if (page_ != Page::Closed) close_menu();
        }
    }
    if (st == net::SessionState::Syncing && net_seen_ == net::SessionState::Running)
        show_toast("Another player is joining...");
    if (st == net::SessionState::Running) {
        if (const unsigned left = net_present_ & ~net_->present()) {
            show_toast(net_seats_text(left) + " left");
            SDL_Log("Online: %s left", net_seats_text(left).c_str());
            net_present_ = net_->present();
        }
        const int late = net_->waiting_for(now_ns);
        if (late >= 0 && late != net_late_) show_toast("Waiting for player " + std::to_string(late + 1) + "...");
        net_late_ = late;
    }
    net_seen_ = st;
    if (page_ == Page::Online) {
        const auto items = menu_items();
        if (items.size() != net_rows_) {
            net_rows_ = items.size();
            menu_sel_ = -1;
            select(net_item_);
            if (menu_sel_ < 0 || !items[std::size_t(menu_sel_)].second.enabled) menu_sel_ = -1, menu_move(1);
        } else if (menu_sel_ >= 0 && menu_sel_ < int(items.size())) {
            net_item_ = items[std::size_t(menu_sel_)].first;
        }
    } else {
        net_rows_ = 0;
        net_item_ = Item::NetCode;
    }
    if (st != net::SessionState::Ended && st != net::SessionState::Desynced) return;
    const double secs = net_running_ns_ ? double(now_ns - net_running_ns_) / 1e9 : 0.0;
    SDL_Log("Online: ended: %s (%llu frames in %.1f s, %llu rollbacks of %llu frames, %llu waits, %llu checks, ping %d ms)",
            net_->reason().c_str(), static_cast<unsigned long long>(net_->frames_played()), secs,
            static_cast<unsigned long long>(net_->rollbacks()), static_cast<unsigned long long>(net_->rolled_frames()),
            static_cast<unsigned long long>(net_->waits()), static_cast<unsigned long long>(net_->hashes_checked()),
            net_->ping_ms());
    net_running_ns_ = 0;
    show_toast("Online play ended: " + net_->reason());
    if (!net_host_ && !net_resume_.empty()) {
        machine_->load_state(net_resume_.data(), net_resume_.size());  // back to this player's own game
        resync_watchers();
        rewind_.clear();
        presenter_->submit(machine_->frame());
    }
    net_resume_.clear();
    if (!net_host_ && net_->ticket()) {
        net_ticket_ = net_->ticket();
        net_ticket_address_ = settings_.net_address;
    }
    net_.reset();
    net_link_.reset();
    if (typing_into_ == &net_invite_) stop_typing();
    clock_.set_speed_percent(effective_speed());
    if (page_ == Page::Online) {
        menu_sel_ = -1;
        menu_move(1);
    }
}

// "Player 2", "Players 2 and 3" or "Players 2, 3 and 4".
std::string App::net_seats_text(unsigned seats) {
    std::string list;
    unsigned left = seats;
    for (int s = 0; s < net::Session::kSeats; ++s) {
        if (!(seats >> s & 1)) continue;
        left &= ~(1u << s);
        list += (list.empty() ? "" : left ? ", " : " and ") + std::to_string(s + 1);
    }
    return (std::popcount(seats) > 1 ? "Players " : "Player ") + list;
}

// A player's line on the Online Play page. A guest knows the way to the host only.
std::string App::net_player_line(int seat) const {
    std::string s = "Player " + std::to_string(seat + 1);
    if (seat == net_->local_seat()) s += ": you";
    if (seat == 0) s += net_host_ ? ", hosting" : ": the host";
    if (seat != net_->local_seat() && (net_host_ || seat == 0))
        s += (seat == 0 ? ", ping " : ": ping ") + std::to_string(net_->ping_ms(seat)) + " ms";
    return s;
}

std::string App::net_status() const {
    if (!net_) return "";
    switch (net_->state()) {
        case net::SessionState::Connecting:
            return net_host_ ? "Waiting for a friend to join..."
                             : "Calling " + settings_.net_address + "...";
        case net::SessionState::Syncing:
            return net_host_ ? "Sending the game to " + net_seats_text(net_->present() & ~1u) + "..." : "Getting the host's game...";
        case net::SessionState::Running:
            return "Online with " + std::to_string(std::popcount(net_->present())) + " players, input delay " +
                   std::to_string(net_->input_delay()) + (net_->input_delay() == 1 ? " frame" : " frames");
        default:
            return net_->reason();
    }
}

// RetroAchievements' messages: unlocks, sign-in and the game found, as toasts labelled as
// RetroAchievements' own (Recomp Achievements' are RecompLauncher's to show).
void App::show_ra_notices() {
    for (const auto& n : ach_.take_ra_notices()) {
        // The library titles its own messages "RetroAchievements": no need to say it twice.
        const std::string title = n.title == "RetroAchievements" ? std::string() : n.title;
        std::string msg = "RetroAchievements: " + title;
        if (!n.text.empty()) msg += (title.empty() ? "" : " - ") + n.text;
        if (n.points) msg += " (" + std::to_string(n.points) + " points)";
        show_toast(msg);
    }
}

// Typing the address to join: text, Backspace, paste (Ctrl+V), Enter or Escape to finish.
void App::start_typing(std::string* into, bool secret) {
    typing_into_ = into;
    typing_secret_ = secret;
    typing_page_ = page_;
    editing_address_ = true;
    typing_keys_ = !input_.button_symbols().keyboard;
    typing_key_ = 10;
    typing_layer_ = TextKeys::Small;
    // A Steam Deck would bring up a keyboard of its own over this one.
    if (!typing_keys_ || !SDL_HasScreenKeyboardSupport()) SDL_StartTextInput(window_);
}

void App::stop_typing() {
    if (!editing_address_) return;
    editing_address_ = typing_keys_ = false;
    SDL_StopTextInput(window_);
    if (typing_into_ == &settings_.net_address) save();
    if (typing_into_ == &net_invite_ && !net_invite_.empty() && net_ && net_link_ && net_host_) {
        std::string error;
        if (net_link_->invite(net_invite_, error)) show_toast("Calling your friend: they can go on waiting");
        else show_toast("That code doesn't work: " + error);
        SDL_Log("Online: a friend's code: %s", error.empty() ? "calling" : error.c_str());
    }
}

void App::type_letter(char c) {
    if (!typing_into_ || typing_into_->size() >= 100) return;
    const auto u = static_cast<unsigned char>(c);
    if (u >= (typing_secret_ ? ' ' : '!') && u < 127) *typing_into_ += c;
}

void App::press_text_key(int key) {
    const PadKey k = text_keys(typing_layer_)[std::size_t(key)];
    typing_key_ = key;
    auto layer = [&](TextKeys to) {
        typing_layer_ = to;
        const auto& keys = text_keys(to);  // the same key, on the other one
        for (std::size_t i = 0; i < keys.size(); ++i)
            if (keys[i].kind == k.kind && k.kind != PadKey::Letter) typing_key_ = int(i);
    };
    switch (k.kind) {
        case PadKey::Shift: layer(typing_layer_ == TextKeys::Small ? TextKeys::Capitals : TextKeys::Small); break;
        case PadKey::Signs: layer(typing_layer_ == TextKeys::Signs ? TextKeys::Small : TextKeys::Signs); break;
        case PadKey::Space: type_letter(' '); break;
        case PadKey::Delete: if (typing_into_ && !typing_into_->empty()) typing_into_->pop_back(); break;
        case PadKey::Done: stop_typing(); break;
        default: type_letter(k.text[0]); break;
    }
}

// A controller's press while typing: on the keyboard on the screen, which it brings up.
bool App::typing_action(Action a) {
    if (a == Action::ToggleFullscreen) return false;
    if (!typing_keys_) {
        typing_keys_ = true;
        return true;
    }
    const auto& keys = text_keys(typing_layer_);
    if (a == Action::Up) typing_key_ = pad_key_next(typing_key_, 0, -1, keys);
    else if (a == Action::Down) typing_key_ = pad_key_next(typing_key_, 0, 1, keys);
    else if (a == Action::Left) typing_key_ = pad_key_next(typing_key_, -1, 0, keys);
    else if (a == Action::Right) typing_key_ = pad_key_next(typing_key_, 1, 0, keys);
    else if (a == Action::Confirm) press_text_key(typing_key_);
    else if (a == Action::Back || a == Action::SystemBack || a == Action::Menu) stop_typing();
    return true;
}

// Typing into a text line: the join address, or a RetroAchievements sign-in field (where a
// password may hold spaces and is never saved).
void App::handle_address_typing(const SDL_Event& e) {
    if (!typing_into_) typing_into_ = &settings_.net_address;
    std::string& a = *typing_into_;
    if (e.type == SDL_EVENT_TEXT_INPUT && e.text.text) {
        for (const char* c = e.text.text; *c; ++c) type_letter(*c);
    } else if (e.type == SDL_EVENT_KEY_DOWN) {
        const SDL_Keycode k = e.key.key;
        if (k == SDLK_BACKSPACE && !a.empty()) a.pop_back();
        else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_ESCAPE || k == SDLK_AC_BACK) stop_typing();
        else if (k == SDLK_V && (e.key.mod & SDL_KMOD_CTRL)) {
            if (char* clip = SDL_GetClipboardText()) {
                for (const char* c = clip; *c; ++c) type_letter(*c);
                SDL_free(clip);
            }
        }
    }
}

// The folders in {data}/hd-packs, sorted by name.
std::vector<std::string> App::hd_pack_names() const {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& e : dir_entries(hd_packs_dir()))
        if (e.is_directory(ec)) names.push_back(path_to_utf8(e.path().filename()));
    std::sort(names.begin(), names.end());
    return names;
}

// Every .slangp under {data}/shaders, as paths from there with '/', sorted so each folder's
// presets are together. RetroArch's whole shader collection is a few thousand.
void App::scan_shaders() {
    shader_presets_.clear();
    std::error_code ec;
    const std::filesystem::path root = shaders_dir();
    std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec);
    for (; !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string ext = path_to_utf8(it->path().extension());
        for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".slangp") continue;
        std::string rel = path_to_utf8(it->path().lexically_relative(root));
        std::replace(rel.begin(), rel.end(), '\\', '/');
        shader_presets_.push_back(rel);
        if (shader_presets_.size() >= 20000) break;
    }
    // Folder first, then name, ignoring case.
    auto key = [](const std::string& p) {
        const std::size_t slash = p.rfind('/');
        std::string k = (slash == std::string::npos ? std::string() : p.substr(0, slash)) + '\x01' +
                        (slash == std::string::npos ? p : p.substr(slash + 1));
        for (char& c : k) c = char(std::tolower(static_cast<unsigned char>(c)));
        return k;
    };
    std::sort(shader_presets_.begin(), shader_presets_.end(),
              [&](const std::string& a, const std::string& b) { return key(a) < key(b); });
}

// Loads the preset settings_.shader names, if it isn't loaded already. One that won't load
// leaves shaders off and says why in the menu and the log. Big presets take a moment.
void App::apply_shader() {
    if (!shader_ || (settings_.shader == shader_loaded_ && shader_error_.empty())) return;
    shader_->unload();
    shader_loaded_.clear();
    shader_error_.clear();
    if (settings_.shader.empty()) return;
    std::string error;
    const Uint64 t0 = SDL_GetTicksNS();
    if (!shader_->load(shaders_dir() / path_from_utf8(settings_.shader), error)) {
        shader_error_ = error.empty() ? "unknown error" : error;
        SDL_Log("Shader %s: %s", settings_.shader.c_str(), shader_error_.c_str());
        // librashader's messages end in a sentence after the detail: show that, the log has all.
        std::string brief = shader_error_.substr(0, shader_error_.find('\n'));
        const std::size_t cut = brief.rfind("): ");
        if (cut != std::string::npos) brief = brief.substr(cut + 3);
        if (brief.size() > 70) brief = brief.substr(0, 67) + "...";
        show_toast("Shader not loaded: " + brief);
        return;
    }
    shader_loaded_ = settings_.shader;
    SDL_Log("Shader %s: loaded in %.0f ms", shader_loaded_.c_str(), double(SDL_GetTicksNS() - t0) / 1e6);
    show_toast("Shader: " + shader_loaded_);
}

// Loads the pack settings_.hd_pack names, if it isn't loaded already, and hands it to the
// presenter. A pack that won't load leaves HD off and says why in the menu and the log.
void App::unload_hd_pack() {
    presenter_->set_hd_pack(nullptr);
    presenter_->set_hd_scenes(nullptr);
    hd_pack_.clear();
    hd_scenes_.clear();
    hd_loaded_.clear();
    hd_error_.clear();
}

void App::apply_hd_pack() {
    if (settings_.hd_pack == hd_loaded_ && hd_error_.empty()) return;
    unload_hd_pack();
    if (settings_.hd_pack.empty()) return;
    std::string error;
    const int scenes = hd_scenes_.load(hd_packs_dir() / path_from_utf8(settings_.hd_pack));
    if (!hd_pack_.load(hd_packs_dir() / path_from_utf8(settings_.hd_pack), error) && scenes == 0) {
        hd_error_ = error;
        SDL_Log("HD tile pack %s: %s", settings_.hd_pack.c_str(), error.c_str());
        show_toast("HD pack not loaded: " + error);
        return;
    }
    hd_loaded_ = settings_.hd_pack;
    presenter_->set_hd_pack(&hd_pack_);
    presenter_->set_hd_scenes(&hd_scenes_);
    if (scenes > 0) {
        SDL_Log("HD pack %s: %d scenes, %zu tiles", hd_loaded_.c_str(), scenes, hd_pack_.count());
        const std::size_t t = hd_scenes_.tracks(), n = hd_scenes_.screens();
        std::string what = t ? std::to_string(t) + (t == 1 ? " track" : " tracks") : "";
        if (n) what += (t ? ", " : "") + std::to_string(n) + (n == 1 ? " screen" : " screens");
        if (machine_) show_toast("HD pack: " + what);  // not at every start
        return;
    }
    SDL_Log("HD tile pack %s: %zu tiles at %dx%s", hd_loaded_.c_str(), hd_pack_.count(), hd_pack_.scale(),
            hd_pack_.skipped() ? (", " + std::to_string(hd_pack_.skipped()) + " files skipped").c_str() : "");
    show_toast("HD pack: " + std::to_string(hd_pack_.count()) + " tiles");
}

// --- the HD art ---------------------------------------------------------------------------

// The arcade's art is for revisions 4 and 3, which share their tracks and pictures; the NES's
// and the SNES's for the cartridges whose RAM the port knows, which share theirs.
bool App::hd_art_fits() const {
    if (nes_playing()) return nes_->map_known();
    if (snes_playing()) return snes_->map_known();
    return arcade_playing() && arcade_map() != nullptr;
}

// Before the first game, or when there is newer art than what is installed: asks, and then
// goes on with `then`. Once for each, whatever the answer.
bool App::offer_hd_art(Launch then) {
    if (!hd_art_fits() || net_ || hd_art_fetching()) return false;
    const std::string& id = hd_art_set().id;
    if (settings_.hd_art_offered == id) return false;
    look_up_hd_art();
    const bool first = !hd_art_state_.installed && settings_.hd_art_offered.empty();
    const bool newer = hd_art_state_.installed && !hd_art_state_.current;
    if ((!first && !newer) || !net::http_available()) return false;
    settings_.hd_art_offered = id;
    save();
    hd_offer_then_ = then;
    open_menu(Page::HdOffer, true);
    launch_page_ = Page::HdOffer;
    menu_sel_ = -1;
    menu_move(1);
    return true;
}

void App::leave_hd_offer(bool go_on) {
    const auto then = hd_offer_then_;
    hd_offer_then_.reset();
    close_menu();
    if (!go_on || !then) return;
    const auto ids = launch_ids();
    for (std::size_t i = 0; i < ids.size(); ++i)
        if (ids[i] == *then) return launch_press(int(i));
}

void App::fetch_hd_art() {
    hd_art_error_.clear();
    settings_.hd_art_fetching = true;
    save();
    SDL_Log("HD art: fetching %s", hd_art_set().id.c_str());
    hd_art_.start(data_dir_, hd_art_set(), hd_art_address());
}

void App::poll_hd_art() {
    const auto p = hd_art_.progress();
    if (p.stage == HdArtInstaller::Stage::Failed) {
        SDL_Log("HD art: %s", p.error.c_str());
        hd_art_.stop();
        hd_art_error_ = p.error;
        settings_.hd_art_fetching = false;
        show_toast("The HD art didn't finish: " + p.error);
    } else if (p.stage == HdArtInstaller::Stage::Ready) {
        unload_hd_pack();  // it may be the old art that is on
        std::string error;
        const bool ok = hd_art_.install(&error);
        hd_art_.stop();
        settings_.hd_art_fetching = false;
        if (ok) settings_.hd_pack = kHdArtFolder;
        else hd_art_error_ = error;
        apply_hd_pack();
        SDL_Log("HD art: %s", ok ? "installed" : error.c_str());
        show_toast(!ok ? "The HD art didn't finish: " + error
                   : settings_.original_view ? "HD art installed: " + input_.button_symbols().view + " shows it"
                                             : "HD art installed: " + input_.button_symbols().view + " flips to the 1989 picture");
    } else {
        return;
    }
    look_up_hd_art();
    save();
    if (page_ == Page::HdArt) {  // its lines have changed
        menu_sel_ = -1;
        menu_move(1);
    }
}

// Every truck's place and nitros, to answer "the computer's trucks race oddly" from the log.
void App::log_race_result() const {
    static constexpr const char* kSnes[] = {"red", "blue", "yellow", "grey"};
    static constexpr const char* kOthers[] = {"red", "yellow", "blue", "grey"};
    const bool snes = snes_playing(), nes = nes_playing();
    std::string text;
    for (int place = 1; place <= 4; ++place)
        for (int t = 0; t < 4; ++t) {
            const int at = snes ? snes_watcher_.place(t) : nes ? nes_watcher_.place(t) : watcher_.place(t);
            if (at != place) continue;
            const bool human = snes  ? snes_watcher_.view().driver[t].human
                               : nes ? nes_watcher_.view().truck[t].human : watcher_.view().truck[t].human;
            const int nitros = snes ? snes_watcher_.nitros_used(t) : nes ? nes_watcher_.nitros_used(t) : watcher_.nitros_used(t);
            text += (text.empty() ? "" : ", ") + std::to_string(place) + " " + (snes ? kSnes : kOthers)[t] +
                    (human ? " (player, " : " (computer, ") + std::to_string(nitros) + " nitros)";
        }
    SDL_Log("Race result: %s: %s", race_track_.empty() ? "unknown track" : race_track_.c_str(), text.c_str());
}

// Events from each version's watcher. The SNES and NES versions' achievement events and
// leaderboards are their own ("snes_" and "nes_" names, boards 2 and 3): a win there isn't an
// arcade win.
void App::on_game_event(const GameEvent& e) {
    using K = GameEventKind;
    const bool snes = snes_playing(), nes = nes_playing();
    if (e.kind == K::RaceStart) result_logged_ = false;
    if (e.kind == K::RaceResult && !result_logged_ && trial_ == TrialStage::Off) {
        result_logged_ = true;
        log_race_result();
    }
    if (e.truck >= machine_->players()) return;
    // Online, this player's truck only: the others' are felt, and won with, on their own
    // computers. Its controller here is the first.
    const bool net = net_ && net_->running();
    if (net && e.kind != K::RaceStart && e.truck != net_->local_seat()) return;
    const int pad = net ? 0 : e.truck;
    switch (e.kind) {
        case K::RaceStart: {
            const char* name = snes ? snes::track_name(e.value) : nes ? nes::track_name(e.value) : watcher_.view().track_name;
            race_track_ = name ? name : "";
            race_reverse_ = snes ? snes_watcher_.view().reverse : nes && nes_watcher_.view().reverse;
            race_start_ns_ = SDL_GetTicksNS();
            SDL_Log("Race start: %s%s", name ? name : "unknown track", race_reverse_ ? " (reverse)" : "");
            break;
        }
        case K::Lap:
            input_.rumble(pad, 0.0f, 0.18f, 70);  // a small buzz
            break;
        case K::Nitro:
            input_.rumble(pad, 0.8f, 0.5f, 450);
            break;
        case K::Landing: {
            // Harder landings rumble harder: from the game's own thud threshold (64) up.
            const float k = std::clamp(float(e.value - 40) / 100.0f, 0.3f, 1.0f);
            input_.rumble(pad, k, k * 0.6f, 160 + int(k * 120));
            break;
        }
        case K::WallHit:
        case K::Bump: {
            // Scraping along a wall or another truck starts contact over and over: one knock
            // per player every 300 ms is enough.
            if (e.truck < 0 || e.truck >= kMaxPlayers) break;
            const Uint64 now = SDL_GetTicks();
            if (now - last_knock_[std::size_t(e.truck)] < 300) break;
            last_knock_[std::size_t(e.truck)] = now;
            if (e.kind == K::WallHit) input_.rumble(pad, 0.55f, 0.35f, 150);
            else input_.rumble(pad, 0.35f, 0.45f, 110);
            break;
        }
        case K::RaceResult: {
            if (trial_ != TrialStage::Off) break;  // alone on the track: no race to win
            const std::string pre = snes ? "snes_" : nes ? "nes_" : "";
            const int humans = snes ? snes_watcher_.view().humans() : nes ? nes_watcher_.view().humans() : watcher_.view().humans();
            const int used = snes ? snes_watcher_.nitros_used(e.truck)
                             : nes ? nes_watcher_.nitros_used(e.truck) : watcher_.nitros_used(e.truck);
            ach_.event(pre + "race_finished");
            if (e.value == 1) {
                input_.rumble(pad, 0.6f, 0.9f, 900);
                ach_.event(pre + "race_won");
                if (!race_track_.empty()) {
                    // "Leapin' Lizards" -> race_won_leapin_lizards
                    std::string slug = pre + "race_won_";
                    for (const char c : race_track_) {
                        const auto u = static_cast<unsigned char>(c);
                        if (std::isalnum(u)) slug += char(std::tolower(u));
                        else if (c == ' ' || c == '-') slug += '_';
                    }
                    ach_.event(slug);
                }
                if (race_reverse_) ach_.event(pre + "race_won_reverse");
                if (used == 0) ach_.event(pre + "race_won_no_nitro");
                if (humans >= 2) ach_.event(pre + "race_won_multiplayer");
                if (humans >= 3) ach_.event(pre + "race_won_three_players");
            }
            if (!ranked()) break;
            if (snes) ach_.lboard(2, snes_watcher_.view().driver[e.truck].money);
            else if (nes) ach_.lboard(3, nes_watcher_.view().truck[e.truck].money);
            else ach_.lboard(1, watcher_.view().truck[e.truck].money * 1000);
            break;
        }
    }
}

// --- save states ---------------------------------------------------------------------------

std::filesystem::path App::slot_path(int slot) const {
    return game_dir_ / "states" / ("slot" + std::to_string(slot) + ".state");
}

std::string App::slot_label(int slot) const {
    SDL_PathInfo info{};
    const std::string p = path_to_utf8(slot_path(slot));
    if (!SDL_GetPathInfo(p.c_str(), &info)) return "Slot " + std::to_string(slot) + ": empty";
    SDL_DateTime dt{};
    if (!SDL_TimeToDateTime(info.modify_time, &dt, true)) return "Slot " + std::to_string(slot);
    static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    char buf[64];
    std::snprintf(buf, sizeof buf, "Slot %d: %d %s %02d:%02d", slot, dt.day, months[(dt.month - 1) % 12], dt.hour, dt.minute);
    return buf;
}

void App::show_toast(std::string msg) {
    toast_ = std::move(msg);
    toast_ns_ = SDL_GetTicksNS();
}

void App::save_slot(int slot) {
    if (online()) { show_toast("Not during online play"); return; }
    std::vector<std::uint8_t> state;
    if (!machine_ || !machine_->save_state(state)) { show_toast("Saving is not available"); return; }
    const auto file = slot_path(slot);
    if (!write_whole(file, state.data(), state.size())) {
        show_toast("Couldn't write slot " + std::to_string(slot) + ": is the disk full?");
        return;
    }
    SDL_Log("Saved state to %s", path_to_utf8(file).c_str());
    show_toast("Saved to slot " + std::to_string(slot));
    close_menu();
}

void App::load_slot(int slot) {
    if (online()) { show_toast("Not during online play"); return; }
    std::ifstream f(slot_path(slot), std::ios::binary);
    const std::vector<std::uint8_t> state((std::istreambuf_iterator<char>(f)), {});
    if (!machine_ || state.empty()) { show_toast("Slot " + std::to_string(slot) + " is empty"); return; }
    // The high scores and settings stay as they are now, not as they were when it was saved.
    const Machine::SlotLoad loaded = machine_->load_state_keeping_records(state.data(), state.size());
    if (loaded == Machine::SlotLoad::Refused) {
        show_toast("Slot " + std::to_string(slot) + " is damaged, or from another version or romset");
        return;
    }
    presenter_->submit(machine_->frame());
    resync_watchers();
    ach_.casual("save_state");
    ach_.save_loaded();
    show_toast("Loaded slot " + std::to_string(slot) +
               (loaded == Machine::SlotLoad::StateRecords ? ", with the high scores and settings of that time" : ""));
    close_menu();
}

// --- scripted UI checks ------------------------------------------------------------------

void App::run_ui_script(std::vector<Action>& actions) {
    if (SDL_Joystick* j = script_pad_ && script_button_ >= 0 && ui_frame_ > script_button_until_ ? SDL_GetJoystickFromID(script_pad_) : nullptr) {
        SDL_SetJoystickVirtualButton(j, script_button_, false);  // a scripted press is let go a few frames on
        script_button_ = -1;
    }
    if (ui_frame_++ == 0) {
        const char* env = std::getenv("OFFROAD_UI_SCRIPT");
        if (!env) return;
        std::string list = env;
        for (std::size_t pos = 0; pos < list.size();) {
            const std::size_t end = std::min(list.find(',', pos), list.size());
            const std::string item = list.substr(pos, end - pos);
            // "g620:coin" counts the playing machine's frames rather than the window's, for
            // steps that must meet the game at a point however long starting up took.
            const std::size_t colon = item.find(':');
            const bool game = !item.empty() && item[0] == 'g';
            if (colon != std::string::npos)
                ui_script_.push_back({std::atol(item.c_str() + (game ? 1 : 0)), item.substr(colon + 1), game});
            pos = end + 1;
        }
        return;
    }
    const long game_frame = machine_ ? long(machine_->frame_number()) : 0;
    for (;;) {
        auto due = std::find_if(ui_script_.begin(), ui_script_.end(), [&](const UiStep& u) {
            return u.frame <= (u.game ? game_frame : ui_frame_);
        });
        if (due == ui_script_.end()) break;
        const std::string w = due->what;
        ui_script_.erase(due);
        static const std::pair<const char*, Action> names[] = {
            {"menu", Action::Menu}, {"back", Action::Back}, {"up", Action::Up}, {"down", Action::Down},
            {"left", Action::Left}, {"right", Action::Right}, {"confirm", Action::Confirm}};
        for (const auto& [n, a] : names)
            if (w == n) actions.push_back(a);
        if (w == "quit") running_ = false;
        if (w == "coin") coin_frames_ = 10;
        if (w == "nitro") nitro_frames_ = 6;
        if (w.rfind("rewind=", 0) == 0) rewind_ticks_ = std::atoi(w.c_str() + 7);
        if (w.rfind("shot=", 0) == 0) ui_shot_ = w.substr(5);
        // text=... types text, as a keyboard's text events bring it (the address to join).
        if (w.rfind("text=", 0) == 0) {
            ui_text_ = w.substr(5);
            SDL_Event t{};
            t.type = SDL_EVENT_TEXT_INPUT;
            t.text.windowID = SDL_GetWindowID(window_);
            t.text.text = ui_text_.c_str();
            SDL_PushEvent(&t);
        }
        // key=NAME presses a key, as SDL names keys (W, Space, Left Ctrl); keyup=NAME lets it go.
        if (w.rfind("key=", 0) == 0 || w.rfind("keyup=", 0) == 0) {
            const bool down = w[3] == '=';
            SDL_Event k{};
            k.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
            k.key.scancode = SDL_GetScancodeFromName(w.c_str() + (down ? 4 : 6));
            k.key.key = SDL_GetKeyFromScancode(k.key.scancode, SDL_KMOD_NONE, false);
            k.key.down = down;
            SDL_PushEvent(&k);
            input_.script_key(k.key.scancode, down);
        }
        // touch=X/Y puts a finger on its right trackpad, X and Y 0 to 100, and touch=up lifts it
        // (steam only). pad=KIND plugs in a pretend controller (xbox360, xbox, ps3, ps4, ps5, switch, steam,
        // gamecube), to check the symbols shown for it; another pad= takes its place.
        if (w.rfind("pad=", 0) == 0) script_pad(w.substr(4));
        if (w.rfind("size=", 0) == 0) {  // size=WxH: resize the window (a Steam Deck is 1280x800)
            int sw = 0, sh = 0;
            if (std::sscanf(w.c_str() + 5, "%dx%d", &sw, &sh) == 2 && sw > 0 && sh > 0) SDL_SetWindowSize(window_, sw, sh);
        }
        // device=lost, device=reset: as when the graphics driver restarts.
        if (w.rfind("device=", 0) == 0) {
            SDL_Event d{};
            d.type = w == "device=lost" ? SDL_EVENT_RENDER_DEVICE_LOST : SDL_EVENT_RENDER_DEVICE_RESET;
            SDL_PushEvent(&d);
        }
        // The track builder's mouse: in render pixels, as click= is.
        auto point = [&](const char* word, float& x, float& y) {
            const std::size_t n = std::strlen(word);
            if (w.rfind(word, 0) != 0 || w.find('/') == std::string::npos) return false;
            SDL_RenderCoordinatesToWindow(renderer_, float(std::atof(w.c_str() + n)), float(std::atof(w.c_str() + w.find('/') + 1)), &x, &y);
            return true;
        };
        // moza=R12 plugs in a pretend MOZA wheel with its pedals on it, moza=CRP2 pedals of
        // their own: then turn=-100 to 100, gas=0 to 100, rim=BUTTON (counted from 1), and
        // unrim=BUTTON lets it go.
        if (w.rfind("moza=", 0) == 0) script_wheel(w.substr(5));
        if (SDL_Joystick* j = script_base_ && w.rfind("turn=", 0) == 0 ? SDL_GetJoystickFromID(script_base_) : nullptr)
            SDL_SetJoystickVirtualAxis(j, 0, Sint16(std::atof(w.c_str() + 5) * 327));
        if (SDL_Joystick* j = w.rfind("gas=", 0) == 0 ? SDL_GetJoystickFromID(script_pedals_ ? script_pedals_ : script_base_) : nullptr)
            SDL_SetJoystickVirtualAxis(j, script_pedals_ ? 0 : 2, Sint16(std::atof(w.c_str() + 4) * 655 - 32768));
        for (const bool down : {true, false})
            if (SDL_Joystick* j = script_base_ && w.rfind(down ? "rim=" : "unrim=", 0) == 0 ? SDL_GetJoystickFromID(script_base_) : nullptr)
                SDL_SetJoystickVirtualButton(j, std::atoi(w.c_str() + (down ? 4 : 6)) - 1, down);
        float mx = 0, my = 0;
        if (point("move=", mx, my)) {
            SDL_Event m{};
            m.type = SDL_EVENT_MOUSE_MOTION;
            m.motion.which = kScriptMouse;
            m.motion.x = mx, m.motion.y = my, m.motion.xrel = 1;
            SDL_PushEvent(&m);
        }
        for (const auto& [word, button, down] : {std::tuple{"down=", SDL_BUTTON_LEFT, true}, std::tuple{"up=", SDL_BUTTON_LEFT, false},
                                                 std::tuple{"rclick=", SDL_BUTTON_RIGHT, true}})
            if (point(word, mx, my)) {
                SDL_Event m{};
                m.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
                m.button.which = kScriptMouse;
                m.button.button = Uint8(button);
                m.button.down = down;
                m.button.x = mx, m.button.y = my;
                SDL_PushEvent(&m);
            }
        if (w.rfind("wheel=", 0) == 0) {
            SDL_Event m{};
            m.type = SDL_EVENT_MOUSE_WHEEL;
            m.wheel.which = kScriptMouse;
            m.wheel.y = float(std::atof(w.c_str() + 6));
            SDL_PushEvent(&m);
        }
        // The pretend controller's buttons and left stick.
        if (SDL_Joystick* j = script_pad_ ? SDL_GetJoystickFromID(script_pad_) : nullptr) {
            if (w.rfind("button=", 0) == 0) {
                if (script_button_ >= 0) SDL_SetJoystickVirtualButton(j, script_button_, false);
                script_button_ = int(SDL_GetGamepadButtonFromString(w.c_str() + 7));
                script_button_until_ = ui_frame_ + 2;
                SDL_SetJoystickVirtualButton(j, script_button_, true);
            }
            for (const bool down : {true, false})  // hold=a keeps it down until let=a
                if (w.rfind(down ? "hold=" : "let=", 0) == 0)
                    SDL_SetJoystickVirtualButton(j, int(SDL_GetGamepadButtonFromString(w.c_str() + (down ? 5 : 4))), down);
            if (w.rfind("stick=", 0) == 0 && w.find('/') != std::string::npos) {
                SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFTX, Sint16(std::atof(w.c_str() + 6) * 327));
                SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFTY, Sint16(std::atof(w.c_str() + w.find('/') + 1) * 327));
            }
            if (w == "touch=up") SDL_SetJoystickVirtualTouchpad(j, 1, 0, false, 0, 0, 0);
            else if (w.rfind("touch=", 0) == 0 && w.find('/') != std::string::npos)
                SDL_SetJoystickVirtualTouchpad(j, 1, 0, true, float(std::atof(w.c_str() + 6) / 100),
                                               float(std::atof(w.c_str() + w.find('/') + 1) / 100), 1);
            if (w.rfind("rstick=", 0) == 0 && w.find('/') != std::string::npos) {
                SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHTX, Sint16(std::atof(w.c_str() + 7) * 327));
                SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHTY, Sint16(std::atof(w.c_str() + w.find('/') + 1) * 327));
            }
        }
        if (w.rfind("click=", 0) == 0) {
            float x = float(std::atof(w.c_str() + 6)), y = float(std::atof(w.c_str() + w.find('/') + 1));
            SDL_Event e{};
            e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
            e.button.button = SDL_BUTTON_LEFT;
            // handle_mouse maps window to render coordinates; script coordinates are render pixels.
            SDL_RenderCoordinatesToWindow(renderer_, x, y, &e.button.x, &e.button.y);
            handle_mouse(e);
        }
    }
}

void App::script_pad(const std::string& kind) {
    static const struct { const char* kind; Uint16 vendor, product; } pads[] = {
        {"xbox360", 0x045e, 0x028e}, {"xbox", 0x045e, 0x0b12}, {"ps3", 0x054c, 0x0268}, {"ps4", 0x054c, 0x09cc},
        {"ps5", 0x054c, 0x0ce6}, {"switch", 0x057e, 0x2009}, {"steam", 0x28de, 0x1302}, {"gamecube", 0x057e, 0x0337}};
    if (script_pad_) SDL_DetachVirtualJoystick(script_pad_);
    script_pad_ = 0;
    for (const auto& p : pads) {
        if (kind != p.kind) continue;
        SDL_VirtualJoystickDesc d;
        SDL_INIT_INTERFACE(&d);
        d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        d.vendor_id = p.vendor;
        d.product_id = p.product;
        d.naxes = SDL_GAMEPAD_AXIS_COUNT;
        d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        d.name = p.kind;
        const SDL_VirtualJoystickTouchpadDesc pads2[2] = {{1, {}}, {1, {}}};  // a Steam Controller's two
        if (kind == "steam") d.ntouchpads = 2, d.touchpads = pads2;
        script_pad_ = SDL_AttachVirtualJoystick(&d);
        if (!script_pad_) SDL_Log("No pretend controller: %s", SDL_GetError());
    }
}

void App::script_wheel(const std::string& kind) {
    const bool base = kind == "R12";
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = Uint16(base ? SDL_JOYSTICK_TYPE_WHEEL : SDL_JOYSTICK_TYPE_UNKNOWN);
    d.vendor_id = 0x346e;
    d.product_id = base ? 0x0006 : 0x0001;  // the pedals' own number isn't known
    d.naxes = base ? 8 : 3;
    d.nbuttons = base ? 128 : 0;
    d.nhats = base ? 1 : 0;
    d.name = base ? "Gudsen MOZA R12 Base" : "Gudsen MOZA CRP2 Pedals";
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    (base ? script_base_ : script_pedals_) = id;
    SDL_Joystick* j = id ? SDL_OpenJoystick(id) : nullptr;
    if (!j) SDL_Log("No pretend wheel: %s", SDL_GetError());
    for (int a = base ? 1 : 0; j && a < d.naxes; ++a) SDL_SetJoystickVirtualAxis(j, a, -32768);
}

void App::ui_script_shot() {
    if (SDL_Surface* s = SDL_RenderReadPixels(renderer_, nullptr)) {
        SDL_SaveBMP(s, ui_shot_.c_str());
        SDL_DestroySurface(s);
    }
    ui_shot_.clear();
}

// --- title-screen buttons and the mouse ---------------------------------------------------

bool App::launch_screen() const {
    return !builder_ && machine_ && page_ == Page::Closed && !show_pads_ && !net_ && attract_mode();
}

bool App::launch_visible() const { return launch_screen() && !launch_resting_; }

bool App::board() const {
    if (!machine_ || builder_ || show_pads_ || launch_resting_ || !attract_mode()) return false;
    if (net_ && net_->running()) return false;
    return page_ == Page::Closed ? !net_ : options_from_title_;
}

std::vector<App::Launch> App::launch_ids() const {
    std::vector<Launch> v{Launch::Play};
    v.push_back(Launch::TimeTrial);
    if (builder_available()) v.push_back(Launch::Builder);
    for (Launch l : {Launch::Online, Launch::HowTo, Launch::Options, Launch::Mods}) v.push_back(l);
    static constexpr Launch kTo[] = {Launch::ToArcade, Launch::ToSnes, Launch::ToNes};
    for (const Edition e : kEditions)
        if (e != edition_ && edition_machine(e)) v.push_back(kTo[int(e)]);
    if (!missing_editions().empty()) v.push_back(Launch::AddVersion);
    v.push_back(Launch::Exit);
    return v;
}

void App::launch_press(int i) {
    const auto ids = launch_ids();
    if (i < 0 || i >= int(ids.size())) return;
    switch (ids[std::size_t(i)]) {
        case Launch::Play:
            if (offer_hd_art(Launch::Play)) break;
            // a coin for player 1, as the coin button gives (the consoles take it as Start)
            play_frames_ = 1980;
            SDL_Log("Play chosen on the launch screen");
            break;
        case Launch::TimeTrial:
            if (!trial_available()) {
                show_toast(net_              ? "Time Trial isn't available online"
                           : console_playing() ? "Time Trial isn't available for this cartridge or its mods"
                                           : "Time Trial isn't available for this version of the game");
                break;
            }
            if (offer_hd_art(Launch::TimeTrial)) break;
            best_times_.load(best_times_path());
            scan_custom_tracks();
            trial_layout_ %= trial_choices();
            open_menu(Page::TimeTrial, true);
            launch_page_ = Page::TimeTrial;
            menu_sel_ = 3;  // Start
            break;
        case Launch::Builder:
            scan_custom_tracks();
            open_menu(Page::Builder, true);
            launch_page_ = Page::Builder;
            break;
        case Launch::Online:
            open_menu(Page::Online, true);
            launch_page_ = Page::Online;
            menu_sel_ = -1;
            menu_move(1);  // past the lines to read
            break;
        case Launch::HowTo:
            open_menu(Page::HowTo, true);
            howto_from_ = Page::Closed;
            menu_sel_ = int(menu_items().size()) - 1;
            break;
        case Launch::Options: open_menu(Page::Options, true); break;
        case Launch::Mods:
            rescan_mods();  // pick up folders added since
            open_menu(Page::Mods, true);
            launch_page_ = Page::Mods;
            menu_sel_ = -1;
            menu_move(1);
            break;
        case Launch::ToArcade: case Launch::ToSnes: case Launch::ToNes:
            switch_edition(ids[std::size_t(i)] == Launch::ToArcade ? Edition::Arcade
                           : ids[std::size_t(i)] == Launch::ToSnes ? Edition::Snes : Edition::Nes);
            title_hover_ = 0;  // Play, in the other version too
            break;
        case Launch::AddVersion: add_edition(); break;
        case Launch::Exit: running_ = false; break;
    }
}

// The main menu's lines, with a sentence of help each.
std::vector<MenuLine> App::launch_lines() const {
    auto line = [](const char* icon, std::string label, std::string help) {
        MenuLine l{std::move(label)};
        l.icon = icon;
        l.help = std::move(help);
        return l;
    };
    std::vector<MenuLine> v;
    for (const Launch id : launch_ids()) switch (id) {
        case Launch::Play:
            v.push_back(line(">", "Play", edition_ == Edition::Snes  ? "Start the Super NES version: one or two players"
                                          : edition_ == Edition::Nes ? "Start the 1990 NES version: up to four players"
                                                                     : "Insert a coin and race: up to three players"));
            break;
        case Launch::TimeTrial:
            v.push_back(line("%", "Time Trial", "Race alone against the clock in a stock truck, on the track you choose"));
            break;
        case Launch::Builder: v.push_back(line("#", "Track Builder", "Make a track of your own, and race it in Time Trial")); break;
        case Launch::Online: v.push_back(line("@", "Online Play", "Race friends over the internet or a home network")); break;
        case Launch::HowTo: v.push_back(line("?", "How to Play", "The controls for this version, on the keyboard and a controller")); break;
        case Launch::Options: v.push_back(line("=", "Options", "Display, sound, controls, players and gameplay")); break;
        case Launch::Mods: v.push_back(line("+", "Mods", "Switch mods on and off, or add new ones")); break;
        case Launch::ToArcade:
            v.push_back(line("~", "Switch to Arcade", "The 1989 arcade game: same settings, same controls"));
            break;
        case Launch::ToSnes:
            v.push_back(line("~", "Switch to SNES", "The Super NES version: same settings, same controls"));
            break;
        case Launch::ToNes:
            v.push_back(line("~", "Switch to NES", "The 1990 NES version: same settings, same controls"));
            break;
        case Launch::AddVersion:
            v.push_back(line("~", "Add " + missing_editions() + " Version",
                             std::string("Choose ") + (arcade_ ? "your Super Off Road (USA) cartridge dump" : "offroad.zip or a cartridge dump") +
                                 " to add it"));
            break;
        case Launch::Exit: v.push_back(line("x", "Exit", "Close Super Off Road")); break;
    }
    return v;
}

// --- Time Trial ---------------------------------------------------------------------------

void App::scan_custom_tracks() {
    custom_tracks_.clear();
    if (edition_ != Edition::Arcade || romset_.version != GameVersion::Rev4) return;
    auto add = [&](const track::TrackDesc& d, std::string file) {
        CustomTrack c;
        c.desc = d;
        c.file = std::move(file);
        std::uint32_t h = 2166136261u;
        for (const char ch : track::write(d)) h = (h ^ std::uint8_t(ch)) * 16777619u;
        c.key = 1000 + int(h % 1000000u);
        custom_tracks_.push_back(std::move(c));
    };
    for (const track::TrackDesc& d : track::samples()) add(d, {});
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (const auto& e : dir_entries(tracks_dir()))
        if (lower_ext(e.path()) == ".track") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    for (const auto& f : files) {
        if (const auto size = std::filesystem::file_size(f, ec); ec || size > track::kMostFileBytes) {
            SDL_Log("Custom track %s skipped: it can't be read, or is too large", path_to_utf8(f.filename()).c_str());
            continue;
        }
        std::ifstream in(f, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        track::TrackDesc d;
        std::string why;
        if (!track::parse(text, d, &why)) {
            SDL_Log("Custom track %s skipped: %s", path_to_utf8(f.filename()).c_str(), why.c_str());
            continue;
        }
        if (d.name.empty()) d.name = path_to_utf8(f.stem());
        add(d, path_to_utf8(f.filename()));
    }
}

// --- the track builder --------------------------------------------------------------------

std::vector<int> App::builder_rows() const {
    std::vector<int> v;
    for (const bool own : {true, false})
        for (std::size_t i = 0; i < custom_tracks_.size(); ++i)
            if (custom_tracks_[i].file.empty() != own) v.push_back(int(i));
    return v;
}

void App::open_builder(track::TrackDesc t, std::string file) {
    if (!builder_available()) return;
    close_menu();
    if (!builder_) builder_ = std::make_unique<TrackBuilder>(window_, renderer_, *overlay_);
    SDL_Log("Track builder: %s (%s)", t.name.c_str(), file.empty() ? "new" : file.c_str());
    builder_->open(std::move(t), std::move(file));
}

void App::leave_builder() {
    builder_.reset();
    scan_custom_tracks();
    open_menu(Page::Builder, true);
    launch_page_ = Page::Builder;
}

// Into its own file in the tracks folder, named after the track; `as_new`: another one, and
// the one it came from stays as it was.
bool App::save_track(bool as_new) {
    track::Editor& ed = builder_->editor();
    std::string file = as_new ? std::string{} : builder_->file;
    std::error_code ec;
    std::filesystem::create_directories(tracks_dir(), ec);
    if (file.empty()) {
        // A name of its own, so the lists can tell them apart: "New Track", "New Track 2".
        auto taken = [&](const std::string& name) {
            return std::any_of(custom_tracks_.begin(), custom_tracks_.end(), [&](const CustomTrack& c) { return SDL_strcasecmp(c.desc.name.c_str(), name.c_str()) == 0; });
        };
        const std::string was = ed.track().name;
        std::string stem = was;
        while (!stem.empty() && std::isdigit(static_cast<unsigned char>(stem.back()))) stem.pop_back();
        while (!stem.empty() && stem.back() == ' ') stem.pop_back();
        if (stem.empty()) stem = "Track";
        for (int n = 2; taken(ed.track().name) && n < 1000; ++n) {
            const std::string number = " " + std::to_string(n);
            ed.set_words(track::Setting::Name, stem.substr(0, track::kNameLetters - number.size()) + number);
        }
        std::string base;
        for (const char c : ed.track().name) {
            if (std::isalnum(static_cast<unsigned char>(c))) base += char(std::tolower(static_cast<unsigned char>(c)));
            else if (!base.empty() && base.back() != '-') base += '-';
        }
        while (!base.empty() && base.back() == '-') base.pop_back();
        if (base.empty()) base = "track";
        file = base + ".track";
        for (int n = 2; std::filesystem::exists(tracks_dir() / file, ec); ++n) file = base + "-" + std::to_string(n) + ".track";
    }
    const std::filesystem::path path = tracks_dir() / path_from_utf8(file);
    if (!write_whole(path, track::write(ed.track()))) {
        show_toast("Couldn't save the track: is the disk full?");
        return false;
    }
    builder_->file = file;
    ed.mark_saved();
    scan_custom_tracks();
    for (std::size_t i = 0; i < custom_tracks_.size(); ++i)  // the one Time Trial offers next
        if (custom_tracks_[i].file == file) trial_layout_ = trial_layouts() + int(i);
    SDL_Log("Track builder: saved %s", file.c_str());
    show_toast(ed.track().name + " saved");
    return true;
}

void App::start_drive() {
    std::string why;
    auto built = builder_->built(&why);
    if (!built) {
        builder_->note("Not ready to race: " + why, true);
        return;
    }
    builder_->rest();
    start_trial(std::move(built));
}

void App::builder_asks() {
    switch (builder_->take_ask()) {
        case TrackBuilder::Ask::Menu:
            builder_->rest();
            open_menu(Page::BuildMenu);
            break;
        case TrackBuilder::Ask::Save: save_track(false); break;
        case TrackBuilder::Ask::Drive: start_drive(); break;
        default: break;
    }
}

int App::trial_choices() const {
    return trial_layouts() + (edition_ == Edition::Arcade && !net_ ? int(custom_tracks_.size()) : 0);
}

const App::CustomTrack* App::trial_custom() const {
    const int i = trial_layout_ - trial_layouts();
    return edition_ == Edition::Arcade && i >= 0 && i < int(custom_tracks_.size()) ? &custom_tracks_[std::size_t(i)] : nullptr;
}

const App::CustomTrack* App::custom_by_key(int key) const {
    if (key < 1000) return nullptr;
    for (const CustomTrack& c : custom_tracks_)
        if (c.key == key) return &c;
    return nullptr;
}

bool App::trial_available() const {
    if (net_) return false;
    return (snes_playing() && snes_->map_known()) || (nes_playing() && nes_->trial_known()) || (arcade_playing() && arcade_map());
}

int App::trial_layouts() const {
    return edition_ == Edition::Snes ? snes::kTrackCount : edition_ == Edition::Nes ? nes::kTrackCount : leland::kLayoutCount;
}

bool App::trial_has_reverse() const {
    if (drive_ || trial_custom()) return false;
    return edition_ != Edition::Snes || !snes_ || snes_->race_for(trial_layout_, true) >= 0;
}

std::string App::trial_layout_name(int layout) const {
    if (layout >= trial_layouts() && layout < trial_choices()) return custom_tracks_[std::size_t(layout - trial_layouts())].desc.name;
    const char* name = edition_ == Edition::Snes ? snes::track_name(layout)
                     : edition_ == Edition::Nes  ? nes::track_name(layout)
                                                 : leland::layout_name(layout, arcade_map() ? *arcade_map() : leland::rev4_map());
    return name ? name : "?";
}

std::string App::trial_track_name(int track) const {
    if (track == kDriveTrack) return builder_ ? builder_->editor().track().name : "Test drive";
    if (const CustomTrack* c = custom_by_key(track)) return c->desc.name;
    const int n = trial_layouts();
    return trial_layout_name(track % n) + (track >= n ? " (reverse)" : "");
}

std::string App::trial_time_text(int time) const {
    return edition_ == Edition::Arcade ? leland::race_time_text(time) : time_text_ms(time);
}

void App::start_trial(std::shared_ptr<const track::BuiltTrack> drive) {
    if (!trial_available()) return;
    drive_ = drive != nullptr;
    if (snes_playing()) {
        snes_->trial_begin(trial_layout_, trial_reverse_ && trial_has_reverse(), env_set("OFFROAD_TRIAL_RIVAL"));
    } else if (nes_playing()) {
        nes_->trial_begin(trial_layout_, trial_reverse_, env_set("OFFROAD_TRIAL_RIVAL"));
    } else {
        // A custom track is built the first time it is raced, and takes layout 7's place.
        std::shared_ptr<const track::BuiltTrack> custom = std::move(drive);
        if (const CustomTrack* c = custom ? nullptr : trial_custom()) {
            auto& entry = custom_tracks_[std::size_t(trial_layout_ - trial_layouts())];
            if (!entry.built) {
                auto built = std::make_shared<track::BuiltTrack>();
                std::string why;
                if (!track::build(c->desc, *built, &why)) {
                    show_toast(c->desc.name + " can't be raced: " + why);
                    return;
                }
                SDL_Log("Custom track %s: lap %.1f cells, %d zones, %d bytes of ground", c->desc.name.c_str(), built->lap,
                        built->zones, built->terrain_bytes);
                entry.built = std::move(built);
            }
            custom = entry.built;
        }
        clock_.set_speed_percent(100.0);
        offroad_->save_nvram(arcade_dir_);  // the records on disk are up to date before they're set aside
        if (!offroad_->set_custom_track(custom) || !offroad_->begin_trial(custom ? track::kSlot : trial_track())) {
            offroad_->set_custom_track(nullptr);
            drive_ = false;
            show_toast("Time Trial couldn't start");
            return;
        }
        offroad_->reset();
    }
    trial_ = TrialStage::Loading;
    trial_frames_ = 0;
    play_frames_ = coin_frames_ = nitro_frames_ = 0;
    rewind_.clear();
    close_menu();
    SDL_Log("Time Trial: %s", trial_track_name(trial_track()).c_str());
}

// The game from a reset to the start line, unseen and unheard. The arcade: the boot, a
// coin at frame 600, joining at 700, the entry screens left to time out, then the race
// loading (about 2,650 frames in all). The SNES: SnesMachine::trial_frame's presses (about
// 1,400 frames). The NES: NesMachine::trial_frame's (about 2,550). Run in batches, a fraction of a second each.
void App::trial_loading() {
    for (int k = 0; k < 500 && trial_ == TrialStage::Loading; ++k, ++trial_frames_) {
        bool on_line;
        if (snes_playing()) {
            on_line = snes_->trial_frame();
        } else if (nes_playing()) {
            on_line = nes_->trial_frame();
        } else {
            MachineInputs in;
            if (trial_frames_ >= 600 && trial_frames_ < 606) in.coin[0] = true;
            if (trial_frames_ >= 700 && trial_frames_ < 706) in.player[0].nitro = true;
            offroad_->run_frame(in);
            on_line = offroad_->park_computer_trucks(env_set("OFFROAD_TRIAL_RIVAL"));
            if (on_line) {
                offroad_->poke_master(std::uint16_t(0xe000 + arcade_map()->winner_time), 0);  // a demo race's winner may be there
                offroad_->poke_master(std::uint16_t(0xe001 + arcade_map()->winner_time), 0);
            }
        }
        if (on_line) {
            machine_->save_state(trial_start_);
            load_ghost();
            start_ghost_recording();
            trial_ = TrialStage::Racing;
            resync_watchers();
            clock_.reset();
            presenter_->submit(machine_->frame());
            SDL_Log("Time Trial: on the start line after %d frames", trial_frames_);
        } else if (trial_frames_ > 6000) {
            SDL_Log("Time Trial: the race didn't load");
            show_toast("Time Trial couldn't start");
            end_trial(Page::Closed);
        }
    }
    audio_buf_.clear();
    machine_->drain_audio(audio_buf_);
    audio_buf_.clear();
}

void App::trial_check_finish() {
    int ticks = 0;
    if (snes_playing()) {
        // The SNES: the lap count goes past four as a truck finishes, and the race clock
        // stops with the winner (with OFFROAD_TRIAL_RIVAL, the grey truck may win).
        const auto& w = snes_->console().wram();
        bool done = false;
        for (int d = 0; d < snes::ram::kDrivers; ++d) done = done || w[std::size_t(snes::ram::kLap + d)] > snes::ram::kLapsPerRace;
        if (!done) return;
        ticks = snes::race_time_ms(w.data());
    } else if (nes_playing()) {
        // The NES: the lap goes past four as the truck finishes, and the clock stops. At 100
        // seconds the game calls the race off: from the start line again.
        const auto& m = nes_->console().ram();
        if (m[nes::ram::kTruck + nes::ram::kLap] <= nes::ram::kLapsPerRace) {
            if (nes::race_time_ms(m.data()) >= nes::kTimeLimitMs) {
                restart_trial();
                show_toast("Out of time: the NES version stops a race at 100 seconds");
            }
            return;
        }
        ticks = nes::race_time_ms(m.data());
        // The picture catches up with the lap and the clock in the next few frames.
        for (int k = 0; k < 4; ++k) machine_->run_frame(MachineInputs{});
    } else {
        // The game writes the winner's time as the winner crosses the line for the last
        // time (cleared on the start line): alone on the track, the winner is the player.
        const std::uint8_t* r = offroad_->master_ram();
        const int at = arcade_map()->winner_time;
        ticks = r[at] | (r[at + 1] << 8);
    }
    if (ticks <= 0) return;
    trial_ticks_ = ticks;
    trial_ = TrialStage::Done;
    if (drive_) {
        trial_place_ = -1;
        ghost_rec_.clear();
        SDL_Log("Test drive: %s in %s", trial_track_name(trial_track()).c_str(), trial_time_text(ticks).c_str());
        open_menu(Page::TrialDone);
        menu_sel_ = -1;
        menu_move(1);
        return;
    }
    trial_place_ = best_times_.add(trial_track(), ticks, today_date());
    // Every finished run goes to the track's leaderboard, in milliseconds; not one the
    // computer drove for a test.
    const int board = trial_board(trial_track()), ms = console_playing() ? ticks : leland::race_time_ms(ticks);
    if (!ranked()) SDL_Log("Time Trial: not posted: the leaderboards are for arcade revision 4 and the USA cartridges");
    else if (!env_set("OFFROAD_TRIAL_RIVAL")) ach_.lboard(board, ms);
    else SDL_Log("Time Trial: not posted to leaderboard %d (%d ms): the computer drove", board, ms);
    if (trial_place_ >= 0 && !best_times_.save(best_times_path())) show_toast("Couldn't save the best times");
    if (trial_place_ == 0) {  // the new best run becomes the track's ghost
        const FrameBuffer& fb = machine_->frame();
        drop_ghost();
        ghost_ = ghost_rec_.finish(ticks, fb.width, fb.height);
        if (!ghost_.save(ghost_path(trial_track()))) show_toast("Couldn't save the ghost");
        SDL_Log("Time Trial: ghost saved, %zu frames, %zu looks", ghost_.frames(), ghost_.looks());
    }
    ghost_rec_.clear();
    SDL_Log("Time Trial: %s in %s (%d)%s", trial_track_name(trial_track()).c_str(), trial_time_text(ticks).c_str(), ticks,
            trial_place_ == 0 ? ", a new best" : "");
    open_menu(Page::TrialDone);
    const auto items = menu_items();
    for (std::size_t i = 0; i < items.size(); ++i)
        if (items[i].first == Item::TrialAgain) menu_sel_ = int(i);
}

void App::trial_record_frame() {
    GhostLook look;
    int x = 0, y = 0;
    if (snes_playing()) {
        if (!snes_->truck_picture(0, look, x, y)) look = GhostLook{};
        ghost_rec_.add(look, x, y);
    } else if (nes_playing()) {
        if (!nes_->truck_picture(0, look, x, y)) look = GhostLook{};
        ghost_rec_.add(look, x, y);
    } else if (offroad_) {
        double ax = 0, ay = 0;
        int facing = 0;
        static const bool rival = env_set("OFFROAD_TRIAL_RIVAL");  // Ironman's run then (see app.h)
        if (!offroad_->truck_picture(rival ? 3 : 0, look, x, y, ax, ay, facing)) look = GhostLook{};
        ghost_rec_.add(look, x, y, facing, ax, ay);
        const FrameBuffer& fb = offroad_->frame();
        ghost_rec_.count_scenery(fb.pens.data(), FrameBuffer::kWidth, FrameBuffer::kHeight, 0x3c0);  // pens are the game's 320
    }
    ++trial_run_frame_;
}

// Frame i of a ghost is the picture shown after the run's frame i + 1. The arcade's truck is
// cut from the picture just made, and so is the NES's; the SNES's sprite table, read after a frame, is the one
// the next frame shows, so its recording starts a frame later.
void App::start_ghost_recording() {
    ghost_rec_.clear();
    trial_run_frame_ = 0;
    if (snes_playing()) ghost_rec_.add(GhostLook{}, 0, 0);
}

void App::load_ghost() {
    drop_ghost();
    if (!ghost_.load(ghost_path(trial_track()))) ghost_.clear();
}

void App::drop_ghost() {
    for (SDL_Texture* t : ghost_tex_)
        if (t) SDL_DestroyTexture(t);
    ghost_tex_.clear();
    ghost_.clear();
}

// The ghost's frame for the picture on screen, faint and a little cooler in colour than the
// trucks, over the game's picture (so in every view, shader and HD pack alike).
void App::draw_ghost() {
    if (trial_ != TrialStage::Racing || !settings_.trial_ghost || ghost_.empty() || !machine_) return;
    const FrameBuffer& fb = machine_->frame();
    if (ghost_.screen_w != fb.width || ghost_.screen_h != fb.height) return;
    const int shown = trial_run_frame_ - 1 + std::clamp(settings_.run_ahead, 0, 2);  // run-ahead shows later frames
    const Ghost::Frame* f = ghost_.at(std::size_t(std::max(0, shown)));
    if (!f || f->look == Ghost::kNone) return;
    if (ghost_tex_.size() < ghost_.looks()) ghost_tex_.resize(ghost_.looks(), nullptr);
    const GhostLook& l = ghost_.look(f->look);
    SDL_Texture*& tex = ghost_tex_[f->look];
    if (!tex) {
        tex = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, l.w, l.h);
        if (!tex) return;
        SDL_UpdateTexture(tex, nullptr, l.argb.data(), l.w * 4);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
        SDL_SetTextureColorMod(tex, 190, 225, 255);
        SDL_SetTextureAlphaModFloat(tex, 0.55f);
    }
    const SDL_FRect r = presenter_->game_rect();
    const float sx = r.w / float(fb.width), sy = r.h / float(fb.height);
    const SDL_FRect dst{r.x + float(f->x) * sx, r.y + float(f->y) * sy, float(l.w) * sx, float(l.h) * sy};
    const SDL_Rect clip{int(r.x), int(r.y), int(r.w), int(r.h)};
    SDL_SetRenderClipRect(renderer_, &clip);
    SDL_RenderTexture(renderer_, tex, nullptr, &dst);
    SDL_SetRenderClipRect(renderer_, nullptr);
}

void App::restart_trial() {
    if (trial_ == TrialStage::Off || trial_start_.empty()) return;
    machine_->load_state(trial_start_.data(), trial_start_.size());
    start_ghost_recording();
    trial_ = TrialStage::Racing;
    rewind_.clear();
    resync_watchers();
    close_menu();
}

void App::drop_trial() {
    if (trial_ == TrialStage::Off) return;
    trial_ = TrialStage::Off;
    drive_ = false;
    drop_ghost();
    ghost_rec_.clear();
    trial_start_.clear();
    rewind_.clear();
    reset_playing();
    resync_watchers();
}

// The playing version only: a game paused in another one stays as it is.
void App::reset_playing() {
    if (edition_ == Edition::Snes) {
        if (snes_) snes_->trial_reset();
    } else if (edition_ == Edition::Nes) {
        if (nes_) nes_->trial_reset();
    } else if (offroad_) {
        offroad_->end_trial();
        offroad_->set_custom_track(nullptr);
        offroad_->reset();
    }
}

void App::back_to_title() {
    if (!machine_) return;
    machine_->save_nvram(game_dir_);
    reset_playing();
    rewind_.clear();
    play_frames_ = coin_frames_ = nitro_frames_ = 0;
    const MachineInputs none;
    for (int k = 0; k < 30; ++k) machine_->run_frame(none);  // into attract mode, for the main menu
    audio_buf_.clear();
    machine_->drain_audio(audio_buf_);
    audio_buf_.clear();
    presenter_->submit(machine_->frame());
    resync_watchers();
}

// Back to the game as it was: the records put back, a fresh boot into attract mode.
void App::end_trial(Page then) {
    trial_ = TrialStage::Off;
    drive_ = false;
    drop_ghost();
    ghost_rec_.clear();
    trial_start_.clear();
    rewind_.clear();
    back_to_title();
    if (then == Page::Closed) {
        close_menu();
    } else {
        open_menu(then, true);
        launch_page_ = then;
        const auto items = menu_items();
        for (std::size_t i = 0; i < items.size(); ++i)
            if (items[i].first == Item::TrialStart) menu_sel_ = int(i);
    }
}

void App::ask_wheel(int bind) {
    if (bind >= kWheelBindCount) {
        wheel_all_ = false;
        show_toast("Your wheel is set up");
        return;
    }
    capture_wheel_ = bind;
    input_.begin_wheel_capture(WheelBind(bind));
    const auto items = menu_items();
    for (std::size_t i = 0; i < items.size(); ++i)
        if (items[i].first == Item(int(Item::WheelSteer) + bind)) menu_sel_ = int(i);
}

std::string App::wheel_question() const {
    const WheelBind b = WheelBind(std::max(0, capture_wheel_));
    const std::string ask = b == WheelBind::Steer ? "Turn the wheel to the right"
                          : b == WheelBind::Gas ? "Press the gas pedal all the way down"
                                                : std::string("Press the button for: ") + wheel_bind_title(b);
    const std::string pass = b == WheelBind::Steer ? "" : "Turning the wheel or ";
    return ask + "   " + pass + key_symbol(SDL_SCANCODE_BACKSPACE) + (wheel_all_ ? " skips   " : " leaves it   ") + key_symbol(SDL_SCANCODE_ESCAPE) + " cancels";
}

std::string App::item_help(Item it, int mod_index) const {
    switch (it) {
        case Item::Options: return "Display, sound, controls and more";
        case Item::ControllerTest: return "See every button, stick and gyro as you use them";
        case Item::ToDisplay: return "View, scale, filters, the CRT look and the window";
        case Item::ToSound: return "Volume, music and effects, the cabinet's sound and latency";
        case Item::ToControls: return "Steering, rumble, keys and buttons";
        case Item::ToPlayers: return "Which controller each player uses";
        case Item::ToGameplay: return "Speed, rewind, run-ahead and hints";
        case Item::ToHowTo: return "The controls for this version";
        case Item::ToOnline: return "Race friends over the internet or a home network";
        case Item::ToMods: return "Switch mods on and off, or add new ones";
        case Item::ToRa: return "Sign in and earn achievements";
        case Item::View: return "Original is the game's own picture; Enhanced uses the settings below " + key_symbol(SDL_SCANCODE_F1);
        case Item::Scale: return "Integer keeps every pixel the same size";
        case Item::Filter: return "Sharp keeps pixels crisp at any size";
        case Item::Crt: return "A curved tube with a glow, like the cabinet's";
        case Item::Scanlines: return "Dark lines between the picture's rows";
        case Item::Brightness: return "Lighter or darker";
        case Item::Contrast: return "More or less difference between light and dark";
        case Item::Saturation: return "Stronger or paler colours";
        case Item::Gamma: return "Lifts or deepens the darker colours";
        case Item::ColourBlind: return "Shifts colours that are hard to tell apart";
        case Item::Blend: return "Mixes frames to soften flicker";
        case Item::Border: return "What fills the sides of a wide screen";
        case Item::ToHdArt: return "New art for all three versions: install it, switch it on or off, or remove it";
        case Item::HdArtGet: return "You can play while it downloads. It stays until you remove it";
        case Item::HdArtLater: return "It stays in Options, under HD Art";
        case Item::HdArtStop: return "Keeps what has downloaded so far, to continue later";
        case Item::HdArtUse: return "The new art, or the game's own pictures with your other settings";
        case Item::HdArtRemove: return "Deletes it from this computer. It can be downloaded again";
        case Item::HdPack: return "The game redrawn in more detail, from a pack of pictures";
        case Item::DumpTiles: return "Saves the game's tiles, for making packs";
        case Item::ShaderFolder: return "A slang shader for the picture";
        case Item::ShaderPreset: return "Which of the shader's presets";
        case Item::Vsync: return "No tearing; may add a little delay";
        case Item::FrameLimit: return "How often the screen is drawn";
        case Item::Fullscreen: return "Also " + key_symbol(SDL_SCANCODE_F11) + " or " + key_symbol(SDL_SCANCODE_LALT) + key_symbol(SDL_SCANCODE_RETURN);
        case Item::UiScale: return "The size of the menus in the game";
        case Item::Hud: return "Frame rate and timing in a corner";
        case Item::Volume: return "How loud the game is";
        case Item::MusicVolume: return "How loud the music is, under the volume above";
        case Item::EffectsVolume: return "Nitro, crashes and the rest, under the volume above";
        case Item::SoundChar: return "Cabinet sounds like the arcade's speaker; Clean is the plain mix";
        case Item::Stereo: return "Wide or Stereo spreads the sound; Mono keeps it in the middle";
        case Item::Latency: return "Raise it if the sound crackles";
        case Item::AudioOut: return "The sound device";
        case Item::Steering: return "Steer with the stick, by tilting the controller, or on its trackpad";
        case Item::SteerSens: return "How far a push turns the truck";
        case Item::SteerInvert: return "Turn the gyro steering the other way";
        case Item::Rumble: return console_playing() ? "Shakes on nitros, laps and wins" : "Shakes on bumps, landings, nitros and wins";
        case Item::ToKeys: return "Change which keys do what";
        case Item::ToButtons: return "Change which buttons do what";
        case Item::ToWheel: return "Set up a steering wheel, its pedals and its force feedback";
        case Item::WheelAll: return "Asks for each control in turn: turn it or press it";
        case Item::WheelSteer: return "Choose, then turn the wheel to the right";
        case Item::WheelGas: return "Choose, then press the gas pedal all the way down";
        case Item::WheelNitro: case Item::WheelCoin: case Item::WheelRewind: case Item::WheelView: case Item::WheelConfirm:
        case Item::WheelBack: case Item::WheelMenu: return "Choose, then press a button, paddle or pedal";
        case Item::WheelLock: return "20% is 90 degrees each way on a 900-degree wheel";
        case Item::WheelFeel: return "Car: turns while the wheel is turned. Cabinet: as far as you spin it";
        case Item::WheelForce: return "Pulls to the middle, shakes on bumps. Start low on a strong wheel";
        case Item::WheelPlayer: return "Whose truck the wheel drives";
        case Item::WheelReset: return "Put the wheel's settings back as they were";
        case Item::Seat1: case Item::Seat2: case Item::Seat3: case Item::Seat4: return "Choose, then press a button on that player's controller";
        case Item::Speed: return "Slower or faster than the original";
        case Item::Rewind: return "Hold " + input_.button_symbols().rewind + " in a race to go back a few seconds";
        case Item::RunAhead: return "Cuts the delay between a press and the picture";
        case Item::PauseUnfocused: return "Pause when the window is in the background";
        case Item::Hints: return "The bar of controls along the edge of the screen";
        case Item::GameVersion: return "Left and right look at the others; choosing one restarts the game";
        case Item::ToMain: return "Ends this game and goes back to the main menu";
        case Item::SaveState: return "Keeps the game as it is now, to go back to";
        case Item::LoadState: return "Goes back to a saved game";
        case Item::Recompile: return "Run the recompiled game code";
        case Item::Edition: return "The arcade game, the SNES version or the NES version";
        case Item::RaEnable: return "Earn achievements on the SNES version";
        case Item::RaUser: case Item::RaPassword: return "Your RetroAchievements account";
        case Item::RaSignIn: return "Sign in to RetroAchievements";
        case Item::RaSignOut: return "Sign out of RetroAchievements";
        case Item::NetHost: return "Wait here for a friend to join";
        case Item::NetAddress: return "The code on the host's screen, or an address; then Join";
        case Item::NetJoin: return "Join that player's game";
        case Item::NetCode: return "Holds your internet address: give it to friends only. Choose it to copy it";
        case Item::NetInvite: return "When a friend can't get in: type the code on their screen";
        case Item::NetDelay: return "More delay hides a slow connection; less feels quicker";
        case Item::NetLeave: return "Leave the online game";
        case Item::Mod:
            if (mod_index < int(mods_found_.size())) {
                const ModInfo& m = mods_found_[std::size_t(mod_index)];
                if (!m.description.empty()) return m.description;
                if (!m.author.empty()) return "By " + m.author + ". Switching it restarts the game";
            }
            return "Switching it restarts the game";
        case Item::AddMods: return "Copy mods from a USB stick, an SD card or Downloads";
        case Item::AddModSource: return "Copy this mod into the game";
        case Item::RescanSources: return "Look again, after plugging in a USB stick or SD card";
        case Item::OpenModsFolder: return "Open the folder in your file manager";
        case Item::BindLeft: case Item::BindRight: case Item::BindGas: case Item::BindNitro: case Item::BindCoin:
        case Item::BindRewind: case Item::BindView: return "Choose, then press the new key or button";
        case Item::ResetBinds: return "Put every key or button back as it was";
        case Item::TrialTrack:
            return edition_ == Edition::Snes ? "The sixteen tracks of the home version"
                   : trial_choices() > trial_layouts() ? "The eight tracks of the arcade game, then tracks of your own"
                                                       : "The eight tracks of the arcade game";
        case Item::TrialDirection:
            return trial_has_reverse() ? "Reverse runs the track the other way round" : "This track only runs one way";
        case Item::TrialGhost: return "A faint copy of your best run on the track races with you";
        case Item::TrialStart: return "Four laps alone in a stock truck: the clock starts at the green light";
        case Item::ToBestTimes: return "Your best time on every track, each way";
        case Item::TrialAgain: return "The same track again, from the start line";
        case Item::BuildNew: return "A track as wide as the arcade game's own";
        case Item::BuildNewWide: return "A bigger track that fills a 16:9 screen";
        case Item::BuildOpen: return "Change this track";
        case Item::TrialNewTrack: return "Back to the Time Trial page";
        case Item::TrialQuit: return "Back to the main menu";
        case Item::Back: return "Back to the page before";
        default: return {};
    }
}

float App::item_level(Item it) const {
    const auto& e = settings_.enhanced;
    auto f = [](int v, int lo, int hi) { return std::clamp(float(v - lo) / float(hi - lo), 0.0f, 1.0f); };
    switch (it) {
        case Item::Volume: return f(settings_.volume, 0, 100);
        case Item::MusicVolume: return f(settings_.music_volume, 0, 100);
        case Item::EffectsVolume: return f(settings_.effects_volume, 0, 100);
        case Item::Scanlines: return f(e.scanlines, 0, 100);
        case Item::Brightness: return f(e.brightness, -50, 50);
        case Item::Contrast: return f(e.contrast, 50, 150);
        case Item::Saturation: return f(e.saturation, 0, 200);
        case Item::Gamma: return f(e.gamma, 50, 200);
        case Item::UiScale: return f(settings_.ui_scale, 75, 200);
        case Item::SteerSens: return f(settings_.steer_sensitivity, 50, 200);
        case Item::Rumble: return f(settings_.rumble, 0, 100);
        case Item::WheelLock: return f(settings_.wheel_lock, 0, 100);
        case Item::WheelForce: return f(settings_.wheel_force, 0, 100);
        default: return -1;
    }
}

BoardView App::board_view(const std::vector<std::pair<Item, MenuLine>>& items) const {
    BoardView v;
    v.look = int(edition_);
    v.version = edition_ == Edition::Arcade ? "ARCADE" : edition_name(edition_);
    const auto b = input_.button_symbols();
    if (page_ == Page::Closed) {
        v.lines = launch_lines();
        v.selected = title_hover_;
    } else {
        static const char* names[] = {"", "Paused", "Options", "Display", "Sound", "Controls", "Players", "Gameplay",
                                      "How to Play", "Keyboard Keys", "Controller Buttons", "Online Play", "Mods",
                                      "RetroAchievements", "Add Mods", "Time Trial", "Time Trial", "Best Times",
                                      "HD Art", "Play It in HD?", "Track Builder", "Track Builder", "Wheel and Pedals"};
        v.crumb = names[int(page_)];
        if (page_ == Page::HdOffer && hd_art_state_.installed) v.crumb = "HD Art Update";
        int mod_index = 0;
        for (const auto& [it, line] : items) {
            MenuLine l = line;
            l.help = item_help(it, it == Item::Mod ? mod_index++ : 0);
            l.level = item_level(it);
            // The bars are short: "(Enhanced)" moves from the label to the help.
            if (const auto at = l.label.find(" (Enhanced)"); at != std::string::npos) {
                l.label.erase(at, 11);
                l.help += l.help.empty() ? "Enhanced view only" : " (Enhanced view)";
            }
            v.lines.push_back(std::move(l));
        }
        v.selected = menu_sel_;
        if (page_ == Page::HowTo) {
            v.help = snes_playing() ? "Start at the title, Select to join; pick letters for your name, then EXIT"
                     : nes_playing() ? "Start at the title and choose the players; pick letters for your name, then FINISH"
                                     : "Insert a coin to join; pick your initials, birthdate and country";
            for (auto& l : v.lines)
                if (!l.info) l.help = v.help;
        }
        if (page_ == Page::WheelSetup && input_.capturing())
            for (auto& l : v.lines) l.help = wheel_question();
        if ((page_ == Page::Keys || page_ == Page::Buttons) && input_.capturing())
            v.help = page_ == Page::Keys ? "Press the new key; " + key_symbol(SDL_SCANCODE_ESCAPE) + " cancels"
                                          : "Press the new button or trigger; " + pad_symbol("start", input_.first_pad_type()) + " cancels";
    }
    auto pct = [](int n) { return std::to_string(n) + "%"; };
    v.glance = {{"Volume", settings_.volume ? pct(settings_.volume) : "Muted", float(settings_.volume) / 100},
                {"Rumble", settings_.rumble ? pct(settings_.rumble) : "Off", float(settings_.rumble) / 100},
                {"Scanlines", settings_.enhanced.scanlines ? pct(settings_.enhanced.scanlines) : "Off",
                 float(settings_.enhanced.scanlines) / 100}};
    if (const auto p = hd_art_.progress(); p.stage == HdArtInstaller::Stage::Working && p.total) {
        const int done = int(p.done * 100 / p.total);
        v.glance.push_back({"HD art", pct(done), float(done) / 100});
    }
    v.legend.push_back({b.up_down, "Move"});
    const bool adjust = v.selected >= 0 && v.selected < int(v.lines.size()) && v.lines[std::size_t(v.selected)].adjustable;
    if (adjust) v.legend.push_back({b.left_right, "Change"});
    v.legend.push_back({b.confirm, "Select"});
    if (page_ != Page::Closed) v.legend.push_back({b.back, "Back"});
    else v.legend.push_back({b.coin, console_playing() ? "Start" : "Coin"});
    v.corner = std::string("v") + OFFROAD_VERSION + "  " + (console_playing() ? cartridge_label() : game_set(romset_.version).title);
    return v;
}

std::string App::control_hint() const {
    if (!machine_) return {};
    const auto b = input_.button_symbols();
    const std::string steer = b.steer;
    const std::string nitro = b.nitro;
    if (net_ && !net_->running()) return net_status() + (net_host_ && !net_link_->reach().code.empty() ? "   Your code: " + net_link_->reach().code : "") + "   " + b.menu + "  Online Play";
    // The launch screen: Up/Down and Confirm in its menu, or the coin button straight away.
    if (attract_mode() && net_)  // online: no launch menu, the coin button starts
        return b.coin + (snes_playing() ? "  Start and join   " : nes_playing() ? "  Start   " : "  Insert coin   ") + b.menu + "  Menu";
    if (attract_mode())
        return b.confirm + "  Select   " + b.up_down + "  Move   " + b.coin +
               (console_playing() ? "  Start" : "  Insert coin") + "   " + b.view + "  Original view";
    if (nes_playing()) {
        const std::string gas = b.keyboard ? first_key_symbol(snes_gas_keys(settings_)) : b.gas;
        if (nes_->choosing_players())
            return b.up_down + "  Move   " + (b.keyboard ? b.confirm : nitro) + "  Pick   " + b.menu + "  Menu";
        if (!nes_watcher_.view().racing)  // the names, flags, the shop, the results
            return b.arrows + "  Move   " + gas + "  Pick   Name: pick FINISH   Shop: Next Race   " +
                   b.menu + "  Menu";
        return steer + "  Steer   " + b.gas + "  Gas   " + nitro + "  Nitro   " + (rewind_works() ? b.rewind + "  Rewind (hold)   " : "") + b.menu + "  Menu";
    }
    if (snes_playing()) {
        const std::string gas = b.keyboard ? first_key_symbol(snes_gas_keys(settings_)) : b.gas;  // the arrows are the D-pad here
        if (!snes_watcher_.view().racing)  // the driver names, the shop, the results
            return b.arrows + "  Move   " + gas +
                   "  Pick   Name: pick EXIT (Up from the top row)   Shop: Start Next Race   " + b.menu + "  Menu";
        return steer + "  Steer   " + b.gas + "  Gas   " + nitro + "  Nitro   " + (rewind_works() ? b.rewind + "  Rewind (hold)   " : "") +
               b.menu + "  Menu";
    }
    const leland::RamMap* map = arcade_map();
    if (map && !watcher_.view().racing) {  // initials, birthdate, Speed Shop, results
        std::string h = b.arrows + "  Move   " + nitro + "  Pick   ";
        // The year list opens on 30-99; 00-29 are above it, out of sight until the cursor
        // goes up past 30. Two digits: 05 does for 1905 or 2005 (the game only matches it).
        for (int p = 0; p < 3; ++p)
            if (leland::menu_task(offroad_->master_ram(), p) == map->year) {
                h += "Born 2000 or later: Up past 30 for 00-29   ";
                break;
            }
        return h + b.coin + "  Add coin   " + b.menu + "  Menu";
    }
    return steer + "  Steer   " + b.gas + "  Gas   " + nitro + "  Nitro   " + (rewind_works() ? b.rewind + "  Rewind (hold)   " : "") +
           b.menu + "  Menu";
}

void App::handle_mouse(const SDL_Event& e) {
    float x = 0, y = 0;
    // A window that moves or resizes under a still pointer reports motion of zero: that is
    // not the player pointing at anything, so it must not take the keyboard's selection.
    if (e.type == SDL_EVENT_MOUSE_MOTION) {
        if (e.motion.xrel == 0.0f && e.motion.yrel == 0.0f) return;
        x = e.motion.x;
        y = e.motion.y;
    }
    else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) { x = e.button.x; y = e.button.y; }
    else return;
    SDL_RenderCoordinatesFromWindow(renderer_, x, y, &x, &y);
    auto hit = [&](const std::vector<SDL_FRect>& rects) {
        const SDL_FPoint p{x, y};
        for (std::size_t i = 0; i < rects.size(); ++i)
            if (SDL_PointInRectFloat(&p, &rects[i])) return int(i);
        return -1;
    };
    const bool click = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
    if (show_pads_) return;
    typing_pointer_ = {x, y};
    if (editing_address_ && typing_keys_) {
        if (const int i = hit(typing_rects_); i >= 0 && click) press_text_key(i);
        return;
    }
    if (!machine_ && page_ == Page::Closed && click && touch_enabled_) {
        open_romset_dialog();  // "tap to choose"
    } else if (page_ != Page::Closed) {
        const int i = hit(menu_rects_);
        if (i < 0) return;
        const auto items = menu_items();
        if (i >= int(items.size()) || !items[std::size_t(i)].second.enabled || items[std::size_t(i)].second.info) return;
        menu_sel_ = i;
        if (click) menu_activate(0);
    } else if (launch_visible()) {
        launch_input_ns_ = SDL_GetTicksNS();
        if (const int i = hit(title_rects_); i >= 0) {
            title_hover_ = i;
            if (click) launch_press(i);
        }
    } else if (launch_screen() && click) {
        launch_resting_ = false;  // a click wakes a resting launch screen
        launch_input_ns_ = SDL_GetTicksNS();
    }
}

void App::tick() {
    std::vector<Action> actions;
    SDL_Event e;
    const bool in_builder = building() && page_ == Page::Closed && !show_pads_;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) running_ = false;
        // The Steam overlay, the Deck's Quick Access menu, alt-tab, or the system going to
        // sleep: stop the race behind the pause menu rather than play on unseen.
        else if ((e.type == SDL_EVENT_WINDOW_FOCUS_LOST || e.type == SDL_EVENT_WILL_ENTER_BACKGROUND) &&
                 settings_.pause_unfocused && in_game() && page_ == Page::Closed && !show_pads_ && !building() &&
                 trial_ != TrialStage::Loading && !(net_ && !net_->running()) && !ui_script_active())
            open_menu(Page::Pause);
        else if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) open_file(path_from_utf8(e.drop.data));
        else if (e.type == SDL_EVENT_AUDIO_DEVICE_ADDED || e.type == SDL_EVENT_AUDIO_DEVICE_REMOVED) audio_devices_changed(e);
        else if (e.type == SDL_EVENT_RENDER_DEVICE_LOST ||
                 (kAndroid && e.type == SDL_EVENT_RENDER_DEVICE_RESET))  // there the OpenGL context itself is a new one
            graphics_reset(true);
        else if (e.type == SDL_EVENT_RENDER_DEVICE_RESET || e.type == SDL_EVENT_RENDER_TARGETS_RESET) graphics_reset(false);
        if (editing_address_ && (e.type == SDL_EVENT_TEXT_INPUT || e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP)) {
            handle_address_typing(e);
            continue;
        }
        touch_event(e);
        if (touch_.handle_event(e, renderer_)) continue;
        input_.handle_event(e, &actions);
        if (in_builder) {
            const bool mouse = e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                               e.type == SDL_EVENT_MOUSE_BUTTON_UP || e.type == SDL_EVENT_MOUSE_WHEEL;
            if (!(mouse && ui_script_active() && e.motion.which != kScriptMouse)) builder_->handle_event(e);
            if (builder_->asking()) break;  // what follows is for the page it opens
            continue;
        }
        if (!ui_script_active()) handle_mouse(e);  // scripted runs: the desk's pointer is not part of the test
    }
    run_ui_script(actions);
    ach_.idle();
    show_ra_notices();
    poll_hd_art();
    auto c = input_.take_capture();
    if (c && capture_wheel_ >= 0) {
        const int asked = capture_wheel_;
        capture_wheel_ = -1;
        if (!c->cancelled && !c->skipped) {
            bind_wheel(settings_, WheelBind(asked), c->wheel);
            configure_input();
            save();
        }
        if (wheel_all_ && !c->cancelled) ask_wheel(asked + 1);
    } else if (c && capture_bind_ >= 0) {
        const Bind b = Bind(capture_bind_);
        if (!c->cancelled) {
            if (c->pad.empty()) bind_key(settings_, b, c->key);
            else bind_pad(settings_, b, c->pad);
            configure_input();
            save();
        }
        capture_bind_ = -1;
    }
    if (!input_.capturing()) capture_bind_ = -1;
    if (capture_wheel_ >= 0 && page_ != Page::WheelSetup) input_.cancel_capture();
    if (!input_.capturing()) capture_wheel_ = -1;
    input_.wheel().update((SDL_GetWindowFlags(window_) & SDL_WINDOW_INPUT_FOCUS) || ui_script_active());
    if (const std::string news = input_.wheel().take_news(); !news.empty()) show_toast(news);
    if (const auto lost = input_.take_lost(); lost && in_game() && !building()) {
        // Their truck stands still until it is back: so does the race.
        show_toast("Player " + std::to_string(lost->player + 1) + "'s " + lost->name + " was unplugged");
        if (!net_ && page_ == Page::Closed && !show_pads_ && trial_ != TrialStage::Loading) open_menu(Page::Pause);
    }
    if (!in_game() && page_ != Page::Players) input_.close_seats();
    input_.set_solo(net_ || trial_ != TrialStage::Off);
    if (editing_address_ && page_ != typing_page_) stop_typing();
    {
        const bool menus = !in_builder && !show_pads_ && !input_.capturing() && (page_ != Page::Closed || launch_visible());
        bool sides = false;  // left and right go on by themselves only along a scale
        if (menus && page_ != Page::Closed && !editing_address_) {
            const auto items = menu_items();
            sides = menu_sel_ >= 0 && menu_sel_ < int(items.size()) && item_level(items[std::size_t(menu_sel_)].first) >= 0;
        }
        input_.menu_directions(menus, !editing_address_, sides || (editing_address_ && typing_keys_), actions);
    }
    if (in_builder) {  // it has read the presses itself; these work everywhere
        std::erase_if(actions, [](Action a) { return a != Action::ToggleFullscreen && a != Action::ToggleControllerTest && a != Action::SystemBack; });
        // In the background a controller's stick is left as it was: not followed.
        const bool here = (SDL_GetWindowFlags(window_) & SDL_WINDOW_INPUT_FOCUS) || ui_script_active();
        builder_->update(here ? input_.pads() : std::vector<PadInfo>{});
        builder_asks();
    }
    for (Action a : actions) handle(a);
    update_touch();
    // The launch screen: Play is picked again whenever a game ends; a minute untouched rests it.
    if (!(machine_ && attract_mode())) {
        title_hover_ = 0;
        launch_resting_ = false;
        launch_input_ns_ = SDL_GetTicksNS();
    } else if (launch_screen() && !launch_resting_ && !ui_script_active() &&
               SDL_GetTicksNS() - launch_input_ns_ > 60'000'000'000ull) {
        launch_resting_ = true;
    } else if (!launch_screen()) {
        launch_input_ns_ = SDL_GetTicksNS();  // a menu open counts as in use
    }

    std::optional<std::string> picked;
    bool no_dialog = false;
    {
        std::lock_guard<std::mutex> lock(dialog_mutex_);
        picked.swap(dialog_result_);
        std::swap(no_dialog, dialog_failed_);
    }
    if (no_dialog) show_toast("This system has no window to choose a file in: drop the file onto this window instead");
    if (picked) open_file(path_from_utf8(*picked));

    // Game time: fixed 65.956 Hz steps, independent of how fast we draw.
    const Uint64 now = SDL_GetTicksNS();
    // The game stands still while a menu is open. Online, it can't: the other player plays
    // on, so it runs behind the menu; and it waits, frozen, until the session is running.
    if (net_) net_update(now);
    int steps = 0;
    if (machine_ && net_) {
        if (net_->running()) steps = clock_.advance(std::int64_t(now - last_ns_));
        else clock_.reset();
    } else if (building()) {
        clock_.reset();  // the game waits behind the track builder
    } else if (machine_ && page_ == Page::Closed && !show_pads_) {
        steps = clock_.advance(std::int64_t(now - last_ns_));
    } else if (machine_ && board()) {
        // A page opened from the main menu: the attract mode plays on in its TV.
        steps = clock_.advance(std::int64_t(now - last_ns_));
    }
    last_ns_ = now;
    if (trial_ == TrialStage::Loading) {
        trial_loading();
        steps = 0;
    }
    // Rewind: while held, each game step goes back one snapshot (two frames), so time
    // runs backwards at twice the speed it was played. No sound while rewinding.
    const bool rewinding = steps > 0 && rewind_works() && !board() &&
                           (input_.rewind_held() || rewind_ticks_ > 0);
    if (rewind_ticks_ > 0) --rewind_ticks_;
    if (rewinding) {
        for (int i = 0; i < steps; ++i)
            if (rewind_.pop(state_buf_)) machine_->load_state(state_buf_.data(), state_buf_.size());
        resync_watchers();
        ach_.casual("rewind");
        presenter_->submit(machine_->frame());
        audio_buf_.clear();
        machine_->drain_audio(audio_buf_);
        input_.drop_motion();
    } else {
        if (page_ != Page::Closed || show_pads_ || building()) input_.drop_motion();
        input_.begin_frames(steps);
    }
    for (int i = 0; i < steps && !rewinding; ++i) {
        // The game's own menus (initials, birthdate, country, Speed Shop, results) take
        // steering as one cursor step per tap.
        input_.set_menu_steering(arcade_playing() && arcade_map() &&
                                 !offroad_->attract_mode() && !watcher_.view().racing);
        input_.set_console_race((nes_playing() && nes_watcher_.view().racing) ||
                                (snes_playing() && snes_watcher_.view().racing));
        MachineInputs in = input_.sample_frame();
        // The main menu: the game plays its attract mode in the TV, untouched by the menu's
        // controls. A coin still starts it from the menu itself (Play gives one too).
        if (board()) {
            MachineInputs quiet;
            if (page_ == Page::Closed) std::copy(std::begin(in.coin), std::end(in.coin), std::begin(quiet.coin));
            in = quiet;
        }
        if (trial_ != TrialStage::Off) {  // alone: no coins, no other players
            std::fill(std::begin(in.coin), std::end(in.coin), false);
            std::fill(std::begin(in.player) + 1, std::end(in.player), PlayerInput{});
        }
        if (coin_frames_ > 0) { in.coin[0] = true; --coin_frames_; }
        if (play_frames_ > 0) {
            if (!attract_mode()) play_frames_ = 0;           // the game has begun
            else if (--play_frames_ % 60 >= 50) in.coin[0] = true;  // 10 frames on, 50 off
        }
        if (nitro_frames_ > 0) { in.player[0].nitro = true; --nitro_frames_; }
        pick_players(in);
        if (net_) {
            // Online: this player's controls go to their seat; the session plays the frame
            // (or waits), going back and replaying when the other player's controls differ
            // from its guess.
            const int seat = net_->local_seat();
            MachineInputs mine;
            if (page_ == Page::Closed && !show_pads_) {
                mine.player[seat] = in.player[0];
                mine.coin[seat] = in.coin[0];
                menu_vertical(mine, seat);
            }
            machine_->record_tiles(dumper_ || !hd_loaded_.empty());
            net::SeatInput local;
            local.player = mine.player[seat];
            local.coin = mine.coin[seat];
            if (net_->step(local, now)) {
                watch_game();
                presenter_->submit(machine_->frame());
            }
            continue;
        }
        menu_vertical(in);
        machine_->record_tiles(dumper_ || !hd_loaded_.empty());
        machine_->run_frame(in);
        if (dumper_ && machine_->frame().has_spans && machine_->frame().tiles) {
            const FrameBuffer& fb = machine_->frame();
            dumper_->dump(fb.pens.data(), fb.palette.data(), *fb.tiles, fb.spans);
        }
        if (dumper_ && machine_->frame().pixel_tiles) dumper_->dump_pixels(*machine_->frame().pixel_tiles);
        if (trial_ != TrialStage::Off && snes_playing()) snes_->trial_park();
        if (trial_ == TrialStage::Racing) trial_record_frame();
        watch_game();
        if (trial_ == TrialStage::Racing) {
            trial_check_finish();
            if (trial_ == TrialStage::Done) {
                presenter_->submit(machine_->frame());
                break;
            }
        }
        // Up and Down on the game's own menus: the game moves its cursor one place at a
        // time, so the walk to the place above or below would show the cursor sliding along
        // the row. Run the rest of the walk now, so the cursor lands in the next picture as
        // a step left or right does. Those frames' sound is dropped (the first step's blip
        // has played) and the screen's timer loses them: a fifth of a second, or half when
        // the year list scrolls.
        if (std::any_of(std::begin(menu_seek_), std::end(menu_seek_), [](const MenuSeek& s) { return s.active; })) {
            pump_audio();
            for (int k = 0; k < 90; ++k) {
                MachineInputs walk;  // nothing held but the walk's own steps
                menu_vertical(walk, -1, false);
                if (std::none_of(std::begin(menu_seek_), std::end(menu_seek_), [](const MenuSeek& s) { return s.active; }))
                    break;
                machine_->run_frame(walk);
                watch_game();
            }
            audio_buf_.clear();
            machine_->drain_audio(audio_buf_);
            audio_buf_.clear();
        }
        if (settings_.rewind && trial_ == TrialStage::Off && (machine_->frame_number() & 1) == 0) {
            machine_->save_state(state_buf_);
            rewind_.push(state_buf_);
        }
        // Run-ahead: on the last step, show the picture from a few frames further on (with
        // the same controls held), then go back. Only the real frames make sound.
        if (i == steps - 1 && settings_.run_ahead > 0 && machine_->save_state(ahead_buf_)) {
            pump_audio();
            for (int k = 0; k < settings_.run_ahead; ++k) machine_->run_frame(in);
            presenter_->submit(machine_->frame());
            audio_buf_.clear();
            machine_->drain_audio(audio_buf_);
            machine_->load_state(ahead_buf_.data(), ahead_buf_.size());
        } else {
            presenter_->submit(machine_->frame());
        }
    }
    if (!rewinding) pump_audio();

    // The game writes high scores and settings at its own pace; flush them every few seconds.
    // A guest's machine holds the host's game: its scores aren't this player's to keep.
    if (machine_ && now - nvram_saved_ns_ >= 3'000'000'000ull && !(net_ && !net_host_)) {
        const bool saved = machine_->save_nvram(game_dir_);
        if (!saved && !nvram_failed_) show_toast("Couldn't save the high scores: is the disk full? Trying again");
        nvram_failed_ = !saved;
        nvram_saved_ns_ = now;
        // Code found while playing: keep it, and compile it in the background.
        const bool found = nes_playing()    ? nes_runtime_ && nes_runtime_->has_new_entries()
                           : snes_playing() ? snes_runtime_ && snes_runtime_->has_new_entries()
                                            : runtime_[0] && (runtime_[0]->has_new_entries() || runtime_[1]->has_new_entries());
        if (found) {
            save_codemap();
            start_recompile();
        }
    }
    poll_recompile();

    stats_sim_frames_ += steps;
    ++stats_display_frames_;
    if (now - stats_start_ns_ >= 500'000'000) {
        const double secs = double(now - stats_start_ns_) / 1e9;
        display_fps_ = stats_display_frames_ / secs;
        sim_fps_ = stats_sim_frames_ / secs;
        stats_display_frames_ = stats_sim_frames_ = 0;
        stats_start_ns_ = now;
    }

    render();

    pace_frame(now);
}

// Frame Limit: wait until this picture's slot is due. Screen Rate needs no waiting with
// vsync on (presenting already waits for the display); Game Rate draws at 65.96 Hz, so on
// a VRR display every refresh is a new game frame. Off still stops at 500 fps.
void App::pace_frame(Uint64 frame_start) {
    Uint64 period = 2'000'000;  // 500 fps
    if (settings_.frame_limit == FrameLimit::Game) {
        // The game's frame rate at the current game speed (65.96 Hz for the arcade, 60.10 for the consoles).
        const double hz = machine_ ? machine_->frame_rate_hz() : timing::kFrameRateHz;
        period = Uint64(1e9 / (hz * std::max(10.0, effective_speed()) / 100.0));
    } else if (settings_.frame_limit == FrameLimit::Screen) {
        if (settings_.vsync) {
            next_frame_ns_ = 0;
            return;
        }
        float hz = 60.0f;
        if (const SDL_DisplayMode* m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_)))
            if (m->refresh_rate > 1.0f) hz = m->refresh_rate;
        period = Uint64(1e9 / double(hz));
    } else if (settings_.vsync) {
        next_frame_ns_ = 0;
        return;
    }
    const Uint64 t = SDL_GetTicksNS();
    if (settings_.frame_limit == FrameLimit::Off) {
        if (t - frame_start < period) SDL_DelayPrecise(period - (t - frame_start));
        return;
    }
    // Deadlines a period apart, so timing errors don't add up; start over after a stall.
    if (next_frame_ns_ == 0 || t > next_frame_ns_ + period) next_frame_ns_ = t;
    if (t < next_frame_ns_) SDL_DelayPrecise(next_frame_ns_ - t);
    next_frame_ns_ += period;
}

void App::render() {
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    const bool on_board = board();

    if (building()) {
        builder_->draw(input_.button_symbols(), input_.first_pad_type(), std::string("v") + OFFROAD_VERSION);
    } else if (machine_ && trial_ != TrialStage::Loading) {
        PresentSettings active = settings_.original_view ? PresentSettings::original() : settings_.enhanced;
        active.colour_filter = settings_.colour_filter;
        active.hd_tiles = !settings_.original_view && !hd_loaded_.empty();
        active.shader = !settings_.original_view && !shader_loaded_.empty();
        if (on_board) {
            const SDL_FRect tv = overlay_->board_back(int(edition_));
            presenter_->draw(active, clock_.fraction(), &tv);
        } else {
            presenter_->draw(active, clock_.fraction());
            draw_ghost();
        }
        if (const std::string why = shader_->take_failure(); !why.empty()) shader_failed(why);
        if (settings_.show_hud) {
            HudStats s;
            s.display_fps = display_fps_;
            s.sim_fps = sim_fps_;
            s.speed_percent = clock_.speed_percent();
            s.frame = machine_->frame_number();
            s.vsync = settings_.vsync;
            s.original_view = settings_.original_view;
            s.active = &active;
            s.steer = settings_.steer_mode;
            s.machine = machine_->name();
            s.cpu = nes_playing() ? nes_recomp_status_.c_str() : snes_playing() ? snes_recomp_status_.c_str() : recomp_status_.c_str();
            s.game = ach_.presence_text().c_str();
            overlay_->hud(s);
        }
        if (view_toggled_ns_ != 0)
            overlay_->view_tag(settings_.original_view, double(SDL_GetTicksNS() - view_toggled_ns_) / 1e9);
    } else {
        std::vector<std::string> lines;
        if (report_) {
            std::string details = report_->details(), line;
            for (char c : details) {
                if (c == '\n') { lines.push_back(line); line.clear(); }
                else line += c;
            }
            if (!line.empty()) lines.push_back(line);
        } else {
            lines.push_back("No game yet.");
        }
        lines.push_back("");
        lines.push_back("Bring your own copy of Super Off-Road. Any one will do:");
        lines.push_back("");
        lines.push_back("  ARCADE  offroad.zip, offroad3.zip, offroadt.zip");
        lines.push_back("          or offroadt2p.zip, as MAME keeps them");
        lines.push_back("  SNES    USA, Europe or Japan (.sfc, .smc or .zip)");
        lines.push_back("  NES     USA or Europe (.nes or .zip)");
        lines.push_back("");
        if (kAndroid) {
            lines.push_back("Got more than one? Hold a file to pick several, and");
            lines.push_back("switch between them from the main menu.");
        } else {
            lines.push_back("Got more than one? Drop the whole folder in, and switch");
            lines.push_back("between them from the main menu.");
        }
        lines.push_back("");
        if (!snes_error_.empty()) lines.push_back("SNES file: " + snes_error_);
        if (!nes_error_.empty()) lines.push_back("NES file: " + nes_error_);
        if (touch_.pad()) lines.push_back("Tap the screen to choose.");
        else if (kAndroid) lines.push_back("Tap the screen or press " + input_.button_symbols().confirm + " to choose.");
        else lines.push_back("Drop it onto this window, or press " + input_.button_symbols().confirm + " to choose.");
        overlay_->message_screen("Offroad Recomp: bring your game", lines);
    }

    if (show_pads_) overlay_->controller_test(input_.pads(), settings_.steer_mode, input_.wheel().report());

    // Control hints along the bottom, for the screen the game is on (none while the launch
    // screen rests: the demo plays clean).
    float hint_h = 0;
    if (page_ == Page::Closed && !show_pads_ && (settings_.control_hints || (net_ && !net_->running())) && !on_board && !touch_.shown() && !building() && !(launch_screen() && launch_resting_)) {
        const double race_s = double(SDL_GetTicksNS() - race_start_ns_) / 1e9;
        const bool racing = nes_playing()    ? nes_watcher_.view().racing
                            : snes_playing() ? snes_watcher_.view().racing
                                           : arcade_playing() && !offroad_->attract_mode() &&
                                                 arcade_map() && watcher_.view().racing;
        // In a race the hints show for its first 12 seconds, then fade.
        const float alpha = racing ? float(std::clamp(13.0 - race_s, 0.0, 1.0)) : 1.0f;
        // On the launch screen the bar sits at the bottom, under its menu; elsewhere at the
        // top, clear of the Speed Shop's initials and the race's start line.
        const bool title = machine_ && attract_mode();
        const float h = overlay_->hint_bar(control_hint(), alpha, !title);
        if (title) hint_h = h;
    }
    (void)hint_h;
    if (touch_.shown()) overlay_->touch_controls(touch_.layout(), console_playing() ? "START" : "COIN");
    if (on_board) {
        auto rects = overlay_->board(board_view(page_ == Page::Closed ? std::vector<std::pair<Item, MenuLine>>{} : menu_items()));
        if (page_ == Page::Closed) {
            title_rects_ = std::move(rects);
            menu_rects_.clear();
        } else {
            menu_rects_ = std::move(rects);
            title_rects_.clear();
        }
    } else if (page_ != Page::Closed && !show_pads_) {
        title_rects_.clear();
        std::vector<MenuLine> lines;
        for (auto& it : menu_items()) lines.push_back(it.second);
        static const char* titles[] = {"", "PAUSED", "OPTIONS", "DISPLAY", "SOUND", "CONTROLS", "PLAYERS", "GAMEPLAY",
                                       "HOW TO PLAY", "KEYBOARD KEYS", "CONTROLLER BUTTONS", "ONLINE PLAY", "MODS",
                                       "RETROACHIEVEMENTS", "ADD MODS", "TIME TRIAL", "TIME TRIAL", "BEST TIMES",
                                       "HD ART", "PLAY IT IN HD?", "TRACK BUILDER", "TRACK BUILDER", "WHEEL AND PEDALS"};
        const auto b = input_.button_symbols();
        std::string hint = b.confirm + " select   " + b.left_right + " change   " + b.back + " back   " + b.menu + " close";
        if (page_ == Page::HowTo)
            hint = snes_playing()
                       ? "Start at the title, Select to join   Pick letters for your name, then EXIT   "
                         "Buy upgrades in the shop, then race   " + b.back + " back"
                   : nes_playing()
                       ? "Start at the title, then choose the players   Pick letters for your name, then FINISH   "
                         "Buy upgrades in the shop, then Next Race   " + b.back + " back"
                       : "Insert a coin to join   Pick your initials, birthdate and country (SKIP skips)   "
                         "Buy upgrades in the Speed Shop, then race   " + b.back + " back";
        if (page_ == Page::Keys || page_ == Page::Buttons)
            hint = input_.capturing()
                       ? page_ == Page::Keys ? "Press the new key   " + key_symbol(SDL_SCANCODE_ESCAPE) + " cancels"
                                             : "Press the new button or trigger   " + pad_symbol("start", input_.first_pad_type()) + " cancels"
                       : b.confirm + " change   The menus keep " + key_symbol(SDL_SCANCODE_RETURN) + key_symbol(SDL_SCANCODE_ESCAPE) +
                             key_symbol(SDL_SCANCODE_BACKSPACE) + arrow_keys_symbols() + "   " + b.back + " back";
        if (page_ == Page::WheelSetup && input_.capturing()) hint = wheel_question();
        if (page_ == Page::Players) hint = b.confirm + " then press any button on that player's controller   " + b.left_right + " swap   " + b.back + " back";
        menu_rects_ = overlay_->menu(titles[int(page_)], lines, menu_sel_, hint);
    } else {
        menu_rects_.clear();
        title_rects_.clear();
    }
    typing_rects_.clear();
    if (editing_address_ && typing_keys_ && typing_into_) {
        const char* what = typing_into_ == &ra_user_ ? "User name" : typing_into_ == &ra_password_ ? "Password" : typing_into_ == &net_invite_ ? "Friend's code" : "Code or address";
        typing_rects_ = overlay_->keyboard(text_keys(typing_layer_), typing_key_, typing_secret_ ? std::string(typing_into_->size(), '*') : *typing_into_,
                                           what, "", typing_pointer_);
    }
    if (trial_ == TrialStage::Loading) {  // the board, with the TV dark until the start line
        overlay_->board_back(0);
        BoardView v;
        v.crumb = drive_ ? "Test Drive" : "Time Trial";
        v.look = int(edition_);
        v.version = edition_ == Edition::Arcade ? "ARCADE" : edition_name(edition_);
        MenuLine note{"Taking a stock truck to the start line of " + trial_track_name(trial_track()) + "..."};
        note.info = true;
        v.lines.push_back(note);
        v.help = trial_track_name(trial_track());
        v.corner = std::string("v") + OFFROAD_VERSION;
        overlay_->board(v);
    }
    overlay_->toast(toast_, double(SDL_GetTicksNS() - toast_ns_) / 1e9);
    if (!ui_shot_.empty()) ui_script_shot();
    SDL_RenderPresent(renderer_);
}

} // namespace offroad
