# Changelog

Notable changes, newest first.

## [Unreleased]

- Project page at deten.github.io/offroad-recomp
- RecompLauncher support: Easy Setup for your romset, a settings page, saves and logs
- `--game` names the romset; logs move to a `logs` folder that keeps the last five runs
- The two Z80 CPUs now run in exact instruction order, and faster than before

## [0.1.0-beta.1] - 2026-12-12

- First test release, for Windows and Linux
- Sound board: 80186 CPU, timers, DACs and the AY-8910; the game runs at full speed with sound
- Frame-by-frame comparison tools against MAME

## [0.0.0] - 2026-12-11

- Main board: the game boots to attract mode and plays the demo race
- Z80 core shared by the interpreter and the future recompiler
- Runtime: romset check, arcade-speed clock, Original View and Enhanced view
