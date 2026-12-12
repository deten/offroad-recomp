#include "core/romset.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

#include <miniz.h>

#include "core/sha1.h"

namespace offroad {

namespace {

constexpr std::uint32_t kRegionSizes[size_t(Region::Count)] = {
    0x40000,   // master
    0x80000,   // slave
    0x100000,  // audiocpu (80186, 1 MB address space)
    0x18000,   // bg_gfx
    0x20000,   // bg_prom
    0x80,      // eeprom
};

// From MAME leland.cpp ROM_START( offroad ). Every value was also checked against
// a real romset (see docs/phase0-research.md §2).
const std::vector<RomEntry> kOffroadRev4 = {
    {"03-22121-04.u58t", Region::Master, 0x00000, 0x10000, 0xc5790988, "a6bae6b024d86b49a23805037b77d15a3c7913ef", LoadKind::Plain},
    {"03-22122-03.u59t", Region::Master, 0x10000, 0x10000, 0xae862fdc, "ac31630cff5850409f87bfa5a7303eeedf8a895d", LoadKind::Plain},
    {"03-22120-01.u57t", Region::Master, 0x20000, 0x10000, 0xe9f0f175, "db8c55015d1e8230f1fb27dfac6b8b364b0718a2", LoadKind::Plain},
    {"03-22119-02.u56t", Region::Master, 0x30000, 0x10000, 0x38642f22, "9167bbc7ed8a8a0b913ead3b8b5a7749a29f15cb", LoadKind::Plain},

    {"03-22100-02.u3",   Region::Slave, 0x00000, 0x02000, 0x08c96a4b, "7d93dd918a5733c190b2668811d161f5f6339cf0", LoadKind::Plain},
    {"03-22108-02.u4t",  Region::Slave, 0x30000, 0x10000, 0x0d72780a, "634b87e7afff4ac2e8e3b98554364c5f3c4d9176", LoadKind::Plain},
    {"03-22109-02.u5t",  Region::Slave, 0x40000, 0x10000, 0x5429ce2c, "73e543796629ac719928f4fe48442f1975db5092", LoadKind::Plain},
    {"03-22110-02.u6t",  Region::Slave, 0x50000, 0x10000, 0xf97bad5c, "c68f8022c86bfc5c0480e5ce426fe2f985dc255f", LoadKind::Plain},
    {"03-22111-01.u7t",  Region::Slave, 0x60000, 0x10000, 0xf79157a1, "a5731aa92f805123cb00c6ef93a0aed3dc84dae4", LoadKind::Plain},
    {"03-22112-01.u8t",  Region::Slave, 0x70000, 0x10000, 0x3eef38d3, "9131960592a44c8567ab483f72955d2cc8898445", LoadKind::Plain},

    {"03-22116-03.u25t", Region::AudioCpu, 0x40001, 0x10000, 0x95bb31d3, "e7bc43b63126fd33663865b2e41bacc58e962628", LoadKind::Byte16},
    {"03-22113-03.u13t", Region::AudioCpu, 0x40000, 0x10000, 0x71b28df6, "caf8e4c98a1650dbaedf83f4d38da920d0976f78", LoadKind::Byte16},
    {"03-22117-03.u26t", Region::AudioCpu, 0x60001, 0x10000, 0x703d81ce, "caf5363fb468a461a260e0ec636b0a7a8dc9cd3d", LoadKind::Byte16},
    {"03-22114-03.u14t", Region::AudioCpu, 0x60000, 0x10000, 0xf8b31bf8, "cb8133effe5484c5b4c40b77769f6ec72441c333", LoadKind::Byte16},
    {"03-22118-03.u27t", Region::AudioCpu, 0xe0001, 0x10000, 0x806ccf8b, "7335a85fc84d5c2f7537548c3856c9cd2f267609", LoadKind::Byte16},
    {"03-22115-03.u15t", Region::AudioCpu, 0xe0000, 0x10000, 0xc8439a7a, "9a8bb1fca8d3414dcfd4839bc0c4289e4d810943", LoadKind::Byte16},

    {"03-22105-02.u93",  Region::BgGfx, 0x00000, 0x08000, 0x4426e367, "298203112d724feb9a75a7bfc34b3dbb4d7fffe7", LoadKind::Plain},
    {"03-22106-02.u94",  Region::BgGfx, 0x08000, 0x08000, 0x687dc1fc, "876c72561d942ebc5f3a148d3d3efdceb39c9e2e", LoadKind::Plain},
    {"03-22107-02.u95",  Region::BgGfx, 0x10000, 0x08000, 0xcee6ee5f, "3f1c6e8d9eb9de207cabca7c9d6d8d633bd69681", LoadKind::Plain},

    {"03-22104-01.u92",  Region::BgProm, 0x04000, 0x04000, 0x03e0497d, "bffd870251d51cce262961b77f1953f360f9607b", LoadKind::Plain},
    {"03-22102-01.u69",  Region::BgProm, 0x08000, 0x04000, 0xc3f2e443, "82f22dabc99b3aaa94acaa303735a155ac13e592", LoadKind::Plain},
    {"03-22103-02.u90",  Region::BgProm, 0x14000, 0x04000, 0x2266757a, "22aaf4b14f11198ffd14c9830c7997fd47ee14b6", LoadKind::Plain},
    {"03-22101-02.u67",  Region::BgProm, 0x18000, 0x04000, 0xecab0527, "6bbf8243d9b2ea775897719592212b51998f1b01", LoadKind::Plain},

    {"eeprom-offroad.bin", Region::Eeprom, 0x0000, 0x0080, 0x57955248, "d8cc09ff57c9de01c1b247a3f1d4555fcb0c2e45", LoadKind::Plain},
};

constexpr std::uintmax_t kMaxZipBytes = 64ull * 1024 * 1024;
constexpr std::uintmax_t kMaxMemberBytes = 4ull * 1024 * 1024;

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

std::string base_name(const std::string& n) {
    const auto pos = n.find_last_of("/\\");
    return pos == std::string::npos ? n : n.substr(pos + 1);
}

std::string to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

struct FoundFile {
    std::string name;            // base name as stored
    std::vector<std::uint8_t> data;
    std::uint32_t crc = 0;
    std::string sha1;
};

bool read_whole_file(const std::filesystem::path& p, std::uintmax_t limit, std::vector<std::uint8_t>* out) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(p, ec);
    if (ec || size > limit) return false;
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out->resize(size_t(size));
    if (size > 0) f.read(reinterpret_cast<char*>(out->data()), std::streamsize(size));
    return bool(f) || f.eof();
}

void finalize(FoundFile* f) {
    f->crc = std::uint32_t(mz_crc32(MZ_CRC32_INIT, f->data.data(), f->data.size()));
    f->sha1 = Sha1::hex(f->data.data(), f->data.size());
}

bool gather_zip(const std::filesystem::path& source, std::vector<FoundFile>* files, std::string* err) {
    std::vector<std::uint8_t> zip_bytes;
    if (!read_whole_file(source, kMaxZipBytes, &zip_bytes)) {
        *err = "could not read the file (missing, unreadable, or larger than 64 MB)";
        return false;
    }
    mz_zip_archive zip;
    std::memset(&zip, 0, sizeof(zip));
    if (!mz_zip_reader_init_mem(&zip, zip_bytes.data(), zip_bytes.size(), 0)) {
        *err = "not a valid .zip file";
        return false;
    }
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count; ++i) {
        if (mz_zip_reader_is_file_a_directory(&zip, i)) continue;
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st)) continue;
        FoundFile f;
        f.name = base_name(st.m_filename);
        if (st.m_uncomp_size > kMaxMemberBytes) { files->push_back(std::move(f)); continue; }
        f.data.resize(size_t(st.m_uncomp_size));
        if (!f.data.empty() && !mz_zip_reader_extract_to_mem(&zip, i, f.data.data(), f.data.size(), 0)) {
            f.data.clear();
        }
        finalize(&f);
        files->push_back(std::move(f));
    }
    mz_zip_reader_end(&zip);
    return true;
}

bool gather_dir(const std::filesystem::path& source, std::vector<FoundFile>* files, std::string* err) {
    std::error_code ec;
    std::filesystem::directory_iterator it(source, ec);
    if (ec) { *err = "could not open the folder"; return false; }
    for (const auto& de : it) {
        if (!de.is_regular_file(ec)) continue;
        FoundFile f;
        f.name = to_utf8(de.path().filename());
        if (read_whole_file(de.path(), kMaxMemberBytes, &f.data)) finalize(&f);
        files->push_back(std::move(f));
    }
    return true;
}

} // namespace

const char* region_name(Region r) {
    switch (r) {
        case Region::Master: return "master";
        case Region::Slave: return "slave";
        case Region::AudioCpu: return "audiocpu";
        case Region::BgGfx: return "bg_gfx";
        case Region::BgProm: return "bg_prom";
        case Region::Eeprom: return "eeprom";
        default: return "?";
    }
}

std::uint32_t region_size(Region r) { return kRegionSizes[size_t(r)]; }

const std::vector<RomEntry>& offroad_rev4_entries() { return kOffroadRev4; }

const char* rom_status_text(RomStatus s) {
    switch (s) {
        case RomStatus::Ok: return "OK";
        case RomStatus::Missing: return "MISSING";
        case RomStatus::WrongSize: return "WRONG SIZE";
        case RomStatus::WrongChecksum: return "WRONG CHECKSUM";
    }
    return "?";
}

bool RomsetReport::ok() const {
    if (!opened || checks.empty()) return false;
    return std::all_of(checks.begin(), checks.end(), [](const RomCheck& c) { return c.status == RomStatus::Ok; });
}

std::string RomsetReport::summary() const {
    if (!opened) return "Could not open romset: " + open_error;
    int good = 0;
    for (const auto& c : checks) good += c.status == RomStatus::Ok;
    std::ostringstream s;
    if (ok()) s << "Romset OK: all " << checks.size() << " files verified (offroad rev 4)";
    else s << "Romset problem: " << good << " of " << checks.size() << " files verified";
    return s.str();
}

std::string RomsetReport::details() const {
    std::ostringstream s;
    s << "Source: " << to_utf8(source) << "\n" << summary() << "\n";
    for (const auto& c : checks) {
        if (c.status == RomStatus::Ok) continue;
        s << "  " << c.entry->name << ": " << rom_status_text(c.status);
        if (!c.found_as.empty() && c.found_as != c.entry->name) s << " (as " << c.found_as << ")";
        s << "\n";
    }
    if (!ok() && !unexpected_files.empty()) {
        s << "Files not part of this set:";
        for (const auto& n : unexpected_files) s << " " << n;
        s << "\n";
        s << "Only MAME's 'offroad' (rev 4) set is supported for now.\n";
    }
    return s.str();
}

Romset Romset::blank() {
    Romset r;
    for (size_t i = 0; i < size_t(Region::Count); ++i) r.regions[i].assign(kRegionSizes[i], 0);
    return r;
}

RomsetReport load_romset(const std::filesystem::path& source, Romset* out) {
    RomsetReport rep;
    rep.source = source;

    std::vector<FoundFile> files;
    std::error_code ec;
    bool gathered = false;
    if (std::filesystem::is_directory(source, ec)) gathered = gather_dir(source, &files, &rep.open_error);
    else gathered = gather_zip(source, &files, &rep.open_error);
    if (!gathered) return rep;
    rep.opened = true;

    std::map<std::string, size_t> by_name;
    for (size_t i = 0; i < files.size(); ++i) by_name[lower(files[i].name)] = i;
    std::vector<bool> used(files.size(), false);

    std::vector<const FoundFile*> matched;
    for (const auto& e : kOffroadRev4) {
        RomCheck chk{&e, RomStatus::Missing, {}};
        const FoundFile* hit = nullptr;
        // 1) by name, 2) by content (renamed files are fine, like MAME)
        if (auto it = by_name.find(lower(e.name)); it != by_name.end()) {
            hit = &files[it->second];
            used[it->second] = true;
        } else {
            for (size_t i = 0; i < files.size(); ++i) {
                if (!used[i] && files[i].data.size() == e.size && files[i].crc == e.crc32) {
                    hit = &files[i]; used[i] = true; break;
                }
            }
        }
        if (hit) {
            chk.found_as = hit->name;
            if (hit->data.size() != e.size) chk.status = RomStatus::WrongSize;
            else if (hit->crc != e.crc32 || hit->sha1 != e.sha1) chk.status = RomStatus::WrongChecksum;
            else chk.status = RomStatus::Ok;
        }
        rep.checks.push_back(chk);
        matched.push_back(chk.status == RomStatus::Ok ? hit : nullptr);
    }
    for (size_t i = 0; i < files.size(); ++i)
        if (!used[i]) rep.unexpected_files.push_back(files[i].name);

    if (rep.ok() && out) {
        *out = Romset::blank();
        for (size_t k = 0; k < kOffroadRev4.size(); ++k) {
            const auto& e = kOffroadRev4[k];
            auto& reg = out->region(e.region);
            const auto& src = matched[k]->data;
            if (e.kind == LoadKind::Plain) {
                std::memcpy(reg.data() + e.offset, src.data(), e.size);
            } else {
                for (std::uint32_t i = 0; i < e.size; ++i) reg[e.offset + 2 * i] = src[i];
            }
        }
    }
    return rep;
}

} // namespace offroad
