#pragma once
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace offroad {

// Any text and any file name will do: what can't be put in the other form becomes a mark in its
// place. path::string() and u8string() throw for some names on Windows, so nothing here uses them.
std::filesystem::path path_from_utf8(const std::string& s);
std::string path_to_utf8(const std::filesystem::path& p);
std::string lower_ext(const std::filesystem::path& p);  // ".zip", in small letters

// What a folder holds now; empty when it can't be read. A drive pulled out half way ends the list.
std::vector<std::filesystem::directory_entry> dir_entries(const std::filesystem::path& dir);

// Writes a file whole or not at all: beside it first, then in its place once every byte is
// down. On a full disk the old file stays as it was. Makes the folder when it isn't there.
bool write_whole(const std::filesystem::path& file, const void* data, std::size_t size);
bool write_whole(const std::filesystem::path& file, std::string_view text);

// Folder containing the executable, or Contents/Resources for a macOS app.
std::filesystem::path exe_dir();

// Where everything we write lives (config, EEPROM, battery RAM, logs, caches).
//  1. --data <dir> (RecompLauncher passes its {data} folder here)
//  2. RECOMPLAUNCHER_DATA
//  3. <exe dir>/recompdata, if writable (skipped on macOS to keep the bundle signed)
//  4. the per-user app data folder from SDL_GetPrefPath
std::filesystem::path resolve_data_dir(const std::optional<std::string>& cli_data_dir);

// Places to look for a romset when none is given or remembered.
std::optional<std::filesystem::path> find_romset_nearby();
// A console's cartridge dump next to the executable or in the current folder (or their roms
// folders): a file with one of the extensions (".sfc") or a zip with "super off road" in its
// name. `rank` says how good a find each is, 0 for another game's; the best is taken, a bare
// file before a zip, then by name.
// The files in a folder that could be a game: .zip, .sfc, .smc and .nes, by name, and in the
// folders in it down to `depth` those named like this game. Each has to be read to be known, so
// of a large collection only those named like it are given, or the first few hundred if none is.
struct FolderScan {
    int found = 0;    // files of those kinds
    int skipped = 0;  // of them, not given
};
std::vector<std::filesystem::path> game_files_in(const std::filesystem::path& dir, int depth = 0, FolderScan* scan = nullptr);

std::optional<std::filesystem::path> find_dump_nearby(std::initializer_list<const char*> extensions,
                                                      int (*rank)(const std::filesystem::path&));
std::optional<std::filesystem::path> find_dump_in(const std::filesystem::path& dir,
                                                  std::initializer_list<const char*> extensions,
                                                  int (*rank)(const std::filesystem::path&));

} // namespace offroad
