#include "core/config.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <map>
#include <sstream>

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
    if (auto v = get("view")) s->original_view = (*v == "original");
    if (auto v = get("fullscreen")) s->fullscreen = parse_bool(*v, s->fullscreen);
    if (auto v = get("vsync")) s->vsync = parse_bool(*v, s->vsync);
    if (auto v = get("video.frame_limit")) {
        for (FrameLimit m : {FrameLimit::Screen, FrameLimit::Game, FrameLimit::Off})
            if (*v == frame_limit_name(m)) s->frame_limit = m;
    }
    if (auto v = get("enhanced.border")) s->enhanced.blur_border = *v == "blurred";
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
    if (auto v = get("steer.invert")) s->steer_invert = parse_bool(*v, s->steer_invert);
    if (auto v = get("audio.volume")) s->volume = parse_int(*v, s->volume, 0, 100);
    if (auto v = get("audio.character")) s->sound = *v == "cabinet" ? SoundCharacter::Cabinet : SoundCharacter::Clean;
    if (auto v = get("audio.stereo")) s->stereo_wide = *v == "wide";
    if (auto v = get("audio.device")) s->audio_device = *v;
    if (auto v = get("audio.latency")) s->audio_latency = *v == "low" ? 0 : *v == "safe" ? 2 : 1;
    if (auto v = get("cpu.recompile")) s->recompile = parse_bool(*v, s->recompile);
    if (auto v = get("controls.rumble")) s->rumble = parse_int(*v, s->rumble, 0, 100);
    if (auto v = get("play.rewind")) s->rewind = parse_bool(*v, s->rewind);
    if (auto v = get("play.run_ahead")) s->run_ahead = parse_int(*v, s->run_ahead, 0, 2);
    return true;
}

bool save_settings(const std::filesystem::path& file, const Settings& s) {
    const auto tmp = std::filesystem::path(file).concat(".tmp");
    {
        std::ofstream f(tmp, std::ios::trunc);
        if (!f) return false;
        f.imbue(std::locale::classic());
        f << "# offroad-recomp settings\n"
          << "romset = " << s.romset << "\n"
          << "game.version = " << s.game_version << "\n"
          << "view = " << (s.original_view ? "original" : "enhanced") << "\n"
          << "fullscreen = " << (s.fullscreen ? 1 : 0) << "\n"
          << "vsync = " << (s.vsync ? 1 : 0) << "\n"
          << "video.frame_limit = " << frame_limit_name(s.frame_limit) << "\n"
          << "enhanced.border = " << (s.enhanced.blur_border ? "blurred" : "black") << "\n"
          << "speed_percent = " << s.speed_percent << "\n"
          << "show_hud = " << (s.show_hud ? 1 : 0) << "\n"
          << "enhanced.scale = " << scale_mode_name(s.enhanced.scale) << "\n"
          << "enhanced.filter = " << filter_mode_name(s.enhanced.filter) << "\n"
          << "enhanced.crt = " << (s.enhanced.crt ? 1 : 0) << "\n"
          << "enhanced.brightness = " << s.enhanced.brightness << "\n"
          << "enhanced.contrast = " << s.enhanced.contrast << "\n"
          << "enhanced.saturation = " << s.enhanced.saturation << "\n"
          << "enhanced.gamma = " << s.enhanced.gamma << "\n"
          << "colour_filter = " << colour_filter_name(s.colour_filter) << "\n"
          << "ui.scale = " << s.ui_scale << "\n"
          << "ui.hints = " << (s.control_hints ? 1 : 0) << "\n"
          << "play.pause_unfocused = " << (s.pause_unfocused ? 1 : 0) << "\n"
          << "enhanced.scanlines = " << s.enhanced.scanlines << "\n"
          << "enhanced.frame_blend = " << (s.enhanced.frame_blend ? 1 : 0) << "\n"
          << "steer.mode = " << steer_mode_name(s.steer_mode) << "\n"
          << "steer.sensitivity = " << s.steer_sensitivity << "\n"
          << "steer.invert = " << (s.steer_invert ? 1 : 0) << "\n"
          << "audio.volume = " << s.volume << "\n"
          << "audio.character = " << sound_character_name(s.sound) << "\n"
          << "audio.stereo = " << (s.stereo_wide ? "wide" : "mono") << "\n"
          << "audio.device = " << s.audio_device << "\n"
          << "audio.latency = " << (s.audio_latency == 0 ? "low" : s.audio_latency == 2 ? "safe" : "normal") << "\n"
          << "cpu.recompile = " << (s.recompile ? 1 : 0) << "\n"
          << "controls.rumble = " << s.rumble << "\n"
          << "play.rewind = " << (s.rewind ? 1 : 0) << "\n"
          << "play.run_ahead = " << s.run_ahead << "\n";
        if (!f) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, file, ec);
    return !ec;
}

} // namespace offroad
