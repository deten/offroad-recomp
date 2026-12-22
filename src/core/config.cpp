#include "core/config.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <map>
#include <sstream>

#include "core/paths.h"

namespace offroad {

const char* scale_mode_name(ScaleMode m) {
    switch (m) {
        case ScaleMode::Integer: return "integer";
        case ScaleMode::Fit: return "fit";
        case ScaleMode::Stretch: return "stretch";
    }
    return "integer";
}

const char* filter_mode_name(FilterMode m) {
    switch (m) {
        case FilterMode::Nearest: return "nearest";
        case FilterMode::Sharp: return "sharp";
        case FilterMode::Smooth: return "smooth";
    }
    return "nearest";
}

const char* steer_mode_name(SteerMode m) {
    switch (m) {
        case SteerMode::Stick: return "stick";
        case SteerMode::Gyro: return "gyro";
        case SteerMode::Trackpad: return "trackpad";
    }
    return "stick";
}

const char* frame_limit_name(FrameLimit m) {
    switch (m) {
        case FrameLimit::Screen: return "screen";
        case FrameLimit::Game: return "game";
        case FrameLimit::Off: return "off";
    }
    return "screen";
}

const char* colour_filter_name(ColourFilter m) {
    switch (m) {
        case ColourFilter::None: return "none";
        case ColourFilter::Protan: return "protan";
        case ColourFilter::Deutan: return "deutan";
        case ColourFilter::Tritan: return "tritan";
    }
    return "none";
}

const char* bind_id(Bind b) {
    static const char* ids[] = {"left", "right", "gas", "nitro", "coin", "rewind", "view"};
    return ids[int(b) % kBindCount];
}

const char* bind_title(Bind b) {
    static const char* t[] = {"Steer Left", "Steer Right", "Gas", "Nitro", "Insert Coin", "Rewind (hold)",
                              "Original / Enhanced View"};
    return t[int(b) % kBindCount];
}

const char* wheel_bind_id(WheelBind b) {
    static const char* ids[] = {"steer", "gas", "nitro", "coin", "rewind", "view", "select", "back", "menu"};
    return ids[int(b) % kWheelBindCount];
}

const char* wheel_bind_title(WheelBind b) {
    static const char* t[] = {"Steering", "Gas", "Nitro", "Insert Coin", "Rewind (hold)", "Switch View",
                              "Select in Menus", "Back in Menus", "Open the Menu"};
    return t[int(b) % kWheelBindCount];
}

std::array<std::string, kWheelBindCount> default_wheel() {
    return {"auto", "auto", "auto", "", "", "", "", "", ""};
}

std::array<std::string, kBindCount> default_keys() {
    return {"Left", "Right", "Up,Z", "Space,X,Left Ctrl", "5", "R", ""};
}

std::array<std::string, kBindCount> default_pad_buttons() {
    return {"", "", "righttrigger", "a", "back", "lefttrigger", "leftshoulder"};
}

const char* sound_character_name(SoundCharacter m) {
    return m == SoundCharacter::Cabinet ? "cabinet" : "clean";
}

namespace {

std::string trim(const std::string& s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

bool parse_bool(const std::string& v, bool fallback) {
    if (v == "1" || v == "true" || v == "on" || v == "yes") return true;
    if (v == "0" || v == "false" || v == "off" || v == "no") return false;
    return fallback;
}

int parse_int(const std::string& v, int fallback, int lo, int hi) {
    int out = fallback;
    auto r = std::from_chars(v.data(), v.data() + v.size(), out);
    if (r.ec != std::errc()) return fallback;
    return std::clamp(out, lo, hi);
}

double parse_double(const std::string& v, double fallback, double lo, double hi) {
    std::istringstream is(v);
    is.imbue(std::locale::classic());
    double out = fallback;
    if (!(is >> out)) return fallback;
    return std::clamp(out, lo, hi);
}

ScaleMode parse_scale(const std::string& v, ScaleMode fallback) {
    if (v == "integer") return ScaleMode::Integer;
    if (v == "fit") return ScaleMode::Fit;
    if (v == "stretch") return ScaleMode::Stretch;
    return fallback;
}

SteerMode parse_steer(const std::string& v, SteerMode fallback) {
    if (v == "stick") return SteerMode::Stick;
    if (v == "gyro") return SteerMode::Gyro;
    if (v == "trackpad") return SteerMode::Trackpad;
    return fallback;
}

} // namespace

bool load_settings(const std::filesystem::path& file, Settings* s) {
    std::ifstream f(file);
    if (!f) return false;
    std::map<std::string, std::string> kv;
    std::string line;
    while (std::getline(f, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        kv[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    auto get = [&](const char* k) -> const std::string* {
        auto it = kv.find(k);
        return it == kv.end() ? nullptr : &it->second;
    };
    if (auto v = get("romset")) s->romset = *v;
    if (auto v = get("game.version")) s->game_version = *v;
    if (auto v = get("snes")) s->snes_file = *v;
    if (auto v = get("nes")) s->nes_file = *v;
    if (auto v = get("view")) s->original_view = (*v == "original");
    if (auto v = get("fullscreen")) s->fullscreen = parse_bool(*v, s->fullscreen);
    if (auto v = get("vsync")) s->vsync = parse_bool(*v, s->vsync);
    if (auto v = get("video.frame_limit")) {
        for (FrameLimit m : {FrameLimit::Screen, FrameLimit::Game, FrameLimit::Off})
            if (*v == frame_limit_name(m)) s->frame_limit = m;
    }
    if (auto v = get("enhanced.border")) s->enhanced.blur_border = *v == "blurred";
    if (auto v = get("enhanced.hd_pack")) s->hd_pack = *v;
    if (auto v = get("hd_art.offered")) s->hd_art_offered = *v;
    if (auto v = get("hd_art.fetching")) s->hd_art_fetching = *v == "1";
    if (auto v = get("enhanced.shader")) s->shader = *v;
    if (auto v = get("retroachievements.enabled")) s->retroachievements = parse_bool(*v, s->retroachievements);
    if (auto v = get("online.port")) s->net_port = std::clamp(int(parse_double(*v, s->net_port, 1024, 65535)), 1024, 65535);
    if (auto v = get("online.address")) s->net_address = *v;
    if (auto v = get("mods.enabled")) s->mods = *v;
    if (auto v = get("online.delay")) s->net_delay = std::clamp(int(parse_double(*v, s->net_delay, 0, 6)), 0, 6);
    if (auto v = get("speed_percent")) s->speed_percent = parse_double(*v, s->speed_percent, 10.0, 400.0);
    if (auto v = get("show_hud")) s->show_hud = parse_bool(*v, s->show_hud);
    if (auto v = get("enhanced.scale")) s->enhanced.scale = parse_scale(*v, s->enhanced.scale);
    // Older files had an on/off smooth filter.
    if (auto v = get("enhanced.linear_filter")) s->enhanced.filter = parse_bool(*v, false) ? FilterMode::Smooth : FilterMode::Nearest;
    if (auto v = get("enhanced.filter")) {
        for (FilterMode m : {FilterMode::Nearest, FilterMode::Sharp, FilterMode::Smooth})
            if (*v == filter_mode_name(m)) s->enhanced.filter = m;
    }
    if (auto v = get("enhanced.crt")) s->enhanced.crt = parse_bool(*v, s->enhanced.crt);
    if (auto v = get("enhanced.brightness")) s->enhanced.brightness = parse_int(*v, s->enhanced.brightness, -50, 50);
    if (auto v = get("enhanced.contrast")) s->enhanced.contrast = parse_int(*v, s->enhanced.contrast, 50, 150);
    if (auto v = get("enhanced.saturation")) s->enhanced.saturation = parse_int(*v, s->enhanced.saturation, 0, 200);
    if (auto v = get("enhanced.gamma")) s->enhanced.gamma = parse_int(*v, s->enhanced.gamma, 50, 200);
    if (auto v = get("colour_filter")) {
        for (ColourFilter m : {ColourFilter::None, ColourFilter::Protan, ColourFilter::Deutan, ColourFilter::Tritan})
            if (*v == colour_filter_name(m)) s->colour_filter = m;
    }
    if (auto v = get("ui.scale")) s->ui_scale = parse_int(*v, s->ui_scale, 75, 200);
    if (auto v = get("ui.hints")) s->control_hints = parse_bool(*v, s->control_hints);
    if (auto v = get("play.pause_unfocused")) s->pause_unfocused = parse_bool(*v, s->pause_unfocused);
    if (auto v = get("enhanced.scanlines")) s->enhanced.scanlines = parse_int(*v, s->enhanced.scanlines, 0, 100);
    if (auto v = get("enhanced.frame_blend")) s->enhanced.frame_blend = parse_bool(*v, s->enhanced.frame_blend);
    if (auto v = get("steer.mode")) s->steer_mode = parse_steer(*v, s->steer_mode);
    if (auto v = get("steer.sensitivity")) s->steer_sensitivity = parse_int(*v, s->steer_sensitivity, 10, 400);
    for (int i = 0; i < kBindCount; ++i) {
        const Bind b = Bind(i);
        if (bind_on_keyboard(b))
            if (auto v = get((std::string("keys.") + bind_id(b)).c_str())) s->keys[std::size_t(i)] = *v;
        if (bind_on_pad(b))
            if (auto v = get((std::string("pad.") + bind_id(b)).c_str())) s->pad_buttons[std::size_t(i)] = *v;
    }
    for (int i = 0; i < kWheelBindCount; ++i)
        if (auto v = get((std::string("wheel.") + wheel_bind_id(WheelBind(i))).c_str())) s->wheel[std::size_t(i)] = *v;
    if (auto v = get("wheel.lock")) s->wheel_lock = parse_int(*v, s->wheel_lock, 5, 100);
    if (auto v = get("wheel.free_spin")) s->wheel_free_spin = parse_bool(*v, s->wheel_free_spin);
    if (auto v = get("wheel.force")) s->wheel_force = parse_int(*v, s->wheel_force, 0, 100);
    if (auto v = get("wheel.player")) s->wheel_player = parse_int(*v, s->wheel_player + 1, 1, 4) - 1;
    if (auto v = get("steer.invert")) s->steer_invert = parse_bool(*v, s->steer_invert);
    if (auto v = get("audio.volume")) s->volume = parse_int(*v, s->volume, 0, 100);
    if (auto v = get("audio.music")) s->music_volume = parse_int(*v, s->music_volume, 0, 100);
    if (auto v = get("audio.effects")) s->effects_volume = parse_int(*v, s->effects_volume, 0, 100);
    if (auto v = get("audio.character")) s->sound = *v == "cabinet" ? SoundCharacter::Cabinet : SoundCharacter::Clean;
    if (auto v = get("audio.stereo")) s->stereo_wide = *v == "wide";
    if (auto v = get("audio.device")) s->audio_device = *v;
    if (auto v = get("audio.latency")) s->audio_latency = *v == "low" ? 0 : *v == "safe" ? 2 : 1;
    if (auto v = get("cpu.recompile")) s->recompile = parse_bool(*v, s->recompile);
    if (auto v = get("controls.rumble")) s->rumble = parse_int(*v, s->rumble, 0, 100);
    if (auto v = get("play.rewind")) s->rewind = parse_bool(*v, s->rewind);
    if (auto v = get("play.run_ahead")) s->run_ahead = parse_int(*v, s->run_ahead, 0, 2);
    if (auto v = get("play.ghost")) s->trial_ghost = parse_bool(*v, s->trial_ghost);
    return true;
}

bool save_settings(const std::filesystem::path& file, const Settings& s) {
    std::ostringstream f;
    {
        f.imbue(std::locale::classic());
        // Every setting, with what it takes. The game rewrites this file when a setting
        // changes in its menus, so comments of your own are not kept.
        f << "# Offroad Recomp settings. Most can also be changed in the game's Options menu.\n"
          << "\n# Game\n"
          << "# Your romset (offroad.zip or its folder), as last opened.\n"
          << "romset = " << s.romset << "\n"
          << "# Which version to play when several romsets are found: offroad, offroad3, offroadt, offroadt2p, or empty for automatic.\n"
          << "game.version = " << s.game_version << "\n"
          << "# Your SNES cartridge dump (Super Off Road (USA): .sfc, .smc or a zip of one), as last opened.\n"
          << "snes = " << s.snes_file << "\n"
          << "# Your NES cartridge dump (Super Off Road (USA): .nes or a zip of one), as last opened.\n"
          << "nes = " << s.nes_file << "\n"
          << "# Run the game's code recompiled (1) or on the interpreter only (0). It plays the same either way.\n"
          << "cpu.recompile = " << (s.recompile ? 1 : 0) << "\n"
          << "\n# Display\n"
          << "# original: as the arcade showed it. enhanced: with the enhanced.* settings below. F1 switches.\n"
          << "view = " << (s.original_view ? "original" : "enhanced") << "\n"
          << "fullscreen = " << (s.fullscreen ? 1 : 0) << "\n"
          << "vsync = " << (s.vsync ? 1 : 0) << "\n"
          << "# screen: the display's rate. game: the arcade's 65.96 Hz. off: as fast as possible.\n"
          << "video.frame_limit = " << frame_limit_name(s.frame_limit) << "\n"
          << "# none, protan, deutan or tritan. Stays on in Original View.\n"
          << "colour_filter = " << colour_filter_name(s.colour_filter) << "\n"
          << "# Menu and message size, 75 to 200 percent.\n"
          << "ui.scale = " << s.ui_scale << "\n"
          << "# A bar naming the keys or buttons for the screen you are on (1 or 0).\n"
          << "ui.hints = " << (s.control_hints ? 1 : 0) << "\n"
          << "# Frame rate and timing on screen (1 or 0).\n"
          << "show_hud = " << (s.show_hud ? 1 : 0) << "\n"
          << "\n# Enhanced view\n"
          << "# integer, fit or stretch.\n"
          << "enhanced.scale = " << scale_mode_name(s.enhanced.scale) << "\n"
          << "# nearest, sharp or smooth.\n"
          << "enhanced.filter = " << filter_mode_name(s.enhanced.filter) << "\n"
          << "enhanced.crt = " << (s.enhanced.crt ? 1 : 0) << "\n"
          << "# 0 to 100.\n"
          << "enhanced.scanlines = " << s.enhanced.scanlines << "\n"
          << "# -50 to 50.\n"
          << "enhanced.brightness = " << s.enhanced.brightness << "\n"
          << "# Percent: contrast 50 to 150, saturation 0 to 200, gamma 50 to 200. 100 is the arcade's colours.\n"
          << "enhanced.contrast = " << s.enhanced.contrast << "\n"
          << "enhanced.saturation = " << s.enhanced.saturation << "\n"
          << "enhanced.gamma = " << s.enhanced.gamma << "\n"
          << "# Blend the last two game frames: smoother on 60 Hz screens, about a frame later.\n"
          << "enhanced.frame_blend = " << (s.enhanced.frame_blend ? 1 : 0) << "\n"
          << "# black or blurred: what fills the bars beside the picture.\n"
          << "enhanced.border = " << (s.enhanced.blur_border ? "blurred" : "black") << "\n"
          << "enhanced.hd_pack = " << s.hd_pack << "\n"
          << "hd_art.offered = " << s.hd_art_offered << "\n"
          << "hd_art.fetching = " << (s.hd_art_fetching ? 1 : 0) << "\n"
          << "enhanced.shader = " << s.shader << "\n"
          << "retroachievements.enabled = " << (s.retroachievements ? 1 : 0) << "\n"
          << "online.port = " << s.net_port << "\n"
          << "online.address = " << s.net_address << "\n"
          << "online.delay = " << s.net_delay << "\n"
          << "mods.enabled = " << s.mods << "\n"
          << "\n# Sound\n"
          << "# 0 to 100.\n"
          << "audio.volume = " << s.volume << "\n"
          << "audio.music = " << s.music_volume << "\n"
          << "audio.effects = " << s.effects_volume << "\n"
          << "# clean or cabinet (the arcade speaker's softer top end).\n"
          << "audio.character = " << sound_character_name(s.sound) << "\n"
          << "# mono or wide.\n"
          << "audio.stereo = " << (s.stereo_wide ? "wide" : "mono") << "\n"
          << "# Output device name, or empty for the system default.\n"
          << "audio.device = " << s.audio_device << "\n"
          << "# low (40 ms), normal (60 ms) or safe (100 ms).\n"
          << "audio.latency = " << (s.audio_latency == 0 ? "low" : s.audio_latency == 2 ? "safe" : "normal") << "\n"
          << "\n# Controls\n"
          << "# stick, gyro or trackpad.\n"
          << "steer.mode = " << steer_mode_name(s.steer_mode) << "\n"
          << "# Percent, 10 to 400.\n"
          << "steer.sensitivity = " << s.steer_sensitivity << "\n"
          << "# Reverse which way tilting steers (1 or 0).\n"
          << "steer.invert = " << (s.steer_invert ? 1 : 0) << "\n"
          << "# Rumble strength, percent; 0 is off.\n"
          << "controls.rumble = " << s.rumble << "\n";
        f << "\n# Keyboard keys (player 1), comma-separated, as SDL names them: Left, Up, Z, Space, Left Ctrl...\n";
        for (int i = 0; i < kBindCount; ++i)
            if (bind_on_keyboard(Bind(i))) f << "keys." << bind_id(Bind(i)) << " = " << s.keys[std::size_t(i)] << "\n";
        f << "\n# Controller buttons (every player): a, b, x, y (south, east, west, north), back, leftshoulder,\n"
          << "# rightshoulder, lefttrigger, righttrigger, leftstick, rightstick, dpup, paddle1...; empty for none.\n";
        for (int i = 0; i < kBindCount; ++i)
            if (bind_on_pad(Bind(i))) f << "pad." << bind_id(Bind(i)) << " = " << s.pad_buttons[std::size_t(i)] << "\n";
        f << "\n# A steering wheel and its pedals: auto, empty for none, or a control as the game writes it when set up.\n";
        for (int i = 0; i < kWheelBindCount; ++i)
            f << "wheel." << wheel_bind_id(WheelBind(i)) << " = " << s.wheel[std::size_t(i)] << "\n";
        f << "# How much of the wheel's travel, each way, is full steering: 5 to 100 percent.\n"
          << "wheel.lock = " << s.wheel_lock << "\n"
          << "# 1: the truck turns as far as the wheel spins, like the cabinet's. 0: it turns while the wheel is turned.\n"
          << "wheel.free_spin = " << (s.wheel_free_spin ? 1 : 0) << "\n"
          << "# Force feedback strength, 0 to 100 percent; 0 is off.\n"
          << "wheel.force = " << s.wheel_force << "\n"
          << "# Whose truck it drives, 1 to 4.\n"
          << "wheel.player = " << s.wheel_player + 1 << "\n";
        f
          << "\n# Gameplay\n"
          << "# Game speed in percent. 100 is the arcade; anything else counts as Casual for achievements.\n"
          << "speed_percent = " << s.speed_percent << "\n"
          << "# Hold R or the left trigger to go back in time (1 or 0).\n"
          << "play.rewind = " << (s.rewind ? 1 : 0) << "\n"
          << "# Frames shown ahead of the game to cut input lag, 0 to 2.\n"
          << "play.run_ahead = " << s.run_ahead << "\n"
          << "# Time Trial: race a faint copy of your best run on the track (1 or 0).\n"
          << "play.ghost = " << (s.trial_ghost ? 1 : 0) << "\n"
          << "# Open the pause menu when the window loses focus (1 or 0).\n"
          << "play.pause_unfocused = " << (s.pause_unfocused ? 1 : 0) << "\n";
    }
    return write_whole(file, f.str());
}

std::vector<std::string> settings_summary(const Settings& s) {
    auto on = [](bool b) { return std::string(b ? "on" : "off"); };
    auto num = [](int n) { return std::to_string(n); };
    std::string keys, pads, wheel;
    for (int i = 0; i < kBindCount; ++i) {
        const auto at = std::size_t(i);
        if (bind_on_keyboard(Bind(i))) keys += std::string(" ") + bind_id(Bind(i)) + "=" + s.keys[at];
        if (bind_on_pad(Bind(i))) pads += std::string(" ") + bind_id(Bind(i)) + "=" + s.pad_buttons[at];
    }
    for (int i = 0; i < kWheelBindCount; ++i)
        wheel += std::string(" ") + wheel_bind_id(WheelBind(i)) + "=" + s.wheel[std::size_t(i)];
    return {
        "Settings: speed " + num(int(s.speed_percent)) + "%, frame limit " + num(int(s.frame_limit)) + ", vsync " + on(s.vsync) +
            ", run-ahead " + num(s.run_ahead) + ", rewind " + on(s.rewind) + ", recompile " + on(s.recompile) +
            ", original view " + on(s.original_view) + ", HD pack " + on(!s.hd_pack.empty()) + ", shader " + on(!s.shader.empty()) +
            ", mods " + on(!s.mods.empty()),
        "Steering: " + std::string(steer_mode_name(s.steer_mode)) + ", sensitivity " + num(s.steer_sensitivity) + "%" +
            (s.steer_invert ? ", inverted" : ""),
        "Keys:" + keys,
        "Controller buttons:" + pads,
        "Wheel:" + wheel,
    };
}

} // namespace offroad
