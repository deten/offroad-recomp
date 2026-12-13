# RAM map (arcade, rev 4)

What the game keeps in the master Z80's RAM (0xE000–0xEFFF), as far as the port uses it. Every field was found by recording RAM over scripted sessions and comparing it with what the screen showed at the same frames: coin and start, gas held, nitro pressed at known frames, a second player, continues, and an hour of attract mode. The code is in `src/machine/leland/offroad_ram.*`, and `offroad_tests --romset` checks the events over a scripted race.

The headless runner does the recording: `OFFROAD_INPUTS` scripts the controls, `OFFROAD_RAMDUMP` writes both CPUs' RAM after every frame, `OFFROAD_WATCH` prints changes of chosen bytes and `OFFROAD_SOUNDCMDS` logs the commands sent to the sound board. `OFFROAD_ROMDUMP` writes the program ROMs as the machine maps them, for reading the code around a sound command.

## Game state

| Address | Meaning | How it was confirmed |
|---|---|---|
| E004–E005 | Pointer to the running game-state routine. **0x7889 while a race runs** (demo races too), 0x77C9 between races | Constant through every race of a 160,000-frame session (19 races, 7 tracks) and an hour of demo races; never 0x7889 outside them |
| E03E | 1 in attract mode; 0 from a coin until game over | Flips at the coin and back after the high-score screen |
| E00E, E010 | Per-track values while racing (E010 also holds small mode values between races) | Each pair seen on only one track, read off the track name on screen |

| E00E | E010 | Track |
|---|---|---|
| 38 | 128 | Fandango |
| 104 | 178 | Huevos Grande |
| 248 | 35 | Sidewinder |
| 26 | 198 | Big Dukes |
| 30 | 212 | Blaster |
| 144 | 34 | Hurricane Gulch |
| 26 | 140 | Cliffhanger |

The game has an eighth track that hasn't come up yet; it shows as an unnamed race.

## Menu cursor

The initials, birthdate, country and Speed Shop screens all move one cursor with the steering spinner.

| Address | Meaning | How it was confirmed |
|---|---|---|
| E166 | Spinner counts gathered toward the next cursor step (stored negated) | One read of 2, 4 or 8 counts leaves 254, 252 or 248 here and moves nothing |
| E16E | Cursor position on the current screen (wraps at either end) | One read of 11 or more counts to the right moves it one place and clears E166; 10 or more to the left moves it back one. Up to 31 counts in one read still move it only one place |

So the port sends 12 counts at once for each tap of an arrow key, D-pad or stick on these screens, repeating while held (`src/input/step_repeat.h`). Sending 6 counts a frame, as it does while racing, moved the cursor every two frames: four places for a short tap.

The game itself has no up or down. For Up and Down the port walks the cursor to the place above or below, one 12-count step at a time, sending each only once the cursor has moved for the last. The game reads the spinner partway through a frame, so steps sent every frame overshoot by one. Each player's panel has its own page: player 1 at E1xx, player 2 at E2xx, player 3 at E3xx. Offsets are within the page (`menu_jump` in `src/machine/leland/offroad_ram.cpp`):

| Offset | Meaning |
|---|---|
| x05-x06 | The panel task's resume address, which tells the screens apart (below) |
| x6E | Cursor on the grids and in the Speed Shop (E16E above) |
| x77 | Cursor on the country list, 0-7 from USA at the top to France |

| Task | Screen | Cursor values, in reading order |
|---|---|---|
| 4653 | Initials | 0-28: A-Z, space, back, SKIP; 5 to a row |
| 4D8A | Birth month | 0-13: JAN-DEC, back, SKIP; 3 to a row |
| 4EF1 | Birth day | 0-32: 1-31, back, SKIP; 5 to a row |
| 508D | Birth year | 30-99, the year itself; 5 to a row |
| 5690 | Country | the list at x77 |
| 4019 | Speed Shop | Left column 0 Nitro, 1 Tires, 2 Shocks; right column 4 Accel, 3 Top Speed, 5 Start Next Race. A step to the right goes clockwise: 0, 4, 3, 5, 2, 1 |

Steering one step to the right adds one to the cursor on the grids and the list.

## Trucks

Four records of 0x100 bytes from E100: red (player 1), yellow (player 2), blue (player 3), grey (Ironman). The HUD's columns are in the same order.

| Offset | Meaning | How it was confirmed |
|---|---|---|
| +68 | Nitros left | Player 1's steps 20 → 19 → 18 → 17 on the frames the HUD does, after nitro presses; carries over between races and goes up when one is bought |
| +72–73 | Money, in thousands of dollars (16-bit) | 0 → 70 at the end of a race that paid "$70,000", → 120 with the $50,000 continue bonus, → 110 after buying a nitro; passes 255 over long sessions |
| +74 | Finishing place, 1–4, set for all trucks when the race ends; 0 while racing | Matches the results screen (player 4th, Ironman 1st) |
| +76 | 1 when a player drives the truck (during a race) | Red only in one-player games, red and yellow in two-player games, none in demo races |
| +77 | 1 when that player has pressed a button to join | 0 for a player who put a coin in but never pressed nitro |
| +86 | Laps completed | Steps at the moment of the lap sound for each truck; the winner reaches 4 |
| +8F | Running order, 0 = leading | Always a permutation of 0–3 across the four trucks; ends matching +74 − 1 |
| +AF | Frames in contact with a wall (0 when clear) | The game's collision code counts it up while a truck rubs a wall and frees the truck at 16 (B74F–B771); it starts within 2 frames of the wall sound (0x21) 207 times out of 234 |
| +09 | Truck number, 0–3 | Constant |
| +34–35 | Vertical speed (16-bit signed, negative while falling) | Copied into the physics workspace at E6A8 while the truck is worked on; the game sends its landing thud (sound 0x20) when this is below −64 and the truck hits the ground (code at B881–B893). The port's landing event uses the same threshold: 8 landings in the test race, each on a 0x20 thud |

## Truck against truck

| Address | Meaning | How it was confirmed |
|---|---|---|
| E676–E67B | One byte per pair of trucks, 1 while those two touch | The collision loop at 4586 walks the pairs in this order: red–yellow, red–blue, red–grey, yellow–grey, blue–grey, blue–yellow. It sets a pair's byte with the bump sound (0x22) and clears it when the trucks part; 58 bumps and 58 bump sounds in the test race |

## Sound commands

The master sends 16-bit commands to the sound board on ports F2 (low byte) and F4 (high byte). The low byte's bits 0–6 pick the effect; bit 7 alternates between commands.

| Effect | Meaning |
|---|---|
| 0x0C | Nitro (2–4 frames after each press) |
| 0x13 | Lap completed (same frame as a truck's +86 stepping) |
| 0x1C–0x1E | Engines, sent continuously while racing |
| 0x20 | Landing thud (truck came down faster than 64) |
| 0x21 | A truck hits a wall |
| 0x22 | Two trucks bump |
| 0x24 | Another impact from the same collision code, not yet tied to a field |
| 0x5E | Menu blip (coin, initials) |
| 0x03, 0x12, 0x51 | Around the finish |
| 0x28 | Set off by a countdown at E713, a timed track effect |

## Sound channels

The sound board mixes six 8-bit DACs and a 10-bit DAC. Logging each one over a race with the gas held and the same race with it released showed that no channel has a fixed role: music and effects take whichever channel is free, and even the 10-bit DAC changes with the driving only part of the time. Sliders for music and effects need the sound board's own program decoded first (its command table and voice allocation). The headless runner's `OFFROAD_MIXLOG` and `OFFROAD_SOLO` options are the tools for that.

## Other versions

Rev 3 and the Track-Pak load and run with the machine differences MAME lists, but nobody has compared their RAM with this map yet. Until then the port reads events only on rev 4.

## Still to find

- Upgrade levels bought in the Speed Shop (tyres, shocks, acceleration, top speed).
- The race time shown on the results screen, for time leaderboards.
- The Track-Pak and rev 3 sets, once those romsets are supported.
