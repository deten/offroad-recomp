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

// The supported set: MAME `offroad`, "Ironman Ivan Stewart's Super Off-Road (rev 4)".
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
    std::vector<std::uint8_t> regions[size_t(Region::Count)];
    std::vector<std::uint8_t>& region(Region r) { return regions[size_t(r)]; }
    const std::vector<std::uint8_t>& region(Region r) const { return regions[size_t(r)]; }

    // Blank romset with correctly sized, zero-filled regions (tests, test pattern).
    static Romset blank();
};

// Opens a .zip or a folder of loose files, verifies every file by size, CRC32 and
// SHA-1, and on success fills `out`. Never modifies the source.
RomsetReport load_romset(const std::filesystem::path& source, Romset* out);

} // namespace offroad
