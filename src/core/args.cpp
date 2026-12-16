#include "core/args.h"

#include <cstdlib>

namespace offroad {

Args parse_args(int argc, char** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        // --flag=value is the same as --flag value.
        std::optional<std::string> inline_value;
        if (arg.rfind("--", 0) == 0) {
            if (const auto eq = arg.find('='); eq != std::string::npos) {
                inline_value = arg.substr(eq + 1);
                arg.resize(eq);
            }
        }
        auto value = [&](const char* flag) -> std::optional<std::string> {
            if (inline_value) return inline_value;
            if (i + 1 < argc) return std::string(argv[++i]);
            a.errors.push_back(std::string(flag) + " needs a value");
            return std::nullopt;
        };
        if (arg == "--game" || arg == "--romset") a.romset = value(arg.c_str());
        else if (arg == "--arcade") a.arcade = value("--arcade");
        else if (arg == "--data") a.data_dir = value("--data");
        else if (arg == "--snes") a.snes = value("--snes");
        else if (arg == "--nes") a.nes = value("--nes");
        else if (arg == "--edition") {
            a.edition = value("--edition");
            if (a.edition && *a.edition != "arcade" && *a.edition != "snes" && *a.edition != "nes")
                a.errors.push_back("--edition takes arcade, snes or nes");
        }
        else if (arg == "--host") {
            // The port is optional: --host, --host=47800 or --host 47800.
            std::string v = inline_value ? *inline_value : "";
            if (!inline_value && i + 1 < argc && argv[i + 1][0] != '-') v = argv[++i];
            a.host_port = 0;
            if (!v.empty()) {
                char* end = nullptr;
                const long p = std::strtol(v.c_str(), &end, 10);
                if (*end || p < 1024 || p > 65535) a.errors.push_back("--host takes a port from 1024 to 65535");
                else a.host_port = int(p);
            }
        }
        else if (arg == "--join") a.join = value("--join");
        else if (arg == "--fullscreen") a.fullscreen = true;
        else if (arg == "--windowed") a.fullscreen = false;
        else if (arg == "--verify") a.verify_only = true;
        else if (arg == "--version") a.version = true;
        else if (arg == "--help" || arg == "-h" || arg == "/?") a.help = true;
        else a.errors.push_back("unknown option: " + arg);
    }
    return a;
}

const char* usage_text() {
    return "offroad-recomp [--game <file|folder>] [--arcade <zip|folder>] [--snes <file>] [--nes <file>]\n"
           "               [--edition arcade|snes|nes] [--data <dir>]\n"
           "               [--fullscreen|--windowed] [--host [port]] [--join <address>] [--verify] [--version]\n"
           "  --game     your copy of any version: a MAME romset (offroad.zip), an SNES or NES cartridge\n"
           "             dump, or a folder with any of them in it (--romset also works)\n"
           "  --arcade   your MAME romset, when --game is another version\n"
           "  --snes     your SNES cartridge dump: USA, Europe or Japan (.sfc, .smc, or a zip of one)\n"
           "  --nes      your NES cartridge dump: USA or Europe (.nes, or a zip of one)\n"
           "  --edition  start in the arcade (the default), the SNES or the NES version\n"
           "  --data     folder for settings, saves, logs and caches (RecompLauncher passes {data})\n"
           "  --host     host an online game for a friend to join (port 47800 unless given)\n"
           "  --join     join a friend's online game at an address (host or host:port)\n"
           "  --verify   check the game files, write romset-report.txt to the data folder, and exit\n";
}

} // namespace offroad
