#pragma once
#include <filesystem>
#include <initializer_list>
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
// A console's cartridge dump next to the executable or in the current folder (or their roms
// folders): a file with one of the extensions (".sfc") or a zip with "super off road" in its
// name. `rank` says how good a find each is, 0 for another game's; the best is taken, a bare
// file before a zip, then by name.
std::optional<std::filesystem::path> find_dump_nearby(std::initializer_list<const char*> extensions,
                                                      int (*rank)(const std::filesystem::path&));
std::optional<std::filesystem::path> find_dump_in(const std::filesystem::path& dir,
                                                  std::initializer_list<const char*> extensions,
                                                  int (*rank)(const std::filesystem::path&));

} // namespace offroad
