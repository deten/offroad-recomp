#pragma once
// Mods: folders of IPS or BPS patches in {data}/mods, applied to the game's own copy of the
// romset or SNES ROM after it is checked. The files on disk are never changed.
//
//   {data}/mods/<mod>/mod.ini            optional: name, author, version, description
//   {data}/mods/<mod>/<rom file>.ips     an arcade ROM, by its MAME file name (03-22102-01.u69.ips)
//   {data}/mods/<mod>/snes.ips|snes.bps  the SNES ROM, without a copier header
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

// "a|b|c" <-> names, as settings keep the enabled mods.
std::vector<std::string> split_mod_list(const std::string& s);
std::string join_mod_list(const std::vector<std::string>& v);

} // namespace offroad
