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

// The other versions, generated from MAME leland.cpp's ROM_STARTs (the same generator
// reproduces the rev 4 table above exactly). Rev 3 and the Track-Pak have been
// checked against real files.
const std::vector<RomEntry> kOffroadRev3 = {
    {"03-22121-03.u58t", Region::Master, 0x00000, 0x10000, 0x8e3d0da1, "777f0c35f46d0c341ea535b36077e198da82d3c2", LoadKind::Plain},
    {"03-22122-02.u59t", Region::Master, 0x10000, 0x10000, 0x37b8a0bd, "676cee4d9feb217ca6fd9eb500478802a7ea0343", LoadKind::Plain},
    {"03-22120-01.u57t", Region::Master, 0x20000, 0x10000, 0xe9f0f175, "db8c55015d1e8230f1fb27dfac6b8b364b0718a2", LoadKind::Plain},
    {"03-22119-01.u56t", Region::Master, 0x30000, 0x10000, 0xe7d144a8, "04befee17aa7e941c68d5f42356f370879ce4e51", LoadKind::Plain},
    {"03-22100-01.u3", Region::Slave, 0x00000, 0x02000, 0x7c959be9, "3073ba8e282f82983e95807f63f82d714a26c6f2", LoadKind::Plain},
    {"03-22108-01.u4t", Region::Slave, 0x30000, 0x10000, 0x7219f9ed, "5b0e7e8b92d6e4d4bf1af5bf1d6e3be36e0e410e", LoadKind::Plain},
    {"03-22109-01.u5t", Region::Slave, 0x40000, 0x10000, 0x3d670117, "c5bf531605a49b991a5533c54698d60a2503bab2", LoadKind::Plain},
    {"03-22110-01.u6t", Region::Slave, 0x50000, 0x10000, 0x22b4dc64, "7f07c42715f1277b2468649e2c7d660237349645", LoadKind::Plain},
    {"03-22111-01.u7t", Region::Slave, 0x60000, 0x10000, 0xf79157a1, "a5731aa92f805123cb00c6ef93a0aed3dc84dae4", LoadKind::Plain},
    {"03-22112-01.u8t", Region::Slave, 0x70000, 0x10000, 0x3eef38d3, "9131960592a44c8567ab483f72955d2cc8898445", LoadKind::Plain},
    {"03-22116-02.u25t", Region::AudioCpu, 0x40001, 0x10000, 0x1d906569, "070641606eda45b2b3b8e20db37c8a35eba3674f", LoadKind::Byte16},
    {"03-22113-02.u13t", Region::AudioCpu, 0x40000, 0x10000, 0xde8a047b, "9cddcb809346737f4ce4d3c9943b4bc502321e27", LoadKind::Byte16},
    {"03-22117-02.u26t", Region::AudioCpu, 0x60001, 0x10000, 0x45f18abd, "9d4ef37398d0a080f2b7daeec1be37b5564983a8", LoadKind::Byte16},
    {"03-22114-02.u14t", Region::AudioCpu, 0x60000, 0x10000, 0xa0257c5a, "92f794fd4f92f1c1f61051fce437f5e715c506ff", LoadKind::Byte16},
    {"03-22118-02.u27t", Region::AudioCpu, 0xe0001, 0x10000, 0xfa62ad6f, "6361b437a3e8c6816e90d3ecb473a52aa75e638c", LoadKind::Byte16},
    {"03-22115-02.u15t", Region::AudioCpu, 0xe0000, 0x10000, 0x448648ae, "d9600fe080e10a7e6ebf7e83a1fe89c6047549a5", LoadKind::Byte16},
    {"03-22105-01.u93", Region::BgGfx, 0x00000, 0x08000, 0xe8af0080, "dc8b20dee75f0d35a63631dec40d1f463213004a", LoadKind::Plain},
    {"03-22106-01.u94", Region::BgGfx, 0x08000, 0x08000, 0x858f27b3, "756e19892961a177549789198daaffb1d10be75c", LoadKind::Plain},
    {"03-22107-01.u95", Region::BgGfx, 0x10000, 0x08000, 0x48059b20, "a76bd28ddf1a5236455f2b18da82b10f22c19827", LoadKind::Plain},
    {"03-22104-01.u92", Region::BgProm, 0x04000, 0x04000, 0x03e0497d, "bffd870251d51cce262961b77f1953f360f9607b", LoadKind::Plain},
    {"03-22102-01.u69", Region::BgProm, 0x08000, 0x04000, 0xc3f2e443, "82f22dabc99b3aaa94acaa303735a155ac13e592", LoadKind::Plain},
    {"03-22103-01.u90", Region::BgProm, 0x14000, 0x04000, 0x0ad8c061, "b55bdb75a5eb73448ae2c730db6380ec144188e2", LoadKind::Plain},
    {"03-22101-01.u67", Region::BgProm, 0x18000, 0x04000, 0x19b46990, "fbf1323d1eab8564ab7b0b0bd369809cca26c38a", LoadKind::Plain},
    {"eeprom-offroad.bin", Region::Eeprom, 0x00000, 0x00080, 0x57955248, "d8cc09ff57c9de01c1b247a3f1d4555fcb0c2e45", LoadKind::Plain},
};

const std::vector<RomEntry> kOffroadTrackPak = {
    {"03-25016-0x.u58t", Region::Master, 0x00000, 0x10000, 0xadbc6211, "cb3181a0dd64754d9a65a7a557e4a183b8d539a2", LoadKind::Plain},
    {"03-25017-0x.u59t", Region::Master, 0x10000, 0x10000, 0x296dd3b6, "01ae1f2976e2fecc8237fc7b4cf4fb86dd170a70", LoadKind::Plain},
    {"03-22120-01.u57t", Region::Master, 0x20000, 0x10000, 0xe9f0f175, "db8c55015d1e8230f1fb27dfac6b8b364b0718a2", LoadKind::Plain},
    {"03-25015-01.u56t", Region::Master, 0x30000, 0x10000, 0x2c1a22b3, "fb18af5ec873968beab47d163d9ef23532c40771", LoadKind::Plain},
    {"03-25000-01.u3", Region::Slave, 0x00000, 0x02000, 0x95abb9f1, "98e9e8f388047d6992a664ae87c50ca65a5db0b1", LoadKind::Plain},
    {"03-25001-01.u2t", Region::Slave, 0x10000, 0x10000, 0xc46c1627, "1e911bc774cbc0a66b2feb68b600aa5ad272daa6", LoadKind::Plain},
    {"03-25002-01.u3t", Region::Slave, 0x20000, 0x10000, 0x2276546f, "d19335504a71ccf74864c8e9896347709bf794e4", LoadKind::Plain},
    {"03-25003-01.u4t", Region::Slave, 0x30000, 0x10000, 0xaa4b5975, "7d695957c283aae4c7e6fb90dab117add65571b4", LoadKind::Plain},
    {"03-25004-01.u5t", Region::Slave, 0x40000, 0x10000, 0x69100b06, "c25d1273d08fd20651d1873ce412bb1e18eff06f", LoadKind::Plain},
    {"03-25005-01.u6t", Region::Slave, 0x50000, 0x10000, 0xb75015b8, "2bb6b4422e087502cfeb9bce0d3e3ffe18192fe0", LoadKind::Plain},
    {"03-25006-01.u7t", Region::Slave, 0x60000, 0x10000, 0xa5af5b4f, "e4992bfbf628d034a879bf9317377348ee4c24e9", LoadKind::Plain},
    {"03-25007-01.u8t", Region::Slave, 0x70000, 0x10000, 0x0f735078, "cb59b11fbed672cb372759384e5916418e6c3dc7", LoadKind::Plain},
    {"03-25021-01.u25t", Region::AudioCpu, 0x40001, 0x10000, 0xf952f800, "0f1fc837b0b5f5495a666b0a42adb6068e58a57a", LoadKind::Byte16},
    {"03-25018-01.u13t", Region::AudioCpu, 0x40000, 0x10000, 0x7beec9fc, "b03b4a28217a8c7c02dc0314db97fef1d4ab6f20", LoadKind::Byte16},
    {"03-25022-01.u26t", Region::AudioCpu, 0x60001, 0x10000, 0x6227ea94, "26384af82f73452b7be8a0eeac9f8a3b464068f6", LoadKind::Byte16},
    {"03-25019-01.u14t", Region::AudioCpu, 0x60000, 0x10000, 0x0a44331d, "1a52da64c44bc91c2fc9499d1c41191725f9f2be", LoadKind::Byte16},
    {"03-25023-01.u27t", Region::AudioCpu, 0xe0001, 0x10000, 0xb80c5f99, "6b0657db870fb4e14e20cbd955655d0990dd7bda", LoadKind::Byte16},
    {"03-25020-01.u15t", Region::AudioCpu, 0xe0000, 0x10000, 0x2a1a1c3c, "990328240a2dba7264bb5add5ea8cae2752327d9", LoadKind::Byte16},
    {"03-25012-01.u93", Region::BgGfx, 0x00000, 0x08000, 0xf0c1d8b0, "aa6e53b56474fa97b17b60ef1123a28442482b80", LoadKind::Plain},
    {"03-25013-01.u94", Region::BgGfx, 0x08000, 0x08000, 0x7460d8c0, "9e3560056da89108c58b320125deeed0e009d0a8", LoadKind::Plain},
    {"03-25014-01.u95", Region::BgGfx, 0x10000, 0x08000, 0x081ee7a8, "2b884a8ed4173b64f7890edf9a6954c62b5ba012", LoadKind::Plain},
    {"03-25011-01.u92", Region::BgProm, 0x04000, 0x04000, 0xf9988e28, "250071f4a26782266303331ddbef5479cc241220", LoadKind::Plain},
    {"03-25009-01.u69", Region::BgProm, 0x08000, 0x04000, 0xfe5f8d8f, "5e520da33f30a594c8f37e8e214d0d257ba5c801", LoadKind::Plain},
    {"03-25010-01.u90", Region::BgProm, 0x14000, 0x04000, 0xbda2ecb1, "c7a70ed794cf1655aebdf4538ab25f74be38cda3", LoadKind::Plain},
    {"03-25008-01.u67", Region::BgProm, 0x18000, 0x04000, 0x38c9bf29, "aa681f0a3eb5d31f2b01116939162d296e113428", LoadKind::Plain},
    {"eeprom-offroad.bin", Region::Eeprom, 0x00000, 0x00080, 0x57955248, "d8cc09ff57c9de01c1b247a3f1d4555fcb0c2e45", LoadKind::Plain},
};

const std::vector<RomEntry> kOffroadTrackPak2P = {
    {"03-27000-04.u58t", Region::Master, 0x00000, 0x10000, 0x8a785b66, "a9e369d446eec658294c81223399acc99e4198c2", LoadKind::Plain},
    {"03-27001-03.u59t", Region::Master, 0x10000, 0x10000, 0xff553895, "8d91b46306fa680ea96ebbb76418d7a82ed19568", LoadKind::Plain},
    {"03-22120-01.u57t", Region::Master, 0x20000, 0x10000, 0xe9f0f175, "db8c55015d1e8230f1fb27dfac6b8b364b0718a2", LoadKind::Plain},
    {"03-25015-01.u56t", Region::Master, 0x30000, 0x10000, 0x2c1a22b3, "fb18af5ec873968beab47d163d9ef23532c40771", LoadKind::Plain},
    {"03-25000-01.u3", Region::Slave, 0x00000, 0x02000, 0x95abb9f1, "98e9e8f388047d6992a664ae87c50ca65a5db0b1", LoadKind::Plain},
    {"03-25001-01.u2t", Region::Slave, 0x10000, 0x10000, 0xc46c1627, "1e911bc774cbc0a66b2feb68b600aa5ad272daa6", LoadKind::Plain},
    {"03-25002-01.u3t", Region::Slave, 0x20000, 0x10000, 0x2276546f, "d19335504a71ccf74864c8e9896347709bf794e4", LoadKind::Plain},
    {"03-25003-01.u4t", Region::Slave, 0x30000, 0x10000, 0xaa4b5975, "7d695957c283aae4c7e6fb90dab117add65571b4", LoadKind::Plain},
    {"03-25004-01.u5t", Region::Slave, 0x40000, 0x10000, 0x69100b06, "c25d1273d08fd20651d1873ce412bb1e18eff06f", LoadKind::Plain},
    {"03-25005-01.u6t", Region::Slave, 0x50000, 0x10000, 0xb75015b8, "2bb6b4422e087502cfeb9bce0d3e3ffe18192fe0", LoadKind::Plain},
    {"03-25006-01.u7t", Region::Slave, 0x60000, 0x10000, 0xa5af5b4f, "e4992bfbf628d034a879bf9317377348ee4c24e9", LoadKind::Plain},
    {"03-25007-01.u8t", Region::Slave, 0x70000, 0x10000, 0x0f735078, "cb59b11fbed672cb372759384e5916418e6c3dc7", LoadKind::Plain},
    {"03-25021-01.u25t", Region::AudioCpu, 0x40001, 0x10000, 0xf952f800, "0f1fc837b0b5f5495a666b0a42adb6068e58a57a", LoadKind::Byte16},
    {"03-25018-01.u13t", Region::AudioCpu, 0x40000, 0x10000, 0x7beec9fc, "b03b4a28217a8c7c02dc0314db97fef1d4ab6f20", LoadKind::Byte16},
    {"03-25022-01.u26t", Region::AudioCpu, 0x60001, 0x10000, 0x6227ea94, "26384af82f73452b7be8a0eeac9f8a3b464068f6", LoadKind::Byte16},
    {"03-25019-01.u14t", Region::AudioCpu, 0x60000, 0x10000, 0x0a44331d, "1a52da64c44bc91c2fc9499d1c41191725f9f2be", LoadKind::Byte16},
    {"03-25023-01.u27t", Region::AudioCpu, 0xe0001, 0x10000, 0xb80c5f99, "6b0657db870fb4e14e20cbd955655d0990dd7bda", LoadKind::Byte16},
    {"03-25020-01.u15t", Region::AudioCpu, 0xe0000, 0x10000, 0x2a1a1c3c, "990328240a2dba7264bb5add5ea8cae2752327d9", LoadKind::Byte16},
    {"03-25012-01.u93", Region::BgGfx, 0x00000, 0x08000, 0xf0c1d8b0, "aa6e53b56474fa97b17b60ef1123a28442482b80", LoadKind::Plain},
    {"03-25013-01.u94", Region::BgGfx, 0x08000, 0x08000, 0x7460d8c0, "9e3560056da89108c58b320125deeed0e009d0a8", LoadKind::Plain},
    {"03-25014-01.u95", Region::BgGfx, 0x10000, 0x08000, 0x081ee7a8, "2b884a8ed4173b64f7890edf9a6954c62b5ba012", LoadKind::Plain},
    {"03-25011-01.u92", Region::BgProm, 0x04000, 0x04000, 0xf9988e28, "250071f4a26782266303331ddbef5479cc241220", LoadKind::Plain},
    {"03-25009-01.u69", Region::BgProm, 0x08000, 0x04000, 0xfe5f8d8f, "5e520da33f30a594c8f37e8e214d0d257ba5c801", LoadKind::Plain},
    {"03-25010-01.u90", Region::BgProm, 0x14000, 0x04000, 0xbda2ecb1, "c7a70ed794cf1655aebdf4538ab25f74be38cda3", LoadKind::Plain},
    {"03-25008-01.u67", Region::BgProm, 0x18000, 0x04000, 0x38c9bf29, "aa681f0a3eb5d31f2b01116939162d296e113428", LoadKind::Plain},
    {"eeprom-offroad.bin", Region::Eeprom, 0x00000, 0x00080, 0x57955248, "d8cc09ff57c9de01c1b247a3f1d4555fcb0c2e45", LoadKind::Plain},
};

const GameSet kSets[] = {
    {GameVersion::Rev4, "offroad", "Super Off-Road (rev 4)", &kOffroadRev4, 0x80000, false, false},
    {GameVersion::Rev3, "offroad3", "Super Off-Road (rev 3)", &kOffroadRev3, 0x80000, false, false},
    {GameVersion::TrackPak, "offroadt", "Super Off-Road Track-Pak", &kOffroadTrackPak, 0x90000, true, false},
    {GameVersion::TrackPak2P, "offroadt2p", "Super Off-Road Track-Pak (2 players)", &kOffroadTrackPak2P, 0x90000, true, true},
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

const GameSet& game_set(GameVersion v) { return kSets[size_t(v)]; }

const GameSet* find_game_set(const std::string& id) {
    for (const auto& g : kSets)
        if (id == g.id) return &g;
    return nullptr;
}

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
    if (ok()) s << "Romset OK: all " << checks.size() << " files verified (" << game_set(version).title << ")";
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
        s << "Closest set: MAME '" << game_set(version).id << "'. Supported: offroad (rev 4), offroad3 (rev 3), "
             "offroadt (Track-Pak), offroadt2p (Track-Pak, 2 players).\n";
    }
    return s.str();
}

Romset Romset::blank(GameVersion v) {
    Romset r;
    r.version = v;
    for (size_t i = 0; i < size_t(Region::Count); ++i) r.regions[i].assign(kRegionSizes[i], 0);
    r.region(Region::Slave).assign(game_set(v).slave_size, 0);
    return r;
}

RomsetReport load_romset(const std::filesystem::path& source, Romset* out, std::optional<GameVersion> want) {
    RomsetReport rep;
    rep.source = source;

    std::vector<FoundFile> files;  // the source's own files first, then its MAME siblings'
    std::error_code ec;
    bool gathered = false;
    if (std::filesystem::is_directory(source, ec)) gathered = gather_dir(source, &files, &rep.open_error);
    else gathered = gather_zip(source, &files, &rep.open_error);
    if (!gathered) return rep;
    rep.opened = true;
    const size_t own = files.size();
    const std::string stem = lower(to_utf8(source.filename().replace_extension()));
    // MAME's sets by name (offroad.zip and its clones, zipped or unzipped): beside the source,
    // and, when the source is a folder, inside it, as in a ROMs folder that holds offroad.zip.
    std::vector<std::filesystem::path> places{source.parent_path()};
    if (std::filesystem::is_directory(source, ec)) places.push_back(source);
    for (const auto& place : places) {
        for (const auto& g : kSets) {
            for (const char* ext : {".zip", ""}) {
                const auto sib = place / (std::string(g.id) + ext);
                if (std::filesystem::equivalent(sib, source, ec) || !std::filesystem::exists(sib, ec)) continue;
                std::string ignored;
                if (*ext) {
                    if (!std::filesystem::is_directory(sib, ec)) gather_zip(sib, &files, &ignored);
                } else if (std::filesystem::is_directory(sib, ec)) {
                    gather_dir(sib, &files, &ignored);
                }
            }
        }
    }

    // Which file holds each entry of a set, by content (nullptr: not found).
    auto find = [&](const RomEntry& e) -> const FoundFile* {
        for (const auto& f : files)
            if (f.data.size() == e.size && f.crc == e.crc32 && f.sha1 == e.sha1) return &f;
        return nullptr;
    };
    int best_found = -1;
    for (const auto& g : kSets) {
        int found = 0;
        for (const auto& e : *g.entries) found += find(e) != nullptr;
        if (found == int(g.entries->size())) rep.available.push_back(g.version);
        if (found > best_found) { best_found = found; rep.version = g.version; }
    }
    auto has = [&](GameVersion v) { return std::find(rep.available.begin(), rep.available.end(), v) != rep.available.end(); };
    if (want && has(*want)) rep.version = *want;
    else if (const GameSet* named = find_game_set(stem); named && has(named->version)) rep.version = named->version;
    else if (!rep.available.empty()) rep.version = rep.available.front();
    const GameSet& set = game_set(rep.version);

    std::map<std::string, size_t> by_name;
    for (size_t i = 0; i < own; ++i) by_name[lower(files[i].name)] = i;
    std::vector<bool> used(own, false);
    std::vector<const FoundFile*> matched;
    for (const auto& e : *set.entries) {
        RomCheck chk{&e, RomStatus::Missing, {}};
        const FoundFile* hit = find(e);
        if (hit) {
            chk.status = RomStatus::Ok;
            chk.found_as = hit->name;
        } else if (auto it = by_name.find(lower(e.name)); it != by_name.end()) {
            // Named right but not the right contents: say what is wrong with it.
            const FoundFile& f = files[it->second];
            chk.found_as = f.name;
            chk.status = f.data.size() != e.size ? RomStatus::WrongSize : RomStatus::WrongChecksum;
        }
        if (hit && hit >= files.data() && hit < files.data() + own) used[size_t(hit - files.data())] = true;
        if (!hit) if (auto it = by_name.find(lower(e.name)); it != by_name.end()) used[it->second] = true;
        rep.checks.push_back(chk);
        matched.push_back(hit);
    }
    for (size_t i = 0; i < own; ++i) {
        // A set's own zip inside the folder was read above: it isn't a stray file.
        const std::string n = lower(files[i].name);
        const bool set_zip = n.size() > 4 && n.ends_with(".zip") && find_game_set(n.substr(0, n.size() - 4));
        if (!used[i] && !set_zip) rep.unexpected_files.push_back(files[i].name);
    }

    if (rep.ok() && out) {
        *out = Romset::blank(rep.version);
        for (size_t k = 0; k < set.entries->size(); ++k) {
            const auto& e = (*set.entries)[k];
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
