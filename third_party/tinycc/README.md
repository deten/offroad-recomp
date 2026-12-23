# TinyCC

The library part of [TinyCC](https://repo.or.cz/tinycc.git) (libtcc), used to compile
recompiled game code on the player's machine. Licensed under the GNU LGPL 2.1 (`COPYING`).

- Source: `https://repo.or.cz/tinycc.git`, branch `mob`, commit
  `04a35765b338235fc2eeb0ff55c81f0a2226acb5` (version in `VERSION`).
- Kept: the compiler sources for the x86-64, i386, ARM, ARM64 and RISC-V targets, the
  ELF, PE and Mach-O linkers, `include/`, and `conftest.c` (used at build time to turn
  `include/tccdefs.h` into C strings).
- Left out: the `tcc` command-line driver, tests, examples, documentation, the Windows
  runtime library and headers, and the C67 and IL targets.
- Files are unmodified. `CMakeLists.txt`, `run_in_pages.h`, `prebuilt/tccdefs_.h` (made from
  `include/tccdefs.h`) and this file were added for this project.

It is built as a separate shared library (`libtcc.dll` / `libtcc.so`) next to the game.
Replacing it with another build of the same version is supported; if it is missing, the
game runs on its interpreter instead.
