#include "core/hd_art.h"

#include <miniz.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

#include "core/hd_art_parts.h"
#include "core/paths.h"
#include "core/sha256.h"

namespace offroad {
namespace fs = std::filesystem;
namespace {

fs::path pack_dir(const fs::path& data) { return data / "hd-packs" / kHdArtFolder; }
fs::path work_dir(const fs::path& data) { return data / "hd-art-download"; }
// The name holds the checksum, so a part that has changed since isn't taken for the old one.
std::string work_name(const HdArtPart& p) { return p.name + "-" + p.sha256.substr(0, 12); }
fs::path zip_file(const fs::path& data, const HdArtPart& p) { return work_dir(data) / (work_name(p) + ".zip"); }
fs::path ready_dir(const fs::path& data, const HdArtPart& p) { return work_dir(data) / work_name(p); }

std::FILE* open_file(const fs::path& p, const char* mode) {
#ifdef _WIN32
    return _wfopen(p.c_str(), std::wstring(mode, mode + std::char_traits<char>::length(mode)).c_str());
#else
    return std::fopen(p.c_str(), mode);
#endif
}

std::uint64_t size_of(const fs::path& p) {
    std::error_code ec;
    const auto n = fs::file_size(p, ec);
    return ec ? 0 : std::uint64_t(n);
}

// A path inside the pack: only plain names, "scenes/wipeout/depth.png".
bool plain_path(const std::string& p) {
    if (p.empty() || p.front() == '/' || p.back() == '/') return false;
    std::istringstream in(p);
    for (std::string part; std::getline(in, part, '/');) {
        if (part.empty() || part.front() == '.' || part.back() == '.') return false;
        for (const char c : part)
            if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_' && c != '.') return false;
    }
    return true;
}

struct Installed {
    std::string sha256;
    std::uint64_t size = 0;
    std::vector<std::string> folders;  // "scenes/wipeout"
};
using PartList = std::map<std::string, Installed>;

// parts.txt: "name sha256 size folder folder...".
PartList read_parts(const fs::path& pack) {
    PartList list;
    std::ifstream in(pack / "parts.txt");
    for (std::string line; std::getline(in, line);) {
        std::istringstream words(line);
        std::string name;
        Installed part;
        if (!(words >> name >> part.sha256 >> part.size)) continue;
        for (std::string f; words >> f;)
            if (plain_path(f)) part.folders.push_back(f);
        list[name] = part;
    }
    return list;
}

bool write_parts(const fs::path& pack, const PartList& list) {
    const fs::path file = pack / "parts.txt", fresh = pack / "parts.new";
    {
        std::ofstream out(fresh, std::ios::trunc);
        for (const auto& [name, p] : list) {
            out << name << ' ' << p.sha256 << ' ' << p.size;
            for (const auto& f : p.folders) out << ' ' << f;
            out << '\n';
        }
        if (!out.flush()) return false;
    }
    std::error_code ec;
    fs::rename(fresh, file, ec);
    return !ec;
}

std::string sha256_of(const fs::path& file, const std::atomic<bool>& stop) {
    std::FILE* f = open_file(file, "rb");
    if (!f) return {};
    Sha256 sha;
    std::vector<char> buf(1 << 20);
    while (!stop) {
        const std::size_t n = std::fread(buf.data(), 1, buf.size(), f);
        if (n == 0) break;
        sha.update(buf.data(), n);
    }
    std::fclose(f);
    return stop ? std::string() : sha.hex();
}

bool unpack(const fs::path& zip_path, const fs::path& to) {
    std::FILE* f = open_file(zip_path, "rb");
    if (!f) return false;
    mz_zip_archive zip{};
    bool ok = mz_zip_reader_init_cfile(&zip, f, size_of(zip_path), 0);
    const bool opened = ok;
    const mz_uint n = ok ? mz_zip_reader_get_num_files(&zip) : 0;
    ok = ok && n > 0;
    for (mz_uint i = 0; ok && i < n; ++i) {
        char name[512];
        mz_zip_reader_get_filename(&zip, i, name, sizeof name);
        if (!plain_path(name)) {
            ok = false;
            break;
        }
        const fs::path file = to / fs::path(name);
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        std::FILE* out = open_file(file, "wb");
        ok = out && mz_zip_reader_extract_to_cfile(&zip, i, out, 0);
        if (out && std::fclose(out) != 0) ok = false;
    }
    if (opened) mz_zip_reader_end(&zip);
    std::fclose(f);
    return ok;
}

// The folders a part brings: each one under scenes, and any other at the top.
std::vector<std::string> folders_in(const fs::path& dir) {
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        const std::string name = path_to_utf8(e.path().filename());
        if (name != "scenes") {
            if (e.is_directory(ec)) out.push_back(name);
            continue;
        }
        std::error_code in;
        for (const auto& s : fs::directory_iterator(e.path(), in))
            if (s.is_directory(in)) out.push_back("scenes/" + path_to_utf8(s.path().filename()));
    }
    std::sort(out.begin(), out.end());
    return out;
}

struct Source {
    HdArtSet set;
    std::string address = kHdArtAddress;
};

const Source& source() {
    static const Source s = [] {
        Source b;
        b.set.id = kHdArtId;
        for (const auto& p : kHdArtParts) b.set.parts.push_back({p.name, p.path, p.size, p.sha256});
        const char* test = std::getenv("OFFROAD_HD_ART_TEST");
        if (!test || !*test) return b;
        Source t;
        std::ifstream in(path_from_utf8(test));
        for (std::string line; std::getline(in, line);) {
            std::istringstream words(line);
            std::string what;
            words >> what;
            if (what == "id") words >> t.set.id;
            else if (what == "address") words >> t.address;
            else if (what == "part") {
                HdArtPart p;
                if (words >> p.name >> p.path >> p.size >> p.sha256) t.set.parts.push_back(p);
            }
        }
        return t;
    }();
    return s;
}

} // namespace

std::uint64_t HdArtSet::size() const {
    std::uint64_t n = 0;
    for (const auto& p : parts) n += p.size;
    return n;
}

const HdArtSet& hd_art_set() { return source().set; }
std::string hd_art_address() { return source().address; }

HdArtState hd_art_state(const fs::path& data_dir, const HdArtSet& set) {
    HdArtState s;
    const PartList have = read_parts(pack_dir(data_dir));
    for (const auto& [name, p] : have) s.installed_size += p.size;
    s.installed = !have.empty();
    s.current = s.installed;
    for (const auto& p : set.parts) {
        const auto it = have.find(p.name);
        std::error_code ec;
        bool there = it != have.end() && it->second.sha256 == p.sha256;
        for (std::size_t i = 0; there && i < it->second.folders.size(); ++i)
            there = fs::is_directory(pack_dir(data_dir) / fs::path(it->second.folders[i]), ec);
        if (there) continue;
        s.current = false;
        const std::uint64_t got = fs::exists(ready_dir(data_dir, p) / "ready", ec) ? p.size
                                                                                : std::min(p.size, size_of(zip_file(data_dir, p)));
        s.fetched += got;
        s.to_fetch += p.size - got;
    }
    return s;
}

bool remove_hd_art(const fs::path& data_dir) {
    std::error_code ec, ec2;
    fs::remove(pack_dir(data_dir) / "parts.txt", ec);  // first: what is left isn't taken for an installed pack
    fs::remove_all(pack_dir(data_dir), ec);
    fs::remove_all(work_dir(data_dir), ec2);
    return !ec && !ec2;
}

// --- the installer ------------------------------------------------------------------------

void HdArtInstaller::set(Stage stage, const std::string& error) {
    std::lock_guard<std::mutex> lock(m_);
    progress_.stage = stage;
    progress_.error = error;
}

HdArtInstaller::Progress HdArtInstaller::progress() const {
    std::lock_guard<std::mutex> lock(m_);
    Progress p = progress_;
    p.done = std::min<std::uint64_t>(done_, p.total);
    return p;
}

bool HdArtInstaller::wait(int ms) {
    for (; ms > 0 && !stop_; ms -= 50) std::this_thread::sleep_for(std::chrono::milliseconds(std::min(ms, 50)));
    return !stop_;
}

void HdArtInstaller::start(const fs::path& data_dir, const HdArtSet& set, const std::string& address) {
    stop();
    data_dir_ = data_dir;
    set_ = set;
    address_ = address;
    stop_ = false;
    const HdArtState s = hd_art_state(data_dir, set);
    done_ = s.fetched;
    {
        std::lock_guard<std::mutex> lock(m_);
        progress_ = {Stage::Working, 0, s.fetched + s.to_fetch, {}};
    }
    thread_ = std::thread([this] { run(); });
}

void HdArtInstaller::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    set(Stage::Idle);
}

void HdArtInstaller::run() {
    std::error_code ec;
    fs::create_directories(work_dir(data_dir_), ec);
    if (ec) return set(Stage::Failed, "can't write to the data folder");

    const PartList have = read_parts(pack_dir(data_dir_));
    std::vector<HdArtPart> todo;
    std::uint64_t need = 0, largest = 0;
    for (const auto& p : set_.parts) {
        const auto it = have.find(p.name);
        bool there = it != have.end() && it->second.sha256 == p.sha256;
        for (std::size_t i = 0; there && i < it->second.folders.size(); ++i)
            there = fs::is_directory(pack_dir(data_dir_) / fs::path(it->second.folders[i]), ec);
        if (there) continue;
        todo.push_back(p);
        if (fs::exists(ready_dir(data_dir_, p) / "ready", ec)) continue;
        need += p.size - std::min(p.size, size_of(zip_file(data_dir_, p)));
        largest = std::max(largest, p.size);
    }
    // What an older set left half-done is of no use to this one.
    for (const auto& e : fs::directory_iterator(work_dir(data_dir_), ec)) {
        const std::string name = path_to_utf8(e.path().stem());
        if (std::none_of(todo.begin(), todo.end(), [&](const HdArtPart& p) { return work_name(p) == name; })) {
            std::error_code gone;
            fs::remove_all(e.path(), gone);
        }
    }
    // A part is there twice while it is unpacked.
    const auto space = fs::space(work_dir(data_dir_), ec);
    if (!ec && space.available < need + largest + (8u << 20))
        return set(Stage::Failed, "not enough free space: it needs " + std::to_string((need + largest) / 1'000'000 + 8) + " MB");

    std::uint64_t before = 0;
    for (const auto& p : todo) {
        const fs::path dir = ready_dir(data_dir_, p);
        if (!fs::exists(dir / "ready", ec)) {
            bool ok = false;
            std::string error;
            for (int tries = 0; tries < 2 && !ok && !stop_; ++tries) {  // a damaged file is fetched once more
                if (!fetch_part(p, before, &error)) return stop_ ? set(Stage::Idle) : set(Stage::Failed, error);
                const std::string sha = sha256_of(zip_file(data_dir_, p), stop_);
                if (stop_) break;
                ok = sha == p.sha256;
                if (!ok) fs::remove(zip_file(data_dir_, p), ec);
            }
            if (stop_) return set(Stage::Idle);
            if (!ok) return set(Stage::Failed, "the download was damaged (" + p.name + ")");
            fs::remove_all(dir, ec);
            if (!unpack(zip_file(data_dir_, p), dir) || folders_in(dir).empty()) {
                fs::remove_all(dir, ec);
                return set(Stage::Failed, "it couldn't be unpacked (" + p.name + ")");
            }
            if (!std::ofstream(dir / "ready").put('1').flush()) return set(Stage::Failed, "can't write to the data folder");
            fs::remove(zip_file(data_dir_, p), ec);
        }
        before += p.size;
        done_ = before;
    }
    set(stop_ ? Stage::Idle : Stage::Ready);
}

// Brings the part's zip to its full size, going on from what is there. A connection that
// drops is tried again, for as long as each try brings something or up to five in a row that
// don't.
bool HdArtInstaller::fetch_part(const HdArtPart& part, std::uint64_t before, std::string* error) {
    const fs::path file = zip_file(data_dir_, part);
    std::error_code ec;
    for (int empty = 0; empty < 5 && !stop_;) {
        std::uint64_t have = size_of(file);
        if (have > part.size) {
            fs::remove(file, ec);
            have = 0;
        }
        done_ = before + have;
        if (have == part.size) return true;
        std::FILE* out = open_file(file, "ab");
        if (!out) {
            *error = "can't write to the data folder";
            return false;
        }
        bool answered = false, disk = false, too_long = false;
        int status = 0;
        const std::uint64_t from = have;
        net::HttpSink sink;
        sink.begin = [&](int code) {
            answered = true;
            status = code;
            if (code == 200 && have > 0) {  // the whole file again
                std::fclose(out);
                out = open_file(file, "wb");
                have = 0;
                done_ = before;
            }
            return out && (code == 200 || (code == 206 && from > 0));
        };
        sink.data = [&](const void* data, std::size_t n) {
            too_long = have + n > part.size;
            if (too_long) return false;
            disk = std::fwrite(data, 1, n, out) != n;
            if (disk) return false;
            have += n;
            done_ = before + have;
            return true;
        };
        const net::HttpReply r = fetch_(address_ + part.path, from, sink, stop_);
        if (!out || std::fclose(out) != 0) disk = true;
        if (stop_) return false;
        if (disk) {
            *error = "can't write to the data folder: is the disk full?";
            return false;
        }
        if (too_long || (!answered && r.status == 200) || (status == 206 && from == 0) || r.status == 416) {
            fs::remove(file, ec);  // not a file to go on with: from the start
            have = 0;
        } else if (r.status >= 400 && r.status < 500 && r.status != 408 && r.status != 429) {
            *error = "the server doesn't have it (" + std::to_string(r.status) + ")";
            return false;
        }
        if (have == part.size) return true;
        *error = !r.error.empty() ? r.error : r.status >= 500 || r.status == 408 || r.status == 429 ? "the server is busy (" + std::to_string(r.status) + ")"
                                                                                                  : "the connection was lost";
        empty = have > from ? 0 : empty + 1;
        if (empty < 5 && !wait(empty ? retry_ms_ << empty : retry_ms_ / 4)) return false;
    }
    return false;
}

bool HdArtInstaller::install(std::string* error) {
    if (progress().stage != Stage::Ready) return false;
    if (thread_.joinable()) thread_.join();
    const fs::path pack = pack_dir(data_dir_);
    PartList list = read_parts(pack);
    std::error_code ec;
    fs::create_directories(pack / "scenes", ec);
    auto failed = [&](const char* why) {
        *error = why;
        set(Stage::Failed, why);
        return false;
    };
    // Each part is struck off the list while its folders change: if this is cut short, the
    // next start finds it missing and puts it right.
    auto take_out = [&](const std::string& name) {
        const auto it = list.find(name);
        if (it == list.end()) return true;
        const auto folders = it->second.folders;
        list.erase(it);
        if (!write_parts(pack, list)) return false;
        std::error_code gone;
        for (const auto& f : folders) fs::remove_all(pack / fs::path(f), gone);
        return !gone;
    };
    for (const auto& p : set_.parts) {
        const fs::path dir = ready_dir(data_dir_, p);
        if (!fs::exists(dir / "ready", ec)) continue;
        if (!take_out(p.name)) return failed("the old files are in use");
        Installed now{p.sha256, p.size, folders_in(dir)};
        for (const auto& f : now.folders) {
            fs::remove_all(pack / fs::path(f), ec);
            fs::rename(dir / fs::path(f), pack / fs::path(f), ec);
            if (ec) return failed("the files couldn't be put in place");
        }
        list[p.name] = now;
        if (!write_parts(pack, list)) return failed("can't write to the data folder");
        fs::remove_all(dir, ec);
    }
    std::vector<std::string> old;
    for (const auto& [name, part] : list)
        if (std::none_of(set_.parts.begin(), set_.parts.end(), [&, &n = name](const HdArtPart& p) { return p.name == n; })) old.push_back(name);
    for (const auto& name : old) take_out(name);
    fs::remove_all(work_dir(data_dir_), ec);
    set(Stage::Idle);
    return true;
}

} // namespace offroad
