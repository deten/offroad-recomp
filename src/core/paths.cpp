#include "core/paths.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <vector>

#include <SDL3/SDL.h>

#include "core/romset.h"

namespace offroad {

std::filesystem::path path_from_utf8(const std::string& s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

std::string path_to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

std::filesystem::path exe_dir() {
    const char* base = SDL_GetBasePath();  // UTF-8, owned by SDL, ends with a separator
    if (base) return path_from_utf8(base);
    std::error_code ec;
    return std::filesystem::current_path(ec);
}

namespace {
bool writable_dir(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (!std::filesystem::is_directory(dir, ec)) return false;
    const auto probe = dir / ".write-test";
    {
        std::ofstream f(probe, std::ios::binary);
        if (!f) return false;
        f << "ok";
    }
    std::filesystem::remove(probe, ec);
    return true;
}
} // namespace

std::filesystem::path resolve_data_dir(const std::optional<std::string>& cli_data_dir) {
    if (cli_data_dir && !cli_data_dir->empty()) {
        auto p = path_from_utf8(*cli_data_dir);
        if (writable_dir(p)) return p;
        SDL_Log("Data folder from --data is not writable: %s", cli_data_dir->c_str());
    }
    // RecompLauncher's data folder, when it started us. Wins over the portable folder.
    if (const char* env = SDL_getenv("RECOMPLAUNCHER_DATA"); env && *env) {
        auto p = path_from_utf8(env);
        if (writable_dir(p)) return p;
        SDL_Log("RECOMPLAUNCHER_DATA is not writable: %s", env);
    }
    auto portable = exe_dir() / "recompdata";
    if (writable_dir(portable)) return portable;

    if (char* pref = SDL_GetPrefPath("OffroadRecomp", "offroad-recomp")) {
        auto p = path_from_utf8(pref);
        SDL_free(pref);
        if (writable_dir(p)) return p;
    }
    std::error_code ec;
    return std::filesystem::current_path(ec) / "recompdata";
}

std::optional<std::filesystem::path> find_romset_nearby() {
    std::error_code ec;
    const std::filesystem::path bases[] = {exe_dir(), std::filesystem::current_path(ec)};
    for (int v = 0; v < int(GameVersion::Count); ++v) {
        const std::string id = game_set(GameVersion(v)).id;
        for (const auto& b : bases)
            for (const auto& p : {b / (id + ".zip"), b / "roms" / (id + ".zip"), b / "roms" / id})
                if (std::filesystem::exists(p, ec)) return p;
    }
    return std::nullopt;
}

std::optional<std::filesystem::path> find_dump_in(const std::filesystem::path& dir,
                                                  std::initializer_list<const char*> extensions,
                                                  int (*rank)(const std::filesystem::path&)) {
    auto lower = [](std::string s) {
        for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    std::error_code ec;
    std::vector<std::filesystem::path> bare, zipped;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& p = it->path();
        const std::string ext = lower(path_to_utf8(p.extension()));
        for (const char* e : extensions)
            if (ext == e) bare.push_back(p);
        // A zip named for the game. The versions' zips have much the same name, so what is
        // inside decides.
        if (ext == ".zip" && lower(path_to_utf8(p.filename())).find("super off road") != std::string::npos) zipped.push_back(p);
    }
    std::optional<std::filesystem::path> best;
    int most = 0;
    for (auto* files : {&bare, &zipped}) {
        std::sort(files->begin(), files->end());
        for (const auto& p : *files)
            if (const int r = rank(p); r > most) {
                most = r;
                best = p;
            }
    }
    return best;
}

std::optional<std::filesystem::path> find_dump_nearby(std::initializer_list<const char*> extensions,
                                                      int (*rank)(const std::filesystem::path&)) {
    std::error_code ec;
    const std::filesystem::path bases[] = {exe_dir(), std::filesystem::current_path(ec)};
    for (const auto& b : bases)
        for (const auto& dir : {b, b / "roms"})
            if (auto p = find_dump_in(dir, extensions, rank)) return p;
    return std::nullopt;
}

} // namespace offroad
