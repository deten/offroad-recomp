#pragma once
// Written by tools/hd_art.py: the parts of the HD art this version of the game uses.
#include <cstdint>

namespace offroad {

inline constexpr const char* kHdArtAddress = "https://github.com/deten/offroad-recomp/releases/download/";
inline constexpr const char* kHdArtId = "62d54eda7276";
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
    {"nes-big-dukes", "hd-art-1/nes-big-dukes.zip", 21418193,
     "15b849d1e152035835461f2b85f4095418ff7d5f52ac87e683e62ff806f503f4"},
    {"nes-blaster", "hd-art-1/nes-blaster.zip", 20774372,
     "25b12895cd55e0a8d3e698dff8fb96e71144fd8dc74b026c7dbaa7ec0c010110"},
    {"nes-cliffhanger", "hd-art-1/nes-cliffhanger.zip", 22012223,
     "586ff526c61bd52b81bd2c6e68061df45dd6aff633efa55cbedec9331c1da7e9"},
    {"nes-fandango", "hd-art-1/nes-fandango.zip", 21546077,
     "198ab263bb498f47ed66afc9d39f67621ec7840b3f20a73c5198a61a030b2411"},
    {"nes-huevos-grande", "hd-art-1/nes-huevos-grande.zip", 20492215,
     "b70414bce5a5e98757f2c0436b25772fd95fc8ce25520410f59c3de0371b401e"},
    {"nes-hurricane-gulch", "hd-art-1/nes-hurricane-gulch.zip", 21112491,
     "40a247d682816f97ddee8c92d26a3a426954bf5c1f6f3c39b811481e5b5c329f"},
    {"nes-sidewinder", "hd-art-1/nes-sidewinder.zip", 18804736,
     "26083be83f70d3eb751a764455f1b99208b47217864df0637f959fcf9ee05c1b"},
    {"nes-wipeout", "hd-art-1/nes-wipeout.zip", 22278734,
     "cb2eeda2d85562cccbc733acaf87ec7d09ca47b8160c0545a6a99d5a7b006727"},
    {"sidewinder", "hd-art-1/sidewinder.zip", 23326335,
     "86f18225af859c025032ff24e472fa8041e96ece0ba3e82deee2c321db6ba703"},
    {"wipeout", "hd-art-1/wipeout.zip", 26423491,
     "a18eb23df6ff7bf6d98b6f834793bb45bd3070521583a1b59d347a5c6ec5022d"},
};

} // namespace offroad
