#pragma once
// NES cartridge dumps: loading (.nes, or one inside a .zip), reading the iNES or NES 2.0
// header, and telling Super Off Road from anything else.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace offroad::nes {

struct CartHeader {
    bool nes20 = false;
    int mapper = 0, submapper = 0;
    std::uint32_t prg_kb = 0, chr_kb = 0;  // chr_kb 0: the pattern tables are RAM
    bool battery = false;
    bool vertical = false;                 // nametable mirroring, when the board fixes it
    bool pal = false;                      // the header says it is for a 50 Hz console
    std::uint16_t nmi = 0, reset = 0, irq = 0;  // from the first bank, as after power-on
};

enum class CartId {
    Known,    // a dump whose SHA-1 is listed in cart.cpp
    Similar,  // the port's own credit is in it, but the contents aren't known (another region, a hack)
    Other,    // some other NES game
};

struct Cartridge {
    std::vector<std::uint8_t> prg;
    CartHeader header;
    std::vector<std::uint8_t> file_header;  // the .nes file's first 16 bytes, for patches that count from them
    std::string sha1;    // of the ROM without its header, so a corrected header changes nothing
    CartId id = CartId::Other;
    std::string name;    // "Super Off Road (USA)" when known
    std::string folder;  // "nes-usa": its saves' folder
    bool ranked = false;   // the USA release: the one whose pace the leaderboards keep
    bool checked = false;  // this very dump has been played through the port's tests
    bool pal = false;    // made for a 50 Hz console: by the dump when known, else by its header
    std::string source;  // file name (inside the zip when zipped)
};

constexpr int kAxrom = 7;  // the mapper Super Off Road uses, and the only one there is here

// Reads a dump from bytes. False (with a reason) when it is not a NES ROM, or one for a board
// this doesn't have.
bool parse_cart(const std::vector<std::uint8_t>& bytes, Cartridge* out, std::string* error);
// Reads a file: .nes, or a .zip holding one (the first that parses).
bool load_cart(const std::filesystem::path& file, Cartridge* out, std::string* error);

} // namespace offroad::nes
