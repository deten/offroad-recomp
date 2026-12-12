#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace offroad {

// Memory regions, named after MAME's ROM_REGIONs for the `offroad` set.
enum class Region { Master, Slave, AudioCpu, BgGfx, BgProm, Eeprom, Count };
const char* region_name(Region r);
std::uint32_t region_size(Region r);

enum class LoadKind {
    Plain,      // ROM_LOAD: contiguous bytes at offset
    Byte16,     // ROM_LOAD16_BYTE: every other byte, starting at offset
};

struct RomEntry {
    const char* name;
    Region region;
    std::uint32_t offset;
    std::uint32_t size;
    std::uint32_t crc32;
    const char* sha1;
    LoadKind kind;
};

// The arcade versions, as MAME's sets: `offroad` (rev 4), `offroad3` (rev 3), `offroadt`
// (Track-Pak) and `offroadt2p` (Track-Pak, two-player cabinet).
enum class GameVersion { Rev4, Rev3, TrackPak, TrackPak2P, Count };

struct GameSet {
    GameVersion version;
    const char* id;       // MAME set name, also the version's id in settings and file names
    const char* title;
    const std::vector<RomEntry>* entries;
    std::uint32_t slave_size;  // the slave region: 0x80000, or 0x90000 with the Track-Pak's two extra ROMs
    bool track_pak;            // Track-Pak board wiring: master VRAM ports at 0x80, I/O at 0x40
    bool two_player;           // start buttons, and player 2's button where player 3's was
};
const GameSet& game_set(GameVersion v);
const GameSet* find_game_set(const std::string& id);  // nullptr when unknown

const std::vector<RomEntry>& offroad_rev4_entries();

enum class RomStatus { Ok, Missing, WrongSize, WrongChecksum };
const char* rom_status_text(RomStatus s);

struct RomCheck {
    const RomEntry* entry;
    RomStatus status;
    std::string found_as;    // file name it was matched to (may differ if renamed)
};

struct RomsetReport {
    std::filesystem::path source;
    GameVersion version = GameVersion::Rev4;  // the set loaded, or the closest one when none is complete
    std::vector<GameVersion> available;       // every complete set found (source and MAME sibling zips)
    bool opened = false;
    std::string open_error;
    std::vector<RomCheck> checks;
    std::vector<std::string> unexpected_files;
    bool ok() const;
    std::string summary() const;       // one-line
    std::string details() const;       // multi-line, for logs and the error screen
};

// The loaded, verified romset. Region buffers are laid out as MAME lays them out
// (before any rotate_memory reordering, which belongs to the machine).
struct Romset {
    GameVersion version = GameVersion::Rev4;
    std::vector<std::uint8_t> regions[size_t(Region::Count)];
    std::vector<std::uint8_t>& region(Region r) { return regions[size_t(r)]; }
    const std::vector<std::uint8_t>& region(Region r) const { return regions[size_t(r)]; }

    // Blank romset with correctly sized, zero-filled regions (tests, test pattern).
    static Romset blank(GameVersion v = GameVersion::Rev4);
};

// Opens a .zip or a folder of loose files, verifies every file by size, CRC32 and
// SHA-1, and on success fills `out`. Never modifies the source. Files are matched by
// content, so renamed files work. MAME's set zips next to the source (offroad.zip,
// offroad3.zip, offroadt.zip, offroadt2p.zip) are read too, so split sets, whose clone
// zips hold only the files that differ from the parent, work as well.
// `want`: the version to load when it is complete; otherwise the one the source is
// named after, then rev 4, rev 3, Track-Pak, Track-Pak 2-player.
RomsetReport load_romset(const std::filesystem::path& source, Romset* out,
                         std::optional<GameVersion> want = std::nullopt);

} // namespace offroad
