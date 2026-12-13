#include "core/mods.h"

#include <algorithm>
#include <cctype>
#include <fstream>

#include "core/paths.h"
#include "miniz.h"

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
                if (lower(path_to_utf8(f.path().stem())) == "snes") m.snes_patches.push_back(f.path());
                else m.arcade_patches.push_back(f.path());
            }
        }
        std::sort(m.arcade_patches.begin(), m.arcade_patches.end());
        std::sort(m.snes_patches.begin(), m.snes_patches.end());
        if (!m.arcade_patches.empty() || !m.snes_patches.empty()) mods.push_back(std::move(m));
    }
    std::sort(mods.begin(), mods.end(), [](const ModInfo& a, const ModInfo& b) { return lower(a.id) < lower(b.id); });
    return mods;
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
