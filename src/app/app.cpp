#include "app/app.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>

#include "core/paths.h"
#include "machine/leland/offroad_machine.h"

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
    g_log.open(name(0), std::ios::trunc);
}

constexpr double k60HzLockPercent = 60.0 / timing::kFrameRateHz * 100.0;

} // namespace

App::App() = default;

App::~App() {
    stop_recompile();
    save_codemap();
    if (machine_) machine_->save_nvram(data_dir_);
    if (offroad_) { offroad_->set_runtime(0, nullptr); offroad_->set_runtime(1, nullptr); }
    runtime_[0].reset();
    runtime_[1].reset();
    if (audio_) SDL_DestroyAudioStream(audio_);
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
    open_log(data_dir_);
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
    init_audio();  // optional: the game runs silently if there is no audio device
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
    // Steam's Gaming Mode / Big Picture sets SteamTenfoot, and RecompLauncher's Big
    // Picture mode sets RECOMPLAUNCHER_MODE=bigpicture: start fullscreen there.
    const char* rl_mode = std::getenv("RECOMPLAUNCHER_MODE");
    const bool big_picture = env_set("SteamTenfoot") || (rl_mode && std::string(rl_mode) == "bigpicture");
    const bool fullscreen = args_.fullscreen.value_or(big_picture || settings_.fullscreen);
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

void App::init_audio() {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        SDL_Log("Audio unavailable: %s", SDL_GetError());
        return;
    }
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 1, Machine::kAudioRate};
    audio_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (!audio_) {
        SDL_Log("Audio unavailable: %s", SDL_GetError());
        return;
    }
    SDL_ResumeAudioStreamDevice(audio_);
    SDL_Log("Audio: %d Hz mono", Machine::kAudioRate);
}

// Game audio is produced in emulated time. Keep ~60 ms queued: nudge the playback
// rate by at most 0.5% to absorb drift between the system clock and the sound card,
// and follow the game-speed setting.
void App::pump_audio() {
    if (!machine_) return;
    audio_buf_.clear();
    machine_->drain_audio(audio_buf_);
    if (!audio_ || audio_buf_.empty()) return;

    const float v = float(settings_.volume) / 100.0f;
    const float gain = v * v;
    for (float& s : audio_buf_) s *= gain;

    constexpr int kTarget = Machine::kAudioRate * 60 / 1000;
    constexpr int kTooMuch = Machine::kAudioRate * 250 / 1000;
    int queued = SDL_GetAudioStreamQueued(audio_) / int(sizeof(float));
    if (queued > kTooMuch) {
        SDL_ClearAudioStream(audio_);  // fell far behind (window drag, breakpoint): resync
        queued = 0;
    }
    SDL_PutAudioStreamData(audio_, audio_buf_.data(), int(audio_buf_.size() * sizeof(float)));
    double trim = 1.0 + 0.005 * double(queued - kTarget) / double(kTarget);
    trim = trim < 0.995 ? 0.995 : trim > 1.005 ? 1.005 : trim;
    SDL_SetAudioStreamFrequencyRatio(audio_, float(clock_.speed_percent() / 100.0 * trim));
}

void App::load_romset_from(const std::filesystem::path& p) {
    Romset loaded;
    RomsetReport rep = load_romset(p, &loaded);
    SDL_Log("%s", rep.details().c_str());
    report_ = rep;
    if (!rep.ok()) return;

    if (machine_) machine_->save_nvram(data_dir_);
    stop_recompile();
    save_codemap();
    romset_ = std::move(loaded);
    settings_.romset = path_to_utf8(std::filesystem::absolute(p));
    save();
    auto m = std::make_unique<leland::OffroadMachine>(romset_);
    offroad_ = m.get();
    machine_ = std::move(m);
    runtime_[0].reset();
    runtime_[1].reset();
    recomp_status_ = "interpreter";
    machine_->load_nvram(data_dir_);
    clock_.reset();
    presenter_->submit(machine_->frame());
    start_recompile();
}

// --- recompiled code ---------------------------------------------------------------------
// Entry points met while playing are kept in <data>/codemap.txt ("m" master, "s" slave),
// so each start compiles more of the game up front.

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
} // namespace

void App::start_recompile() {
    if (!settings_.recompile || !offroad_ || recomp_thread_.joinable()) return;
    if (!compiler_tried_) {
        compiler_tried_ = true;
        if (!compiler_.load()) SDL_Log("Recompiled code unavailable, using the interpreter: %s", compiler_.error().c_str());
    }
    if (!compiler_.loaded()) return;

    std::string entries[2];
    std::ifstream f(data_dir_ / "codemap.txt", std::ios::binary);
    split_codemap(std::string(std::istreambuf_iterator<char>(f), {}), entries);
    for (int n = 0; n < 2; ++n)
        if (runtime_[n]) entries[n] += runtime_[n]->entries_text();
    for (int n = 0; n < 2; ++n) pending_[n] = std::make_unique<recomp::Runtime>(offroad_->code_layout(n));

    recomp_done_ = false;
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

void App::poll_recompile() {
    if (!recomp_thread_.joinable() || !recomp_done_) return;
    recomp_thread_.join();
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

void App::stop_recompile() {
    if (recomp_thread_.joinable()) recomp_thread_.join();
    pending_[0].reset();
    pending_[1].reset();
}

void App::save_codemap() {
    if (!runtime_[0] || !(runtime_[0]->has_new_entries() || runtime_[1]->has_new_entries())) return;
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
    const auto file = data_dir_ / "codemap.txt";
    const auto tmp = std::filesystem::path(file).concat(".tmp");
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << out;
        if (!f) return;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, file, ec);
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
    pump_audio();

    // The game writes high scores and settings at its own pace; flush them every few seconds.
    if (machine_ && now - nvram_saved_ns_ >= 3'000'000'000ull) {
        machine_->save_nvram(data_dir_);
        nvram_saved_ns_ = now;
        // Code found while playing: keep it, and compile it in the background.
        if (runtime_[0] && (runtime_[0]->has_new_entries() || runtime_[1]->has_new_entries())) {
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
            s.cpu = recomp_status_.c_str();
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
