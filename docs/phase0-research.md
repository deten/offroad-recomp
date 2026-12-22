# Super Off Road Recomp — Phase 0 Research

_Compiled 2026-12-11. Hardware facts come from MAME's `leland` driver (master branch, `src/mame/cinematronics/`), read as documentation. Status tags:_

- **[verified]** checked directly against the `offroad.zip` in this folder
- **[source]** read from MAME source code (verbatim)
- **[inferred]** derived from source facts; confirm before relying on it
- **[open]** not yet known; listed in §9

---

## 1. Summary

| Item | Finding |
|---|---|
| Romset | MAME `offroad`, *Ironman Ivan Stewart's Super Off-Road (rev 4)*, Leland 1989. All 24 files match. **[verified]** |
| Game CPUs | 2 × Z80 @ 6 MHz (master + slave) **[source]** |
| Sound CPU | Intel 80186 board ("LELAND_80186"), 8 MHz effective; plus an AY-3-8910 on the master **[source]** |
| Video | 320×240 visible, **65.96 Hz** (not 60), 1024-colour BGR233 palette, ROM tilemap + 4-bit VRAM bitmap overlay **[source]** |
| Steering | Relative **dial** (spinning encoder), not an absolute wheel. Pedals are analog. One "nitro" button per player. 3 players. **[source]** |
| Saves | 93C46 serial EEPROM (128 bytes; default image in the romset) + 16 KB battery RAM (bookkeeping and high scores) **[source]** |
| MAME license | Every Leland file is `BSD-3-Clause` (Aaron Giles, Paul Leaman). Code can be ported if the notice is kept. **[source]** |
| RecompLauncher | Lists ports from your GitHub releases. Needs a `recomplauncher.json` in each release, portable zip/AppImage, no installers. **[source: its docs]** |
| Steam Controller | SDL 3.4.x has a native HIDAPI driver with gyro + 2 touchpads. Under Steam Input, games see a plain Xbox pad. **[source / inferred]** |
| Recomp Achievements | RecompLauncher's own achievement system (C99 library `rl_achievements`, launcher-hosted lists, talks to the launcher over a pipe). This port will use an **event-based** list. RetroAchievements is optional and unlikely to apply. **[source]** |
| Enhancements | Every enhancement lives in a presentation layer on top of an always-produced original 320×240 frame and original audio mix. That is what makes an instant **Original View** toggle possible (§8–9). |

The two findings that most affect the design are the **65.96 Hz refresh** (§3.5) and **dial steering** (§3.7). Dial steering is good news: a trackpad swipe or gyro rotation maps naturally onto a relative encoder.

---

## 2. Romset verification [verified]

Every file's CRC32 and size matches MAME's `ROM_START( offroad )`. SHA-1 was also checked for the master ROMs, slave `u3`/`u4t` and the EEPROM image; all match. The runtime should embed this table and refuse unknown sets with a clear message.

| Region | File | Load offset | Size | CRC32 |
|---|---|---|---|---|
| master (0x40000) | 03-22121-04.u58t | 0x00000 | 64K | c5790988 |
| | 03-22122-03.u59t | 0x10000 | 64K | ae862fdc |
| | 03-22120-01.u57t | 0x20000 | 64K | e9f0f175 |
| | 03-22119-02.u56t | 0x30000 | 64K | 38642f22 |
| slave (0x80000) | 03-22100-02.u3 | 0x00000 | 8K | 08c96a4b |
| | 03-22108-02.u4t | 0x30000 | 64K | 0d72780a |
| | 03-22109-02.u5t | 0x40000 | 64K | 5429ce2c |
| | 03-22110-02.u6t | 0x50000 | 64K | f97bad5c |
| | 03-22111-01.u7t | 0x60000 | 64K | f79157a1 |
| | 03-22112-01.u8t | 0x70000 | 64K | 3eef38d3 |
| audiocpu (0x100000, 16-bit, odd/even byte pairs) | 03-22116-03.u25t | 0x40001 | 64K | 95bb31d3 |
| | 03-22113-03.u13t | 0x40000 | 64K | 71b28df6 |
| | 03-22117-03.u26t | 0x60001 | 64K | 703d81ce |
| | 03-22114-03.u14t | 0x60000 | 64K | f8b31bf8 |
| | 03-22118-03.u27t | 0xE0001 | 64K | 806ccf8b |
| | 03-22115-03.u15t | 0xE0000 | 64K | c8439a7a |
| bg_gfx (0x18000) | 03-22105-02.u93 | 0x00000 | 32K | 4426e367 |
| | 03-22106-02.u94 | 0x08000 | 32K | 687dc1fc |
| | 03-22107-02.u95 | 0x10000 | 32K | cee6ee5f |
| bg_prom (0x20000; U70/U91/U68/U89 empty) | 03-22104-01.u92 | 0x04000 | 16K | 03e0497d |
| | 03-22102-01.u69 | 0x08000 | 16K | c3f2e443 |
| | 03-22103-02.u90 | 0x14000 | 16K | 2266757a |
| | 03-22101-02.u67 | 0x18000 | 16K | ecab0527 |
| eeprom (0x80, 16-bit BE) | eeprom-offroad.bin | 0x0000 | 128 | 57955248 |

Notes:
- `init_offroad` calls `rotate_memory()` once on `master` and **twice** on `slave`. That reorders the 32 KB chunks above 0x10000 after loading. Bank offsets in §3.2 refer to the **rotated** layout. **[source; exact transform is open]**
- Related sets not supported at first: `offroad3` (rev 3), `offroadt` (Track-Pak), `offroadt2p` (Track-Pak, 2-player). These have different code, so they need separate analysis. Recompiling on the user's machine copes with that naturally.

---

## 3. Hardware reference

### 3.1 Machine composition [source]
MAME's machine config chain for this set is `lelandi → quarterb → redline → leland`, with the `redline_state` class and `init_offroad`.

| Part | Detail |
|---|---|
| Master Z80 | 12 MHz XTAL / 2 = 6 MHz |
| Slave Z80 | 6 MHz. Large slave map (`lelandi` override). |
| Sound | `LELAND_80186`: Siemens SAB80186, 16 MHz crystal. MAME passes 16 MHz to the core, while the PCB notes say it runs at 8 MHz via the internal /2 divider. **[inferred: MAME's core applies the /2; confirm]** |
| AY-3-8910 | 10 MHz / 6 ≈ 1.667 MHz, single output. Its port A output also drives the tilemap `gfxbank` (§3.5). |
| EEPROM | 93C46, 16-bit organisation (64 × 16) |
| NVRAM | "battery", zero-filled by default; 2 × 8 KB SRAM on the PCB |

### 3.2 Master Z80 memory map [source]
| Range | Contents |
|---|---|
| 0x0000–0x1FFF | Fixed ROM (master region offset 0) |
| 0x2000–0x9FFF | **Banked ROM** (32 KB window) |
| 0xA000–0xDFFF | Fixed ROM (region offset 0xA000), **or battery RAM** when bank index == 1 |
| 0xE000–0xEFFF | Main RAM (4 KB) |
| 0xF000–0xF3FF | Palette RAM (view enabled by /MCONT bit 1) |
| 0xF800–0xF801 | Video address latch (low/high) |

**Bank select:** master I/O port **0xF0** (`redline_master_alt_bankswitch_w`), bits 0–2. That handler also drives the 80186 control lines (§3.6).

| F0 & 7 | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|---|
| ROM offset | 0x02000 | 0x02000 + battery RAM on | 0x10000 | 0x18000 | 0x20000 | 0x28000 | 0x30000 | 0x38000 |

There are 7 distinct code pages in the banked window. Bank 1 = bank 0 plus battery RAM mapped at 0xA000.

### 3.3 Master Z80 I/O map [source]
`init_master_ports` is called twice, so most ports appear at two bases (MAME notes "yes, this is intentional").

| Port(s) | Read | Write |
|---|---|---|
| 0x00–0x1F, 0x40–0x5F | VRAM data ports (master side) | VRAM data ports |
| 0xC0–0xDF, 0x80–0x9F | Inputs (`leland_master_input_r`) | — |
| 0xC0–0xCF, 0x80–0x8F | — | Outputs (`leland_master_output_w`) |
| 0xF0 | — | Master bank + 80186 control |
| 0xF2 | 80186 response | Sound command low byte |
| 0xF4 | — | Sound command high byte |
| 0xF8 / 0xF9 / 0xFB | Wheel P3 / P1 / P2 | — |
| 0xFD | Analog result (pedal) | — |
| 0xFE | Analog status (always 0 = ready) | Analog channel select |
| 0xFF | Keycard serial | Keycard serial |

**Input bytes** (active-low unless noted):
| Port | Bits |
|---|---|
| IN0 @ 0xC0 | b4/b5/b6 = nitro P1/P2/P3. b0–b2 are read by the game but unknown. |
| IN1 @ 0xC1 | b0 = **slave halted** (read by the master), b1/b2/b3 = coin 3/2/1 |
| IN2 @ 0xD0 | unused |
| IN3 @ 0xD1 | b0 = EEPROM DO (active high), b1 = VBLANK, b3 = service |

**Output: /MCONT (base + 0x09, so 0xC9 / 0x89):**
| Bit | Function |
|---|---|
| 0 | Slave RESET (low = held in reset) |
| 1 | Palette RAM view select |
| 2 | Slave NMI (low = asserted) |
| 3 | Slave INT0 (low = asserted) |
| 4 / 5 / 6 | EEPROM DI / CLK / CS |

Other output offsets: +0x0A/+0x0B = AY-8910; +0x0C–0x0F = tilemap scroll X lo/hi, Y lo/hi. **[source for the generic handler; per-offset mapping for offroad is open]**

### 3.4 Slave Z80 [source]
| Range | Contents |
|---|---|
| 0x0000–0x1FFF | Fixed ROM (`u3`) |
| 0x4000–0xBFFF | Banked ROM (32 KB window) |
| 0xC000 (write) | Bank select: offset = 0x10000 + 0x8000 × (data & 0x0F) |
| 0xE000–0xEFFF | RAM (4 KB) |
| 0xF800–0xF801 | Video address latch |
| 0xF802 (read) | Raster (current scanline) |
| I/O 0x00–0x1F (mirrored ×4) | VRAM data ports (slave side) |

The slave has no interrupt source of its own; the master drives its RESET, NMI and INT0 through /MCONT. The slave polls the raster register. 0x2000–0x3FFF is unmapped.

### 3.5 Video [source]
- **Timing:** pixel clock 14.31818 MHz / 2; htotal 424, vtotal 256; visible **320 × 240**. That gives **65.96 Hz** (PCB measurement: 65.9459 Hz).
- **VRAM:** 128 KB (4 × 64K×4 DRAM). A row is 256 bytes = 512 nibble pixels, of which 320 are shown. Only the lower 64 KB is reachable through the ports in MAME (high "buffer" bit is stored but unused; MAME TODO). **[open: does the game use the upper half?]**
- **Access:** both CPUs write VRAM through an address latch (0xF800/1) and data ports with hi/lo latch modes, optional auto-increment, and (slave only) transparent writes where a zero nibble keeps the old pixel. MAME synchronises the CPUs on every master VRAM write, which signals that ordering matters.
- **CPU mailbox:** VRAM ≥ 0xF000 is used as master↔slave communication (MAME labels it "comm").
- **Background:** ROM tilemap of 8×8 tiles, 3 bitplanes (`bg_gfx`), tile map from `bg_prom`, 256×256 map with X/Y scroll. Tile bank comes from `gfxbank`, written through the AY-8910 port A output.
- **Compositing:** final pen = background pen (6 bits: 3 colour + 3 pixel) | VRAM foreground nibble << 6. That indexes a **1024-entry BGR-233 palette**. The foreground layer is not scrolled.

**Design decision: game speed is decoupled from display FPS.** The emulated machine runs on a fixed timestep at its real rate. Derived from the clocks: 7,159,090.5 Hz ÷ (424 × 256) ≈ **65.956 Hz**; the PCB measurement is 65.9459 Hz. The display runs at whatever the screen does (60, 120, 144 Hz or VRR), and the two never affect each other:

- **Simulation clock.** A real-time accumulator steps the whole machine (both Z80s, the 80186, video and sound) in whole emulated frames at 65.956 Hz. Input is polled just before each step. Game speed is therefore the same on every display, and a catch-up cap stops a stall from turning into a fast-forward burst.
- **Presentation.** Each display refresh shows the newest completed emulated frame, or a blend of the last two (an option). With VRR the display simply runs at the game's rate (or an exact multiple) and every frame appears exactly once.
- **Audio** is produced by the simulation, so its pitch and tempo are always correct. A tiny dynamic resampling adjustment (±0.5%) absorbs drift between the audio device clock and the real-time clock.
- **Game speed** is a separate setting: 100% (original) by default, with 60 Hz-locked and other speeds as options. Anything other than 100% counts as Casual for achievements (§7.4).

On a fixed 60 Hz screen without VRR, about 6 of every 66 game frames are never shown. That causes slight judder but no slowdown; frame blending or a 120 Hz+ / VRR display smooths it out.

### 3.6 Sound [source]
**80186 board (`LELAND_80186`):**
- Memory: 16 KB RAM at 0x00000 (mirrored), ROM 0x20000–0xFFFFF (the romset fills 0x40000–0x7FFFF and 0xE0000–0xFFFFF; the reset vector is at 0xFFFF0).
- Peripheral block (chip-select relocatable): status, sound command latch / response, **2 × 8254 PIT** (4 MHz clocks), 10-bit DAC.
- **6 × 8-bit DACs** with 8-bit volume each, plus **1 × 10-bit DAC** (AD7533). Fed by CPU writes and 80186 DMA, with DMA requests paced by the PIT outputs.
- Master link: command via 0xF2/0xF4, response via 0xF2, and control bits through port 0xF0 (bit 7 RESET, bit 5 INT0, bit 4 TEST, bit 3 INT1).

**AY-3-8910** on the master side drives `gfxbank` and the master DAC enables through port A. [verified by I/O trace] Super Off-Road leaves its tone channels muted (volumes 0, mixer register 0xFF) and writes port A = 3, which disables both scanline DACs, so all of the game's sound comes from the 80186 board.

**Boot handshake** [verified by I/O trace]: the master writes command 0xFFFF, pulses the 80186 reset through port 0xF0, waits for response 0xFF, sends command 0 and waits for response 0 (each wait is a 50000-iteration loop, retried 10 times). Without a working sound board the game keeps retrying, even during races, which costs most of the master CPU's time.

Output sample rate isn't fixed by the hardware; pick 48 kHz and resample.

### 3.7 Inputs [source]
| Control | Hardware model | Notes |
|---|---|---|
| Steering ×3 | `IPT_DIAL`: relative encoder | Read at 0xF9/0xFB/0xF8. Result: bit 7 = direction, low 5 bits = running counter. Each read moves at most 0x1F. |
| Gas ×3 | `IPT_PEDAL`: 0–255 analog | Select channel 0–2 via port 0xFE, read from 0xFD |
| Nitro ×3 | Button | IN0 b4/b5/b6. There are no start buttons; nitro is also used for menus and service mode. |
| Coins ×3, service | Buttons | Map coin to a "credit" button in the frontend |

### 3.8 Interrupts and timing [source]
- **Master INT0:** every 16 scanlines starting at line 8 (16 per frame), HOLD_LINE.
- **Master NMI:** raised on VBLANK when any coin input is active; acknowledged by reading /GIN2.
- **Slave:** interrupts only from the master via /MCONT. The master polls whether the slave has halted (IN1 b0).
- **80186:** internal timers and the PITs. The 8254 outputs pace DMA and DAC clocks.

### 3.9 Non-volatile storage [source]
- **EEPROM:** 93C46. The default contents are loaded from `eeprom-offroad.bin` in the romset. MAME's table marks offroad as `SERIAL_TYPE_ENCRYPT_XOR` (only relevant if we ever generate defaults). On first run, copy it to the data folder and never write back into the user's zip.
- **Battery RAM:** 16 KB, visible at master 0xA000–0xDFFF in bank 1. It holds bookkeeping and high scores, so save it to the data folder.

---

## 4. Implications for the recompiler

1. **Function identity = (CPU, bank, address).** Master has 7 banked pages plus fixed ROM; slave has up to 16 banks. A call into a banked window must dispatch on the current bank register.
2. **Two CPUs in lockstep.** They share VRAM, the mailbox and reset/NMI/IRQ lines, and the master polls the slave's HALT. Recompiled code must count cycles and yield to a scheduler at bounded intervals (e.g. per basic block, plus every I/O access) so ordering matches.
3. **Interpreter fallback is mandatory.** Computed jumps (`JP (HL)`), jump tables and bank-crossing calls will defeat static discovery in places. Unknown targets fall back to the interpreter and are logged so later analysis can include them.
4. **80186: interpret it.** It runs no gameplay logic, has little modding value, and its timing is DMA/PIT driven.
5. **Hardware to build by hand:** VRAM latch/port semantics including transparency, tilemap + palette compositor, EEPROM bit-banging, dial encoder, analog mux, AY-8910, 80186 peripherals (2 × 8254, DMA, DACs).
6. **Test oracle:** compare against MAME frame by frame (RAM, VRAM, palette, framebuffer hash) under recorded inputs. Run interpreter vs MAME first, then recompiled code vs interpreter.
7. **Nothing from the game ships.** Translation and compilation (embedded TinyCC) run on first launch from the user's verified romset. The output is cached in the launcher's `{data}` folder. A changed romset or runtime version invalidates the cache.

---

## 5. RecompLauncher requirements

Source: recomplauncher.com and github.com/elripalda/RecompLauncher (`docs/DEVELOPERS.md`). The launcher is GPL-3.0 and in beta (v0.95 Beta 1).

**Listing**
- Create a free developer account (each is approved by hand) and submit the GitHub repo at recomplauncher.com/submit.
- The catalogue reads `recomplauncher.json` **from the release assets**, not from the repo. A copy only in the repo is ignored.

**Release format**
- Portable only: no `.msi`, setup `.exe` or installers. Windows gets a `.zip`. Linux gets a `.tar.gz`/`.tar.zst` **and** an `.AppImage` of the same folder (the launcher unpacks AppImages and does not run them).
- Asset names like `OffroadRecomp-v0.1.0-Windows-x64.zip` and `OffroadRecomp-v0.1.0-Linux-x64.AppImage`. Files named `debug`, `symbols`, `pdb`, `source`, `.sha256` etc. are ignored.
- `recomplauncher.json` goes at the top level of the zip, next to the executable, and inside the AppImage root.
- Downloads are checked against GitHub's SHA-256. Updates unpack over the install folder; anything under `{data}` survives.

**Runtime rules**
- Write **only** to `{install}` and `{data}` (`{data}` = `{install}/recompdata`). That covers translation cache, EEPROM, battery RAM, config and logs.
- No admin rights, and no self-updater when the env var `RECOMPLAUNCHER=1` is set.
- The game file is declared as an `input`. The launcher's setup screen collects it, optionally checks it, and passes the path as `{input:<id>}`.

**Draft manifest** (based on the documented example; check every field against the schema at `https://recomplauncher.com/schema/recomplauncher.json` before shipping):
```json
{
  "$schema": "https://recomplauncher.com/schema/recomplauncher.json",
  "format": 1,
  "repo": "<github-user>/<repo>",
  "inputs": [
    {
      "id": "romset",
      "label": "Your Super Off-Road arcade romset (MAME 'offroad', rev 4) as offroad.zip",
      "formats": [{ "type": "file" }]
    }
  ],
  "start": {
    "program": ["offroad-recomp.exe", "offroad-recomp"],
    "args": ["--romset", "{input:romset}", "--data", "{data}"]
  }
}
```

**Open:** whether the `dumps` check can verify zip members by CRC/SHA-1 (it would give a Verified badge); the full schema; arcade scope (the catalogue already lists arcade recomps such as a CPS-2 project, so it appears to be allowed); whether Steam Deck/SteamOS is officially supported.

---

## 6. Steam Machine and Steam Controller

**Platform**
- The Steam Machine is an x86-64 PC running SteamOS (Linux). The Linux build is the Steam Machine build.
- Valve: Steam Machine dev kits aren't available, and the way to ensure compatibility is to target **Steam Deck compatibility**. A hardware-detection API is "being worked on".
- Deck/Machine guidance worth following:
  - Start fullscreen when the `SteamTenfoot` env var is set (Big Picture / Gaming Mode).
  - Text at least 24 px at 1080p.
  - Show the on-screen keyboard for any text entry.
  - The default controller config must reach every function.
  - Keep all functionality inside the game, not in a separate launcher.

**SDL3 support** (latest 3.4.22, 2026-12-01)
- `src/joystick/hidapi/SDL_hidapi_steam_triton.c` is a native driver named "Steam Controller". It handles wired, BLE and dongle connections and exposes **gyro + accelerometer**, **two touchpads with pressure**, capacitive sticks/grips, rumble and battery.
- Related changes: rumble fix for "the new Steam Controller" (3.4.10), `SDL_HINT_ENABLE_STEAM_SCREEN_KEYBOARD` for Steam Deck/Machine (3.4.12), `SDL_GAMEPAD_TYPE_STEAM` (3.4.18).
- **[inferred]** "Triton" is the 2026 controller. Confirm via the product IDs in `src/joystick/hidapi/steam/controller_constants.h`.

**Steam Input caveat**
- Valve's docs: when Steam is handling the controller, the game sees a **regular Xbox controller**, with no gyro or touchpad data.
- Users launching through RecompLauncher on a Steam Machine will probably add it as a non-Steam shortcut, so Steam Input will usually be on.

**Input design that copes with both cases**
1. **Baseline (always works):** left stick steers, right trigger is gas, A is nitro. Fully playable through Steam Input's virtual pad.
2. **Native mode (Steam Input disabled for the shortcut, or no Steam):** SDL reads gyro and trackpads directly. Gyro roll or a trackpad swipe drives the dial.
3. **Steam Input templates:** publish a recommended layout using Steam Input's gyro-to-joystick output, so gyro steering works even through the virtual pad.
4. Up to 4 controllers pair with a Steam Machine, which covers all 3 players.

**Must test on hardware:** SDL's native driver and Steam competing for the device, and whether disabling Steam Input per shortcut hands the raw HID device to SDL.

---

## 7. Recomp Achievements

Sources: github.com/elripalda/RecompAchievements (README, `docs/SPEC.md`, `docs/retroachievements.md`), recomplauncher.com/pc/achievements, and the RecompLauncher manifest schema. The library is alpha/open beta, and the docs disagree on which.

### 7.1 What it is
- RecompLauncher's **own** achievement system, delivered as a small C99 library (`<rl_achievements.h>`, prebuilt `include/` + `lib/` in its releases, or built with CMake). It is free for games; rcheevos and cJSON are bundled under MIT.
- **Achievement lists are hosted by RecompLauncher**, not shipped in the port. Once we claim the recomp in the developer hub we can write the list; the RecompLauncher team reviews every list before it goes live. Lists can be fixed without a port update.
- The port never talks to accounts or servers. The launcher handles sync, toasts and the Ranked checks.
- Recomp Achievements needs **no `recomplauncher.json` field**. The only manifest field, `"retroachievements": true`, is for the separate RetroAchievements route.

### 7.2 How the port talks to it
- The launcher sets `RL_SESSION` to a named pipe on Windows (`\\.\pipe\RecompLauncher-<session>`) or a socket path on Linux. Messages are one JSON object per line. When `RL_SESSION` is unset (launched outside RecompLauncher), every call is a no-op.
- The launcher draws the unlock toasts. When it sends "quiet", the port hides any popups of its own.
- Calls we'll use:

| Call | Our use |
|---|---|
| `rl_ach_set_info("offroad-recomp", version)` | At startup |
| `rl_ach_init(...)` | At startup. **[open: required arguments for an events-only list]** |
| `rl_ach_frame()` | Once per emulated frame (65.96/s) |
| `rl_ach_event("name")` | When our RAM watcher detects a game event |
| `rl_ach_lboard(id, value)` | Leaderboards, e.g. best race result per track |
| `rl_ach_presence("Race 3 – …")` | Rich presence: current track, race, players |
| `rl_ach_save_loaded()` | After loading a save state |
| `rl_ach_casual("reason")` | When cheats, rewind, save states or gameplay-altering options are used |

### 7.3 Event-based list
The library supports three list sources: `memory` (rules over console RAM), `native`, and `events`. `memory` lists need a console id, and arcade isn't on the supported list (n64, snes, gb, gba, psx, ps2, ps3, dc, xbox, x360). So this port uses an **`events`** list:

1. A **RAM watcher** in the runtime reads the master/slave Z80 RAM each frame. It can, because the runtime owns that memory. When a condition is met, it fires a named event such as `race_won`.
2. The list on RecompLauncher maps events to achievements (title, description, points 5/10/25/50).
3. The event names and RAM conditions live in our source code. The **RAM map is game research** done in phase 4: race state, positions, laps, money, upgrade levels, nitro count, track index, player count.

Candidate achievements, to confirm against what the RAM actually exposes:
- First race win.
- Win a race without using nitro.
- Max out one upgrade, then all upgrades.
- Finish every track.
- Win a 3-player race.
- Lap the field.
- Leaderboards: fastest race per track and longest win streak.

All achievement text must be original. Sets may not be copied from RetroAchievements or anywhere else.

### 7.4 Ranked vs Casual
An unlock is **Ranked** only when it happens live, in a launcher-seen session, on the player's own save, and not in a burst right after a save is loaded. Otherwise it's kept as **Casual**. We call `rl_ach_casual(...)` when any of these are on:
- save states, rewind or fast-forward;
- cheats (infinite nitro, max upgrades, etc.);
- gameplay-altering options: any game speed other than 100%, assists, CPU-opponent changes. Display FPS never matters, since game speed is independent of it.

Purely visual or audio enhancements (shaders, scaling, mixer) stay Ranked. The **Original View** toggle never affects achievement status.

### 7.5 RetroAchievements (optional, probably not)
- It works through the same library (build with `-DRL_ACH_RETROACHIEVEMENTS=ON`, manifest `"retroachievements": true`), **casual only**, and needs the player's RA account.
- It uses RA's existing set as-is. The game draws its own popups and must show "Powered by RetroAchievements (retroachievements.org)".
- The guide says RA fits console-memory recomps and arcade isn't on its list.
- **[open]** Check by hand whether retroachievements.org has a set for the arcade game. If it does, and its RAM addresses match our Z80 RAM layout (they should, since we keep the original memory map), it's worth a look later.

---

## 8. Enhancements and options

**Ground rule:** the simulation always produces the original 320×240 indexed frame and the original mixed audio. Every visual and audio enhancement is a separate presentation pass or alternate renderer of the same machine state. Enhancements therefore can't change gameplay or desync anything, and they can be switched off in one frame (§9). Gameplay-affecting features are kept in a separate "Gameplay" group and flag Casual (§7.4).

### 8.1 Graphics
| Option | Notes |
|---|---|
| Renderer | SDL3 GPU API (Vulkan / D3D12 / Metal under the hood) |
| Scaling | Integer, fit 4:3, stretch, custom. Pixel-aspect correction (320×240 is 4:3 with square pixels). Sharp-bilinear. |
| Shaders / filters | Built-in CRT (scanlines, shadow mask, curvature, bloom), LCD and smooth pixel-art upscalers (xBRZ / ScaleFX style). **Stretch:** RetroArch `.slangp` presets via librashader. **[open: librashader + SDL_GPU interop]** |
| Colour | Gamma / CRT colour profile, brightness and contrast, saturation, colour-blind filters |
| Frame pacing | Game speed is decoupled from display FPS (§3.5). The simulation always steps at 65.956 Hz and presentation follows the display. Options: VRR on/off, frame blending, vsync on/off, FPS cap. **Game speed** setting: 100% (default), 60 Hz-locked, custom; anything other than 100% is Casual. |
| Input-lag reduction | **Run-ahead** (deterministic save states make this practical), adjustable 0–2 frames |
| Borders | Solid colour, blurred-edge fill, or **user-supplied** bezel artwork. We ship no original artwork. |
| HD tile packs (stretch) | Replacement graphics for the ROM tilemap, keyed by tile hash and supplied by modders. The CPU-drawn VRAM layer stays as is. |
| HUD / UI | Resolution-independent menus, 24 px+ at 1080p (Steam guidance), UI scale setting |
| Widescreen | Not planned. The game is a single fixed screen, so "widescreen" is borders, not more track. |

### 8.2 Audio
| Option | Notes |
|---|---|
| Output | 48 kHz, high-quality sinc resampling, selectable output device, latency setting |
| Mixer | Master volume plus per-hardware-channel volume (6 × 8-bit DAC, 10-bit DAC, AY-8910). Done as Music and Effects sliders (§16.2): the channels are shared, so the split follows each note instead of each channel. |
| Sound character | "Original cabinet" (amp low-pass and speaker response) vs "Clean" (unfiltered DAC output) |
| Stereo | The original is mono. Offer optional pseudo-stereo widening. |
| Sync | Audio-driven vs video-driven timing, dynamic rate control so crackle-free sound coexists with VRR |

### 8.3 Controls
- Per-player controller assignment for up to 3 players (4 controllers pair with a Steam Machine).
- Full remapping; keyboard and mouse supported (mouse X can act as the dial).
- Steering modes: stick (rate), trackpad swipe (relative, closest to the real spinning wheel), gyro roll, mouse. Sensitivity, deadzone and curve settings, plus gyro calibration.
- Analog trigger gas with dead-zone and curve.
- Rumble on collisions, nitro and landings, driven by the RAM watcher. Haptics on the Steam Controller trackpads where SDL exposes them.

### 8.4 Gameplay and quality of life
- Coin button and an optional **free play** setting. Operator/service settings (difficulty and the rest kept in EEPROM) are reachable from our menu.
- High scores persisted through battery RAM in `{data}`.
- Save states, rewind and fast-forward (Casual).
- Cheats such as infinite nitro, max upgrades and money (Casual).
- Assists such as auto-gas (Casual).
- Pause menu that freezes the emulated machine, so pausing works even though the arcade game itself can't pause.

### 8.5 Home menu: Exit and Options
The arcade game has no menu of its own. Its "home" is the attract loop: title, hints, high scores and the demo race. We add one that looks like part of the game.

- **Where:** while the attract loop runs with no credits in, two buttons sit on the title screen: **Options** and **Exit**. They are drawn with the game's own font and palette, read from the player's romset at runtime, so nothing from the game ships. Inserting a coin or pressing Start hides them and the game carries on as normal.
- **Navigation:** d-pad or stick with A / B on controllers, arrows with Enter / Esc on keyboard, or the mouse.
- **Exit** saves high scores and settings, then closes the program. That returns the player to RecompLauncher, or to whatever started the game (Steam in Gaming Mode, a desktop shortcut). It asks for confirmation first.
- **Options** pauses the emulated machine and opens the options menu. The settings on F-keys today move into it first: view, scaling, scanlines, frame blending, vsync, game speed, volume, steering mode and the controller test. Every later feature adds its own page here: graphics and audio (§8.1–8.2), controls (§8.3), gameplay and cheats (§8.4), achievements (§7). The F-keys stay as shortcuts.
- **During a race:** the same menu is reachable from a pause menu (Esc, or the controller's Menu button) with Resume, Options and Exit. The controller test moves off the Menu button into Options.
- **Original View** (F1 / L1) hides our overlays but never blocks the menu: the menu always draws on top.
- Phase 3 builds the menu, the pause menu and the title-screen buttons, detecting the attract loop from its credit and game-state bytes. Phase 4's RAM map confirms those bytes, and phase 5 fills in the full graphics and audio pages.

### 8.6 Game versions
A player may own any of three versions of Super Off-Road. Any of them should be enough to play.

| Version | What the player supplies | Hardware | Work |
|---|---|---|---|
| Arcade (rev 4, rev 3) | MAME `offroad` / `offroad3` romset | Leland | Rev 4 done; rev 3 recognised, needs a check with the romset |
| Arcade Track-Pak | MAME `offroadt` / `offroadt2p` romset | Same Leland board | Detection and the driver differences MAME lists done; needs a check with the romsets, then its own RAM map |
| SNES | Cartridge dump (`.sfc` / `.smc`, zipped or not) | 65816 CPU, SNES PPU, SPC700 sound | Phase 7, planned in §14: new CPU cores, recompiler front end and renderer |

- **Detection:** by file hashes, as the romset check does now. SNES dumps with a 512-byte copier header are recognised by size. Unknown files are refused with a clear message.
- **Choosing:** when more than one version is supplied, Options has a Game version page. Switching restarts into that version; it never happens mid-game. Each version keeps its own high scores, saves and settings overrides.
- **Shared by all versions:** everything that doesn't depend on the game's code works on every version by construction. That covers graphics and audio options, Original View, save states, rewind, run-ahead, the menus, controls and Steam Input. New features must be written against the machine interface and the presentation layer, never against Leland specifics.
- **Per version:** features driven by the game's RAM need that version's RAM map: achievements, rumble, rich presence and named audio sliders. Achievement sets per version need checking against how Recomp Achievements lists a game.
- **Differences to respect:** the arcade versions have 3 players and a spinning wheel; the SNES version has 2 players and d-pad steering.

### 8.7 Longer-term (post-1.0)
- **Mod support:** the recompiled functions give hook points (RecompLauncher's manifest has a `mods` field).
- **Online multiplayer:** rollback netplay is feasible because the runtime is deterministic and supports save states.
- Optional RetroAchievements (§7.5).

---

## 9. "Original View" button

**One input, instant, reversible.** Pressing it switches the presentation to exactly what the arcade showed; pressing again returns to the player's enhanced setup. Everything happens on the next frame, with no reload, no pause and no reset.

| Switched to original | Not touched |
|---|---|
| Native 320×240, 4:3, integer-scaled, black borders | Game state, inputs, timing of the simulation |
| No shaders, filters, upscalers, colour adjustments or HD tile packs | Achievement status (stays Ranked/Casual as it was) |
| Original audio mix: all channels at unity, "original cabinet" sound character, mono | Gameplay options (cheats/assists stay as set, with a small on-screen icon reminding the player they're on) |
| Original frame presentation (no frame blending; run-ahead stays as set because it's latency, not looks) | Controller mappings |

How it works:
- Settings are stored as two profiles, **Original** (built in and read-only) and **Enhanced** (the user's). The button swaps which profile the presentation layer reads. Because of the §8 ground rule, the original frame and audio already exist every frame, so the swap is just a pipeline switch.
- Default bindings (all remappable):

  | Device | Button |
  |---|---|
  | Keyboard | **F1** |
  | Steam Controller | **L1** (left bumper) |
  | Xbox-style pads | **LB** |
  | PlayStation pads | **L1** |
  | Nintendo pads | **L** |

  All controllers use SDL's `SDL_GAMEPAD_BUTTON_LEFT_SHOULDER`, which also works through Steam Input's virtual pad. The default gameplay layout (stick steer, right trigger gas, south button nitro) leaves the left shoulder free. An accidental press only changes the view, never the game.
- An optional **hold-to-compare** mode shows the original only while held, and a short on-screen tag reads "Original" / "Enhanced".
- The setting is per session, so it remembers which view you were in when you quit.

---

## 10. Roadmap (updated)

**Phase 13 is in progress.** Drawing tracks, test drives and Time Trial on them work, in HD too; full races and online play on them come next.

| Phase | Deliverable | Achievements and enhancement work in this phase |
|---|---|---|
| 0 | This research doc | Achievements, enhancements and the Original View button defined (§7–9) |
| 1 | Skeleton: CMake + SDL3, romset verifier, `{data}` handling, Windows/Linux CI, gyro/trackpad prototype | Fixed-timestep simulation clock decoupled from display FPS; presentation-layer architecture (original frame → passes); Original/Enhanced switch on F1 / L1 — all from day one |
| 2 | Interpreter build reaches attract mode and gameplay; MAME frame-by-frame comparison | Basic integer scaling and the Original View button working |
| 3 | Static recompiler + interpreter fallback, verified against the interpreter | Save states (also enable run-ahead and rewind). Home menu: **Exit** and **Options** buttons on the title screen, pause menu, Options menu holding today's F-key settings (§8.5). **Exit test:** a full race driven by scripted inputs, recompiled vs interpreter identical; then a hands-on playtest |
| 4 | Game research: RAM map, events, audio channel roles. **Track-Pak** support and the game-version picker (§8.6) | RAM watcher, event list, rumble triggers, Recomp Achievements integration + drafting the list for review, leaderboards, rich presence, mixer sliders |
| 5 | Platform polish: Steam Machine / Gaming Mode, controller-only UI, steering modes, 3-player | Full graphics/audio menus (§8.1–8.2), CRT shaders, VRR/frame pacing, Steam Input template |
| 6 | Packaging: zip, tarball, AppImage, `recomplauncher.json`, listing | Achievement list submitted and approved; claim the recomp in the developer hub |
| 7 | **SNES version** as a third base (§8.6): 65816 and SPC700 cores and recompiler front end, PPU renderer, its own RAM map | Every game-independent feature carries over; RAM-driven features get SNES maps |
| 8+ | Post-1.0 (§15) | HD tile packs (done, 8a; SNES 8d), HD tracks and screens on the arcade (done, with the art for the tracks as a download from the game's menu), online play (done, 8b), mods (done, 8c), slang shaders (done, 8e), optional RetroAchievements (done, 8f) |
| 9 | Time trials (§16) | Birth years from 2000, a Time Trial mode with best times, a ghost truck, time leaderboards |
| 10 | Online play for three (§17) | The arcade version's third player online, joining and leaving at any time |
| 11 | **NES version** as another base (§18): 6502, picture and sound cores, a recompiler front end, its own RAM map | Save states, rewind, run-ahead and online play from the start; RAM-driven features after its map |
| 12 | **Every version** (§19): the European and Japanese cartridges, and starting from any one | 50 Hz SNES and NES, features found by the fingerprints of the game's code |
| 13 | **Track builder** (§20): draw a track and race it on the arcade version's own code, also in widescreen | An editor for mouse and controller, test drives, your tracks in Time Trial with best times and ghosts, and in HD; then full races and online play on them |

---

## 11. Licensing

- MAME's Leland files are **BSD-3-Clause**. Logic can be ported if their copyright notice and license text are kept in `THIRD_PARTY_NOTICES`. Check each file's header before borrowing; some MAME files carry other licenses.
- Pick a permissive license (BSD-3 or MIT) for this project so borrowed BSD code fits cleanly. RecompLauncher's own GPL-3.0 doesn't constrain listed projects.
- Never commit or ship ROM data, generated code, extracted graphics or the EEPROM image. CI must not need the romset; tests that do are run locally.
- Brand the port as an unofficial runtime for the romset. Don't use the original logo or claim affiliation.
- `rl_achievements` is free for games (launchers need written permission); its bundled rcheevos and cJSON are MIT. Include their notices.

---

## 12. Risks

| Risk | Mitigation |
|---|---|
| Static discovery misses code (computed jumps, banking) | Interpreter fallback + logging + trace-driven discovery |
| Master/slave/80186 timing desync | Cycle counting, bounded-slice scheduler, frame-by-frame MAME comparison |
| `rotate_memory` / bank layout misread | Port the transform exactly; check bank contents against MAME's debugger memory view |
| 65.96 Hz on 60 Hz displays | Speed-accurate default, VRR when present, user setting |
| Steam Input hides gyro/trackpad | Baseline stick controls + Steam Input template + native mode |
| TinyCC unavailable or blocked (AV heuristics on Windows) | In-memory compile, no temp `.exe`; interpreter-only fallback mode |
| RecompLauncher schema changes (beta) | Validate the manifest in CI against the live schema |
| Recomp Achievements is alpha/beta and its API may change | Wrap it behind our own small interface; pin the library version |
| RAM events hard to detect reliably (false unlocks) | Require conditions to be false for a frame before firing, as the SPEC does for memory rules; test with recorded play sessions |
| An enhancement leaks into game state | Enforce the §8 ground rule in code: presentation passes get read-only access to machine state |

---

## 13. Open questions, to resolve at the start of phase 1

1. Exact `rotate_memory()` transform and resulting master/slave bank layout (body in `leland_m.cpp`).
2. Per-offset meaning of master output ports 0xC0–0xCF / 0x80–0x8F for offroad (scroll, AY, sound control) and the NMI-acknowledge read.
3. Does the game use the upper 64 KB of VRAM (the "buffer" bit MAME ignores)?
4. Is the keycard port (0xFF) used by offroad at all?
5. What IN0 bits 0–2 do (the game reads them; MAME marks them unknown).
6. 80186 effective clock (16 MHz input, /2 internal) and interrupt sources as MAME models them (`leland_a.cpp`).
7. RecompLauncher: full schema, `dumps` check format for zip members, SteamOS support statement.
8. Steam Controller product IDs in SDL, and SDL/Steam Input behaviour on real hardware.
9. Recomp Achievements:
   - the arguments `rl_ach_init` needs for an events-only list (and which `console` value, if any, an arcade port uses);
   - read `docs/adding-it.md`, the samples, and the SDK guide at recomplauncher.com/sdk;
   - whether players need a RecompLauncher account.
10. Does retroachievements.org have a set for the arcade game? Check by hand. (It has one for the SNES game, game 3808, which 8f uses.)
11. librashader interop with the SDL3 GPU API (needed only for the stretch slang-shader feature). Answered in §15.2 (8e): the game draws with SDL's renderer, not the GPU API, and librashader draws with the renderer's own Direct3D 11 device or OpenGL context.

## 14. Phase 7: the SNES version

### 14.1 The cartridge [verified on a dump]
*Super Off Road* for the SNES (Software Creations, published by Tradewest) keeps the arcade's single-screen overhead view. Not to be confused with the sequel *Super Off Road: The Baja*, a Mode 7 chase-view game. The USA dump checked here:

| Field | Value |
|---|---|
| File | `Super Off Road (USA).sfc`, 524,288 bytes, no copier header (also accepted zipped) |
| CRC32 / SHA-1 | `fe263383` / `1784c53c1b60047337109a5a9bf6a638d77b4219` |
| Header title | `SUPER OFFROAD` |
| Layout | LoROM, SlowROM (map mode `$20`), 512 KB ROM, no save RAM, no coprocessor, region USA |
| Checksum / complement | `$1F0F` / `$E0F0`, matches the ROM |
| Vectors (native) | NMI `$9BCA`, IRQ `$9C06`; reset (emulation) `$8000` |

No save RAM means no battery saves to keep: high scores last until power-off, as on the console. Other regions' dumps: see §19.

### 14.2 Hardware to build
| Part | What the game needs | Approach |
|---|---|---|
| CPU (5A22: 65816 core) | Native and emulation modes, 8/16-bit A and X/Y (M and X flags), decimal mode | Interpreter first, checked instruction by instruction; then a recompiler front end (14.4) |
| CPU extras | DMA and HDMA, multiply and divide, H/V timer IRQs, NMI at vblank, automatic joypad reading, WRAM and its port | Part of the machine's bus |
| PPU (S-PPU1/2) | Background modes and sprites the game uses, found by running it; CGRAM's 15-bit colour; 256x224 picture | A scanline renderer into the presenter's frame |
| Sound (S-SMP SPC700 + S-DSP) | The game uploads its sound program through the four APU ports | Interpreted, as the arcade's 80186 board is: it runs from data the game sends |
| Timing | NTSC: 21.477 MHz master clock, 1364 x 262 per frame, 60.10 frames a second | Its own `machine_timing` |

The presentation layer currently takes a 320x240 frame with a 1024-colour palette. The SNES frame is 256x224 in 15-bit colour, shown at 4:3 (pixels 8:7 wide), so `FrameBuffer` grows a size and a direct-colour form before the SNES machine can draw.

### 14.3 Stages
1. **7a** Cartridge loading and identification; 65816 interpreter with its tests.
2. **7b** The bus: LoROM map, WRAM, the CPU's registers, DMA. The game's reset code runs to its main loop.
3. **7c** PPU: the title screen and a race drawn correctly.
4. **7d** SPC700 and DSP: sound.
5. **7e** Controls (the SNES pad: D-pad steering), the game-version picker, save states, rewind, run-ahead.
6. **7f** Recompiler front end for the 65816, checked against the interpreter like the Z80's.
7. **7g** The SNES RAM map: race events, rumble, rich presence, achievements.
8. **7h** A faster picture processor, for the Steam Deck: every picture unchanged.

### 14.4 Progress
- **7a done.** The cartridge loader (`src/machine/snes/cart.*`) reads `.sfc`/`.smc` (copier headers stripped) or either inside a zip, scores the LoROM and HiROM headers, checks the checksum and identifies the dump. The 65816 interpreter (`src/cpu/w65816/`) is tested against the datasheet's cycle counts, binary and decimal arithmetic, emulation-mode wraps, interrupts, block moves, and an executed-length check of every opcode against the decoder's length table. It also matches the public [SingleStepTests 65816 suite](https://github.com/SingleStepTests/65816) on registers, memory and every bus cycle: the first 200 KB of each of its 512 files, 200,876 tests covering every opcode in native and emulation mode. To rerun: `python tools/w65816-tests.py <json folder> <out folder>`, then `offroad_tests --w65816-tests <out folder>`. The suite found three things the hand tests had missed: COP pushes B set in emulation mode; the 65816's own stack instructions (PEA, PEI, PER, PHD, PLD, PLB, JSL, RTL, JSR (a,x)) leave page 1 in emulation mode; and WDM skips its second byte without reading it.
- **7b under way.** `src/machine/snes/snes.*` has the LoROM map, WRAM and its port, the CPU's registers (NMI, H/V IRQ, multiply and divide, automatic joypad reading), DMA, the PPU's memory ports and the master-clock timing. The sound unit's loader is done in C++, so no console firmware is needed. On the USA dump the game uploads 64,512 bytes of sound program in two parts (the first ends by restarting the loader at `$FFC0`), starts it at `$0400`, turns on NMI and joypad reading, fills 10,250 words of VRAM and 113 colours, sets BG mode 1, fades in and starts HDMA. Its main loop is at `$00:9A6B`. Still to do for 7b: HDMA itself, and save states.
- **7b: HDMA done.** Save states are still to do.
- **7c: picture done** (`src/machine/snes/ppu.*`). It draws one scanline at a time: background modes 0–7, mode 7, sprites, both windows, colour math, mosaic and brightness. High resolution, interlace, offset-per-tile, direct colour and the per-line sprite tile limit are not done. The game doesn't seem to use any of them so far. `offroad_tests --snes <dump> <folder>` runs a scripted path from the title through driver select, name entry and the shop into the first race, saving a picture each second. The licence screen, the title (with its HDMA), driver select, name entry, the shop and the race on Fandango all draw correctly.
- **First comparison with the arcade.** The SNES shop sells the arcade's upgrades: nitro, acceleration, tyres, top speed and shocks. Fandango has the arcade's layout (the top straight with flags, the diagonal ramp, the S-bends on the right, the start line with the flagman), redrawn narrower at 256 pixels with black bars above and below. It's the same course, but not pixel for pixel. The SNES has its own name entry (pick EXIT when done) and driver select (press Select to join).
- The game keeps almost no plain text: its words are tile numbers, as in the arcade.
- **7d: sound done.** The SPC700 (`src/cpu/spc700/`) runs every documented instruction with its cycle counts and does each memory access in turn, so a store's dummy read clears a timer as the chip's does. Its tests cover flags, multiply and divide (including the overflowed divide), decimal adjust, the 16-bit instructions, calls, bit instructions, and an executed-length check of every opcode. The sound unit (`src/machine/snes/apu.*`) has the RAM, the three timers, the ports and the sound chip (`dsp.*`). The sound chip handles BRR samples, Gaussian interpolation, pitch modulation, ADSR and GAIN envelopes, noise, and the echo with its 8-tap filter, giving 32 kHz stereo. Its interpolation curve is generated to the shape of the chip's table, not copied from it, so the output is close to the console's but not identical. The unit catches up with the main CPU whenever the CPU touches the ports, and at each frame's end.
- The boot ROM is still not needed. Its protocol runs in C++, and when the program jumps back to `$FFC0` the C++ loader takes over again. Like the ROM, the loader reads a byte a few cycles after it sees the count change. That matters: the game's 16-bit writes put the count in port 0 just before the data in port 1, and reading at once picked up the previous byte. The C++ stand-in used for 7b–7c had that fault; the picture didn't depend on the sound program, so it never showed.
- On the USA dump the sound program sets up the chip from a table and plays music from the title onward, with engine and effect sounds in the race. Its samples (32 in the directory at `$5000`) are well formed. The voices use direct GAIN envelopes, and the music has no echo or noise. The scripted run leaves the picture path unchanged and still runs about 8 times faster than real time.
- **7e: playable in the window.** The SNES is one of the app's machines (`src/machine/snes/snes_machine.*`): a 256×224 picture shown at the console's 8:7 pixel shape, its own 32 kHz stereo resampled to 48 kHz, and save states (about 550 KB before compression) for the four slots, rewind and run-ahead. Two frames of run-ahead still run with plenty to spare. The app keeps both versions loaded: the pause menu's Version line and a title-screen button switch between them at once. If only one is there, the other's entry says to add it. The arcade version starts by default; `--edition snes` starts the SNES. `--snes <file>`, a remembered path, or a `.sfc`/`.smc` or Super Off Road zip next to the executable finds the dump, and dropping either file on the window adds it. The game clock runs at each machine's own rate: 65.956 Hz for the arcade and 60.099 Hz for the SNES. "60 Hz Lock" means 60 for both. The clock's speed now goes in 0.001% steps; at 0.1% the lock was 60.02 Hz on the arcade and 59.98 on the SNES.
- Settings are shared: display, colour, sound volume and latency, keys and buttons, rewind and run-ahead. The SNES leaves out what is only the arcade's: the steering dial modes and sensitivity, the cabinet sound character, recompiled code and the arcade revision. Stereo there is the console's own or folded to mono. Saves are kept apart, with the SNES's states under `versions/snes-usa`.
- **The SNES pad.** From the game's manual layout: B accelerates, Y fires nitro, Start begins at the title and pauses, Select joins on the driver screen, and Left/Right steer, with the D-pad moving through menus. In the port, gas is B, nitro is Y and B together (B is the game's pick button, so nitro still picks, as the arcade's does), and coin is Start and Select together. Tried at the title and on the driver screen, that pair does exactly what each button does there alone. On the keyboard the arrows are the D-pad, so Up and Down leave the gas binding while the SNES plays, except in a race, where an arrow bound to gas is gas again. Picking letters works reliably with B; Y or A alone miss some presses.
- **Attract mode.** `$7E:0558` is 0 from power-on through the title, high scores, credits, demo race and the "push Select" screen, and 1 once a driver joins. It was found by comparing WRAM from an idle run and a played run. The title buttons and hints use it as the arcade uses its own flag. Stage 7g found it is a bit per joined driver.
- **7f: the 65816 recompiled** (`src/recomp/w65816_*`). Code is known by its ROM offset and its mode (emulation, or native with 8- or 16-bit A and X/Y), since the mode decides each instruction's length. Discovery starts at the reset vector and tracks the mode through REP and SEP. It stops after PLP, XCE and RTI, guessing that the next instruction keeps the mode (or, after XCE from emulation mode, native with 8-bit registers). The interrupt handlers, and anything else the run meets, are recorded and kept in `versions/snes-usa/codemap.txt`, so each start compiles more up front. Each 32 KB bank becomes one C function, compiled by TinyCC as the Z80's code is. Every instruction calls the same `w65816_sem.h` functions as the interpreter, with the register widths and operands as constants. An instruction's code fetches go to the bus as one call that charges their time and sets the open bus. That is exact: one `advance` over all of them passes the same points in the line (HDMA, the H/V IRQ, the line's end) as one per byte, and reading code from ROM has no other effect. Interrupts, WAI, STP and code in RAM stay with the interpreter.
- How it was checked. A unit test runs every opcode in all five modes from random states through both the interpreter and the compiled code, and compares the registers and every bus cycle (address, value and kind, in order). The 200,876-test SingleStepTests suite passes through the compiled code with no wrong state or bus cycle (`offroad_tests --w65816-tests <folder> recompiled`). With `OFFROAD_SNES_RECOMP=<file>`, the scripted run from the title through name entry and the shop into the first race runs a recompiled console beside the interpreted one. After every one of its 3,600 frames, the two have the same registers, clock, WRAM, picture and sound. Of its 52.9 million instructions, 1,200 ran on the interpreter.
- Speed. The compiled CPU runs about as fast as the interpreter: TinyCC doesn't inline, and the time is in the bus. Neither is where a frame goes, though. The picture processor takes about 70% of it (5.1 of 7.3 s on that run), the sound unit 6%, and the CPU with its bus the rest. Making the SNES faster is work for the picture processor, not the CPU.
- **7g: the SNES RAM map** ([snes-ram-map.md](snes-ram-map.md), `src/machine/snes/snes_ram.*`). The fields came from WRAM traced over scripted games and from the code that writes them. A race is on while `$0083` is $1F. `$0558` and `$0006` hold a bit per player's driver, `$062F` the running order (the finishing order once the race ends), `$04E5` the laps and `$061B` the nitros in BCD. The money is six one-digit bytes per driver, and a prize goes into a digit uncarried two frames after the finish. The track is a layout number, 0–15, from a 64-race table, and some races run it in reverse. Writing the race number during the previous race's results put each layout on screen to read its name; the first seven are the arcade's tracks. The watcher (`snes::Watcher`) reports race starts, laps, nitros and results through the same events as the arcade's, which move to `core/race_events.h`. The app fires the SNES's achievement events with `snes_` in front and posts its money to leaderboard 2, so a win in one version doesn't unlock the other's. The game keeps no per-truck record of landings, wall hits or bumps (wall hits send one sound effect for any truck), so on the SNES the rumble is for laps, nitros and wins. Save states and rewind now mark achievements Casual in both versions.
- How it was checked. A unit test runs the watcher on hand-made WRAM: a two-player reversed race, laps, a nitro, a pickup, results with an uncarried prize, a borrow, a state loaded while results wait, and the demo. `offroad_tests --snes <dump>` now prints the events of its scripted game. They show the race start on Fandango, the nitro on the frame Y fires it, the result after the race (4th, $100,000), a second race forced onto reversed Blaster, both players' places in a two-player race, and nothing during eleven minutes of demo races. In the app a scripted race logged its start, `snes_race_finished` and its leaderboard post, with the presence line following the race. For that, the UI script's `key=` now holds a key until `keyup=`, and a `g` before a step's frame counts the game's frames.
- **7h: a faster picture processor.** Drawing took about 70% of each frame. Four changes, none to what is drawn. Tile rows are decoded through a table that spreads a plane byte to one bit per pixel. Backgrounds are drawn a span at a time (the pixels up to the next 8-pixel map column share one map entry and one tile row), with the pixel-at-a-time path kept for mosaic. Sprites reuse a row they have just decoded; before, they decoded all 8 pixels for each one drawn. A layer with no window enabled fills its mask at once. When nothing clips or blends and the screen is at full brightness, the final pass looks colours up in a table. `offroad_tests --snes` now prints a hash of every picture. Three scripted runs (the first race, 40,000 frames of the title and its demo races, and two races with the podium, continue screen and shop) give the same hashes before and after, and run the console in 57–59% of the time. The race run went from 6.7 s to 3.8 s, about 1.07 ms a frame on the development PC.


### 14.5 Recompiling the 65816
Unlike the Z80, an instruction's length depends on the M and X flags at that point (immediate operands are 1 or 2 bytes). The decoder follows those flags along each path from the vectors and from `REP`/`SEP`/`PLP`/`XCE`; where they can't be known, that code stays on the interpreter, which the runtime already falls back to.

## 15. Phase 8: after 1.0

Phase 8 takes the longer-term items of §8.1 and §8.7 one at a time, each its own milestone.

### 15.1 Stages
1. **8a** HD tile packs for the arcade background.
2. **8b** Online play: rollback netplay for two, for both versions.
3. **8c** Mods: IPS and BPS patches, for both versions.
4. **8d** HD tile packs for the SNES version.
5. **8e** Slang shaders through librashader.
6. **8f** RetroAchievements for the SNES version (casual).

### 15.2 Progress
- **8a: HD tile packs.** The board's background is a ROM tilemap: 4,096 8x8 tiles of 3-bit colour, in 8 palette groups, scrolled as a whole. A CPU-drawn foreground layer (VRAM) sits on top. Each pixel's 10-bit pen holds both: background in d0-d5, foreground in d6-d9. The palette decides what shows, and a pen with any foreground bits shows the foreground.
  - The machine keeps each line's scroll and tile bank (also in save states, version 2). When asked, it works out each frame's tile runs from them: tile, row, starting column and palette group. Tiles are named by a hash of their 64 colour numbers, so names don't depend on the romset, and by a hash of their eight colours.
  - The presenter composes the frame N times larger. It enlarges the original pixels, then puts the pack's tile over every pixel whose pen has no foreground bits. With colour settings changed, the HD picture goes through a 6-bit-a-channel table. The CRT look keeps the original picture.
  - Packs are folders of PNG files in `{data}/hd-packs`, at one scale from 2x to 8x, loaded with SDL's own PNG reader. Options, Display has the pack choice and a tile dump. The dump writes each tile in each set of colours once, at 1x, under the name a pack uses. The headless tool dumps too, with `OFFROAD_HD_DUMP`. A guide for makers is in [docs/hd-packs.md](hd-packs.md).
  - How it was checked. `offroad_tests --romset` dumps a 2,400-frame run of coin, start and racing (156 tiles), then loads the dump as a 1x pack and, enlarged by whole pixels, as a 3x pack. On 65 frames, both give back the original picture exactly. A pack of solid tiles changes all 505,711 background pixels in those frames and no foreground pixel. A state loaded 100 frames after it was saved brings back its tile layout exactly. In the app, a 4x test pack built from a full game's 677 dumped tiles drew a race with bevelled background tiles and the foreground untouched, at 65.9 frames a second.

- **8b: Online play.** Rollback netplay, written against the generic machine interface, so the arcade and SNES versions share it (`src/net`).
  - Transport: UDP, IPv6 with IPv4 mapped where the system allows (`udp.cpp`, Winsock and POSIX). The host takes its guest from the first packet; after that, packets from anyone else are dropped. Every packet starts with `ORNP` and a protocol number.
  - Start: the guest says HELLO with a game id (edition and revision). The host saves its whole machine, packs it with miniz and sends it in 1 KB chunks, 32 in flight, resent when acknowledgements stop. The guest loads it and both run from the same state. Each lost step of this is repeated on its own timer.
  - Running: the host is seat 0, the guest seat 1. A press is applied `delay` frames later (2 unless the host picks 0 to 6). Each INPUT packet carries the sender's frame, its view of the other's frame, an ack, the newest fingerprint, and every unacknowledged frame of controls (up to 64), so lost packets need no resend. Unknown controls are guessed as the last known, with no coin. The machine is saved before every frame (12 kept); when real controls differ from the guess, it goes back and replays, without sound. It runs at most 10 frames ahead of the other's known controls.
  - Checks: an FNV-1a hash of game RAM (both Z80s' for the arcade, work RAM for the SNES) every 60 frames, once both sides' controls for the frame are confirmed. A difference ends the session as out of step.
  - Time sync: each side compares how far ahead it sees itself with how far ahead the other says it is; the side further ahead skips one frame, at most one in 20.
  - App: Options, Online Play has Host, the address to join (typed or pasted), input delay and Leave; `--host [port]` and `--join <address>` start a session at once. During a session the game runs behind the menu; save states, rewind, run-ahead, speed, edition and revision changes are off; achievements turn Casual; the guest doesn't save battery RAM or EEPROM and gets its own game back on leaving. A user guide is [docs/online-play.md](online-play.md).
  - How it was checked. Unit tests run two sessions in one process over a simulated network that delays, reorders, duplicates and drops packets (5 ms, 40-70 ms and 90-150 ms with 15% loss), at 60 Hz screen ticks with the guest's clock 0.5% fast. 1,500 frames each time: the controls both sides played agree on every frame, a plain run of those controls reaches the same RAM, sound is one frame's worth per frame, and over 99.5% of frames play on time. Twenty starts over a link losing 30% of packets all connect. A game made to drift by one bit is caught at the next check. Two sessions also run over real sockets on 127.0.0.1. `offroad_tests --romset` and `--snes` do the same with two real machines for 2,400 frames, coins, starts and racing: identical to a plain run for both versions. In the app, two copies on one PC connected in 1.6 s, coined up both seats, showed the same screens, and ran at 65 frames a second.
- **8c: Mods.** §8.7 suggested hooks in the recompiled functions. Patches come first: they are what ROM hackers already make, the recompiler compiles whatever program it is given, and they need no API to keep stable.
  - `src/core/mods`: IPS (with runs and the truncation extension) and BPS (all four actions; source, target and patch CRC-32s checked, so a patch for other data is refused). A mod is a folder in `{data}/mods` with an optional `mod.ini` (name, author, version, description). Arcade patches are named after the MAME file they patch and applied to that file's bytes where the loader placed them, every other byte for the sound CPU's interleaved ROMs; the file's size must stay the same. SNES patches (`snes.ips` / `snes.bps`) apply to the headerless ROM and may resize it.
  - App: the enabled mods are a setting (`mods.enabled`, folder names). They are applied after the romset or cartridge is checked, so the check and the ROM's identity are the original's. A modded version's NVRAM, code map and states go in `{data}/modded/<version>-<hash>`, the hash covering every patch applied. Options, Mods switches each mod and reloads both versions; it lists patches that failed and opens the folder. Achievements turn Casual; the netplay game id includes the hash.
  - How it was checked. Unit tests apply hand-made IPS patches (records, a run, growth, truncation, a cut-off patch refused with the data unchanged) and a BPS patch using every action, including a backwards source copy; the wrong source and a damaged patch are refused. A mod folder test patches one interleaved sound ROM file and changes exactly one byte of the region, reports a patch for a file the version lacks and a damaged one, and patches a SNES ROM. In the app, an IPS patch of two strings in `03-22121-04.u58t` showed "Mods Active" where the panels say "Insert Coin", with the log naming the patch, achievements Casual and saves in their own folder; switching it off on the Mods page restarted the game unmodded.
- **8d: SNES HD tile packs.** The SNES has no single background layer to replace: each pixel comes from one of up to four backgrounds or the sprites, by priority, then colour math and brightness. So the picture processor records, per pixel, the tile it shows: a per-frame table of tiles (keyed by their VRAM address, depth and palette; named by the hash of their 64 colour numbers and of their palette's colours, colour 0 left out), the pixel's row and column in the tile as stored, and whether it is mirrored. A pixel is recorded only when it shows the tile's colour as is: not clipped to black and not mixed by colour math. Each line's brightness is kept, and the composer dims pack pixels the way the console does (5 bits a channel times (b + 1) / 16), so fades match. Mode 7 and mosaic aren't recorded. The record is a new object each frame, shared with the presenter, and is made only while a pack or the dump is on.
  - Packs now keep transparency: a pixel under half opaque shows the original. Arcade packs, opaque, draw as before.
  - How it was checked. `offroad_tests --snes` with `OFFROAD_SNES_RECORD=1` gives the same picture hash over 3,600 frames as without (ec448357f8f6c98e), at 4.6 s against 3.8 s. Its HD check dumps 3,000 frames of title, demo and play (1,604 tiles), loads them as a 1x pack and a 3x pack enlarged by whole pixels, and gets back 97 frames exactly, 896 faded lines among them. A pack of solid tiles changes only recorded pixels, and nearly all of them (the rest are already that colour or on black lines). The arcade check is unchanged. In the app, a 4x bevelled pack built from the dump redrew the SNES title screen's logo and text.
- **8e: Slang shaders.** librashader runs RetroArch's slang presets on Direct3D, OpenGL, Vulkan and Metal. SDL's renderer gives out its device and its textures (Direct3D 11 on Windows, OpenGL on Linux by default), and `SDL_FlushRenderer` makes it set all its cached state again, so a chain can draw in between.
  - Loading: `librashader_ld.h` loads the library by a fixed name, so the game has its own small loader instead (`src/present/shader_chain.cpp`): SDL's library calls, next to the game first, then the system's path (`librashader.so` and `librashader.so.2` on Linux). It checks the C ABI (2) and takes options at the newest API version both know. Only `librashader.h`, MIT-licensed, is in the repository. The Windows package adds the official 0.12.0 DLL (MPL-2.0), unmodified and checked by SHA-256, with its license and source address.
  - Direct3D 11: SDL's device is single-threaded, so no deferred context; the chain draws on the immediate context. SDL sets its input layout, vertex shader and its constants only once, so everything the chain may touch is saved first and put back after.
  - OpenGL: the program, framebuffers, vertex array, buffer bindings and active unit are saved and put back; samplers are unbound (they override SDL's filtering), and scissor and blending are off while the chain draws (SDL sets both again). librashader samples the input with mipmap filters, and SDL's texture has a single level, so without `GL_TEXTURE_MAX_LEVEL` 0 the texture is incomplete and reads as black. With that set, Direct3D 11 and OpenGL give identical pictures.
  - App: Options, Display picks a folder under `{data}/shaders`, then a preset in it (found at any depth; a whole collection is a few thousand). The shader draws the Enhanced view at the shown size, from the picture with colour settings and any HD pack applied; the CRT look, scanlines, filter and blending are skipped. A preset that won't load leaves the plain picture, with librashader's message in the log.
  - How it was checked. A two-pass test preset (a tint from a lookup picture, then dark lines between source lines) drew the same 1280x960 picture on Direct3D 11 and OpenGL, every pixel equal, and a `#reference` preset loaded. A missing preset, a shader that doesn't compile and a missing DLL each showed the plain picture and a message. The menu went from Off through each folder and preset, and the choice was saved. Not yet tried: presets from libretro's collection, and Linux itself (the OpenGL path was tried on Windows).
- **8f: RetroAchievements.** The Recomp Achievements SDK in `third_party/rl-achievements` has an optional RetroAchievements part (`rl_retroachievements.h`, rcheevos inside) that talks to retroachievements.org itself, casual only, with the game's own name and version in each request. It is built in (`RL_ACH_RETROACHIEVEMENTS`), so no rcheevos download was needed.
  - Console and memory: the library takes a console and a memory reader once, at `rl_ach_init`, and Recomp Achievements' messages to RecompLauncher carry the console name. So RetroAchievements is a setting that takes effect at the next start: off, the library starts as before (no console, no memory); on, it starts as `snes` with a reader of work RAM at RetroAchievements' addresses 0 to 0x1FFFF. Shutting it down and starting it again mid-session would reconnect to RecompLauncher as a new session, so the game doesn't.
  - The arcade version has no RetroAchievements memory map here (its sets read memory as an arcade emulator lays it out), so the rules are held while it runs, and while mods change the SNES game. The reader still serves the SNES's memory whenever a dump is loaded: rcheevos checks every address when a set loads and disables achievements whose memory it can't read. That was found in testing, when a set loaded while the arcade ran came up with its achievement disabled.
  - The game is identified from the dump before mods (`rl_ra_load_game_data`). Options, RetroAchievements has the switch, user name and password lines (typed; the password shown as `*`, never saved, cleared once sent), Sign In, Sign Out, and the status. Notices become toasts starting "RetroAchievements:". While a menu pauses the game, the library is kept connected once a second.
  - How it was checked: against a stand-in server on 127.0.0.1 (`OFFROAD_RA_HOST`). Covered: sign-in by password, then by the kept token after a restart; a wrong password; the hash sent (MD5 of the 512 KB ROM, `0c1cc5369a31c988858a087598bab9c3`); a one-achievement set on work RAM byte 0x540, which the title demo sets, unlocked in casual mode; held while the arcade version ran, then unlocked after a switch to the SNES. The password appeared only in the sign-in request, never in the log, settings or the kept file. Not tried: retroachievements.org itself, with a real account and the game's real set.

## 16. Phase 9: time trials

The game has only a money leaderboard, and a race's time depends on the upgrades bought, so times can't be compared. A Time Trial mode on a set truck makes them comparable; a ghost truck replays the best run. Online play for three, the NES version and a track editor wait until after it.

### 16.1 Stages
1. **9a** Research: the race time on the results screen, each truck's position and facing, starting a chosen track, taking the computer's trucks off it, and the birth-year code. Both versions where they apply.
2. **9b** Birth years from 2000 in the arcade's birthdate entry. 9a found the game already takes 00–29 by scrolling up, so this is hints that say so.
3. **9c** A Time Trial mode on the main menu: a chosen track, a stock truck, alone, with a Best Times page. The arcade version first, then the SNES.
4. **9d** A ghost truck replaying the best run.
5. **9e** Time leaderboards per track, added to the achievement list for review.

### 16.2 Progress
- **9a: research done.** Arcade findings are in [ram-map.md](ram-map.md), SNES in [snes-ram-map.md](snes-ram-map.md).
  - Birth years: the year screen already scrolls through 00–99. It opens on 30–99 and shows 00–29 only once the cursor moves up past 30, so a player born in 2000 or later can pick their year today without knowing it. The birthdate is only part of the key that finds a returning player's record in battery RAM (165 records of 99 bytes, matched on initials and birthdate); no age is worked out. So 9b needs no change to the game: the hint bar on the year screen and How to Play should say that Up past 30 reaches 00–29.
  - The race time: the arcade's race clock is E515, in ticks of two frames (33 a second, as the game counts), from the green light until the race ends. The winner's time also goes into E684 and each truck's +94. The results screen also shows a track record with initials and each player's average and best times, which come from battery RAM and are still to map. The race ends when the first truck finishes, so only a winner has a finishing time; laps can be timed off the clock.
  - Positions and facing: arcade trucks keep X, Y and height (+14, +16, +18, 1/32 pixel), facing (+1A) and direction of travel (+39). A linear fit gives the screen position to about 2 pixels. On the SNES, 0439+2d and 0479+d hold each driver's x and ground y, and 0340+4d is its sprite. For the ghost, the simplest route is to keep a copy of the player's own truck pixels for each facing as it is drawn, then draw that copy faintly at the recorded positions.
  - Choosing a track: the arcade's track is E045 (layout 0–7, plus 8 for reverse), numbered as the SNES's first eight, and the race order is a 32-entry list at 54CA that E6E3 walks. Pointing E6E3 at an entry picks the next race between races; the first race needs the two instructions that reset E6E3 (0317, 5510) pointed at a few bytes of RAM holding the chosen track. On the SNES, the race number (001C) picks the track, as already known.
  - Computer trucks: pointing a truck's routine (+0E) at a RET freezes it, and the race runs with the player alone. One frozen truck was still drawn where it stopped, so 9c needs to park them off the track first. The SNES is still to try.
  - How it was checked (9a). Headless runs of the arcade game recorded RAM over a full race and 45,000 frames of attract mode, with the inputs scripted and RAM written at chosen frames (`OFFROAD_POKE`); `OFFROAD_FG` drew only the foreground layer so the trucks could be found on screen and matched to RAM. The Z80 code was read around the year screen, the player record lookup, the race order and the race clock. On the SNES, WRAM was recorded over the test runner's scripted game and matched with its sprite table.
- **9b: birth years from 2000 done.** The port's Up and Down on the year screen covered 30–99, so Up stopped at the top of the list the game opens on. They now cover 00–99, and a walk waits while the game redraws the scrolled list (task 4FFB) instead of giving up. On the year screen the hint bar adds "Born 2000 or later: Up past 30 for 00-29", and How to Play has a line for it. The year stays two digits, as the game keeps it.
  - Up and Down now land at once on all of the game's own menus. The game moves its cursor one place per step, so a walk of five places showed the cursor sliding along the row; the port now runs the walk's frames (about ten, or forty across the year list's scroll) before the next picture, reading no controls meanwhile and dropping their sound. Writing the cursor byte instead left the old cursor box on screen.
  - How it was checked. A unit test steps Up from 30 to 25 and finds nothing above 00–04. In the app, seven Up presses from the starting 57 reached 22 through the scroll, with the hint on screen; the first picture after each press showed the cursor already in its new place (57 to 52, 37 to 32, and 32 to 27 with the list scrolled); in a headless run, 19 picked from the scrolled list was stored as the year (E17D).
- **9c: Time Trial on the arcade version done.** The main menu's Time Trial page picks one of the eight tracks and a direction. Starting resets the game with the battery RAM cleared and runs it unseen to the start line: a coin, joining, the entry screens left to time out and the race loading on the chosen track, about 2,650 frames, run in batches of 500 a displayed frame behind a loading board. The three computer trucks are stopped before they are placed on the grid and parked off the track ([ram-map.md](ram-map.md), "Time Trial"), and a save state of the start line serves Race Again and Restart Run. The finish is the game's own: the winner's time in E684, shown as the game's results screen shows it (ticks ÷ 33). The five best times on each of the 16 track and direction pairs are kept in `best-times.txt` in the arcade's data folder (per version and mods, as its saves are). A trial runs at 100% speed with rewind, coins and other players held off, counts nothing toward achievements, and ends (records put back) if the version, romset or mods change or online play starts.
  - How it was checked. A romset test runs a trial on Wipeout and finds the track, the human red truck, the three parked trucks and the records restored afterwards; a unit test covers the best-times list and file. In the app, a trial on Fandango loaded in 2,648 frames with only the red truck on the track; with `OFFROAD_TRIAL_RIVAL=1` leaving Ironman racing, the finish opened the results at 1:31.75 (3,028 ticks), saved it as the best, Race Again went back to the start line, and the Time Trial and Best Times pages listed it.
- **9c: Time Trial on the SNES version done.** The same pages, with the SNES's 16 tracks each way (Boulder Hill forward only, as the game runs it). Starting presses the console's reset button and plays the way to the start line unseen, about 1,400 frames: joining, the name AAA, and the Speed Shop left with the stock truck. The game picks a new game's first track from the first entry of its race table in the same frame it zeroes the race number, so the port writes the chosen track into that entry of its copy of the ROM until the start line. There the other three drivers are taken away from the computer by marking them as players, and held each frame far off the track, past the right edge of the screen. The time is the game's race clock (06C3–06C5), which stops as the winner finishes, in milliseconds; the best times go in `best-times.txt` in the SNES data folder ([snes-ram-map.md](snes-ram-map.md), "Time Trial").
  - How it was checked. Headless runs found the clock (0684.96 at a finish the results showed as 68.4), the per-driver loop of the computer's steering and the track positions, and placed the parked trucks: at X 5000 a parked truck still showed on screen, at 6000–7000 none did. A SNES test runs a trial on Wipeout with red given to the computer: the start line in 1,388 frames, the track, red's finish in 1:02.03 with the clock stopped, and the other trucks still parked and on their first lap. In the app with `OFFROAD_TRIAL_RIVAL=1` (red on the computer), a trial on Wipeout showed the loading board, then only the red truck racing, finished in 1:02.03 as a new best, and the Best Times page listed 16 tracks with no reverse for Boulder Hill.
- **9d: the ghost done.** Each real frame of a run keeps the player's truck as drawn and where (`GhostRecorder`, `src/core/ghost.*`). A new best time saves the run as the track's ghost in `ghosts/track-N.ghost` beside `best-times.txt` (compressed: the run's pictures once each, then a place and a picture per frame). While a later run is on, the ghost's frame with the same number since the start line is drawn over the game's picture, faint and a little cooler in colour, so it shows in every view, shader and HD pack. Ghost On/Off is on the Time Trial page and in config.ini (`play.ghost`).
  - The SNES truck is one sprite, tile 2d in palette d, with its shadow the same tile in palette 4: the picture is decoded from the sprite table ([snes-ram-map.md](snes-ram-map.md)). The arcade truck is cut from the foreground layer around the position fit, then cleaned of scenery and passing dust by keeping one picture per facing ([ram-map.md](ram-map.md), "Time Trial").
  - How it was checked. The romset and SNES tests record a whole run (Ironman on the arcade, red on autopilot on the SNES), find the truck on nearly every frame (5,173 of 5,177; 4,118 of 4,118), and save and load the ghost unchanged: 151 and 567 pictures, 26 KB and 51 KB. In the app, with the computer driving, a new best saved the ghost; Race Again replayed the same run and the ghost lay exactly on the truck in both versions; a trial with nobody driving showed the ghost going round the track while the player's truck sat on the line.
- **9e: time leaderboards done, awaiting review.** The achievement list draft gains a Time Trial leaderboard for each track and direction: 100 + the track on the arcade (16 boards), 200 + the track on the SNES (31: Boulder Hill has no reverse), in the list format's `millisecs`, lower is better. Every finished run posts to its track's board (`rl_ach_lboard`): the SNES race clock as it stops, the arcade's ticks × 1000 ÷ 33, rounded down so the hundredths match its results screen. A run the computer drove for a test (`OFFROAD_TRIAL_RIVAL`) is only logged. RecompLauncher decides what counts, as for any result: live, at the game's own speed, without mods.
  - How it was checked. A unit test finds a board in the list for every track and direction and none for the reverse Boulder Hill, and checks the conversion (3,028 ticks to 91,757 ms). In the app, a trial on Wipeout named board 207 with 62,032 ms on the SNES and board 107 with 74,545 ms (2,460 ticks, 1:14.54) on the arcade. Not tried: a post reaching RecompLauncher itself, which needs the reviewed list live.
- **Phase 9 done** but for that review: Time Trial, best times, the ghost and the leaderboards in both versions.
- **After phase 9: Music and Effects volumes**, the last item left over from phase 5. Both sound programs were disassembled to find how they tell the two apart (`docs/ram-map.md` and `docs/snes-ram-map.md`, "Sound program"). On the arcade each DAC feeds the mixer as two sources, one while it plays an effect and one for music, and the 10-bit DAC's sum is divided between them; on the SNES the sound chip scales each voice as it mixes it. Who plays what is read from the sound unit's RAM when it is needed, so save states are unchanged and the volumes can't affect the game.
  - How it was checked. At 100% the arcade's sound over a three-minute run (title, demo, entry, a race) is the same, sample for sample, as before the change, and music only plus effects only add up to it. Every arcade song and effect played alone is silent on the other side. On the SNES the game runs the same with either turned off and the parts add up to the whole. The settings were set in the app on one version and read back on the other. Not tried: listening to it by ear, and the sound programs of rev 3 and the Track-Pak, where the two sliders don't show.

## 17. Phase 10: online play for three

The cabinet takes three players; 8b's online play took two. The session (`src/net/netplay.*`) now holds a list of peers instead of one other side. The SNES version, a two-player game, keeps to two (`Machine::players`).

- **A star.** The guests talk only to the host, which sends each one the host's controls and the other guest's. Only the host must be reachable from outside, and no two players can disagree about who is in. The price is distance: a guest's controls take two trips to reach the other.
- **Epochs.** When a guest joins, at any time, the host saves its machine as it stands, sends it to every guest, and all count frames from 0 again. Welcome, chunk, acknowledgement, ready and input packets carry the epoch's number, so late ones from the last are dropped. A guest doesn't play until the host's first controls of the epoch arrive. That comes only when every guest has the game.
- **Leaving.** The host fills a lost guest's seat with empty controls from the last it had, and passes them on as if they were the guest's. The other guest needs no special case and stays in step. The seat is free for the next to join. With no guests left the session ends, as before; without the host it ends for all.
- **Staying in step.** The host waits for whichever guest is furthest behind it, and guests keep to the host. Hashes are compared between the host and each guest; a guest that differs is dropped and the others go on.
- The packets changed, so the protocol number is 2 and earlier releases are refused with a message.

How it was checked. The unit tests of 8b run for two and three players, the guests' clocks 0.5% and 1% fast: every frame's controls agree on all sides, a plain run of them reaches the same RAM, and over 99% of frames play on time. Another test has a third join mid-game, a fourth refused, a guest's link cut (the others wait 6 seconds, then go on), the seat taken by someone new, a guest leaving, a guest whose game drifts, and the host leaving. Twenty starts over a link losing 30% of packets connect, half of them with three. Three sessions run over real sockets on 127.0.0.1. `offroad_tests --romset` races three real arcade machines for 2,400 frames, identical to a plain run. In a simulated network with 2% loss, three players keep 99% of frames on time up to 70-80 ms each way between a guest and the host, and 91% at 80-90 ms; two players keep 99% at 130-140 ms. In the app, three copies on one PC played together, the third joining late and leaving first. Not tried: three computers over the real internet, and rumble with a controller in hand.

## 18. Phase 11: the NES version

### 18.1 The cartridge [verified on a dump]
*Ivan "Ironman" Stewart's Super Off Road* for the NES (Rare, published by Tradewest, 1990) keeps the single-screen overhead view and takes up to four players.

| Field | Value |
|---|---|
| SHA-1, without the 16-byte header | `61df677041a4899a8cd6eeeb1f789a2c70adb482` |
| Board | iNES mapper 7 (AxROM), submapper 2: one 32 KB program bank at a time, one of two single screens, bus conflicts on the bank register |
| Memory | 128 KB program ROM, 8 KB character RAM, no save RAM |
| Controllers | Four, through the Four Score adapter |
| Vectors | NMI `$FFEC`, reset `$FFE4`, IRQ `$FE8E` |

No save RAM, so there's nothing to keep between sessions, as on the console. A dump with the same credits in its program but another hash is taken with a warning; any other game is refused.

### 18.2 Stages
| Stage | What | State |
|---|---|---|
| 11a | Cartridge and 6502 core | done |
| 11b | Bus, bank switching, sprite DMA, controllers and the Four Score, NMI | done |
| 11c | Picture (PPU) | done |
| 11d | Sound (APU) | done |
| 11e | In the app as a third edition | done |
| 11f | Recompiler front end for the 6502 (§18.6) | done |
| 11g | RAM map: events, rumble, presence, achievements (§18.7) | done |
| 11h | The rest of what the other versions have: Time Trial, HD packs, mods, music and effects volumes, four players (§18.8) | done |

### 18.3 How it is built
- **CPU** (`src/cpu/m6502`). Every bus access of every instruction, the extra reads and double writes included, and the undocumented instructions. Each access is one cycle, and the picture and sound run three dots and one tick for it, so a register written mid-line takes effect where it should. They may run late: they catch up when the CPU reads or writes them, or at the next cycle that could move an interrupt line, ask for a sample or finish the picture, and then take whole tiles and whole stretches between timers at once. Nothing the game can see differs from stepping every cycle.
- **Picture** (`src/machine/nes/ppu.*`). Dot by dot: background shifters, sprite evaluation with the eight-sprite limit, sprite 0's hit, the skipped dot, the blank flag's race. The console has no RGB palette; the colours are computed from its video signal.
- **Sound** (`apu.*`). Two pulses, triangle, noise and samples, mixed with the console's non-linear curves. Level changes are added as band-limited steps at 48 kHz, so high notes don't alias.
- **Machine** (`nes_machine.*`) wraps it in the interface the other versions use, which is why save states, rewind, run-ahead and netplay needed nothing new.

### 18.4 The game
A is gas and picks in menus, B is nitro, Start begins. After the title comes a choice of one to four players, then names (ending with FINISH), flags and the race. What it keeps in RAM is in [nes-ram-map.md](nes-ram-map.md).

### 18.5 How it was checked
- Unit tests, which need no game files: the 151 documented instructions, 300 random cases each, against the 65816 core's emulation mode (which passes the public 65816 tests); every opcode's cycle count; bus traces; interrupt timing; the picture pixel by pixel on made-up tiles; each sound channel's pitch, length, envelope and sweep; and a small made-up cartridge that switches banks, copies sprites and reads four pads.
- `offroad_tests --nes <dump> [folder]` drives the real game from the title into a race and uses a nitro there, checks that save states replay identically over 20 seconds of racing, and runs three consoles over a bad link for 2,400 frames, identical to a plain run.
- The demo ran for 24,000 frames with its screens drawn as they should be. A frame took about 0.9 ms on the development PC, and 0.4 ms since 11f.
- In the app: the main menu, a race, save and load, rewind, two frames of run-ahead, switching versions, and three copies online up to the name screen.
- Not tried: the sound by ear against a real console, real controllers, other dumps, and the public 6502 test suites.

### 18.6 Recompiled code
`src/recomp/m6502_*` follows the 65816's (14.4). A 32 KB bank of the ROM is one unit, one C function over `m6502_sem.h`, the header the interpreter is built on too.
- **Finding code.** Discovery starts from each bank's NMI, reset and IRQ vectors and follows branches, jumps and calls. The 6502 has no register widths to track, so code is known by its place in the ROM alone. Indirect jumps and returns after a change of bank are found while playing, recorded in `versions/nes-usa/codemap.txt` and compiled in the background. From the vectors alone it finds 5,312 instructions; after a race, about 11,200.
- **Changing banks.** The bank register is anywhere in ROM, so an instruction that could write there (its address is known not to be, or isn't) checks afterwards whether its own bank is still in place, and leaves if it isn't.
- **Interrupts.** The chip looks at its interrupt lines every cycle and acts a cycle late. Recompiled instructions keep the same two looks (`poll`, `poll_before`) and leave when an interrupt is due; the interpreter takes it.
- **Plain accesses.** Reads of RAM and ROM and writes to RAM happen in place while nothing else is due, in the interpreter and in recompiled code alike, and an instruction's reads of its own bytes are one step.

How it was checked. Every opcode, the undocumented ones too, runs 200 times from random states with the interrupt lines moving in the middle of it, against the interpreter: the same registers and the same bus accesses in the same order. `offroad_tests --nes <dump>` runs two consoles side by side, one recompiled, through a scripted race and then random controls for three players: the whole state, the picture and the sound are the same after every frame. `OFFROAD_NES_FRAMES` and `OFFROAD_NES_SEED` make that longer or different. The catching up was compared with release 0.7.0 frame by frame in the same way, and has unit tests of its own against stepping one dot or cycle at a time.

What it brings. The game runs only about 9,300 instructions a frame and most of the time goes to the picture, so recompiled code is no faster than the interpreter here: both take about 0.4 ms a frame on the development PC. The time saved since 0.7.0 comes from the catching up.

### 18.7 Events from RAM
`src/machine/nes/nes_ram.*` reads the fields in [nes-ram-map.md](nes-ram-map.md) after each frame and reports what players do, as the other versions' watchers do. Unlike the SNES game, this one records each truck's contact and time in the air, so landings, wall hits and bumps rumble too. Its achievement events start with `nes_`, and its money goes to leaderboard 3.

How it was checked. Unit tests on made-up RAM; `offroad_tests --nes <dump>` runs the demo for 20,000 frames, which must report nothing, and a whole race with the game's own driver on player 1's truck, whose laps, place and money must agree. In the app: a race to its podium, a pause, and a rewind during a race. Not tried: the feel of the rumble on a real controller.

### 18.8 What the other versions have
- **Four players.** The machine had four pads from 11b; the app, the settings, the Players page and online play went from three seats to four. A session is sized by its machine's players, but its packets name at least three seats, as 0.7.0's do, so arcade and SNES sessions still connect to 0.7.0: tried with the two releases on one computer, each as host and as guest. An NES session has another name than before (`nes4`), so it won't connect to a three-seat one.
- **Mods** patch the `.nes` file, header included, before it's loaded, and the patched game is recompiled like the plain one.
- **Music and effects** are told apart by the sound program's own slots ([nes-ram-map.md](nes-ram-map.md), Sound program).
- **HD packs.** The picture chip records the tile, row and column of each pixel it draws, in the same form as the SNES's. The tiles are in RAM, so they are named as they are at that dot.
- **Time Trial** runs the first race on a chosen layout, with the other trucks out of sight (nes-ram-map.md, Time Trial).

How it was checked. `offroad_tests --nes <dump>`: music alone and effects alone add up to the whole; a 1x and a 3x pack made from a run's own tiles give back the same frames; all 16 Time Trial start lines and three whole runs, the others never drawn or heard; four copies over a made-up network agree with a plain run. In the app, with scripted keys: a trial to its finish, its ghost, the 100-second limit, a tile pack, a mod that changes the first race, and the Players and Sound pages. Not tried: four real controllers, four real computers, a person driving.

## Sources
- SNES: Wikipedia, "Super Off Road" (https://en.wikipedia.com/wiki/Super_Off-Road); SNES Central (https://snescentral.com/article.php?id=0678); MobyGames, *Super Off Road: The Baja* (https://mobygames.com/game/47253/super-off-road-the-baja)
- MAME: `leland.cpp`, `leland.h`, `leland_m.cpp`, `leland_v.cpp`, `leland_a.cpp`, `leland_a.h` at https://github.com/mamedev/mame/tree/master/src/mame/cinematronics
- RecompLauncher: https://recomplauncher.com/ , https://github.com/elripalda/RecompLauncher (`docs/DEVELOPERS.md`)
- Recomp Achievements: https://github.com/elripalda/RecompAchievements (`README`, `docs/SPEC.md`, `docs/retroachievements.md`), https://recomplauncher.com/pc/achievements , https://recomplauncher.com/schema/recomplauncher.json
- SDL: https://github.com/libsdl-org/SDL/releases , https://github.com/libsdl-org/SDL/blob/main/src/joystick/hidapi/SDL_hidapi_steam_triton.c
- Valve: https://partner.steamgames.com/doc/steamhardware/steammachine , https://partner.steamgames.com/doc/steamhardware/recommendations , https://partner.steamgames.com/doc/features/steam_controller/getting_started_for_devs , https://partner.steamgames.com/doc/store/application/platforms/linux

## 19. Phase 12: every version

### 19.1 The releases
No-Intro's public lists name these releases; the SHA-1s are of the ROM without a copier or iNES header. Every one has been through `offroad_tests` with a real dump.

| Release | Size | SHA-1 | Checked with a dump |
|---|---|---|---|
| SNES, USA | 524,288 | `1784c53c1b60047337109a5a9bf6a638d77b4219` | yes |
| SNES, Europe | 524,288 | `51066be2f620798efdc96f937aa3407c51118904` | yes |
| SNES, Japan | 524,288 | `ce9c7bbba7a7259c063ce921ee5f149d507f510b` | yes |
| NES, USA | 131,072 | `61df677041a4899a8cd6eeeb1f789a2c70adb482` | yes |
| NES, Europe | 131,072 | `e83443c990d36dd3c851a317fafc87f2abf4a944` | yes |

A dump that isn't listed still loads when it says it is the game: the SNES header's title and checksum, or the NES credit text.

### 19.2 The 50 Hz consoles
| | SNES | NES |
|---|---|---|
| Master clock | 21,281,370 Hz | 26,601,712 Hz |
| Lines in a frame | 312 | 312 |
| Frames a second | 50.007 | 50.007 |
| Picture | status bit 4 of `$213F` set | 3.2 dots to a CPU cycle, no dropped dot, red and green emphasis swapped |
| Sound | its own clock, as in the USA | CPU clock 1,662,607 Hz; its own noise, sample and frame-counter tables |

Which console a cartridge is for: the known dump, else the SNES header's region byte (2 to 12, or 17), else the NES 2.0 header's timing or the old header's TV bit.

### 19.3 Finding the game's variables
`snes_marks.h` and `nes_marks.h` hold short runs of instructions that use each address the port reads, as hashes with the addresses left out. At load every place in the ROM is compared (`machine/code_marks.h`), and each match gives the address that ROM uses. The map is known when every variable is found where `snes_ram.h` or `nes_ram.h` says. The lists of races and the NES's table of screens may be anywhere: they are used where they are found. Otherwise everything that reads the game's memory is off. In the real European and Japanese dumps every variable was found where the USA one keeps it. Leaderboards take times only from the USA cartridges and arcade revision 4: the game's clock counts frames, so a 50 Hz race reads the same time while taking a fifth longer, and the Japanese cartridge and revision 3 drive at another pace (on Wipeout the same computer truck takes 1:01.04 in the Japanese cartridge and 1:02.03 in the USA one; Ironman 1:11.42 in revision 3 and 1:17.06 in revision 4).

### 19.4 Tests without the cartridges
Before the dumps were at hand, the USA games stood in, and these tests remain. They stand in for the others: marked as European, run at 50 Hz, and on the SNES with the list of races moved elsewhere and the old one spoiled. Time trials, ghosts, online play and the recompiled code must all work as at 60 Hz, and a ROM with a variable moved must be noticed.

## 20. Phase 13: a track builder

Findings from the arcade game, revision 4, and how the port uses them. [track-builder.md](track-builder.md) is the player's guide and has the track file's format.

### 20.1 What a track is
All of a track is data: the race code looks it up by layout number (E045) and holds nothing about a track except the screen offset of layouts 0 and 3 and some special handling of layout 0. A track put in the place of layouts 1, 2 or 4 to 7, in the port's copy of the ROM, needs no change to the code. The tables are in [ram-map.md](ram-map.md), "What a track is made of".

| Part | Size | Can be worked out from a drawn road? |
|---|---|---|
| Ground: 44 by 44 cells, each flat, or split into four triangles | 5 to 13 KB | yes |
| Walls: cells that rise 64 units in one step | in the ground | yes |
| Lap zones, with the distance round the lap | 7 bytes each, 14 to 25 of them | yes |
| The line the computer trucks drive | 100 to 200 bytes | yes |
| Starting grid, money and nitro places | under 100 bytes | yes |
| Lap board, track name, starter | 2 to 4 bytes each | yes |
| Flags, pennants, scenery drawn over trucks | 8 bytes each | optional; may be empty |
| Picture | the port draws it | yes |

The ground needs a 32 KB bank of the ROM copy while the track is in use (bank 7, which holds the ground of layouts 5 to 7), and it must be put back afterwards. The smaller lists fit in unused ROM at D1B9 and 8FF0.

### 20.2 What was tried
A road drawn as a loop of points was turned into every part above by a script and raced by the game's own code.

- **1,000 random tracks** of 85 to 135 cells a lap, with jumps, ridges, dips, bumps and water, driven by four computer trucks: all 1,000 races finished. An earlier 440 had two that hung (20.3).
- **A player's truck**, steered by a script, finished a race and a Time Trial on a new track. The game timed both, and after the race went on to the winners' page, the Speed Shop and the next race.
- **The picture** was drawn from the heights and put behind the game's own trucks, lap board and a newly made name sprite.

| Tried | Result |
|---|---|
| Road 4 cells wide or less | no truck gets round |
| Road 5 cells wide | finishes, but slowly and against the walls; 6 or more is right, 7 to 8 is typical |
| Jumps and ridges 10 to 45 high | all finish |
| Dips to 40 deep | all finish |
| Bumps all the way round | finishes |
| Figure of eight, crossing on the level | finishes; trucks sometimes take the wrong arm and come back |

### 20.3 Rules a builder must keep
- **With the game's own wall code, no notch or spur in a wall narrower than two cells.** It pushes a truck out and looks again until it is clear, so a truck in such a notch is pushed from side to side for ever and the game hangs. The port's wall code (20.5) does away with this rule: walls can be any shape.
- **No steep cell without a direction.** A wall whose normal is nearly upright but below the wall limit hangs it too. The port keeps the road's normals at the limit, 26 (hex), or above.
- **One height to a place**, so no bridges or tunnels.
- **One screen** in the game's own picture: there is no scrolling. The world itself can be larger (20.4).
- **The start on a level straight along X.** The four trucks need about five cells of it.
- **Four laps and four trucks**, as in the game.

Water only splashes. It does not slow a truck: laps were the same to the frame with and without it.

### 20.4 Wider and larger tracks
The original world is 44 by 44 cells, the size of the 4:3 screen. Nothing in the race code holds it there but four limits in the code (B565, B56B, B5A7, B5AD) and the table of rows at A400, which is data. With those changed in the port's copy of the ROM, random tracks were raced by four computer trucks, on the game's own code:

| World | For | Finished | Lap |
|---|---|---|---|
| 44 by 44 | 4:3, as now | 1,000 of 1,000 | 85 to 135 cells |
| 62 by 44 | a whole 16:9 screen | 100 of 100 | 106 to 160 cells in the first six |
| 64 by 64 | larger than a screen, about twice the ground | 100 of 100 | 184 to 249 cells in the first twelve |

64 by 64 is the limit: the computer trucks' line keeps its places in six bits, and the distance round a lap is one byte, so at most 255 cells. The ground took up to 20 KB of the 30 KB there is.

The port has 44 by 44 and 62 by 44. What a larger world needs from it:
- **Draw the whole picture.** The game's own stays 320 by 240. On a wide track the port draws the ground, and past the 320th pixel the trucks, dust and shadows too, from the game's list of sprites.
- **Follow the truck** on a 64 by 64 track, or show it all smaller. 62 by 44 needs neither.
- **Keep money and nitro in the old area**: their places are screen bytes.

### 20.5 In the port
A track is a description (`src/track/custom_track.h`): corners, widths, and pieces along the road or at a place. `build()` makes it into a picture and a list of bytes to change in the port's copy of the ROM, and `set_custom_track()` puts them in. The track stands in for layout 7, with its ground in bank 7, and the game's own bytes are put back afterwards.

- **One drawing for both.** The road's heights, its edges and its water are worked out once, eight points to a cell each way (`src/track/track_field.cpp`). The picture and the ground both come from them, so a truck meets a wall where it is seen.
- **Walls.** Each is a quarter of a cell, its normal pointing to the nearest of the road, in one of 128 directions. The game's code would round that to one of 8 and move the truck by whole cells ([ram-map.md](ram-map.md), "What a track is made of"), which threw trucks off at wild angles on a curve. So on these tracks only, BC44 and BCAD jump to a short Z80 routine in unused ROM at D200. It moves the truck out along the normal, an eighth of a cell at a time, plays the sound once a truck and update, finds the wall's angle in a table and goes on at BDAB, the game's own. As every step out is one nearer the road, a truck can't be pushed to and fro for ever.
- **Recompiled code.** The bytes of code that change are listed in the built track (`code_bytes`). Recompiled code that holds any of them is left to the interpreter while the track is in; the rest runs as before.
- **Wide worlds** change the edges at B565 and B56B and the table of rows at A400.
- **Save states** know their track by a hash of the bytes it puts in the ROM.
- **HD.** `src/track/track_hd.cpp` paints the track for the HD view from the same field: each pixel of a picture six times the game's size is traced down the line of sight and lit by the sun and sky the 3D trucks are lit by, with soft shadows and the sky hidden by walls nearby. The walls stand where the game has them, from the road's edge out, a little thicker so their round tops show, and run level over rows of logs instead of going up and down with each. It takes about a second, on threads of its own, and becomes a scene made in memory (`HdScenes::make`) with the trucks of the pack's Wipeout scene. The machine names it by the track's hash and gives the game's own pixels over the whole picture, with the lap board where the track put it.

Walls before and after the routine, with scripted trucks driven into them on six tracks:

| | Game's own wall code, thin walls smoothed away | The port's |
|---|---|---|
| Bounces more than 30 degrees off the wall's line | 19 to 51% by track | 0 to 2% |
| Runs that ended through a wall | 165, all on one track | 0 |

Then 600 random tracks, many of them folded back on themselves: 115 were refused, with the reason, for a lap too long or a road off the screen. Four computer trucks raced the other 485. None hung; 470 finished, and in 15 the trucks jammed in tight hairpins.

### 20.6 Stages
1. **In the port** (done): a track file raced in Time Trial, recompiled, with the picture drawn by the port, 4:3 or widescreen. The original tracks come back untouched.
2. **The editor** (done): `src/track/track_edit.cpp` holds what can be done to a track, with undo, and `src/app/track_builder.cpp` the page, the mouse and the controller.
3. **HD pictures** (done): painted by the port as a track loads.
4. **Next**: full races against the computer trucks, and online play, which needs the same track on every computer. A world of 64 by 64, larger than the screen, would need a picture that follows the truck.

Open question: whether the SNES and NES versions could take a track; their formats have not been looked at.
