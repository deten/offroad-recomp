# Third-party notices

## SDL 3
zlib License. Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>.
https://github.com/libsdl-org/SDL

The Android app includes SDL's Java classes, unmodified, in `android/app/src/main/java/org/libsdl`.

## miniz
MIT License. Copyright 2013-2014 RAD Game Tools and Valve Software; Copyright 2010-2014 Rich Geldreich and Tenacious Software LLC.
https://github.com/richgel999/miniz

```
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## librashader
Mozilla Public License 2.0 (`LICENSE-librashader.txt`). Copyright 2022 chyyran and the librashader contributors.
https://github.com/SnowflakePowered/librashader

Draws slang shader presets. Windows packages carry the project's own unmodified 0.12.0 build,
`librashader.dll`; `README-librashader.txt` says where its source is. On Linux the game uses
the system's copy when there is one. Its C header, under the MIT License, is in this
repository under `third_party/librashader/include`.

## TinyCC
GNU Lesser General Public License 2.1 (`LICENSE-TinyCC.txt`). Copyright (C) 2001-2004 Fabrice Bellard and the TinyCC contributors.
https://repo.or.cz/tinycc.git

Shipped as a separate library (`libtcc.dll` on Windows, `libtcc.so` on Linux) that the
game loads at start-up to compile recompiled game code on your machine. Its complete
source, the exact upstream commit and the build file are in this project's repository
under `third_party/tinycc`. You may replace the library with your own build of it; if it
is missing, the game uses its interpreter instead.

## Recomp Achievements (rl-achievements 1.2.0)
Recomp Achievements License 1.0 (`LICENSE-RecompAchievements.txt`). Copyright (c) 2026 Ripalda.
https://github.com/elripalda/RecompAchievements

Built into the game to send achievement events, leaderboard entries and rich presence to
RecompLauncher. Started any other way, it does nothing. Its source (tag v1.2.0, commit
89f4c47bbf52bdb0e786273b970b51e8d3a5c075) is under `third_party/rl-achievements`.

It includes:

- **rcheevos**: MIT License (`LICENSE-rcheevos.txt`). Copyright (c) 2018 RetroAchievements.org.
  https://github.com/RetroAchievements/rcheevos
- **cJSON**: MIT License (`LICENSE-cJSON.txt`). Copyright (c) 2009-2017 Dave Gamble and cJSON contributors.
  https://github.com/DaveGamble/cJSON

## MAME
Parts of this program are adapted from MAME (https://github.com/mamedev/mame), BSD-3-Clause:

- Leland driver, sound board and video (`src/machine/leland/`): copyright Aaron Giles, Paul Leaman
- 80186 CPU (`src/cpu/i186/`): copyright Carl
- 8254 timer (`src/machine/leland/pit8254.*`): copyright Wilbert Pol, Nathan Woods
- 93C46 EEPROM (`src/machine/leland/eeprom_93c46.*`): copyright Aaron Giles
- AY-3-8910 port logic (`src/machine/leland/ay8910.*`): copyright Couriersud
- DAC output levels (`src/machine/leland/leland_sound.cpp`): copyright smf

```
Redistribution and use in source and binary forms, with or without modification, are
permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this list of
   conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice, this list
   of conditions and the following disclaimer in the documentation and/or other
   materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its contributors may be
   used to endorse or promote products derived from this software without specific
   prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT
OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```
