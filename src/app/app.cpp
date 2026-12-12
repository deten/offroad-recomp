#include "app/app.h"

#include <cstdlib>
#include <fstream>

#include "core/paths.h"
#include "machine/test_machine.h"

namespace offroad {

namespace {

std::ofstream g_log;
SDL_LogOutputFunction g_default_log = nullptr;
void* g_default_log_userdata = nullptr;

void SDLCALL log_to_file(void* userdata, int category, SDL_LogPriority priority, const char* message) {
    (void)userdata;
    if (g_log) g_log << message << "\n" << std::flush;
    if (g_default_log) g_default_log(g_default_log_userdata, category, priority, message);
}

bool env_set(const char* name) {
    const char* v = std::getenv(name);
    return v && *v && std::string(v) != "0";
}

constexpr double k60HzLockPercent = 60.0 / timing::kFrameRateHz * 100.0;

} // namespace

App::App() = default;

App::~App() {
    presenter_.reset();
    overlay_.reset();
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    SDL_Quit();
}

int App::run(int argc, char** argv) {
    args_ = parse_args(argc, argv);
    SDL_SetAppMetadata("Offroad Recomp", OFFROAD_VERSION, "io.github.offroadrecomp");

    if (args_.help || !args_.errors.empty()) {
        std::string msg;
        for (auto& e : args_.errors) msg += e + "\n";
        msg += usage_text();
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Offroad Recomp", msg.c_str(), nullptr);
        return args_.errors.empty() ? 0 : 2;
    }

    data_dir_ = resolve_data_dir(args_.data_dir);
    config_file_ = data_dir_ / "config.ini";
    g_log.open(data_dir_ / "log.txt", std::ios::trunc);
    SDL_GetLogOutputFunction(&g_default_log, &g_default_log_userdata);
    SDL_SetLogOutputFunction(log_to_file, nullptr);
    SDL_Log("Offroad Recomp %s", OFFROAD_VERSION);
    SDL_Log("Data folder: %s", path_to_utf8(data_dir_).c_str());
    if (env_set("RECOMPLAUNCHER")) SDL_Log("Started by RecompLauncher");

    load_settings(config_file_, &settings_);

    // Romset: --romset, then the remembered one, then next to the executable.
    std::optional<std::filesystem::path> rom_path;
    if (args_.romset) rom_path = path_from_utf8(*args_.romset);
    else if (!settings_.romset.empty()) rom_path = path_from_utf8(settings_.romset);
    else rom_path = find_romset_nearby();

    if (args_.verify_only) {
        RomsetReport rep = rom_path ? load_romset(*rom_path, nullptr) : RomsetReport{};
        if (!rom_path) rep.open_error = "no romset given (use --romset)";
        std::ofstream(data_dir_ / "romset-report.txt") << rep.details();
        SDL_Log("%s", rep.details().c_str());
        return rep.ok() ? 0 : 1;
    }

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }
    if (!init_video()) return 1;

    input_.configure(settings_);
    clock_.set_speed_percent(settings_.speed_percent);
    if (rom_path) load_romset_from(*rom_path);

    last_ns_ = stats_start_ns_ = SDL_GetTicksNS();
    while (running_) tick();

    save();
    return 0;
}

bool App::init_video() {
    // Gaming Mode / Big Picture sets SteamTenfoot: start fullscreen there.
    const bool fullscreen = args_.fullscreen.value_or(env_set("SteamTenfoot") || settings_.fullscreen);
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (fullscreen) flags |= SDL_WINDOW_FULLSCREEN;
    window_ = SDL_CreateWindow("Offroad Recomp", 1280, 960, flags);
    if (!window_) { SDL_Log("SDL_CreateWindow failed: %s", SDL_GetError()); return false; }
    renderer_ = SDL_CreateRenderer(window_, nullptr);
    if (!renderer_) { SDL_Log("SDL_CreateRenderer failed: %s", SDL_GetError()); return false; }
    SDL_SetRenderVSync(renderer_, settings_.vsync ? 1 : 0);
    SDL_Log("Renderer: %s", SDL_GetRendererName(renderer_));
    presenter_ = std::make_unique<Presenter>(renderer_);
    overlay_ = std::make_unique<Overlay>(renderer_);
    return true;
}

void App::load_romset_from(const std::filesystem::path& p) {
    Romset loaded;
    RomsetReport rep = load_romset(p, &loaded);
    SDL_Log("%s", rep.details().c_str());
    report_ = rep;
    if (!rep.ok()) return;

    romset_ = std::move(loaded);
    settings_.romset = path_to_utf8(std::filesystem::absolute(p));
    save();
    install_eeprom_default();
    machine_ = make_test_machine(romset_);
    clock_.reset();
    presenter_->submit(machine_->frame());
}

void App::install_eeprom_default() {
    // The romset's EEPROM image is the factory default. Copy it once; the game's
    // own writes then go to the data folder, never back into the user's files.
    const auto dst = data_dir_ / "eeprom.bin";
    std::error_code ec;
    if (std::filesystem::exists(dst, ec)) return;
    const auto& e = romset_.region(Region::Eeprom);
    std::ofstream(dst, std::ios::binary).write(reinterpret_cast<const char*>(e.data()), std::streamsize(e.size()));
}

void SDLCALL App::on_dialog(void* self, const char* const* files, int) {
    auto* app = static_cast<App*>(self);
    std::lock_guard<std::mutex> lock(app->dialog_mutex_);
    app->dialog_open_ = false;
    if (files && files[0]) app->dialog_result_ = std::string(files[0]);
}

void App::open_romset_dialog() {
    {
        std::lock_guard<std::mutex> lock(dialog_mutex_);
        if (dialog_open_) return;
        dialog_open_ = true;
    }
    static const SDL_DialogFileFilter filters[] = {{"Arcade romset (offroad.zip)", "zip"}};
    SDL_ShowOpenFileDialog(on_dialog, this, window_, filters, 1, nullptr, false);
}

void App::save() {
    if (!config_file_.empty()) save_settings(config_file_, settings_);
}

void App::handle(Action a) {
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
            input_.configure(settings_);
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
            const double s = settings_.speed_percent;
            settings_.speed_percent = s == 100.0 ? k60HzLockPercent : (s > 60.0 && s < 100.0) ? 50.0 : 100.0;
            clock_.set_speed_percent(settings_.speed_percent);
            save();
            break;
        }
        case Action::ToggleFullscreen: {
            const bool fs = (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
            SDL_SetWindowFullscreen(window_, !fs);
            settings_.fullscreen = !fs;
            save();
            break;
        }
        case Action::Confirm:
            if (!machine_) open_romset_dialog();
            break;
        case Action::Quit: running_ = false; break;
    }
}

void App::tick() {
    std::vector<Action> actions;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) running_ = false;
        else if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) load_romset_from(path_from_utf8(e.drop.data));
        input_.handle_event(e, &actions);
    }
    for (Action a : actions) handle(a);

    std::optional<std::string> picked;
    {
        std::lock_guard<std::mutex> lock(dialog_mutex_);
        picked.swap(dialog_result_);
    }
    if (picked) load_romset_from(path_from_utf8(*picked));

    // Game time: fixed 65.956 Hz steps, independent of how fast we draw.
    const Uint64 now = SDL_GetTicksNS();
    const int steps = machine_ ? clock_.advance(std::int64_t(now - last_ns_)) : 0;
    last_ns_ = now;
    input_.begin_frames(steps);
    for (int i = 0; i < steps; ++i) {
        machine_->run_frame(input_.sample_frame());
        presenter_->submit(machine_->frame());
    }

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

    if (!settings_.vsync) {
        // Uncapped still shouldn't spin a core at 100%: cap at 500 fps.
        const Uint64 spent = SDL_GetTicksNS() - now;
        if (spent < 2'000'000) SDL_DelayPrecise(2'000'000 - spent);
    }
}

void App::render() {
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);

    if (machine_) {
        const PresentSettings active = settings_.original_view ? PresentSettings::original() : settings_.enhanced;
        presenter_->draw(active, clock_.fraction());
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
            lines.push_back("No romset found.");
        }
        lines.push_back("");
        lines.push_back("This needs your own copy of the arcade romset: MAME 'offroad' (rev 4), as offroad.zip.");
        lines.push_back("Drop the zip onto this window, or press Enter / A to choose it.");
        overlay_->message_screen("Offroad Recomp: romset needed", lines);
    }

    if (show_pads_) overlay_->controller_test(input_.pads(), settings_.steer_mode);
    SDL_RenderPresent(renderer_);
}

} // namespace offroad
