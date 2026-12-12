#pragma once
#include <SDL3/SDL.h>

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "core/args.h"
#include "core/config.h"
#include "core/romset.h"
#include "core/sim_clock.h"
#include "input/input.h"
#include "machine/machine.h"
#include "present/presenter.h"
#include "ui/overlay.h"

namespace offroad {

class App {
public:
    App();
    ~App();
    int run(int argc, char** argv);

private:
    bool init_video();
    void init_audio();
    void pump_audio();
    void load_romset_from(const std::filesystem::path& p);
    void open_romset_dialog();
    void handle(Action a);
    void tick();
    void render();
    void save();

    static void SDLCALL on_dialog(void* self, const char* const* files, int filter);

    Args args_;
    Settings settings_;
    std::filesystem::path data_dir_;
    std::filesystem::path config_file_;

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_AudioStream* audio_ = nullptr;
    std::vector<float> audio_buf_;
    std::unique_ptr<Presenter> presenter_;
    std::unique_ptr<Overlay> overlay_;
    Input input_;
    SimClock clock_;

    Romset romset_;
    std::optional<RomsetReport> report_;
    std::unique_ptr<Machine> machine_;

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
