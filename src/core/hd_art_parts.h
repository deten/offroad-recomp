#pragma once
// Written by tools/hd_art.py: the parts of the HD art this version of the game uses.
#include <cstdint>

namespace offroad {

inline constexpr const char* kHdArtAddress = "https://github.com/deten/offroad-recomp/releases/download/";
inline constexpr const char* kHdArtId = "b86d17abc469";
struct HdArtPartEntry { const char* name; const char* path; std::uint64_t size; const char* sha256; };
inline constexpr HdArtPartEntry kHdArtParts[] = {
    {"trucks", "hd-art-1/trucks.zip", 1546776,
     "b8f763798bb8b3acf17eb5c4812f1d2352aae9e8ec5fae81bba72a673301b586"},
    {"big-dukes", "hd-art-1/big-dukes.zip", 26984779,
     "ca5e0ceffc26d3d8f5f059e163ad85971769d3eb868ace524b846669f875dc98"},
    {"blaster", "hd-art-1/blaster.zip", 25886754,
     "4e2645d4204c6fb42d54669a2f3f8b69bd6d6115b7ce74481eaefda712f8577f"},
    {"cliffhanger", "hd-art-1/cliffhanger.zip", 26377704,
     "494d3adc269a65ae74ac5b6c06f11cb0d9cd3bf92a01116d38675190dec8396c"},
    {"fandango", "hd-art-1/fandango.zip", 25450292,
     "a542f36307aff78e28b7e22aaa8af25f112a6b1b343f0b3fd113999c272b7dd0"},
    {"huevos-grande", "hd-art-1/huevos-grande.zip", 25043290,
     "2c589c968c769ae39d253f58bf182548a32ed4ba4f831f38c5ade0ca441a5303"},
    {"hurricane-gulch", "hd-art-1/hurricane-gulch.zip", 25751928,
     "e0eb370ccc49b4e35a97e1c45656b91e1e81f4fb78614526ca29abc54b930013"},
    {"sidewinder", "hd-art-1/sidewinder.zip", 23326335,
     "86f18225af859c025032ff24e472fa8041e96ece0ba3e82deee2c321db6ba703"},
    {"wipeout", "hd-art-1/wipeout.zip", 26423491,
     "a18eb23df6ff7bf6d98b6f834793bb45bd3070521583a1b59d347a5c6ec5022d"},
};

} // namespace offroad
