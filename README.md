# Offroad Recomp

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

**Super Off-Road, reborn on Windows, Linux and SteamOS. Bring the arcade, SNES or NES version you own: any one gets you racing.**

![The main menu, with the arcade, SNES and NES versions loaded and the game playing beside it](site/screens/menu.png)

## Bring your game

**The port knows nine versions of the game, across the arcade, the SNES and the NES. Eight are tested from real copies, start to finish line**, each with Time Trial and ghosts, online play, rewind, recompiled code and achievements. The ninth is built in and waiting for a copy. (The [HD art](#then-and-now) is for arcade revisions 4 and 3 and the SNES and NES cartridges, and the shared leaderboards for revision 4 and the USA cartridges.)

You don't need a particular version, or all of them. Start with whichever you own and add others later: each one turns up in the main menu, keeps its own saves and shares your settings.

| | Versions | Your file | Players |
|---|---|---|---|
| **Arcade** | Revision 4 ✅, revision 3 ✅, Track-Pak ✅ (eight tracks of its own), Track-Pak 2 players | `offroad.zip`, `offroad3.zip`, `offroadt.zip` or `offroadt2p.zip`, as MAME keeps them | 3 |
| **SNES** | USA ✅, Europe ✅, Japan ✅ | `.sfc`, `.smc` or a zip of one | 2 |
| **NES** | USA ✅, Europe ✅ | `.nes` or a zip of one | 4 |

✅ has been through the port's own checks from start to finish line. The two-player Track-Pak is built in, but nobody has brought a real copy yet. **Own one? You may be the first to race it here:** [say how it went](https://github.com/deten/offroad-recomp/issues).

- **Any name, zipped or not.** The port looks inside the file to see which version it is. Got several? Give it the whole folder, then change between them under Options, **Gameplay**.
- **One port, not nine.** The port finds the parts of the game it needs by the fingerprints of their code. Rumble, Time Trial, achievements and the rest work on a European or Japanese cartridge as they do on the American one, and on revision 3 and the Track-Pak as on revision 4. In a copy it doesn't know, those switch off and the game still plays.
- **At its own speed.** European cartridges run at 50 frames a second, as on a European console, whatever your screen does.

**This project contains no game code, graphics, sound or data**, and doesn't supply games or link to them. The optional HD art is newly made and [downloads separately](#then-and-now). Yours is rebuilt from your own copy, on your own computer. It is not affiliated with or endorsed by the game's rights holders. The sequel *Super Off Road: The Baja* and versions for other systems aren't supported.

## Feature chart

Every version the port knows, and what works in it. The last rows are the roadmap.

| | Arcade<br>Rev 4 | Arcade<br>Rev 3 | Arcade<br>Track-Pak | Arcade<br>Track-Pak 2P | SNES<br>USA | SNES<br>Europe | SNES<br>Japan | NES<br>USA | NES<br>Europe |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Races from start to finish line | ✅ | ✅ | ✅ | 🧪 | ✅ | ✅ | ✅ | ✅ | ✅ |
| Players | 3 | 3 | 3 | 2 | 2 | 2 | 2 | 4 | 4 |
| Tracks | 8 | 8 | 8 | 8 | 16 | 16 | 16 | 8 | 8 |
| Recompiled code | ✅ | ✅ | ✅ | 🧪 | ✅ | ✅ | ✅ | ✅ | ✅ |
| Save states, rewind and run-ahead | ✅ | ✅ | ✅ | 🧪 | ✅ | ✅ | ✅ | ✅ | ✅ |
| Online play | ✅ | ✅ | ✅ | 🧪 | ✅ | ✅ | ✅ | ✅ | ✅ |
| Time Trial, ghosts and best times | ✅ | ✅ | ✅ | – | ✅ | ✅ | ✅ | ✅ | ✅ |
| Rumble | ✅ | ✅ | ✅ | – | ✅ | ✅ | ✅ | ✅ | ✅ |
| Recomp Achievements | ✅ | ✅ | ✅ | – | ✅ | ✅ | ✅ | ✅ | ✅ |
| Shared leaderboards | ✅ | – | – | – | ✅ | – | – | ✅ | – |
| RetroAchievements | – | – | – | – | ✅ | 🧪 | 🧪 | – | – |
| Music and effects volumes | ✅ | ✅ | ✅ | – | ✅ | ✅ | ✅ | ✅ | ✅ |
| CRT look, filters and shaders | ✅ | ✅ | ✅ | 🧪 | ✅ | ✅ | ✅ | ✅ | ✅ |
| HD tile packs and mods | ✅ | ✅ | ✅ | 🧪 | ✅ | ✅ | ✅ | ✅ | ✅ |
| HD tracks with 3D trucks | ✅ | ✅ | ✅ | – | ✅ | ✅ | ✅ | ✅ | ✅ |
| Track builder: draw your own track, widescreen too | ✅ | – | – | – | – | – | – | – | – |
| **The road ahead** |  |  |  |  |  |  |  |  |  |
| Your own tracks in HD | ✅ | – | – | – | – | – | – | – | – |
| Your own tracks in full races and online | 🚧 | – | – | – | – | – | – | – | – |
| Custom tracks bigger than the screen | 🚧 | – | – | – | – | – | – | – | – |
| A test with a real two-player Track-Pak | – | – | – | 🚧 | – | – | – | – | – |
| **???** | ❓ | ❓ | ❓ | ❓ | ❓ | ❓ | ❓ | ❓ | ❓ |

✅ works, tested with a real copy · 🧪 built in, not tested yet · 🚧 in the works · – not in this version

- **Leaderboards** are for arcade revision 4 and the USA cartridges, because the others race at another pace. Every version keeps its own best times.
- **RetroAchievements** has a set for the SNES game.
- **Rumble** on the SNES is for laps, nitros and wins; the arcade and the NES add walls and bumps, and the arcade jumps.

## What the port adds

- **Chase your own ghost.** Time Trial puts you alone on any track, with your best run driving beside you and your five best times kept.
- **Build your own tracks.** Draw a road with the mouse or a controller, put jumps, water and rocks on it, and drive it a second later. A track can fill a widescreen display. It is for arcade revision 4; [docs/track-builder.md](docs/track-builder.md) has the guide.
- **Race friends online.** Two on the SNES, three on the arcade, four on the NES, with rollback. Friends can join mid-race.
- **Rewind** the last 18 seconds, and four save slots.
- **Then and now on one button.** Flip between the original picture and the enhanced one: CRT look, scanlines, slang shaders, sharp pixels.
- **Rumble** for nitros, laps and wins, plus jumps, walls and bumps on the arcade and NES.
- **Your buttons on screen.** Menus and hints show your own controller's buttons, Xbox, PlayStation, Switch or Steam Deck, and key caps when you pick up the keyboard.
- **Play it in HD.** The arcade, SNES and NES versions can fetch their HD art from their own menu: every track of each, the SNES's sixteen too, with 3D trucks. See [below](#then-and-now).
- **Make it yours.** Mods and HD tile packs for all three versions, rebindable controls, colour-blind filters, separate music and effects volumes.
- **Bring a steering wheel.** Wheels, pedals and force feedback on every version. MOZA bases such as the R12, and the CRP2 pedals, are recognised by name; [docs/wheels.md](docs/wheels.md) has the guide.
- **Couch first.** Every menu works from a controller, full screen, including gyro and trackpad steering.

<img src="site/screens/controls.png" width="100%" alt="The same menu hints on a keyboard and on Xbox, PlayStation, Switch and Steam Deck controllers">

<img src="site/screens/race.png" width="32%" alt="A race on the arcade version"> <img src="site/screens/snes.png" width="32%" alt="A race on the SNES version"> <img src="site/screens/nes.png" width="32%" alt="A race on the NES version">

![The track builder: a widescreen track with dots to drag, and the pieces to put on it](site/screens/track-builder.png)

### Then and now

![A race on Wipeout: the left half is the 1989 picture, the right half the same track in HD](site/screens/hd.png)

The same race in the same game, one button apart. A pack can replace an arcade, SNES or NES track with a single picture of any size, and the port drives 3D trucks over it from the positions and angles in the original's own physics. Nothing about how it plays changes.

**Getting it.** The arcade, SNES and NES versions offer the HD art the first time you press Play; later it is under Options, **HD Art**. It is a separate download of about 980 MB from this project's GitHub releases, and you can play while it comes. Stop it whenever you like and it carries on from there. It stays through updates of the port, and when a new version of the port has newer art, only the changed parts download. **Remove** deletes it again.

The HD art is newly made: no graphics are copied from the game, but it follows the shapes of the original's tracks. The title, the Speed Shop, the winners and the scores stay as they were, and so do the SNES and NES versions' lap boards. It is for arcade revisions 4 and 3, whose tracks are the same, for the arcade Track-Pak, whose eight are the SNES version's other eight, for the USA, European and Japanese SNES cartridges and for the USA and European NES cartridges, which share theirs. The Track-Pak's dune buggy stays as the game draws it. The format is open: [docs/hd-packs.md](docs/hd-packs.md) says how to make your own.

## How to play

1. In [RecompLauncher](https://recomplauncher.com), install Offroad Recomp and pick your game when Easy Setup asks.
2. Or download a [release](https://github.com/deten/offroad-recomp/releases), start it and drop your game onto the window. On Linux, take the `.AppImage` (make it executable and run it) or the `.tar.gz`; both are the same build and need glibc 2.31 or later (SteamOS, Ubuntu 20.04, Debian 11, Fedora 32 and newer).
3. To add another version, choose **Add** on the main menu, or drop its file onto the window.

Arcade sets that are split need `offroad.zip` beside them.

## Status

**Status: Phase 13 in progress: a track builder. Drawing tracks, test drives and Time Trial on them work in the arcade version, in HD too; full races and online play on them come next.** The game runs from your own copy: both main-board Z80s, video, EEPROM, battery RAM, controls and the 80186 sound board. The Z80 code is recompiled to C and compiled on your PC when the game starts, and a scripted two-minute race runs identically recompiled and interpreted. A pause menu holds save states, options and exit, and a main menu plays the game's title and demo in a TV beside its choices. Rewind and run-ahead work; phase 3 waits only on a hands-on playtest. Phase 4 reads the game's RAM for events: rumble on nitro, jump landings, wall hits, bumps, laps and wins, rich presence, and Recomp Achievements through RecompLauncher's library, with the list drafted in [docs/achievements.md](docs/achievements.md) for review. Rev 3 and the Track-Pak have their own RAM maps, with an Arcade Revision choice in Options. Phase 5 added a CRT look, colour controls with gamma and colour-blind filters, a sharp pixel filter, a frame limit, sound options with music and effects volumes, a player assignment page and pausing in the background; [docs/steam-deck.md](docs/steam-deck.md) covers the Steam Deck and Steam Machine. Phase 6 packages it for RecompLauncher: Linux builds come from the Steam Runtime SDK, run on glibc 2.31 and later, and ship as an AppImage and a tarball; the achievement list waits on RecompLauncher's review. Phase 7 added the SNES version as a second base game: its cartridge loads, the game runs on a new 65816 core, its picture is drawn from title to race, its music and effects come from new SPC700 and sound-chip cores, and it plays in the window beside the arcade version with save states, rewind and run-ahead. Its 65816 code is recompiled like the Z80s', matching the interpreter cycle for cycle, and its RAM map gives it rumble, rich presence and its own draft achievements ([docs/snes-ram-map.md](docs/snes-ram-map.md)). Phase 8 added HD tile packs, online play, mods, slang shaders and RetroAchievements, each optional. Phase 9 let birth years run from 2000 and added a Time Trial to both versions. Phase 10 took the arcade version's online play to three. Phase 11 added the NES version: it plays in the window with sound, save states, rewind and online play, for up to four players, on new 6502, picture and sound cores, with its 6502 code recompiled like the others' and a RAM map for rumble, rich presence, Time Trial and its own draft achievements ([docs/nes-ram-map.md](docs/nes-ram-map.md)). Phase 12 takes in the cartridges of other regions, with 50 Hz models of both consoles, and starts from any one version. Phase 13 adds the track builder for arcade revision 4 ([docs/track-builder.md](docs/track-builder.md)): the port makes the ground, walls, lap zones and the computer trucks' line from a drawn road, and the game's own code races it; with the HD art on, the port paints the track in HD as it loads. See [docs/features.tsv](docs/features.tsv) for every feature's status, [CHANGELOG.md](CHANGELOG.md) for changes and [docs/phase0-research.md](docs/phase0-research.md) for the hardware reference and roadmap. Project page: https://deten.github.io/offroad-recomp/

## Running

```
offroad-recomp --game path/to/your-game
```

`--game` takes any version, or a folder with several in it. To name them one by one:

```
offroad-recomp --arcade offroad.zip --snes game.sfc --nes game.nes [--edition arcade|snes|nes]
```

Everything you load is remembered. With more than one, the arcade version starts unless `--edition` says otherwise. `--verify` checks your files, writes what it found to `romset-report.txt` in the data folder and exits; the report holds no game data, only the names of your files and their folder, so you can attach it to an issue.

On the SNES the coin key is Start and Select (start, then join), gas is B, nitro is Y, and the arrows are the D-pad. On the NES the coin key is Start, gas (and picking in menus) is A, nitro is B, and the arrows are the D-pad. In a race on either, Up is gas as on the arcade, with Z still there too.

**First time?** Press **5** to insert a coin. Pick your initials, birthdate and country with the arrow keys and Space (or choose SKIP), then race: Left/Right steer, Up is gas, Space is nitro. A bar at the edge of the screen shows the keys for wherever you are, and **How to Play** on the launch screen or in the pause menu lists them all.

| Key / button | Action |
|---|---|
| F1 / L1 (left shoulder) | Switch between Original View and Enhanced |
| F2 | Stats overlay |
| Esc / Start (Menu) | Pause menu: resume, save and load states (four slots), options (Display, Sound, Controls, Players, Gameplay), exit |
| Arrows or D-pad, Enter or A, Backspace or B | Move, choose and go back in menus (the mouse works too) |
| R / left trigger (hold) | Rewind, up to about 18 seconds |
| F3 | Controller test (gyro, trackpads, wheels and pedals, Steam Input detection) |
| F4 / R1 | Steering mode: stick, gyro, trackpad |
| F5 / F6 / F7 | Scaling, scanlines, frame blending (Enhanced view) |
| F8 | Vsync |
| F9 | Game speed: 100% / 60 Hz-locked / 50% |
| F10 | Volume: 25 / 50 / 75 / 100% / mute |
| F11, Alt+Enter | Fullscreen |
| Left / Right, Up or Z, Space or X | Steer, gas, nitro (player 1; the others use controllers) |
| 5 / 6 / 7 / 8 | Coin for players 1-4 (Start on the consoles; a fourth player only on the NES version) |
| 9 | Service (test mode) |

The game starts on its main menu: **Play**, **Time Trial**, **Track Builder** (arcade revision 4), **Online Play**, **How to Play**, **Options**, **Mods**, the other versions and **Exit**, with the game's own title page and demo playing in a TV beside them. Click one, or move with Up/Down (arrows or D-pad) and press Enter or A; Play is already picked, so Enter or A starts a game. Left alone for a minute, the demo fills the screen until a button is pressed. Time Trial races you alone in a stock truck on the track you pick, keeps your five best times on each track, and sends the ghost of your best run round with you. Tracks you make in the Track Builder are raced there too; [docs/track-builder.md](docs/track-builder.md) covers making and sharing them. Every F-key setting is also in Options. Gas, nitro, coin, rewind and steering keys, and the controller's gas, nitro, coin, rewind and view buttons, can be changed in Options > Controls. Save states are kept in the `states` folder of your data folder. HD tile packs, which redraw the game's tiles at a higher resolution, go in its `hd-packs` folder; [docs/hd-packs.md](docs/hd-packs.md) says how to use and make them. Options > Online Play races friends on other computers (up to three players on the arcade version, four on the NES and two on the SNES), over the internet or a home network; [docs/online-play.md](docs/online-play.md) explains hosting and joining. Mods, IPS or BPS patches applied to the game's own copy of your files, go in the `mods` folder and are switched on in Options > Mods; [docs/mods.md](docs/mods.md) covers using and making them. Slang shader presets, RetroArch's format, go in the `shaders` folder and are chosen in Options > Display; [docs/shaders.md](docs/shaders.md) says what they need. The SNES version can also earn RetroAchievements, in casual mode, with your own account, from Options > RetroAchievements; see [docs/retroachievements.md](docs/retroachievements.md).

Game speed is independent of your display: the arcade version always runs at its own 65.956 Hz, and the consoles at their 60.1 or 50, whether your screen is 60 Hz, 144 Hz or variable refresh.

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
