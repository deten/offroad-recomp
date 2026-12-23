#include "core/paths.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <vector>

#include <SDL3/SDL.h>

#include "core/romset.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace offroad {

#ifdef _WIN32
std::filesystem::path path_from_utf8(const std::string& s) {
    if (s.empty()) return {};
    std::wstring w(std::size_t(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), int(w.size()));
    return std::filesystem::path(std::move(w));
}

std::string path_to_utf8(const std::filesystem::path& p) {
    const std::wstring& w = p.native();
    if (w.empty()) return {};
    std::string s(std::size_t(WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), int(s.size()), nullptr, nullptr);
    return s;
}
#else
std::filesystem::path path_from_utf8(const std::string& s) { return std::filesystem::path(s); }
std::string path_to_utf8(const std::filesystem::path& p) { return p.native(); }
#endif

std::string lower_ext(const std::filesystem::path& p) {
    std::string s = path_to_utf8(p.extension());
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::vector<std::filesystem::directory_entry> dir_entries(const std::filesystem::path& dir) {
    std::vector<std::filesystem::directory_entry> out;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec))
        out.push_back(*it);
    return out;
}

bool write_whole(const std::filesystem::path& file, const void* data, std::size_t size) {
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    auto fresh = file;
    fresh += ".tmp";
    std::ofstream f(fresh, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    if (size) f.write(static_cast<const char*>(data), std::streamsize(size));
    f.close();  // a full disk may show only now, as the last of it goes out
    bool ok = bool(f) && std::filesystem::file_size(fresh, ec) == size && !ec;
    if (ok) {
        std::filesystem::rename(fresh, file, ec);
        ok = !ec;
    }
    if (!ok) std::filesystem::remove(fresh, ec);
    return ok;
}

bool write_whole(const std::filesystem::path& file, std::string_view text) { return write_whole(file, text.data(), text.size()); }

std::filesystem::path exe_dir() {
#ifdef __ANDROID__
    // An app has no folder beside its program. Its folder on shared storage stands in for it:
    // {here}/roms and {here}/recompdata can be reached from a computer over USB.
    if (const char* shared = SDL_GetAndroidExternalStoragePath(); shared && *shared) return path_from_utf8(shared);
    if (const char* own = SDL_GetAndroidInternalStoragePath(); own && *own) return path_from_utf8(own);
#endif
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

// "Super Off Road", "offroad", "Off-Road"...
static bool named_like_the_game(const std::filesystem::path& p) {
    std::string s;
    for (const char c : path_to_utf8(p.stem()))
        if (const auto u = static_cast<unsigned char>(c); std::isalnum(u)) s += char(std::tolower(u));
    return s.find("offroad") != std::string::npos;
}

// Of a large collection, the files worth reading.
static void keep_likely(std::vector<std::filesystem::path>& files) {
    constexpr std::size_t kFew = 200, kMost = 500;
    std::sort(files.begin(), files.end());
    if (files.size() <= kFew) return;
    std::vector<std::filesystem::path> named;
    std::copy_if(files.begin(), files.end(), std::back_inserter(named), named_like_the_game);
    if (!named.empty()) files = std::move(named);
    else if (files.size() > kMost) files.resize(kMost);
}

std::vector<std::filesystem::path> game_files_in(const std::filesystem::path& dir, int depth, FolderScan* scan) {
    std::vector<std::filesystem::path> files, folders{dir};
    int looked = 0, found = 0;
    for (int level = 0; level <= depth && !folders.empty(); ++level) {
        std::vector<std::filesystem::path> next;
        for (const auto& folder : folders) {
            std::error_code ec;
            for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
                if (++looked > 100000) break;  // somebody's whole disk
                const auto& e = *it;
                std::error_code fec;
                if (e.is_directory(fec) && !e.is_symlink(fec)) {
                    next.push_back(e.path());
                    continue;
                }
                const std::string ext = lower_ext(e.path());
                if (ext != ".zip" && ext != ".sfc" && ext != ".smc" && ext != ".nes") continue;
                if (!e.is_regular_file(fec) || e.file_size(fec) > (8u << 20)) continue;
                ++found;
                if (level == 0 || named_like_the_game(e.path())) files.push_back(e.path());
            }
        }
        folders = std::move(next);
    }
    keep_likely(files);
    if (scan) *scan = {found, found - int(files.size())};
    return files;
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
        const std::string ext = lower_ext(p);
        for (const char* e : extensions)
            if (ext == e) bare.push_back(p);
        // A zip named for the game. The versions' zips have much the same name, so what is
        // inside decides.
        if (ext == ".zip" && lower(path_to_utf8(p.filename())).find("super off road") != std::string::npos) zipped.push_back(p);
    }
    std::optional<std::filesystem::path> best;
    int most = 0;
    for (auto* files : {&bare, &zipped}) {
        keep_likely(*files);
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
