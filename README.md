# Offroad Recomp

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

An unofficial native PC runtime for the 1989 Leland arcade game *Ironman Ivan Stewart's Super Off-Road*, for Windows, Linux and Steam Machine / SteamOS.

**Bring your own files.** This project contains no game code, graphics, sound or data. You need your own copy of the arcade romset (MAME set `offroad`, rev 4; rev 3 and the Track-Pak sets are recognised too). The game is rebuilt from your files on your machine.

This project is not affiliated with or endorsed by the game's rights holders.

## How to play

1. You need the arcade romset `offroad.zip` (MAME set `offroad`, rev 4), as MAME keeps it. `offroad3.zip`, `offroadt.zip` and `offroadt2p.zip` work as well; keep `offroad.zip` next to a split clone.
2. In RecompLauncher, install Offroad Recomp and pick your `offroad.zip` when Easy Setup asks.
3. Or download a release yourself and run `offroad-recomp --game path/to/offroad.zip`, or drop `offroad.zip` onto the window.
4. For the SNES version as well, add your own dump of *Super Off Road* (USA): pick it as the add-on in RecompLauncher, pass `--snes path/to/dump.sfc`, or drop it onto the window. The NES version works the same way from your own dump of *Ivan "Ironman" Stewart's Super Off Road* (USA), with `--nes path/to/dump.nes`. The Version line in the pause menu and the launch screen's menu switch between them. On Linux, take the `.AppImage` (make it executable and run it) or the `.tar.gz`; both are the same build and need glibc 2.31 or later (SteamOS, Ubuntu 20.04, Debian 11, Fedora 32 and newer).

## Status

**Status: Phase 11 done, with a few checks of it and the phases before it still open (release 0.7.0; the last parts of phase 11 come with the next release).** The game runs from your romset: both main-board Z80s, video, EEPROM, battery RAM, controls and the 80186 sound board. The Z80 code is recompiled to C and compiled on your PC when the game starts, and a scripted two-minute race runs identically recompiled and interpreted. A pause menu holds save states, options and exit, and a main menu plays the game's title and demo in a TV beside its choices. Rewind and run-ahead work; phase 3 waits only on a hands-on playtest. Phase 4 reads the game's RAM for events: rumble on nitro, jump landings, wall hits, bumps, laps and wins, rich presence, and Recomp Achievements through RecompLauncher's library, with the list drafted in [docs/achievements.md](docs/achievements.md) for review. Rev 3 and the Track-Pak sets are recognised, with a Game Version choice in Options; they still need a test with those romsets. Phase 5 added a CRT look, colour controls with gamma and colour-blind filters, a sharp pixel filter, a frame limit, sound options with music and effects volumes, a player assignment page and pausing in the background; [docs/steam-deck.md](docs/steam-deck.md) covers the Steam Deck and Steam Machine. Phase 6 packages it for RecompLauncher: Linux builds come from the Steam Runtime SDK, run on glibc 2.31 and later, and ship as an AppImage and a tarball; the achievement list waits on RecompLauncher's review. Phase 7 added the SNES version as a second base game: its cartridge loads, the game runs on a new 65816 core, its picture is drawn from title to race, its music and effects come from new SPC700 and sound-chip cores, and it plays in the window beside the arcade version with save states, rewind and run-ahead. Its 65816 code is recompiled like the Z80s', matching the interpreter cycle for cycle, and its RAM map gives it rumble, rich presence and its own draft achievements ([docs/snes-ram-map.md](docs/snes-ram-map.md)). Phase 8 added HD tile packs, online play, mods, slang shaders and RetroAchievements, each optional. Phase 9 let birth years run from 2000 and added a Time Trial to both versions. Phase 10 took the arcade version's online play to three. Phase 11 added the NES version: it plays in the window with sound, save states, rewind and online play, for up to four players, on new 6502, picture and sound cores, with its 6502 code recompiled like the others' and a RAM map for rumble, rich presence, Time Trial and its own draft achievements ([docs/nes-ram-map.md](docs/nes-ram-map.md)). See [docs/features.tsv](docs/features.tsv) for every feature's status, [CHANGELOG.md](CHANGELOG.md) for changes and [docs/phase0-research.md](docs/phase0-research.md) for the hardware reference and roadmap. Project page: https://deten.github.io/offroad-recomp/

## Running

```
offroad-recomp --game path/to/offroad.zip
```

Or drop `offroad.zip` onto the window. The romset path is remembered.

```
offroad-recomp --game path/to/offroad.zip --snes path/to/dump.sfc [--edition snes]
offroad-recomp --game path/to/offroad.zip --nes path/to/dump.nes [--edition nes]
```

The SNES version needs your own dump of *Super Off Road* (USA): `.sfc`, `.smc` or a zip holding one. The arcade version starts unless `--edition snes` is given. Settings are shared and each version keeps its own saves. On the SNES the coin key is Start and Select (start, then join), gas is B, nitro is Y, and the arrows are the D-pad.

The NES version needs your own dump of *Ivan "Ironman" Stewart's Super Off Road* (USA): `.nes` or a zip holding one. There the coin key is Start, gas (and picking in menus) is A, nitro is B, and the arrows are the D-pad.

**First time?** Press **5** to insert a coin. Pick your initials, birthdate and country with the arrow keys and Space (or choose SKIP), then race: Left/Right steer, Up is gas, Space is nitro. A bar at the edge of the screen shows the keys for wherever you are, and **How to Play** on the launch screen or in the pause menu lists them all.

| Key / button | Action |
|---|---|
| F1 / L1 (left shoulder) | Switch between Original View and Enhanced |
| F2 | Stats overlay |
| Esc / Start (Menu) | Pause menu: resume, save and load states (four slots), options (Display, Sound, Controls, Players, Gameplay), exit |
| Arrows or D-pad, Enter or A, Backspace or B | Move, choose and go back in menus (the mouse works too) |
| R / left trigger (hold) | Rewind, up to about 18 seconds |
| F3 | Controller test (gyro, trackpads, Steam Input detection) |
| F4 / R1 | Steering mode: stick, gyro, trackpad |
| F5 / F6 / F7 | Scaling, scanlines, frame blending (Enhanced view) |
| F8 | Vsync |
| F9 | Game speed: 100% / 60 Hz-locked / 50% |
| F10 | Volume: 25 / 50 / 75 / 100% / mute |
| F11, Alt+Enter | Fullscreen |
| Left / Right, Up or Z, Space or X | Steer, gas, nitro (player 1; the others use controllers) |
| 5 / 6 / 7 / 8 | Coin for players 1-4 (Start on the consoles; a fourth player only on the NES version) |
| 9 | Service (test mode) |

The game starts on its main menu: **Play**, **Time Trial**, **Online Play**, **How to Play**, **Options**, **Mods**, the other versions and **Exit**, with the game's own title page and demo playing in a TV beside them. Click one, or move with Up/Down (arrows or D-pad) and press Enter or A; Play is already picked, so Enter or A starts a game. Left alone for a minute, the demo fills the screen until a button is pressed. Time Trial races you alone in a stock truck on the track you pick, keeps your five best times on each track, and sends the ghost of your best run round with you. Every F-key setting is also in Options. Gas, nitro, coin, rewind and steering keys, and the controller's gas, nitro, coin, rewind and view buttons, can be changed in Options > Controls. Save states are kept in the `states` folder of your data folder. HD tile packs, which redraw the game's tiles at a higher resolution, go in its `hd-packs` folder; [docs/hd-packs.md](docs/hd-packs.md) says how to use and make them. Options > Online Play races friends on other computers (up to three players on the arcade version, four on the NES and two on the SNES), over the internet or a home network; [docs/online-play.md](docs/online-play.md) explains hosting and joining. Mods, IPS or BPS patches applied to the game's own copy of your files, go in the `mods` folder and are switched on in Options > Mods; [docs/mods.md](docs/mods.md) covers using and making them. Slang shader presets, RetroArch's format, go in the `shaders` folder and are chosen in Options > Display; [docs/shaders.md](docs/shaders.md) says what they need. The SNES version can also earn RetroAchievements, in casual mode, with your own account, from Options > RetroAchievements; see [docs/retroachievements.md](docs/retroachievements.md).

Game speed is independent of your display: the game always runs at the arcade's 65.956 Hz whether your screen is 60 Hz, 144 Hz or variable refresh.

High scores and operator settings (EEPROM and battery RAM), settings and logs live in `recompdata/` next to the executable, in the folder given with `--data`, or in `RECOMPLAUNCHER_DATA` when RecompLauncher starts the game. Logs are in its `logs/` folder, with the last five runs kept.

## Building

Requires CMake 3.28+, Ninja and a C++20 compiler (MSVC 2022, GCC 12+ or Clang 15+). SDL3 and miniz are fetched automatically.

```
cmake --preset windows-release   # or linux-release
cmake --build --preset windows-release
ctest --preset windows-debug     # after a debug build
```

On Linux, install SDL3's build dependencies first (see `.github/workflows/build.yml`).

## License

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for bundled libraries.
