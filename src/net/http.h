#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace offroad::net {

// Fetches a file over HTTPS: WinHTTP on Windows, Java's own on Android, the system's libcurl on
// Linux (loaded when first used, so the game starts without it). Plain http:// is only for this computer
// (127.0.0.1), for tests.

struct HttpReply {
    int status = 0;     // the server's answer, 0 if there was none
    std::string error;  // why it stopped early; empty when the answer came through to its end
    bool complete() const { return status > 0 && error.empty(); }
};

// What to do with the answer. Either returning false ends the request.
struct HttpSink {
    std::function<bool(int status)> begin;  // once, before any data
    std::function<bool(const void* data, std::size_t n)> data;
};

// False on Linux without libcurl.
bool http_available();

// Waits for the whole answer. `from` asks for the rest of the file from that byte (a server
// that does so answers 206, one that sends it all from the start 200). Setting `stop` from
// another thread ends it within moments.
HttpReply http_get(const std::string& url, std::uint64_t from, const HttpSink& sink, const std::atomic<bool>& stop);

// The addresses http_get takes: https, or http on 127.0.0.1.
bool http_url_allowed(const std::string& url);

} // namespace offroad::net
