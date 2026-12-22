# RAM map (arcade, rev 4)

What the game keeps in the master Z80's RAM (0xE000–0xEFFF), as far as the port uses it. Every field was found by recording RAM over scripted sessions and comparing it with what the screen showed at the same frames: coin and start, gas held, nitro pressed at known frames, a second player, continues, and an hour of attract mode. The code is in `src/machine/leland/offroad_ram.*`, and `offroad_tests --romset` checks the events over a scripted race.

The headless runner does the recording: `OFFROAD_INPUTS` scripts the controls, `OFFROAD_RAMDUMP` writes both CPUs' RAM after every frame, `OFFROAD_WATCH` prints changes of chosen bytes and `OFFROAD_SOUNDCMDS` logs the commands sent to the sound board. `OFFROAD_ROMDUMP` writes the program ROMs as the machine maps them, for reading the code around a sound command. `OFFROAD_POKE` writes RAM bytes before a chosen frame, and `OFFROAD_FG=1` draws only the CPU-drawn foreground layer (the trucks and text), which made the trucks easy to find on screen.

## Game state

| Address | Meaning | How it was confirmed |
|---|---|---|
| E004–E005 | Pointer to the running game-state routine. **0x7889 while a race runs** (demo races too), 0x77C9 between races | Constant through every race of a 160,000-frame session (19 races, 7 tracks) and an hour of demo races; never 0x7889 outside them |
| E03E | 1 in attract mode; 0 from a coin until game over | Flips at the coin and back after the high-score screen |
| E00E, E010 | The text cursor: where the next characters print (column, row). While racing they are left where the track's name was printed, so each track leaves its own pair; rich presence tells the tracks apart that way, but E045 below is the track itself | The code that prints text sets them (bank 1, 3E6E and 4AF6) |
| E045 | **The track**: bits 0–2 the layout, bit 3 set for the reverse direction | The background's tile bank and scroll are looked up from it as the race loads (4F8E–500F); six demo races gave Fandango 4, Huevos Grande 6 and 14, Sidewinder 2 and 10, Big Dukes 1 |
| E513–E514 | Races started since power-on, demo races included | Steps by one at each race (36FE) |
| E515–E516 | **The race clock**, in ticks of two frames (33 a second, as the game counts them): 0 at the green light, stopped when the race ends | 2,946 when the race ended; the results screen showed the winner's 89.21 s, 2,944 ticks |
| E517–E518 | The race clock when the race started: the demo races don't set the clock back, and the code at 4E63 takes this off it | 2,945 in a demo race whose board showed 10.4 with the clock at 3,290 |
| E7E5–E7E7 | The lap board's clock, as the characters it shows: tenths, seconds, tens of seconds, "!" for a place left empty. It counts on its own (4CDA) and goes on from 99.9 to 00.0. Now and then the game paints the board and the track's name again, as sprites (44E7 and 44D7, and 40A4 to 4174) | Read beside the board through whole races |
| E684–E685 | The winner's time in clock ticks, written as the winner crosses the line (also into each truck's +94) | 2,944 = 89.21 s × 33, the time on the results screen |
| E6E3–E6E4 | The next entry of the race order (below) | 54CA at the start of a game, one more after each race |

The pairs left in E00E and E010 on each track:

| E00E | E010 | Track |
|---|---|---|
| 38 | 128 | Fandango |
| 104 | 178 | Huevos Grande |
| 248 | 35 | Sidewinder |
| 26 | 198 | Big Dukes |
| 30 | 212 | Blaster |
| 144 | 34 | Hurricane Gulch |
| 26 | 140 | Cliffhanger |

The eighth track, Wipeout (entries 07 and 0F of the race order below), hadn't come up in a scripted session, so it has no pair here and shows as an unnamed race in rich presence. Reading E045 instead would name it.

## Tracks and race order

E045's layouts are numbered as the SNES version numbers its first eight: 0 Blaster, 1 Big Dukes, 2 Sidewinder, 3 Cliffhanger, 4 Fandango, 5 Hurricane Gulch, 6 Huevos Grande, 7 Wipeout, the eighth track (four checked against the demo races, Wipeout by starting a race on it, the rest from the SNES table). Adding 8 runs the layout the other way.

The order of races is a list of these bytes at 54CA in the fixed ROM, 32 races long, ending with FF and a jump back to its start: 04 0E 0A 01 06 02 09 00 0A 01 08 0D 09 00 05 0B 08 0D 03 07 05 0B 0F 0C 03 07 04 0E 0F 0C 06 02. Each of the 16 values is in it. As a race loads, the routine at 5311 takes the entry E6E3 points to (an entry with bit 7 set is a jump, its next two bytes the new address) and the race runs it. The demo races walk the same list.

Time Trial uses the list's first entry instead: it is data, read through the bank at 2000–9FFF while bank 0 is selected, so changing the byte at 54CA in the port's copy of the ROM picks the first race of the next game without touching any code (recompiled code is unaffected). The port puts the byte back after the trial.

Pointing E6E3 at another entry between races picks the next race's track: set to 54DD (07) on the continue screen, the next race ran on Wipeout, named on screen. The first race of a game can't be picked that way: the routines at 0317 and 5510 put 54CA back in E6E3 in the same frame the list is read. A Time Trial would change those two `LD HL,54CA` instructions to point at a few bytes of RAM holding the chosen track, then FF and 54CA. E9E9–EF47 stayed 0 throughout a game and 45,000 frames of attract mode, so it is a candidate for those bytes.

### What a track is made of

Found in the code and checked by racing tracks made from nothing ([phase0-research.md](phase0-research.md), section 20). Tables of 8 are by layout; tables of 16 hold the reversed layouts after the first eight. Addresses from 2000 to 9FFF are in bank 0 unless said otherwise. A cell is 8 units, 1/44 of the world each way; X runs right and Y away.

| Table | Entries | Holds |
|---|---|---|
| 54C2 | 8 bytes | Bank of the ground data |
| 531E | 8 words | The ground: 44 by 44 words, row by row from Y 0, each the address of a surface. With bit 0 set it is the address of four words instead, a surface for each quarter of the cell (near, right, left, far) |
| 548E, 549E, 54AE | 8 words, 8 words, 8 bytes | The picture's scroll across and down, and its bank |
| 0399 | 8 words | Palette |
| 54BA | 8 bytes | Music |
| 5356, 53F6, 544E | 16 words | Lists of the four trucks' starting X, Y and height |
| 532E | 16 words | List of their starting directions (bytes; 0 is +X, 80 is −X) |
| A8F4 | 16 words | Lap zones, 7 bytes each: first and last X cell, first and last Y cell, distance at its start, length (corners), kind. Kinds 0 to 3 run straight along +X, +Y, −X, −Y; 4 to 11 are corners. Bit 7 of the kind marks the last |
| 7B02 | 16 words | The computer trucks' line (below) |
| 3F06 | 16 words | Money and nitro places, 3 bytes each: half the screen X, screen Y, depth. FF ends the list |
| B1DF, B30D | 16 words | Pennants and flags, 8 bytes each: the cells that strike it, depth, screen X and Y. A first byte with bit 7 ends the list |
| 4087 | 16 words | Scenery drawn over the trucks, 8 bytes each: X, Y, flags, depth, sprite. A second byte of 80 ends the list |
| 41A4, 41C4, 41E4 | 16 words, 16 words, 16 bytes | The starter's X, Y and kind |
| 4D24, 4D34 | 8 words | The lap board's X and Y |
| 4D44, 4D54, 4D6C | 8 words, 8 bytes, 8 words | The track name's X and Y, and its sprite |

A surface is 4 bytes: the normal's X, Y and Z (its length about 127), then the height at the cell's near left corner. Bit 7 of Z is water, which splashes but does not slow a truck. A surface whose Z is below 26 (hex) is a wall.

How a truck meets a wall (the fixed ROM, revision 4; all numbers hex unless said otherwise):

| Code | Does |
|---|---|
| B5CD–B74F | Tests the truck's four wheels one by one: points about a cell out, 45 and 135 degrees to each side of the way it faces. If the surface under one is a wall, calls BC44 and tests the same wheel again, until it is clear |
| B470 | Finds the surface under a point: B, C and A are its normal's X, Y and Z. Called from B5CD–B74F only |
| BC44 | The truck has met a wall: marks E73E, plays sound 21 and sees to the flags |
| BCAD | Halves the normal's X and Y and compares each with 13, which leaves one of 8 directions. Moves the truck (E688 its X, E68A its Y, in cells with 8 bits of fraction) to the cell's edge, or to its diagonal, and puts the direction's angle in B: 0 is +X, 40 is +Y, 100 to the turn |
| BDAB | Turns the truck by the angle in B, which can be any. If its direction (E6AD) is already within 40 of B, nothing changes. A glancing hit sets the direction to B plus or minus 38, 11 degrees (decimal) off the wall's line |
| BE55 | A hit within about 22 degrees (decimal) of square on sends the truck back instead: its speed (E6B0) becomes D800 |

So the game knows walls at 8 angles only, and moves a truck out by whole cells. Its own tracks are made to suit: their slanted walls are cells cut along the diagonal, half level road and half one wall at 45 degrees. [phase0-research.md](phase0-research.md), section 20.5, has what the port does for walls at other angles.

The computer trucks' line is a list of cells to steer for, 2 bytes each (X, Y), with these commands among them:

| Bytes | Meaning |
|---|---|
| 80 a b | The cells that follow are for lap zones a to b |
| 81 address | Go on from there |
| 82 x x | Speed the grey truck up or down by how far the leading player is ahead |
| 83 n, 84 n | Set two values for the truck, usually 28 and 7F (hex); what each does is not pinned down |
| 85 a b | Use a nitro in zones a to b when behind |
| 87 | End |
| 40 a b address, 41 n address, 42 a b address | Go there by zone, by chance, or by the truck's skill |

## Menu cursor

The initials, birthdate, country and Speed Shop screens all move one cursor with the steering spinner.

| Address | Meaning | How it was confirmed |
|---|---|---|
| E166 | Spinner counts gathered toward the next cursor step (stored negated) | One read of 2, 4 or 8 counts leaves 254, 252 or 248 here and moves nothing |
| E16E | Cursor position on the current screen (wraps at either end) | One read of 11 or more counts to the right moves it one place and clears E166; 10 or more to the left moves it back one. Up to 31 counts in one read still move it only one place |

So the port sends 12 counts at once for each tap of an arrow key, D-pad or stick on these screens, repeating while held (`src/input/step_repeat.h`). Sending 6 counts a frame, as it does while racing, moved the cursor every two frames: four places for a short tap.

The game itself has no up or down. For Up and Down the port walks the cursor to the place above or below, one 12-count step at a time, sending each only once the cursor has moved for the last. It runs the walk's frames before drawing the next picture, so the cursor appears at its new place at once. Writing the cursor byte directly doesn't work: the game erases its cursor box where the cursor is when it next steps, so the old box would stay on screen. The game reads the spinner partway through a frame, so steps sent every frame overshoot by one. Each player's panel has its own page: player 1 at E1xx, player 2 at E2xx, player 3 at E3xx. Offsets are within the page (`menu_jump` in `src/machine/leland/offroad_ram.cpp`):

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
| 508D | Birth year | 0-99, the year itself; 5 to a row. The list opens on 30-99; moving past 30 or 69 hands the screen to task 4FFB for about 30 frames while it redraws the list scrolled |
| 5690 | Country | the list at x77 |
| 4019 | Speed Shop | Left column 0 Nitro, 1 Tires, 2 Shocks; right column 4 Accel, 3 Top Speed, 5 Start Next Race. A step to the right goes clockwise: 0, 4, 3, 5, 2, 1 |

Steering one step to the right adds one to the cursor on the grids and the list.

## Player records

The initials and birthdate identify a returning player. The battery RAM, mapped at A000 in bank 1 of port F0, holds 165 records of 99 bytes from A02C. After the entry screens the routine at 26E1 looks for a record whose initials, month, day and year match the player's (record bytes 2–7) and loads it into the player's truck record; a new player takes the least recently used one (2911). A player who skips the birthdate is matched by truck instead of day. Nothing found computes an age: the year is only part of the key.

The year screen scrolls a list of 00–99 (the text rows at bank 1 5293): it opens on 30–99 with the cursor on 57, and moving up past 30 shows 00–69. So a player born in 2000 or later can already pick 00–29 for their year; the screen just doesn't show those years until the cursor moves up to them.

## Trucks

Four records of 0x100 bytes from E100: red (player 1), yellow (player 2), blue (player 3), grey (Ironman). The HUD's columns are in the same order.

| Offset | Meaning | How it was confirmed |
|---|---|---|
| +68 | Nitros left | Player 1's steps 20 → 19 → 18 → 17 on the frames the HUD does, after nitro presses; carries over between races and goes up when one is bought |
| +69–6C | Upgrades bought: tyres, shocks, top speed, acceleration | Each goes from 0 to 1 when that part is bought in the Speed Shop, as the money falls by its price (40, 60, 100 and 80 thousand) |
| +72–73 | Money, in thousands of dollars (16-bit) | 0 → 70 at the end of a race that paid "$70,000", → 120 with the $50,000 continue bonus, → 110 after buying a nitro; passes 255 over long sessions |
| +74 | Finishing place, 1–4, set for all trucks when the race ends; 0 while racing | Matches the results screen (player 4th, Ironman 1st) |
| +76 | 1 when a player drives the truck (during a race) | Red only in one-player games, red and yellow in two-player games, none in demo races |
| +77 | 1 when that player has pressed a button to join | 0 for a player who put a coin in but never pressed nitro |
| +86 | Laps completed | Steps at the moment of the lap sound for each truck; the winner reaches 4 |
| +8F | Running order, 0 = leading | Always a permutation of 0–3 across the four trucks; ends matching +74 − 1 |
| +AF | Frames in contact with a wall (0 when clear) | The game's collision code counts it up while a truck rubs a wall and frees the truck at 16 (B74F–B771); it starts within 2 frames of the wall sound (0x21) 207 times out of 234 |
| +09 | Truck number, 0–3 | Constant |
| +0E–0F | The truck's routine, called once per update by the race loop (50C6–50FB) | 515F as the race loads (it places the truck on the grid), then 521D for every truck in a race. Pointing the three computer trucks' routines at a RET (0328) froze them: the race went on with the player alone, but one frozen truck stayed drawn |
| +14–15, +16–17, +18–19 | Position: X, Y and height, in 1/32 pixel (height signed) | Updated every other frame. On screen, x ≈ X + 0.286 Y + 0.15 height − 68.8 and y ≈ 245 − 0.663 Y − 0.767 height (all in pixels): a least-squares fit to 365 trucks found in the foreground layer over a race, median error 2.4 pixels across and 1 down |
| +1A–1B | Facing (+1B: 0–255 for a full turn) | Follows the direction of travel except in slides (agreement 0.91) |
| +39 | Direction of travel, 0–255 for a full turn, 0 along +X | Agrees with the change in position at 0.98 over 1,893 samples |
| +7B, +7C, +7D | Birth month (1–12), day and year (two digits, 0–99) from the entry screens; the record lookup takes month 0 as skipped | Set as each is picked; the year screen's cursor starts on 57 |
| +94–95 | The winner's time in clock ticks, set for every truck as the race ends | Same as E684 |
| +34–35 | Vertical speed (16-bit signed, negative while falling) | Copied into the physics workspace at E6A8 while the truck is worked on; the game sends its landing thud (sound 0x20) when this is below −64 and the truck hits the ground (code at B881–B893). The port's landing event uses the same threshold: 8 landings in the test race, each on a 0x20 thud |

## Time Trial

How the port races one truck alone (rev 4), from a reset with the battery RAM cleared, a coin at frame 600 and nitro at 700 to join; the entry screens time out and the race loads about 2,650 frames in:

| What | How | How it was confirmed |
|---|---|---|
| The track | The race order's first entry (54CA) changed to the chosen track, as above | E045 took the chosen value as the race loaded, for Wipeout and Fandango, and the track drawn was that one |
| A stock truck | The battery RAM cleared for the trial, so no player record is found and the player starts as a new one; the real records are set aside and put back afterwards, and nothing is saved meanwhile | A unit test fills the records with a pattern, runs a trial and finds them unchanged after |
| The computer trucks | As the race loads, each truck's routine (+0E) is first 515F, which places it on the grid, then 521D for the race. Pointing the three computer trucks' routine at the RET at 0328 while it is still 515F means they are never placed or drawn; their X and Y are set to 7F00, far off any track, so nothing touches them | Frames over a whole race show only the red truck; frozen at 521D instead, a truck was placed and drawn on the grid as it stood |
| The finish | E684 (the winner's time), cleared on the start line, is written as the winner crosses the line for the fourth time; alone, that is the player | With Ironman left racing and the others parked, E684 took 3,028 ticks as he finished, the same frame his laps (+86) reached 4, two frames before the places were set |

The ghost (9d) keeps the player's truck as drawn each frame. The trucks are drawn into the foreground layer, so the port takes the foreground pixels joined to the point the position fit gives (+14), through gaps of a pixel, within 24 pixels; that includes the shadow, and sometimes dust or a flag touching the truck. Pixels drawn in over half of a run's frames are scenery (flags, the start line) and are taken out. Then, for each facing (+1B), the picture with the fewest pixels among those seen at least three times is the truck alone, and every frame with that facing shows it, where it appears in that frame's cut (or at its usual offset from the fit when covered). An Ironman run on Wipeout gave 151 pictures over 5,177 frames, 26 KB saved. `OFFROAD_GHOST_SHEET=<folder>` makes the romset and SNES tests write a run's pictures side by side.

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
| 0x1C–0x1E | Engines, sent continuously while racing. The board acts only on 0x1D, whose high byte sets the engine's pitch; 0x1C and 0x1E do nothing |
| 0x20 | Landing thud (truck came down faster than 64) |
| 0x21 | A truck hits a wall |
| 0x22 | Two trucks bump |
| 0x24 | Another impact from the same collision code, not yet tied to a field |
| 0x15 | Starts the engine sound, as a race loads; 0x1D sets its pitch and 0x19 stops it |
| 0x29 | Coin |
| 0x2C | A choice made in the menus (nitro pressed on the entry screens) |
| 0x50–0x6B | Songs, but 0x51, which stops the music. 0x5E plays on the entry screens, 0x54 from just after a race loads |
| 0x03, 0x12 | Around the finish. 0x03 stops the engine and every sound of priority F9 or less; 0x02 stops them all |
| 0x28 | Set off by a countdown at E713, a timed track effect |

## Sound program

The sound board mixes six 8-bit DACs and a 10-bit DAC, and music and effects take whichever is free, so no DAC has a fixed role. Its program (revision 4, at FABE:0000 in the 80186's ROM) keeps a record of what each one plays, which is how the port gives music and effects their own volumes. Addresses here are in the board's RAM, which the code reaches through DS = 1C00:

| Address | Meaning |
|---|---|
| 0482 + 20·n | Voice n (DAC 0–5). +4 its sample pointer, +8 samples left, +1A the note it plays, +1C its port, +1F its volume |
| 0548 + 28·n | Ten notes for those voices. +1 priority, +2 the sound's number, +24 its voice. A note is put in the voice's record just after its first sample is written, while SI points to it |
| 06DE | The notes mixed into the 10-bit DAC: the first of a list, from six notes of 1A bytes at 06E6. +2 the sound's number, +0C the next note, +0E its script, +10 its sample pointer, +16 its bias |
| 0782 | The 10-bit DAC's resting value: 200 less every listed note's bias. Each sample written is this plus one sample from each note, so this DAC can play music and effects at once |
| 0AE0 | The music player. +6 is 2 while it plays, +1C the song position, +42 its instruments |

- **Commands.** A command's number indexes the table at FABE:3565. 0x50–0x6B (but 0x51 and 0x62) each start a song, of which 17 are tunes of about five seconds and nine play on for longer; 0x51 stops the song. The others start, stop or retune an effect, or do nothing.
- **Sounds.** The table at FABE:39B9 describes each sound by number. The music player starts only 20–26 (instruments) and 27–2E (drums), and no command starts one of those, so **a note is music when its sound's number is 20–2F**.
- **Splitting the 10-bit DAC.** The music's share of a written value is the sum, over the listed music notes, of the sample each has just played less its bias; the rest is effects. A note that has just ended is already off the list while its last sample is still in the sum, so a sum with no effects in it counts as music.

The port knows the program by a hash of its code and leaves any other alone (no separate volumes). `offroad_tests --romset` plays every command's sound alone with the music off and with the effects off: 26 songs (20 in rev 3) and 23 effects, each silent on the other side. In the headless runner, `OFFROAD_SOUNDMIX=<music>,<effects>` sets the two volumes, `OFFROAD_MIXLOG` logs each DAC's activity for each, and `OFFROAD_SOLO` keeps one.

## Other versions

Found by matching each version's code with rev 4's, its addresses left out, then watched in its own races and menus. Whatever isn't listed is where rev 4 keeps it, the trucks' records included. The port has these in `offroad_ram.cpp` (`RamMap`). Nobody has compared the two-player Track-Pak yet, so the port reads nothing there.

| | Rev 4 | Rev 3 | Track-Pak |
|---|---|---|---|
| Race routine (E004) | 7889 | 77FF | 7B39 |
| Outside races | 77C9 | 773D | 7A39 |
| Truck's routine: setting up, then racing | 515F, 521D | 50E3, 51A1 | 5355, 5413 |
| A RET in the fixed ROM | 0328 | 0310 | 032B |
| The order of races (ROM) | 54CA | 544E | 5710 |
| The race order's next entry | E6E3 | E6E3 | E6E6 |
| Race clock | E515 | E515 | E518 |
| The ground's table (ROM, 8 words) and its banks (8 bytes) | 531E, 54C2 | | 5514, 56C8 |
| Pairs of trucks touching | E676 | E676 | E679 |
| Winner's time | E684 | E684 | E687 |
| The physics' workspace | E688 | E688 | E68B |
| Lap board's clock | E7E5 | E7E5 | E7F0 |
| A player's truck (+76) in a race | 1 | 3 | 1 |
| Nitros at the start | 20 | 25 | 20 |
| Screens: choice of truck | | | 5366 |
| Initials | 4653 | 45ED | 320D |
| Month, day, year | 4D8A, 4EF1, 508D | 4D01, 4E68, 5004 | 3D7F, 3EE6, 4082 |
| Year list scrolling | 4FFB | 4F72 | 3FF0 |
| Country | 5690 | 560B | 4685 |
| Speed Shop | 4019 | 3FAF | 2BC9 |
| Sound program (80186 ROM) | FABE0 | FACC0 | FAF70 |
| Its effects start at sound | 30 | 30 | 2B |

- The Track-Pak opens with a choice of truck or dune buggy: E1x6E is 0 for the upper picture and 16 for the lower, and the cursor moves on 20-odd spinner counts instead of 11.
- Its layouts 0 to 7 are Cutoff Pass, Boulder Hill, Redoubt-about, Rio Trio, Leapin' Lizards, Shortcut, Pig Bog and Volcano Valley, the SNES version's other eight in the same order.
- Its grounds are 44 cells across like rev 4's, and rows 43 to 47 are there too, flat. Their heights are the SNES version's less 64, as rev 4's are, except Cutoff Pass's, which are the SNES's less 32.
- Its trucks are drawn where rev 4's would be drawn 3 columns right and 1.5 lines lower (on Cutoff Pass, in the same columns and half a line lower): sprite x = truck x + 0.33203125 × y − 68, y = 242.5 − 0.6640625 × y − 0.75 × height, in track units. Its tracks' pictures stand about 4 lines higher than that.
- The dune buggy's pictures are in banks 0 and 3, the trucks' in A to D as in rev 4. In bank 7, every picture after the money bag is numbered 20 (hex) before rev 4's: the flags, dust, smoke, starter, lap board (44B7, 44C7) and nitro (44D7). The track's name is one picture of bank 4, 40A4 for Cutoff Pass and on by 10 (hex) a layout.
- Its overpasses are blocks: pictures of kind 2 (45CD on Cutoff Pass, 4673 to 4693 on Rio Trio) with no pixels of their own, for which the slave copies the track's back over the trucks. Its slave, with these to paint, takes a frame or two over each list of sprites and starts on the next as soon as it is handed over, so pieces of the last two lists and of the next can be on the screen too.
- Rev 3's tracks are rev 4's. Only the shading of the ground in Big Dukes and Wipeout differs. Its sprites have rev 4's numbers, but for the tracks' names, which are two earlier (4084 to 4154).
- The sound program is the same code in all three, with other sounds and songs: rev 3 has 20 songs, the others 26.

## Still to find

- Each truck's own finishing time: the race ends when the winner finishes, so the others may not have one. Lap times can be read off the race clock (E515) as each truck's laps (+86) step.
- The track records and players' best and average times the results screen shows ("Record (XXX): 99.99", "Avg", "Best"). E984–E994 held BCD 99 99 … through a race, the default record for each track.
- The two-player Track-Pak, once someone has that romset.
