#pragma once
// Where the SNES game keeps what the port reads (snes_ram.h), found by the code that uses it, so
// that other versions of the cartridge can be checked against the map. Made from the USA
// cartridge; see machine/code_marks.h.
#include "machine/code_marks.h"

namespace offroad::snes {

enum class Place : std::uint8_t {
    Racers, Track, Race, Mode, Reverse, Lap, Players, Money, Nitro, Order, X, Y, Speed, Clock,
    RaceTable, Count
};

constexpr CodeMark kMarks[] = {
    {int(Place::Racers), 16, 0x0002, 1, 1, 0xa5, 0x0006, 0xaf9643ae34041bc0ull},
    {int(Place::Racers), 16, 0x0002, 1, 1, 0xa5, 0x0006, 0x793503f4d364407full},
    {int(Place::Racers), 16, 0x0002, 1, 1, 0xa5, 0x0006, 0x02b95a648e8dc48cull},
    {int(Place::Racers), 16, 0x0008, 3, 1, 0x85, 0x0006, 0xd5a6e6834edfd150ull},
    {int(Place::Track), 16, 0x0010, 4, 1, 0x60, 0x001b, 0x2b66fa4cf68c50e4ull},
    {int(Place::Track), 16, 0x0002, 1, 1, 0xa5, 0x001b, 0x9c1ba80a2a3dcc73ull},
    {int(Place::Track), 16, 0x0002, 1, 1, 0xa5, 0x001b, 0x9c1ba80a2a3dcc73ull},
    {int(Place::Track), 16, 0x0008, 3, 1, 0xe2, 0x001b, 0x10de818009309a7cull},
    {int(Place::Race), 16, 0x0020, 5, 1, 0xa5, 0x001c, 0xa18af006a0cd006eull},
    {int(Place::Race), 16, 0x0058, 6, 1, 0xe2, 0x001c, 0xf702e07cbb9d2f67ull},
    {int(Place::Race), 16, 0x0068, 3, 1, 0xe2, 0x001c, 0x0c633f7c7cb38516ull},
    {int(Place::Race), 15, 0x0608, 3, 1, 0xe2, 0x001c, 0x285dbe029fd6383eull},
    {int(Place::Mode), 16, 0x0062, 1, 1, 0x85, 0x0083, 0x0581dc083e55d4c4ull},
    {int(Place::Mode), 16, 0x0368, 3, 1, 0x85, 0x0083, 0xa72da89995289556ull},
    {int(Place::Mode), 15, 0x1862, 1, 1, 0x85, 0x0083, 0xba10330e4b283ae9ull},
    {int(Place::Mode), 15, 0x6c40, 6, 1, 0xca, 0x0083, 0x5078b608cd9775eeull},
    {int(Place::Reverse), 16, 0x0c10, 4, 1, 0x08, 0x00d0, 0x81f13cbbb9db203aull},
    {int(Place::Reverse), 16, 0xc040, 6, 1, 0xa5, 0x00d0, 0xe0a9fb5142355b5cull},
    {int(Place::Reverse), 16, 0xc1a0, 5, 1, 0x10, 0x00d0, 0x5cd968438213c533ull},
    {int(Place::Reverse), 15, 0x3098, 7, 1, 0xa5, 0x00d0, 0xd2f21d58fc66df1full},
    {int(Place::Lap), 16, 0x0006, 1, 2, 0xbd, 0x04e5, 0xbaabde59c3944f1aull},
    {int(Place::Lap), 15, 0x0006, 1, 2, 0xbd, 0x04e5, 0xf9afcecb4d7c05ebull},
    {int(Place::Lap), 15, 0x0180, 7, 2, 0xd0, 0x04e5, 0x4ed9b27d162d29b1ull},
    {int(Place::Lap), 16, 0x0306, 1, 2, 0xbd, 0x04e5, 0x50175949b8bd7038ull},
    {int(Place::Players), 16, 0x0318, 3, 2, 0xe2, 0x0558, 0x05c372da2e29c770ull},
    {int(Place::Players), 16, 0x0360, 8, 2, 0x90, 0x0558, 0x1f48c4f895421109ull},
    {int(Place::Players), 16, 0xc060, 5, 2, 0x85, 0x0558, 0x8ebad56a4e3ef185ull},
    {int(Place::Players), 16, 0x0c18, 3, 2, 0xa2, 0x0558, 0x14161cb61d6fabb5ull},
    {int(Place::Money), 16, 0x0db6, 1, 2, 0x8d, 0x0562, 0x1df718f3ddc69fdbull},
    {int(Place::Money), 15, 0x1b6c, 5, 2, 0xaa, 0x0562, 0xcdba392f9f3d6d5full},
    {int(Place::Nitro), 16, 0x0018, 3, 2, 0xe9, 0x061b, 0xabbe9459ad1fe699ull},
    {int(Place::Nitro), 16, 0x0006, 1, 2, 0x9e, 0x061b, 0x93b14bbe26830972ull},
    {int(Place::Nitro), 16, 0x0018, 3, 2, 0xa9, 0x061b, 0xfb2ddb6d4090427eull},
    {int(Place::Nitro), 15, 0x0180, 7, 2, 0x10, 0x061b, 0x081f61258e2c743full},
    {int(Place::Order), 16, 0x0618, 3, 2, 0xa5, 0x062f, 0xad2f347e2fc823ecull},
    {int(Place::Order), 16, 0x030c, 2, 2, 0xda, 0x062f, 0x2324fc0ce8d0f2baull},
    {int(Place::Order), 16, 0xe006, 1, 2, 0xbd, 0x062f, 0x081cbda1af3a1000ull},
    {int(Place::Order), 15, 0x0c60, 5, 2, 0x60, 0x062f, 0xb7030058c6adf639ull},
    {int(Place::X), 16, 0x0006, 1, 2, 0x99, 0x04e9, 0x6ec1a3dce25fc04eull},
    {int(Place::X), 16, 0x0330, 4, 2, 0xe2, 0x04e9, 0x46667f91ad8062d0ull},
    {int(Place::X), 16, 0x00c6, 1, 2, 0x9d, 0x04e9, 0x17afea77b7dde0f3ull},
    {int(Place::X), 15, 0x0cc0, 6, 2, 0xc2, 0x04e9, 0x8212492ddba02d5dull},
    {int(Place::Y), 16, 0x000c, 2, 2, 0x38, 0x04f1, 0x982ddfc0f3806ffaull},
    {int(Place::Y), 16, 0x0006, 1, 2, 0xfd, 0x04f1, 0xf95de8545ea652acull},
    {int(Place::Y), 16, 0x000c, 2, 2, 0x38, 0x04f1, 0x5365b75b7cc993e1ull},
    {int(Place::Y), 16, 0x300c, 2, 2, 0x38, 0x04f1, 0xb77e5a7b35026c78ull},
    {int(Place::Speed), 16, 0x00c0, 6, 2, 0xd0, 0x0501, 0x44cb5cc77823ad5eull},
    {int(Place::Speed), 16, 0x0180, 7, 2, 0xf0, 0x0501, 0xbe2b928cb958ccb3ull},
    {int(Place::Speed), 16, 0x0006, 1, 2, 0x99, 0x0501, 0x3889e865c3a342e1ull},
    {int(Place::Speed), 16, 0x0018, 3, 2, 0x85, 0x0501, 0x8a0f6e7b506bae7bull},
    {int(Place::Clock), 16, 0x0db0, 4, 2, 0xca, 0x06c3, 0x4c9a3947a6ba322bull},
    {int(Place::Clock), 14, 0x30c0, 6, 2, 0xc9, 0x06c3, 0x4b559af10a5dee17ull},
    {int(Place::RaceTable), 16, 0x0060, 5, 2, 0xe2, 0x8216, 0x3d86c5a4daf8a480ull},
};

} // namespace offroad::snes
