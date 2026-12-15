#pragma once
#include <optional>
#include <string>
#include <vector>

namespace offroad {

struct Args {
    std::optional<std::string> romset;   // --game / --romset <zip or folder>
    std::optional<std::string> snes;     // --snes <.sfc, .smc or a zip of one>: the SNES version
    std::optional<std::string> nes;      // --nes <.nes or a zip of one>: the NES version
    std::optional<std::string> edition;  // --edition arcade|snes|nes: which version to start in
    std::optional<std::string> data_dir; // --data <dir>
    std::optional<bool> fullscreen;      // --fullscreen / --windowed
    std::optional<int> host_port;        // --host [port]: host an online game (0: the saved port)
    std::optional<std::string> join;     // --join <address[:port]>: join one
    bool verify_only = false;            // --verify: check the romset, write a report, exit
    bool help = false;
    bool version = false;                // --version: print the version and exit
    std::vector<std::string> errors;
};

Args parse_args(int argc, char** argv);
const char* usage_text();

} // namespace offroad
