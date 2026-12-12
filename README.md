# Offroad Recomp

An unofficial native PC runtime for the 1989 Leland arcade game *Ironman Ivan Stewart's Super Off-Road*, for Windows, Linux and Steam Machine / SteamOS.

**Bring your own files.** This project contains no game code, graphics, sound or data. You need your own copy of the arcade romset (MAME set `offroad`, rev 4). The game is rebuilt from your files on your machine.

This project is not affiliated with or endorsed by the game's rights holders.

## Status

Phase 1: foundation. The runtime verifies your romset and runs a test machine that exercises the clock, display, controller and settings systems. The real game does not run yet. See [docs/phase0-research.md](docs/phase0-research.md) for the hardware reference and roadmap.

## Running

```
offroad-recomp --romset path/to/offroad.zip
```

Or drop `offroad.zip` onto the window. The romset path is remembered.

| Key / button | Action |
|---|---|
| F1 / L1 (left shoulder) | Switch between Original View and Enhanced |
| F2 | Stats overlay |
| F3 / Start | Controller test (gyro, trackpads, Steam Input detection) |
| F4 / R1 | Steering mode: stick, gyro, trackpad |
| F5 / F6 / F7 | Scaling, scanlines, frame blending (Enhanced view) |
| F8 | Vsync |
| F9 | Game speed: 100% / 60 Hz-locked / 50% |
| F11, Alt+Enter | Fullscreen |
| Arrows, Up, Space | Steer, gas, nitro (player 1) |
| 5 / 6 / 7 | Coin for players 1-3 |

Game speed is independent of your display: the game always runs at the arcade's 65.956 Hz whether your screen is 60 Hz, 144 Hz or variable refresh.

Settings, saves and logs live in `recompdata/` next to the executable, or in the folder given with `--data`.

## Building

Requires CMake 3.24+, Ninja and a C++20 compiler (MSVC 2022, GCC 12+ or Clang 15+). SDL3 and miniz are fetched automatically.

```
cmake --preset windows-release   # or linux-release
cmake --build --preset windows-release
ctest --preset windows-debug     # after a debug build
```

On Linux, install SDL3's build dependencies first (see `.github/workflows/build.yml`).

## License

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for bundled libraries.
