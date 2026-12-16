#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "net/http.h"

namespace offroad {

// The HD art: an HD pack for the arcade version, downloaded from inside the game when the
// player asks for it. It comes in parts, a zip for each track and one for the trucks, and each build of
// the game names the parts it wants by their SHA-256 (hd_art_parts.h, written by
// tools/hd_art.py). So nothing has to be looked up online to know whether the art on this
// computer is the right one, and a new version fetches only the parts that changed.
//
// Installed: {data}/hd-packs/<kHdArtFolder>, with parts.txt saying which parts are in it.
// On the way: {data}/hd-art-download, where a stopped download is picked up again.

struct HdArtPart {
    std::string name;    // "wipeout"
    std::string path;    // under the download address: "hd-art-1/wipeout.zip"
    std::uint64_t size = 0;
    std::string sha256;  // of the zip
};

struct HdArtSet {
    std::string id;  // changes with any part
    std::vector<HdArtPart> parts;
    std::uint64_t size() const;
};

inline constexpr const char* kHdArtFolder = "Super Off Road HD";

const HdArtSet& hd_art_set();     // what this build of the game wants
std::string hd_art_address();     // where its parts are ("https://...", ending in '/')
// OFFROAD_HD_ART_TEST=<file>: another set for tests, as lines of "id X", "address X" and
// "part NAME PATH SIZE SHA256".

struct HdArtState {
    bool installed = false;            // some of it is in hd-packs
    bool current = false;              // all of it, as the set wants it
    std::uint64_t installed_size = 0;  // of the parts in place, in bytes
    std::uint64_t to_fetch = 0;        // bytes still to come
    std::uint64_t fetched = 0;         // bytes of a stopped download
};
HdArtState hd_art_state(const std::filesystem::path& data_dir, const HdArtSet& set);
// Takes the art and any half-done download away. False when a file couldn't be removed.
bool remove_hd_art(const std::filesystem::path& data_dir);

class HdArtInstaller {
public:
    using Fetch = std::function<net::HttpReply(const std::string& url, std::uint64_t from, const net::HttpSink& sink,
                                               const std::atomic<bool>& stop)>;
    enum class Stage { Idle, Working, Ready, Failed };
    struct Progress {
        Stage stage = Stage::Idle;
        std::uint64_t done = 0, total = 0;  // bytes
        std::string error;                  // when Failed
    };

    explicit HdArtInstaller(Fetch fetch = net::http_get, int retry_ms = 1000) : fetch_(std::move(fetch)), retry_ms_(retry_ms) {}
    ~HdArtInstaller() { stop(); }
    HdArtInstaller(const HdArtInstaller&) = delete;
    HdArtInstaller& operator=(const HdArtInstaller&) = delete;

    // Fetches, checks and unpacks what is missing, on a thread of its own. Nothing in
    // hd-packs changes until install().
    void start(const std::filesystem::path& data_dir, const HdArtSet& set, const std::string& address);
    // Ends a download and keeps what has come, for the next start().
    void stop();
    Progress progress() const;
    // Once Ready: puts the new parts in place. The pack must not be in use.
    bool install(std::string* error);

private:
    void run();
    bool fetch_part(const HdArtPart& part, std::uint64_t before, std::string* error);
    void set(Stage stage, const std::string& error = {});
    bool wait(int ms);

    Fetch fetch_;
    int retry_ms_;
    std::filesystem::path data_dir_;
    HdArtSet set_;
    std::string address_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<std::uint64_t> done_{0};
    mutable std::mutex m_;
    Progress progress_;
};

} // namespace offroad
