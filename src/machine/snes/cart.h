#pragma once
// SNES cartridge dumps: loading (.sfc, .smc, or either inside a .zip), finding and checking
// the internal header, and telling Super Off Road from anything else.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace offroad::snes {

struct CartHeader {
    std::string title;           // 21 characters at most, trailing spaces removed
    bool hirom = false;          // HiROM (header at $FFC0) or LoROM (header at $7FC0)
    bool fastrom = false;        // map mode bit 4: banks $80+ run at 3.58 MHz
    std::uint8_t map_mode = 0;
    std::uint8_t cart_type = 0;  // 0: ROM only; 1/2: with RAM, with battery; 3+: coprocessors
    std::uint32_t rom_kb = 0;    // as the header states it
    std::uint32_t sram_kb = 0;
    std::uint8_t region = 0;     // 1: USA, 0: Japan, 2+: Europe and others
    bool pal() const { return (region >= 2 && region <= 12) || region == 17; }  // made for a 50 Hz console
    std::uint16_t checksum = 0, complement = 0;
    bool checksum_matches = false;  // the stated checksum is what the ROM adds up to
    std::uint16_t reset = 0, nmi = 0, irq = 0;  // reset in emulation mode; NMI and IRQ in native mode
};

// How sure we are that a dump is Super Off Road.
enum class CartId {
    Known,       // a dump whose SHA-1 is listed in cart.cpp
    TitleOnly,   // header says SUPER OFFROAD and its checksum is right: another region or revision
    Other,       // a SNES game, but not this one (or a damaged dump)
};

struct Cartridge {
    std::vector<std::uint8_t> rom;   // without any copier header
    bool had_copier_header = false;
    CartHeader header;
    std::string sha1;                // of `rom`
    CartId id = CartId::Other;
    std::string name;                // "Super Off Road (USA)" when known
    std::string folder;              // "snes-usa": its saves' folder
    bool ranked = false;   // the USA release: the one whose pace the leaderboards keep
    bool checked = false;            // this very dump has been played through the port's tests
    std::string source;              // file name (inside the zip when zipped)
};

// Reads a dump from bytes: strips a 512-byte copier header, finds the header, checks it.
// False (with a reason) when it is not a SNES ROM at all.
bool parse_cart(std::vector<std::uint8_t> bytes, Cartridge* out, std::string* error);
// Reads a file: .sfc / .smc, or a .zip holding one (the first that parses).
bool load_cart(const std::filesystem::path& file, Cartridge* out, std::string* error);

// The 16-bit sum of every byte, with a ROM whose size isn't a power of two mirrored up
// to one, as the console's own checksum is defined.
std::uint16_t rom_checksum(const std::vector<std::uint8_t>& rom);

// LoROM: the ROM offset seen at CPU address bank:addr ($8000-$FFFF of every bank but WRAM's
// $7E-$7F), or -1 for addresses that aren't ROM.
std::int64_t lorom_offset(std::uint32_t address, std::size_t rom_size);

} // namespace offroad::snes
