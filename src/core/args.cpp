#include "core/args.h"

namespace offroad {

Args parse_args(int argc, char** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&](const char* flag) -> std::optional<std::string> {
            if (i + 1 < argc) return std::string(argv[++i]);
            a.errors.push_back(std::string(flag) + " needs a value");
            return std::nullopt;
        };
        if (arg == "--romset") a.romset = value("--romset");
        else if (arg == "--data") a.data_dir = value("--data");
        else if (arg == "--fullscreen") a.fullscreen = true;
        else if (arg == "--windowed") a.fullscreen = false;
        else if (arg == "--verify") a.verify_only = true;
        else if (arg == "--help" || arg == "-h" || arg == "/?") a.help = true;
        else a.errors.push_back("unknown option: " + arg);
    }
    return a;
}

const char* usage_text() {
    return "offroad-recomp [--romset <offroad.zip|folder>] [--data <dir>] [--fullscreen|--windowed] [--verify]\n"
           "  --romset   your MAME 'offroad' (rev 4) romset\n"
           "  --data     folder for settings, saves and caches (RecompLauncher passes {data})\n"
           "  --verify   check the romset, write romset-report.txt to the data folder, and exit\n";
}

} // namespace offroad
