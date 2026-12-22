#include "machine/snes/cart.h"

#include <miniz.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>

#include "core/paths.h"
#include "core/sha1.h"

namespace offroad::snes {

namespace {

struct KnownDump {
    const char* name;
    const char* folder;
    const char* sha1;
    bool checked;
};
// The cartridge's releases, by the SHA-1 No-Intro lists for each, the USA one first. `checked`:
// a dump has been through offroad_tests --snes.
constexpr KnownDump kKnown[] = {
    {"Super Off Road (USA)", "snes-usa", "1784c53c1b60047337109a5a9bf6a638d77b4219", true},
    {"Super Off Road (Europe)", "snes-europe", "51066be2f620798efdc96f937aa3407c51118904", true},
    {"Super Off Road (Japan)", "snes-japan", "ce9c7bbba7a7259c063ce921ee5f149d507f510b", true},
};

constexpr std::size_t kMaxRom = 8u << 20;  // the largest SNES carts are 6 MB

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::uint16_t le16(const std::vector<std::uint8_t>& d, std::size_t at) {
    return std::uint16_t(d[at] | d[at + 1] << 8);
}

// How much a header candidate at `base` (the $xFC0 offset) looks like the real one.
int score(const std::vector<std::uint8_t>& rom, std::size_t base, bool hirom) {
    if (base + 0x40 > rom.size()) return -100;
    int s = 0;
    const std::uint16_t complement = le16(rom, base + 0x1c), checksum = le16(rom, base + 0x1e);
    if (std::uint16_t(checksum ^ complement) == 0xffff) s += 4;
    const std::uint8_t mode = rom[base + 0x15] & ~0x10;  // without the FastROM bit
    if ((hirom && (mode == 0x21 || mode == 0x25)) || (!hirom && (mode == 0x20 || mode == 0x22))) s += 3;
    const std::uint16_t reset = le16(rom, base + 0x3c);
    if (reset >= 0x8000) s += 2;
    int printable = 0;
    for (int i = 0; i < 21; ++i) {
        const std::uint8_t c = rom[base + std::size_t(i)];
        if (c >= 0x20 && c < 0x7f) ++printable;
    }
    if (printable == 21) s += 2;
    return s;
}

bool read_file(const std::filesystem::path& p, std::size_t max, std::vector<std::uint8_t>* out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    const auto size = f.tellg();
    if (size < 0 || std::size_t(size) > max) return false;
    out->resize(std::size_t(size));
    f.seekg(0);
    return f.read(reinterpret_cast<char*>(out->data()), std::streamsize(out->size())) || out->empty();
}

} // namespace

std::uint16_t rom_checksum(const std::vector<std::uint8_t>& rom) {
    if (rom.empty()) return 0;
    std::size_t pow2 = 1;
    while (pow2 < rom.size()) pow2 <<= 1;
    std::uint32_t sum = 0;
    if (pow2 == rom.size()) {
        for (std::uint8_t b : rom) sum += b;
        return std::uint16_t(sum);
    }
    // e.g. 1.5 MB: the first 1 MB, then the last 0.5 MB twice.
    std::size_t base = pow2 >> 1;
    while (base > rom.size()) base >>= 1;
    for (std::size_t i = 0; i < base; ++i) sum += rom[i];
    std::vector<std::uint8_t> rest(rom.begin() + std::ptrdiff_t(base), rom.end());
    const std::uint32_t rest_sum = rom_checksum(rest);
    std::size_t rest_mirrored = 1;
    while (rest_mirrored < rest.size()) rest_mirrored <<= 1;
    sum += rest_sum * std::uint32_t((pow2 - base) / rest_mirrored);
    return std::uint16_t(sum);
}

bool parse_cart(std::vector<std::uint8_t> bytes, Cartridge* out, std::string* error) {
    Cartridge c;
    if (bytes.size() % 1024 == 512) {  // copier header (.smc from old backup units)
        bytes.erase(bytes.begin(), bytes.begin() + 512);
        c.had_copier_header = true;
    }
    if (bytes.size() < 0x8000 || bytes.size() > kMaxRom) {
        *error = "not a SNES ROM (wrong size)";
        return false;
    }
    const int lo = score(bytes, 0x7fc0, false), hi = score(bytes, 0xffc0, true);
    if (std::max(lo, hi) < 5) {
        *error = "not a SNES ROM (no cartridge header found)";
        return false;
    }
    const bool hirom = hi > lo;
    const std::size_t b = hirom ? 0xffc0 : 0x7fc0;
    CartHeader& h = c.header;
    h.hirom = hirom;
    for (int i = 0; i < 21; ++i) {
        const char ch = char(bytes[b + std::size_t(i)]);
        h.title += (ch >= 0x20 && ch < 0x7f) ? ch : ' ';
    }
    h.title.erase(h.title.find_last_not_of(' ') + 1);
    h.map_mode = bytes[b + 0x15];
    h.fastrom = (h.map_mode & 0x10) != 0;
    h.cart_type = bytes[b + 0x16];
    h.rom_kb = bytes[b + 0x17] < 16 ? 1u << bytes[b + 0x17] : 0;
    h.sram_kb = bytes[b + 0x18] && bytes[b + 0x18] < 16 ? 1u << bytes[b + 0x18] : 0;
    h.region = bytes[b + 0x19];
    h.complement = le16(bytes, b + 0x1c);
    h.checksum = le16(bytes, b + 0x1e);
    h.nmi = le16(bytes, b + 0x2a);
    h.irq = le16(bytes, b + 0x2e);
    h.reset = le16(bytes, b + 0x3c);
    h.checksum_matches = rom_checksum(bytes) == h.checksum && std::uint16_t(h.checksum ^ h.complement) == 0xffff;

    c.sha1 = Sha1::hex(bytes.data(), bytes.size());
    for (const auto& k : kKnown)
        if (c.sha1 == k.sha1) {
            c.id = CartId::Known;
            c.name = k.name;
            c.folder = k.folder;
            c.checked = k.checked;
            c.ranked = &k == &kKnown[0];
        }
    if (c.id != CartId::Known && h.title == "SUPER OFFROAD" && h.checksum_matches) {
        c.id = CartId::TitleOnly;
        c.name = "Super Off Road (unlisted dump)";
        c.folder = "snes-" + c.sha1.substr(0, 8);
    }
    c.rom = std::move(bytes);
    *out = std::move(c);
    return true;
}

bool load_cart(const std::filesystem::path& file, Cartridge* out, std::string* error) {
    std::vector<std::uint8_t> bytes;
    if (!read_file(file, 64u << 20, &bytes)) {
        *error = "could not read the file";
        return false;
    }
    const std::string ext = lower_ext(file);
    if (ext != ".zip") {
        if (!parse_cart(std::move(bytes), out, error)) return false;
        out->source = path_to_utf8(file.filename());
        return true;
    }
    mz_zip_archive zip;
    std::memset(&zip, 0, sizeof zip);
    if (!mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0)) {
        *error = "not a valid .zip file";
        return false;
    }
    *error = "no SNES ROM in the zip";
    bool found = false;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip) && !found; ++i) {
        mz_zip_archive_file_stat st;
        if (mz_zip_reader_is_file_a_directory(&zip, i) || !mz_zip_reader_file_stat(&zip, i, &st)) continue;
        const std::string name = lower(st.m_filename);
        const bool rom_ext = name.size() > 4 && (name.ends_with(".sfc") || name.ends_with(".smc") ||
                                                 name.ends_with(".swc") || name.ends_with(".fig"));
        if (!rom_ext || st.m_uncomp_size > kMaxRom + 512) continue;
        std::vector<std::uint8_t> member(std::size_t(st.m_uncomp_size));
        if (!mz_zip_reader_extract_to_mem(&zip, i, member.data(), member.size(), 0)) continue;
        std::string why;
        if (parse_cart(std::move(member), out, &why)) {
            out->source = st.m_filename;
            found = true;
        } else {
            *error = why;
        }
    }
    mz_zip_reader_end(&zip);
    return found;
}

std::int64_t lorom_offset(std::uint32_t address, std::size_t rom_size) {
    if (rom_size == 0) return -1;
    const std::uint32_t full_bank = (address >> 16) & 0xff, bank = full_bank & 0x7f, addr = address & 0xffff;
    // ROM fills the upper half of every bank except WRAM's $7E-$7F ($FE-$FF are ROM again).
    // The lower halves are the system area (banks $00-$3F) or, on this cartridge, nothing.
    if (addr < 0x8000 || full_bank == 0x7e || full_bank == 0x7f) return -1;
    const std::uint32_t off = bank * 0x8000 + (addr & 0x7fff);
    return std::int64_t(off % rom_size);  // a smaller ROM repeats through the space
}

} // namespace offroad::snes
