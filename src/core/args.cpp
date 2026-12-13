#include "core/args.h"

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
        else if (arg == "--data") a.data_dir = value("--data");
        else if (arg == "--snes") a.snes = value("--snes");
        else if (arg == "--edition") {
            a.edition = value("--edition");
            if (a.edition && *a.edition != "arcade" && *a.edition != "snes")
                a.errors.push_back("--edition takes arcade or snes");
        }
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
    return "offroad-recomp [--game <offroad.zip|folder>] [--snes <file>] [--edition arcade|snes] [--data <dir>]\n"
           "               [--fullscreen|--windowed] [--verify] [--version]\n"
           "  --game     your MAME 'offroad' (rev 4) romset (--romset also works)\n"
           "  --snes     your Super Off Road (USA) SNES cartridge dump (.sfc, .smc, or a zip of one)\n"
           "  --edition  start in the arcade (the default) or the SNES version\n"
           "  --data     folder for settings, saves, logs and caches (RecompLauncher passes {data})\n"
           "  --verify   check the romset, write romset-report.txt to the data folder, and exit\n";
}

} // namespace offroad
