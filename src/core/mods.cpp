#include "core/mods.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>

#include <SDL3/SDL.h>

#include "core/paths.h"
#include "core/romset.h"
#include "miniz.h"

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

namespace {

std::uint32_t crc32_of(const std::uint8_t* p, std::size_t n) {
    return std::uint32_t(mz_crc32(MZ_CRC32_INIT, p, n));
}

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool read_file(const std::filesystem::path& p, std::vector<std::uint8_t>& out) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(p, ec);
    if (ec || size > (64u << 20)) return false;
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.resize(std::size_t(size));
    if (size) f.read(reinterpret_cast<char*>(out.data()), std::streamsize(size));
    return bool(f) || f.eof();
}

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// FNV-1a, continued.
std::uint32_t fnv(std::uint32_t h, const std::uint8_t* p, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}

bool apply_any(const std::filesystem::path& file, std::vector<std::uint8_t>& data, std::vector<std::uint8_t>& patch,
               std::string* error) {
    if (!read_file(file, patch)) {
        *error = "can't read it";
        return false;
    }
    const std::string ext = lower(file.extension().string());
    return ext == ".bps" ? apply_bps(data, patch, error) : apply_ips(data, patch, error);
}

} // namespace

// IPS: "PATCH", then records of a 3-byte offset and 2-byte length with that many bytes, or
// length 0 and a 2-byte count of one repeated byte; "EOF", then optionally a 3-byte size to
// cut the file to.
bool apply_ips(std::vector<std::uint8_t>& data, const std::vector<std::uint8_t>& p, std::string* error) {
    if (p.size() < 8 || std::string(p.begin(), p.begin() + 5) != "PATCH") {
        *error = "not an IPS patch";
        return false;
    }
    std::vector<std::uint8_t> out = data;
    std::size_t at = 5;
    for (;;) {
        if (at + 3 > p.size()) {
            *error = "the IPS patch is cut short";
            return false;
        }
        if (p[at] == 'E' && p[at + 1] == 'O' && p[at + 2] == 'F') {
            at += 3;
            if (at + 3 <= p.size()) out.resize(std::size_t(p[at]) << 16 | std::size_t(p[at + 1]) << 8 | p[at + 2]);
            break;
        }
        if (at + 5 > p.size()) {
            *error = "the IPS patch is cut short";
            return false;
        }
        const std::size_t offset = std::size_t(p[at]) << 16 | std::size_t(p[at + 1]) << 8 | p[at + 2];
        std::size_t len = std::size_t(p[at + 3]) << 8 | p[at + 4];
        at += 5;
        if (len > 0) {
            if (at + len > p.size()) {
                *error = "the IPS patch is cut short";
                return false;
            }
            if (out.size() < offset + len) out.resize(offset + len);
            std::copy(p.begin() + std::ptrdiff_t(at), p.begin() + std::ptrdiff_t(at + len), out.begin() + std::ptrdiff_t(offset));
            at += len;
        } else {
            if (at + 3 > p.size()) {
                *error = "the IPS patch is cut short";
                return false;
            }
            len = std::size_t(p[at]) << 8 | p[at + 1];
            const std::uint8_t v = p[at + 2];
            at += 3;
            if (out.size() < offset + len) out.resize(offset + len);
            std::fill(out.begin() + std::ptrdiff_t(offset), out.begin() + std::ptrdiff_t(offset + len), v);
        }
    }
    data.swap(out);
    return true;
}

// BPS: "BPS1", source, target and metadata sizes, the metadata, then actions copying from
// the source, the patch or the target so far; then CRC-32s of source, target and patch.
bool apply_bps(std::vector<std::uint8_t>& data, const std::vector<std::uint8_t>& p, std::string* error) {
    if (p.size() < 4 + 3 + 12 || std::string(p.begin(), p.begin() + 4) != "BPS1") {
        *error = "not a BPS patch";
        return false;
    }
    auto u32 = [&](std::size_t at) {
        return std::uint32_t(p[at]) | std::uint32_t(p[at + 1]) << 8 | std::uint32_t(p[at + 2]) << 16 |
               std::uint32_t(p[at + 3]) << 24;
    };
    const std::size_t end = p.size() - 12;
    if (crc32_of(p.data(), p.size() - 4) != u32(p.size() - 4)) {
        *error = "the BPS patch is damaged";
        return false;
    }
    if (crc32_of(data.data(), data.size()) != u32(end)) {
        *error = "made for a different file (or version) than yours";
        return false;
    }
    std::size_t at = 4;
    bool bad = false;
    auto number = [&]() -> std::uint64_t {
        std::uint64_t v = 0, shift = 1;
        for (int i = 0; i < 10; ++i) {
            if (at >= end) {
                bad = true;
                return 0;
            }
            const std::uint8_t x = p[at++];
            v += (x & 0x7f) * shift;
            if (x & 0x80) return v;
            shift <<= 7;
            v += shift;
        }
        bad = true;
        return 0;
    };
    const std::uint64_t source_size = number(), target_size = number(), meta = number();
    if (bad || source_size != data.size() || target_size > (64u << 20) || meta > end - at) {
        *error = bad || source_size == data.size() ? "the BPS patch is damaged" : "made for a different file than yours";
        return false;
    }
    at += std::size_t(meta);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(target_size));
    std::size_t out_at = 0;
    std::int64_t source_rel = 0, target_rel = 0;
    while (at < end) {
        const std::uint64_t d = number();
        if (bad) break;
        const std::size_t len = std::size_t(d >> 2) + 1;
        if (len > out.size() - out_at) {
            bad = true;
            break;
        }
        switch (d & 3) {
            case 0:  // source read: the same place in the source
                if (out_at + len > data.size()) bad = true;
                else std::copy_n(data.begin() + std::ptrdiff_t(out_at), len, out.begin() + std::ptrdiff_t(out_at));
                break;
            case 1:  // target read: bytes from the patch
                if (at + len > end) bad = true;
                else {
                    std::copy_n(p.begin() + std::ptrdiff_t(at), len, out.begin() + std::ptrdiff_t(out_at));
                    at += len;
                }
                break;
            case 2: {  // source copy: from anywhere in the source
                const std::uint64_t o = number();
                source_rel += (o & 1 ? -1 : 1) * std::int64_t(o >> 1);
                if (bad || source_rel < 0 || std::uint64_t(source_rel) + len > data.size()) bad = true;
                else {
                    std::copy_n(data.begin() + source_rel, len, out.begin() + std::ptrdiff_t(out_at));
                    source_rel += std::int64_t(len);
                }
                break;
            }
            default: {  // target copy: from what's written so far, byte by byte (it may overlap)
                const std::uint64_t o = number();
                target_rel += (o & 1 ? -1 : 1) * std::int64_t(o >> 1);
                if (bad || target_rel < 0 || std::size_t(target_rel) >= out_at) bad = true;
                else
                    for (std::size_t i = 0; i < len; ++i) out[out_at + i] = out[std::size_t(target_rel++)];
                break;
            }
        }
        if (bad) break;
        out_at += len;
    }
    if (bad || out_at != out.size()) {
        *error = "the BPS patch is damaged";
        return false;
    }
    if (crc32_of(out.data(), out.size()) != u32(end + 4)) {
        *error = "the patched file came out wrong";
        return false;
    }
    data.swap(out);
    return true;
}

std::vector<ModInfo> find_mods(const std::filesystem::path& dir) {
    std::vector<ModInfo> mods;
    std::error_code ec;
    for (const auto& d : std::filesystem::directory_iterator(dir, ec)) {
        if (!d.is_directory(ec)) continue;
        ModInfo m;
        m.dir = d.path();
        m.id = path_to_utf8(d.path().filename());
        m.title = m.id;
        for (const auto& f : std::filesystem::directory_iterator(d.path(), ec)) {
            if (!f.is_regular_file(ec)) continue;
            const std::string name = lower(path_to_utf8(f.path().filename()));
            const std::string ext = lower(f.path().extension().string());
            if (name == "mod.ini") {
                std::ifstream in(f.path());
                std::string line;
                while (std::getline(in, line)) {
                    const auto eq = line.find('=');
                    if (eq == std::string::npos || line[0] == '#' || line[0] == ';') continue;
                    const std::string k = lower(trim(line.substr(0, eq))), v = trim(line.substr(eq + 1));
                    if (k == "name" && !v.empty()) m.title = v;
                    else if (k == "author") m.author = v;
                    else if (k == "version") m.version = v;
                    else if (k == "description") m.description = v;
                }
            } else if (ext == ".ips" || ext == ".bps") {
                const std::string stem = lower(path_to_utf8(f.path().stem()));
                if (stem == "snes") m.snes_patches.push_back(f.path());
                else if (stem == "nes") m.nes_patches.push_back(f.path());
                else m.arcade_patches.push_back(f.path());
            }
        }
        std::sort(m.arcade_patches.begin(), m.arcade_patches.end());
        std::sort(m.snes_patches.begin(), m.snes_patches.end());
        std::sort(m.nes_patches.begin(), m.nes_patches.end());
        if (!m.arcade_patches.empty() || !m.snes_patches.empty() || !m.nes_patches.empty()) mods.push_back(std::move(m));
    }
    std::sort(mods.begin(), mods.end(), [](const ModInfo& a, const ModInfo& b) { return lower(a.id) < lower(b.id); });
    return mods;
}

// --- adding mods from elsewhere ---------------------------------------------------------------

namespace {

bool is_patch_ext(const std::string& ext) { return ext == ".ips" || ext == ".bps"; }

// An arcade ROM's file name, as a patch for it is named (03-22102-01.u69 for 03-22102-01.u69.ips).
bool arcade_rom_name(const std::string& stem) {
    for (int v = 0; v < int(GameVersion::Count); ++v)
        for (const RomEntry& e : *game_set(GameVersion(v)).entries)
            if (lower(e.name) == stem) return true;
    return false;
}

// A patch file name as a mod folder holds it: snes.ips, nes.bps and the like, or an arcade ROM's.
bool mod_patch_name(const std::string& file_lower) {
    const std::filesystem::path p(file_lower);
    const std::string ext = p.extension().string(), stem = p.stem().string();
    return is_patch_ext(ext) && (stem == "snes" || stem == "nes" || arcade_rom_name(stem));
}

std::FILE* open_read(const std::filesystem::path& p) {
#ifdef _WIN32
    return _wfopen(p.wstring().c_str(), L"rb");
#else
    return std::fopen(p.c_str(), "rb");
#endif
}

// The names (without folders) of a zip's mod files: mod.ini and patches.
bool zip_mod_files(const std::filesystem::path& p, std::vector<std::pair<mz_uint, std::string>>* files) {
    std::FILE* f = open_read(p);
    if (!f) return false;
    mz_zip_archive zip{};
    std::error_code ec;
    const auto size = std::filesystem::file_size(p, ec);
    bool any = false;
    if (!ec && mz_zip_reader_init_cfile(&zip, f, size, 0)) {
        const mz_uint n = mz_zip_reader_get_num_files(&zip);
        for (mz_uint i = 0; i < n && i < 4096; ++i) {
            if (mz_zip_reader_is_file_a_directory(&zip, i)) continue;
            char name[512];
            if (!mz_zip_reader_get_filename(&zip, i, name, sizeof name)) continue;
            std::string base = name;
            if (const auto slash = base.find_last_of("/\\"); slash != std::string::npos) base = base.substr(slash + 1);
            const std::string l = lower(base);
            if (l == "mod.ini" || is_patch_ext(std::filesystem::path(l).extension().string())) {
                any = true;
                if (files) files->emplace_back(i, base);
            }
        }
        mz_zip_reader_end(&zip);
    }
    std::fclose(f);
    return any;
}

std::string ini_name(const std::filesystem::path& ini) {
    std::ifstream in(ini);
    std::string line;
    while (std::getline(in, line)) {
        const auto eq = line.find('=');
        if (eq != std::string::npos && lower(trim(line.substr(0, eq))) == "name") return trim(line.substr(eq + 1));
    }
    return {};
}

// A folder name made from a mod's name: no characters a file system won't take.
std::string folder_name(std::string s) {
    for (char& c : s)
        if (std::string("<>:\"/\\|?*").find(c) != std::string::npos || static_cast<unsigned char>(c) < 32) c = '_';
    s = trim(s);
    while (!s.empty() && s.back() == '.') s.pop_back();
    return s.empty() ? std::string("mod") : s;
}

bool write_file(const std::filesystem::path& p, const void* data, std::size_t n) {
    std::ofstream o(p, std::ios::binary);
    if (n) o.write(static_cast<const char*>(data), std::streamsize(n));
    return bool(o);
}

bool unzip_mod(const std::filesystem::path& zip_path, const std::filesystem::path& to, std::string* error) {
    std::vector<std::pair<mz_uint, std::string>> files;
    if (!zip_mod_files(zip_path, &files)) {
        *error = "it holds no mod";
        return false;
    }
    std::FILE* f = open_read(zip_path);
    if (!f) {
        *error = "can't read it";
        return false;
    }
    std::error_code ec;
    mz_zip_archive zip{};
    bool ok = mz_zip_reader_init_cfile(&zip, f, std::filesystem::file_size(zip_path, ec), 0);
    std::set<std::string> taken;
    for (std::size_t k = 0; ok && k < files.size(); ++k) {
        if (!taken.insert(lower(files[k].second)).second) continue;  // the same name twice: the first
        std::size_t n = 0;
        void* data = mz_zip_reader_extract_to_heap(&zip, files[k].first, &n, 0);
        if (!data || n > (64u << 20)) ok = false;
        else ok = write_file(to / path_from_utf8(files[k].second), data, n);
        mz_free(data);
    }
    if (ok) mz_zip_reader_end(&zip);
    else {
        mz_zip_reader_end(&zip);
        *error = "it couldn't be unpacked";
    }
    std::fclose(f);
    return ok;
}

} // namespace

std::vector<ModPlace> mod_search_places() {
    std::vector<ModPlace> v;
    // For tests: OFFROAD_MOD_PLACES names the one folder to look in instead.
    if (const char* only = SDL_getenv("OFFROAD_MOD_PLACES"); only && *only) {
        v.push_back({path_from_utf8(only), "Test folder"});
        return v;
    }
    if (const char* dl = SDL_GetUserFolder(SDL_FOLDER_DOWNLOADS)) v.push_back({path_from_utf8(dl), "Downloads"});
#ifdef _WIN32
    const DWORD drives = GetLogicalDrives();
    for (int d = 0; d < 26; ++d) {
        if (!(drives & (1u << d))) continue;
        const wchar_t root[] = {wchar_t(L'A' + d), L':', L'\\', 0};
        if (GetDriveTypeW(root) != DRIVE_REMOVABLE) continue;
        v.push_back({std::filesystem::path(root), std::string("Drive ") + char('A' + d) + ":"});
    }
#else
    // Where Linux desktops and SteamOS mount USB sticks and SD cards: /run/media/<user>/<label>
    // (or /run/media/<label>, as SteamOS has mounted the SD card), and /media/<user>/<label>.
    std::error_code ec;
    const char* user = std::getenv("USER");
    for (const char* base : {"/run/media", "/media"}) {
        for (const auto& d : std::filesystem::directory_iterator(base, ec)) {
            if (!d.is_directory(ec)) continue;
            const std::string n = path_to_utf8(d.path().filename());
            if (user && n == user) {
                for (const auto& m : std::filesystem::directory_iterator(d.path(), ec))
                    if (m.is_directory(ec)) v.push_back({m.path(), "Drive: " + path_to_utf8(m.path().filename())});
            } else if (!n.empty() && n[0] != '.') {
                v.push_back({d.path(), "Drive: " + n});
            }
        }
    }
#endif
    return v;
}

std::vector<ModSource> find_mod_sources(const std::vector<ModPlace>& places, std::size_t budget) {
    std::vector<ModSource> found;
    std::size_t seen = 0;
    auto scan = [&](auto& self, const std::filesystem::path& dir, const std::string& place, int depth) -> void {
        std::error_code ec;
        std::vector<std::filesystem::path> dirs;
        for (auto it = std::filesystem::directory_iterator(dir, std::filesystem::directory_options::skip_permission_denied, ec);
             !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
            if (++seen > budget) return;
            const auto& e = *it;
            const std::string name = path_to_utf8(e.path().filename());
            if (name.empty() || name[0] == '.' || name[0] == '$') continue;
            const std::string ext = lower(e.path().extension().string());
            if (e.is_directory(ec)) {
                dirs.push_back(e.path());
            } else if (ext == ".zip") {
                if (zip_mod_files(e.path(), nullptr))
                    found.push_back({ModSource::Kind::Zip, e.path(), path_to_utf8(e.path().stem()), place});
            } else if (is_patch_ext(ext)) {
                found.push_back({ModSource::Kind::Patch, e.path(), path_to_utf8(e.path().stem()), place});
            }
        }
        std::sort(dirs.begin(), dirs.end());
        for (const auto& d : dirs) {
            bool ini = false, patches = false;
            for (const auto& f : std::filesystem::directory_iterator(d, std::filesystem::directory_options::skip_permission_denied, ec)) {
                if (++seen > budget) return;
                const std::string l = lower(path_to_utf8(f.path().filename()));
                ini = ini || l == "mod.ini";
                patches = patches || mod_patch_name(l);
            }
            if (ini || patches) {
                std::string n = ini ? ini_name(d / "mod.ini") : std::string();
                if (n.empty()) n = path_to_utf8(d.filename());
                found.push_back({ModSource::Kind::Folder, d, n, place});
            } else if (depth < 2) {
                self(self, d, place, depth + 1);
            }
        }
    };
    for (const auto& p : places) scan(scan, p.path, p.name, 0);
    std::stable_sort(found.begin(), found.end(), [](const ModSource& a, const ModSource& b) { return lower(a.name) < lower(b.name); });
    return found;
}

const char* lone_patch_console(const std::filesystem::path& file, bool nes) {
    constexpr std::size_t kNesFile = 16 + (128u << 10);  // the dump the port knows, header and all
    std::vector<std::uint8_t> p;
    if (read_file(file, p) && p.size() > 8) {
        const std::string magic(p.begin(), p.begin() + 4);
        if (magic == "BPS1") {
            std::uint64_t size = 0, shift = 1;
            for (std::size_t i = 4; i < p.size() && i < 14; ++i) {
                size += (p[i] & 0x7f) * shift;
                if (p[i] & 0x80) break;
                shift <<= 7;
                size += shift;
            }
            return size <= kNesFile ? "nes" : "snes";
        }
        if (magic == "PATC") {
            for (std::size_t at = 5; at + 5 <= p.size();) {
                const std::size_t offset = std::size_t(p[at]) << 16 | std::size_t(p[at + 1]) << 8 | p[at + 2];
                if (offset == 0x454f46) break;  // "EOF"
                if (offset >= kNesFile) return "snes";
                const std::size_t n = std::size_t(p[at + 3]) << 8 | p[at + 4];
                at += n ? 5 + n : 8;
            }
        }
    }
    const std::string name = lower(path_to_utf8(file.stem()));
    if (name.find("snes") != std::string::npos) return "snes";
    if (name.find("nes") != std::string::npos) return "nes";
    return nes ? "nes" : "snes";
}

bool install_mod(const ModSource& s, const std::filesystem::path& mods_dir, std::string* folder, std::string* error, bool nes) {
    std::error_code ec;
    std::filesystem::create_directories(mods_dir, ec);
    const std::string base = folder_name(s.name);
    std::string name = base;
    for (int n = 2; std::filesystem::exists(mods_dir / path_from_utf8(name), ec); ++n) name = base + " " + std::to_string(n);
    const std::filesystem::path to = mods_dir / path_from_utf8(name);
    if (!std::filesystem::create_directory(to, ec)) {
        *error = "can't make its folder in the mods folder";
        return false;
    }
    bool ok = true;
    switch (s.kind) {
        case ModSource::Kind::Zip: ok = unzip_mod(s.path, to, error); break;
        case ModSource::Kind::Patch: {
            const std::string file = lower(path_to_utf8(s.path.filename()));
            const std::string ext = lower(s.path.extension().string());
            const std::filesystem::path dest = to / (mod_patch_name(file) ? s.path.filename() : path_from_utf8(lone_patch_console(s.path, nes) + ext));
            ok = std::filesystem::copy_file(s.path, dest, ec);
            if (!ok) *error = "can't copy it";
            break;
        }
        case ModSource::Kind::Folder: {
            for (const auto& f : std::filesystem::directory_iterator(s.path, ec)) {
                const std::string l = lower(path_to_utf8(f.path().filename()));
                if (l != "mod.ini" && !is_patch_ext(lower(f.path().extension().string()))) continue;
                if (!std::filesystem::copy_file(f.path(), to / f.path().filename(), ec)) {
                    ok = false;
                    *error = "can't copy " + path_to_utf8(f.path().filename());
                    break;
                }
            }
            break;
        }
    }
    bool has_patch = false;
    for (const auto& f : std::filesystem::directory_iterator(to, ec))
        has_patch = has_patch || is_patch_ext(lower(f.path().extension().string()));
    if (ok && !has_patch) {
        ok = false;
        *error = "it has no patches";
    }
    if (!ok) {
        std::filesystem::remove_all(to, ec);
        return false;
    }
    *folder = name;
    return true;
}

int unpack_dropped_mods(const std::filesystem::path& mods_dir) {
    int n = 0;
    std::error_code ec;
    std::vector<std::filesystem::path> zips;
    for (const auto& e : std::filesystem::directory_iterator(mods_dir, ec))
        if (e.is_regular_file(ec) && lower(e.path().extension().string()) == ".zip") zips.push_back(e.path());
    for (const auto& z : zips) {
        if (std::filesystem::exists(mods_dir / z.stem(), ec)) continue;
        std::string folder, error;
        if (zip_mod_files(z, nullptr) && install_mod({ModSource::Kind::Zip, z, path_to_utf8(z.stem()), ""}, mods_dir, &folder, &error)) ++n;
    }
    return n;
}

ModResult apply_arcade_mods(const std::vector<ModInfo>& mods, Romset& roms) {
    ModResult r;
    std::uint32_t h = 2166136261u;
    const auto& entries = *game_set(roms.version).entries;
    for (const auto& m : mods) {
        for (const auto& file : m.arcade_patches) {
            const std::string fname = path_to_utf8(file.filename());
            const std::string target = lower(path_to_utf8(file.stem()));  // "03-22102-01.u69"
            const RomEntry* e = nullptr;
            for (const auto& x : entries)
                if (lower(x.name) == target) e = &x;
            if (!e) {
                r.errors.push_back(m.id + ": " + fname + ": no file " + path_to_utf8(file.stem()) + " in this version (" +
                                   game_set(roms.version).id + ")");
                continue;
            }
            // The file's bytes, as the loader spread them in its region.
            auto& reg = roms.region(e->region);
            const std::size_t step = e->kind == LoadKind::Byte16 ? 2 : 1;
            if (e->offset + (std::size_t(e->size) - 1) * step >= reg.size()) continue;
            std::vector<std::uint8_t> bytes(e->size);
            for (std::uint32_t i = 0; i < e->size; ++i) bytes[i] = reg[e->offset + i * step];
            std::vector<std::uint8_t> patch;
            std::string err;
            if (!apply_any(file, bytes, patch, &err)) {
                r.errors.push_back(m.id + ": " + fname + ": " + err);
                continue;
            }
            if (bytes.size() != e->size) {
                r.errors.push_back(m.id + ": " + fname + ": changes the size of " + e->name + ", which the board can't hold");
                continue;
            }
            for (std::uint32_t i = 0; i < e->size; ++i) reg[e->offset + i * step] = bytes[i];
            h = fnv(h, reinterpret_cast<const std::uint8_t*>(target.data()), target.size());
            h = fnv(h, patch.data(), patch.size());
            r.applied.push_back(m.id + ": " + fname);
        }
    }
    if (!r.applied.empty()) r.hash = h ? h : 1;
    return r;
}

ModResult apply_snes_mods(const std::vector<ModInfo>& mods, std::vector<std::uint8_t>& rom) {
    ModResult r;
    std::uint32_t h = 2166136261u;
    for (const auto& m : mods) {
        for (const auto& file : m.snes_patches) {
            const std::string fname = path_to_utf8(file.filename());
            std::vector<std::uint8_t> patch;
            std::string err;
            if (!apply_any(file, rom, patch, &err)) {
                r.errors.push_back(m.id + ": " + fname + ": " + err);
                continue;
            }
            h = fnv(h, patch.data(), patch.size());
            r.applied.push_back(m.id + ": " + fname);
        }
    }
    if (!r.applied.empty()) r.hash = h ? h : 1;
    return r;
}

ModResult apply_nes_mods(const std::vector<ModInfo>& mods, std::vector<std::uint8_t>& nes_file) {
    ModResult r;
    std::uint32_t h = 2166136261u;
    for (const auto& m : mods) {
        for (const auto& file : m.nes_patches) {
            const std::string fname = path_to_utf8(file.filename());
            std::vector<std::uint8_t> patch;
            std::string err;
            if (!apply_any(file, nes_file, patch, &err)) {
                // Made from the ROM without its header?
                std::vector<std::uint8_t> bare;
                if (nes_file.size() > 16) bare.assign(nes_file.begin() + 16, nes_file.end());
                std::string bare_err;
                if (lower(file.extension().string()) != ".bps" || !apply_bps(bare, patch, &bare_err)) {
                    r.errors.push_back(m.id + ": " + fname + ": " + err);
                    continue;
                }
                nes_file.resize(16);
                nes_file.insert(nes_file.end(), bare.begin(), bare.end());
            }
            h = fnv(h, patch.data(), patch.size());
            r.applied.push_back(m.id + ": " + fname);
        }
    }
    if (!r.applied.empty()) r.hash = h ? h : 1;
    return r;
}

std::vector<std::string> split_mod_list(const std::string& s) {
    std::vector<std::string> v;
    std::size_t pos = 0;
    while (pos <= s.size()) {
        const std::size_t end = std::min(s.find('|', pos), s.size());
        const std::string item = trim(s.substr(pos, end - pos));
        if (!item.empty()) v.push_back(item);
        pos = end + 1;
    }
    return v;
}

std::string join_mod_list(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& x : v) s += (s.empty() ? "" : "|") + x;
    return s;
}

} // namespace offroad
