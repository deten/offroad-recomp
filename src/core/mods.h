#pragma once
// Mods: folders of IPS or BPS patches in {data}/mods, applied to the game's own copy of the
// romset or console ROM after it is checked. The files on disk are never changed.
//
//   {data}/mods/<mod>/mod.ini            optional: name, author, version, description
//   {data}/mods/<mod>/<rom file>.ips     an arcade ROM, by its MAME file name (03-22102-01.u69.ips)
//   {data}/mods/<mod>/snes.ips|snes.bps  the SNES ROM, without a copier header
//   {data}/mods/<mod>/nes.ips|nes.bps    the NES ROM, as a .nes file with its 16-byte header
//
// Mods can also be added from elsewhere (a USB stick, an SD card, Downloads): a mod's
// folder, a .zip holding one, or a lone patch. Adding copies the mod's files into a folder
// of its own here; a .zip dropped straight into the mods folder is unpacked the same way.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "core/romset.h"

namespace offroad {

// Applies a patch to `data` in place. False, with a reason and `data` unchanged, when the
// patch is damaged or (BPS) made for other data.
bool apply_ips(std::vector<std::uint8_t>& data, const std::vector<std::uint8_t>& patch, std::string* error);
bool apply_bps(std::vector<std::uint8_t>& data, const std::vector<std::uint8_t>& patch, std::string* error);

struct ModInfo {
    std::string id;           // the folder's name, as kept in settings
    std::string title;        // mod.ini's name, else the folder's
    std::string author, version, description;
    std::filesystem::path dir;
    std::vector<std::filesystem::path> arcade_patches;  // <rom file>.ips / .bps
    std::vector<std::filesystem::path> snes_patches;    // snes.ips / snes.bps
    std::vector<std::filesystem::path> nes_patches;     // nes.ips / nes.bps
};

// Every mod folder in `dir`, sorted by folder name.
std::vector<ModInfo> find_mods(const std::filesystem::path& dir);

struct ModResult {
    std::vector<std::string> applied;  // "mod: file" for each patch applied
    std::vector<std::string> errors;   // "mod: file: reason" for each that wasn't
    std::uint32_t hash = 0;            // of what was applied: 0 when nothing was
};

// Applies the arcade patches of `mods` (in order) to the romset's files.
ModResult apply_arcade_mods(const std::vector<ModInfo>& mods, Romset& roms);
// Applies the SNES patches of `mods` (in order) to a ROM without its copier header.
ModResult apply_snes_mods(const std::vector<ModInfo>& mods, std::vector<std::uint8_t>& rom);
// Applies the NES patches of `mods` (in order) to a .nes file: its 16-byte header, then the
// ROM. IPS patches for NES games count from the header, so that is how these are applied; a
// BPS patch made from the ROM alone is recognised by its checksum and applied to that.
ModResult apply_nes_mods(const std::vector<ModInfo>& mods, std::vector<std::uint8_t>& file);

// A place to look for mods to add, and what to call it ("Downloads", "USB: KINGSTON").
struct ModPlace {
    std::filesystem::path path;
    std::string name;
};
// The Downloads folder, then the USB sticks and SD cards plugged in.
std::vector<ModPlace> mod_search_places();

// A mod found in one of those places.
struct ModSource {
    enum class Kind { Folder, Zip, Patch };
    Kind kind = Kind::Folder;
    std::filesystem::path path;
    std::string name;   // the mod's name: mod.ini's, else the folder's or file's
    std::string place;  // the ModPlace's name
};
// Mods in these places, looking two folders deep and at no more than `budget` entries in
// all, so a large drive can't hold the menu up. A folder is a mod when it has a mod.ini or
// patches named as mods name them; other folders are looked into.
std::vector<ModSource> find_mod_sources(const std::vector<ModPlace>& places, std::size_t budget = 6000);
// Copies a mod into a new folder in `mods_dir`, named for it (with " 2", " 3"... if taken):
// a folder's mod.ini and patches, a zip's (unpacked, without the zip's own folders), or a
// lone patch (kept as it is when named for an arcade ROM, else as the console's it is for:
// see lone_patch_console). The new folder's name in `*folder`.
bool install_mod(const ModSource& s, const std::filesystem::path& mods_dir, std::string* folder, std::string* error,
                 bool nes = false);
// "snes" or "nes", for a patch on its own: by the size of the file a BPS patch was made from,
// how far into the file an IPS patch reaches, or its name; `nes` says which when none of
// those tell (the app passes whether the NES version is playing).
const char* lone_patch_console(const std::filesystem::path& file, bool nes);
// Unpacks each mod .zip in `mods_dir` that has no folder of its name yet. Returns how many.
int unpack_dropped_mods(const std::filesystem::path& mods_dir);

// "a|b|c" <-> names, as settings keep the enabled mods.
std::vector<std::string> split_mod_list(const std::string& s);
std::string join_mod_list(const std::vector<std::string>& v);

} // namespace offroad
