#include "machine/nes/cart.h"

#include <miniz.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>

#include "core/paths.h"
#include "core/sha1.h"

namespace offroad::nes {

namespace {

struct KnownDump {
    const char* name;
    const char* folder;
    const char* sha1;
    bool pal, checked;
};
// The cartridge's releases, by the SHA-1 No-Intro lists for each without its header,
// the USA one first. `checked`: a dump has been through offroad_tests --nes.
constexpr KnownDump kKnown[] = {
    {"Ivan \"Ironman\" Stewart's Super Off Road (USA)", "nes-usa", "61df677041a4899a8cd6eeeb1f789a2c70adb482", false, true},
    {"Ivan \"Ironman\" Stewart's Super Off Road (Europe)", "nes-europe", "e83443c990d36dd3c851a317fafc87f2abf4a944", true, true},
};

constexpr std::size_t kMaxFile = 4u << 20;

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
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

bool parse_cart(const std::vector<std::uint8_t>& bytes, Cartridge* out, std::string* error) {
    if (bytes.size() < 16 || std::memcmp(bytes.data(), "NES\x1a", 4) != 0) {
        *error = "not a NES ROM (no iNES header)";
        return false;
    }
    Cartridge c;
    CartHeader& h = c.header;
    const std::uint8_t* b = bytes.data();
    h.nes20 = (b[7] & 0x0c) == 0x08;
    std::uint32_t prg16 = b[4], chr8 = b[5];
    h.mapper = b[6] >> 4;
    // Old tools left text in bytes 7-15; a plain iNES header has zeros at the end.
    const bool clean = b[12] == 0 && b[13] == 0 && b[14] == 0 && b[15] == 0;
    if (h.nes20 || clean) h.mapper |= b[7] & 0xf0;
    if (h.nes20) {
        h.mapper |= (b[8] & 0x0f) << 8;
        h.submapper = b[8] >> 4;
        prg16 |= std::uint32_t(b[9] & 0x0f) << 8;
        chr8 |= std::uint32_t(b[9] & 0xf0) << 4;
    }
    h.pal = h.nes20 ? (b[12] & 3) == 1 : clean && (b[9] & 1);
    h.prg_kb = prg16 * 16;
    h.chr_kb = chr8 * 8;
    h.battery = (b[6] & 2) != 0;
    h.vertical = (b[6] & 1) != 0;
    const std::size_t start = (b[6] & 4) ? 16 + 512 : 16;  // a 512-byte trainer may come first
    const std::size_t prg = std::size_t(h.prg_kb) * 1024, chr = std::size_t(h.chr_kb) * 1024;
    if (prg == 0 || prg > kMaxFile || chr > kMaxFile || bytes.size() < start + prg + chr) {
        *error = "a damaged NES ROM (shorter than its header says)";
        return false;
    }
    if (h.mapper != kAxrom || chr != 0 || prg % 0x8000 != 0) {
        *error = "a NES game, but not Super Off Road (cartridge board " + std::to_string(h.mapper) + ")";
        return false;
    }
    c.file_header.assign(bytes.begin(), bytes.begin() + 16);
    c.file_header[6] &= std::uint8_t(~4);  // the trainer is left out of `prg`
    c.prg.assign(bytes.begin() + std::ptrdiff_t(start), bytes.begin() + std::ptrdiff_t(start + prg));
    auto word = [&](std::size_t at) { return std::uint16_t(c.prg[at] | c.prg[at + 1] << 8); };
    h.nmi = word(0x7ffa);
    h.reset = word(0x7ffc);
    h.irq = word(0x7ffe);
    c.sha1 = Sha1::hex(c.prg.data(), c.prg.size());
    static constexpr char kCredit[] = "Conversion by Paul Machacek";  // the cartridge has no title field
    if (std::search(c.prg.begin(), c.prg.end(), kCredit, kCredit + sizeof kCredit - 1) != c.prg.end()) {
        c.id = CartId::Similar;
        c.folder = "nes-" + c.sha1.substr(0, 8);
    }
    c.pal = h.pal;
    for (const auto& k : kKnown)
        if (c.sha1 == k.sha1) {
            c.id = CartId::Known;
            c.name = k.name;
            c.folder = k.folder;
            c.checked = k.checked;
            c.ranked = &k == &kKnown[0];
            c.pal = k.pal;
        }
    *out = std::move(c);
    return true;
}

bool load_cart(const std::filesystem::path& file, Cartridge* out, std::string* error) {
    std::vector<std::uint8_t> bytes;
    if (!read_file(file, 64u << 20, &bytes)) {
        *error = "could not read the file";
        return false;
    }
    if (lower_ext(file) != ".zip") {
        if (!parse_cart(bytes, out, error)) return false;
        out->source = path_to_utf8(file.filename());
        return true;
    }
    mz_zip_archive zip;
    std::memset(&zip, 0, sizeof zip);
    if (!mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0)) {
        *error = "not a valid .zip file";
        return false;
    }
    *error = "no NES ROM in the zip";
    bool found = false;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip) && !found; ++i) {
        mz_zip_archive_file_stat st;
        if (mz_zip_reader_is_file_a_directory(&zip, i) || !mz_zip_reader_file_stat(&zip, i, &st)) continue;
        if (!lower(st.m_filename).ends_with(".nes") || st.m_uncomp_size > kMaxFile) continue;
        std::vector<std::uint8_t> member(std::size_t(st.m_uncomp_size));
        if (!mz_zip_reader_extract_to_mem(&zip, i, member.data(), member.size(), 0)) continue;
        std::string why;
        if (parse_cart(member, out, &why)) {
            out->source = st.m_filename;
            found = true;
            error->clear();
        } else {
            *error = why;
        }
    }
    mz_zip_reader_end(&zip);
    return found;
}

} // namespace offroad::nes
