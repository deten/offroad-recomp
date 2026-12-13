#pragma once
#include <filesystem>
#include <optional>
#include <string>

namespace offroad {

std::filesystem::path path_from_utf8(const std::string& s);
std::string path_to_utf8(const std::filesystem::path& p);

// Folder containing the executable.
std::filesystem::path exe_dir();

// Where everything we write lives (config, EEPROM, battery RAM, logs, caches).
//  1. --data <dir> (RecompLauncher passes its {data} folder here)
//  2. <exe dir>/recompdata, if writable (portable, same as RecompLauncher's layout)
//  3. the per-user app data folder from SDL_GetPrefPath
std::filesystem::path resolve_data_dir(const std::optional<std::string>& cli_data_dir);

// Places to look for a romset when none is given or remembered.
std::optional<std::filesystem::path> find_romset_nearby();
// A SNES dump next to the executable or in the current folder (or their roms folders): the
// first .sfc or .smc, else a zip named "Super Off Road...".
std::optional<std::filesystem::path> find_snes_nearby();

} // namespace offroad
