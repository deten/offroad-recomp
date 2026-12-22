# RAM map (SNES, Super Off Road USA)

What the SNES game keeps in WRAM (bank $7E), as far as the port uses it. Each field was found by recording WRAM over scripted games, comparing it with the screen at the same frames, and then reading the code that writes it. The scripted games covered one and two players, a nitro fired and bought, a lost race with its continue screen, game over, eleven minutes of the title's demo races, and races forced onto each track. The code is in `src/machine/snes/snes_ram.*`, and `offroad_tests --snes <dump>` prints the events it reads over its scripted game.

The test runner does the recording. `OFFROAD_SNES_PRESSES` scripts both pads (`frame:buttons:frames[:pad]`), and `OFFROAD_SNES_NOGAS` leaves out its usual held accelerator. `OFFROAD_SNES_FRAMES` sets the length, `OFFROAD_SNES_TRACE` writes WRAM after every frame, `OFFROAD_SNES_WRAM` writes it at each checkpoint, `OFFROAD_SNES_POKE` writes bytes at chosen frames, `OFFROAD_SNES_WATCH` prints each write to chosen bytes with the instruction that made it, and `OFFROAD_SNES_PCS` counts how often each instruction runs over chosen frames.

## Game state

| Address | Meaning | How it was confirmed |
|---|---|---|
| 0083 | The screen running. **$1F while a race is on**, paused too; 5 for the results and the screens after them; $15 for name entry, the Speed Shop and the continue screen | Constant through every race; pausing shows STOP! and leaves it at $1F |
| 0558 | A bit per driver a player has joined as (1 with one player, 3 with two); **0 on the title and in its demo** | Set by Select on each pad; cleared at game over |
| 0006 | A bit per driver a player races in this race, set as it loads; 0 in the demo | 1 with one player, 3 with two. The demo's code stores 0, and the code that sends sound effects skips them while it is 0 |
| 001C | Race number in the championship, from 0 (up to 63) | The code after each race adds 1 and looks up the track |
| 001B | Track layout, 0–15, from a 64-entry table at $00:8216 indexed by the race number | Writing the race number before a race loads gives the table's track, checked for all 16 |
| 00D0 | 1 when the race runs the track the other way (bit 7 of the table entry) | Race 8 starts on Blaster from the other side of the line, trucks facing the other way |
| 06C3–06C5 | The race clock: three BCD bytes, lowest first, read as 06C5 06C4 . 06C3 in tenths of a second (0684.96 is 68.496 s). It counts from the race loading and **stops when the winner finishes** | At the finish it read 0684.96 and the results screen showed "Finish Time: 68.4"; the HUD's clock shows the same tenths |

The demo cycles through Fandango, Huevos Grande, Sidewinder and Big Dukes with its own counter ($0637), gives every truck 99 nitros, and leaves 0006 at 0.

| 001B | Track | 001B | Track |
|---|---|---|---|
| 0 | Blaster | 8 | Cutoff Pass |
| 1 | Big Dukes | 9 | Boulder Hill |
| 2 | Sidewinder | 10 | Redoubt-about |
| 3 | Cliffhanger | 11 | Rio Trio |
| 4 | Fandango | 12 | Leapin' Lizards |
| 5 | Hurricane Gulch | 13 | Shortcut |
| 6 | Huevos Grande | 14 | Pig Bog |
| 7 | Wipeout | 15 | Volcano Valley |

The names are read off the screen in each race. The first seven are the arcade's tracks.

## Random numbers

004D–0051 hold the game's random numbers: the routine at $00:99C2 shifts the five bytes along and mixes two of them into 004D. Nothing in the game ever sets them, so they start as whatever a console's memory held when it was switched on. From all zeros every number is 0 for good, and the port's memory starts as zeros, so it puts $55 in the five bytes at power-on (and after loading a state from a release that didn't).

What they decide, at each checkpoint a computer's truck passes ($00:A5FB):

- **Its speed.** 0627 + d goes up or down a step towards its target, 0797 + d. The targets are set from the players' upgrades ($00:A58B): Ironman's is two above the best player's, up to 7, and the others' are one below the players'.
- **A nitro.** At the target, there is a chance of pressing every button for a frame ($00:A664), Y with them. The faster the truck, the likelier, and most of all with just one player ahead of it; with none ahead it only happens on the last lap.
- **How far it strays** from the line it follows (04D9 + d, $00:8A37).

How it was confirmed: in twelve races each way against the same scripted player, no computer truck used a nitro from zeros and the grey one won one and came last in three; with the bytes set they all did, and it won all twelve. `offroad_tests --snes` checks that they do.

In Time Trial the port leaves the bytes at zero, so that every run is the same race and earlier best times stay comparable.

## Drivers

Four drivers: red, blue, yellow and grey. Players drive the first two (pad 1 the red, pad 2 the blue); the others are the computer's.

| Address | Meaning | How it was confirmed |
|---|---|---|
| 04E5 + d | The lap being run, 1–4; 5 once the driver has finished | Matches the HUD's lap row |
| 061B + d | Nitros, two BCD digits | Matches the HUD's nitro row; drops by 1 as Y fires one, rises with pickups and purchases. Players start with none, the computer with 15 |
| 062F–0632 | The drivers in running order, leader first | Updated as trucks pass checkpoints; at the end of a race it is the podium's order |
| 0562 + 6d | Money: six bytes, one decimal digit each, highest first | $100,000 is 01 00 00 00 00 00; a $10K nitro takes it to 00 09 00 … |

Positions, per driver d:

| Address | Meaning | How it was confirmed |
|---|---|---|
| 0439 + 2d | X on screen, 16 bits | Equal to the x of the driver's shadow sprite in the sprite table copy (0340 + 4d) through a race (correlation 1.0) |
| 0479 + d | Y of the truck on the ground | The sprite's y (0341 + 4d) is this plus or minus up to 7 as the truck bounces and jumps (correlation 1.0) |
| 0340 + 4d | The driver's **shadow** in the copy of the sprite table: x, y, tile, attributes | Drawn from it, it is the dark shape under the truck; palette 4 |
| (sprite table) | The truck itself: a large sprite of tile 2d in palette d (red 0, blue 1, yellow 2, grey 3); its shadow is the same tile in palette 4. The game sorts the sprite table by height each frame, so where they sit in it changes | Decoded from the sprite table over a race, the red truck's sprite was the red truck on every frame, with its shadow under it; the tile is reloaded with the picture for its facing |
| 04E9 + 2d | X on the track, 16 bits | Changes as the truck drives and holds while it waits on the grid; writing it moves the truck, and the screen x (0439) follows |
| 04F1 + 2d | Y on the track, 16 bits | As for X |
| 0501 + 2d | Speed, 16 bits | 0 on the grid, rising as the gas is held |

## When a race ends

0083 leaves $1F when the first truck finishes its fourth lap and the checkered flag has shown. The running order is then the finishing order. Two frames later each prize is added into one digit of the money without carrying (15 in the hundred-thousands for +$150,000), and the digits are carried over the following frames. About two seconds later the computer drivers' money is cleared. The port reads the results 30 frames after the race ends, so the money includes the prize. A digit borrowing during a purchase reads as −1 for a frame, and counting it signed keeps the total right.

## Time Trial

The port's Time Trial (see `SnesMachine::trial_begin`) races driver 1 alone on a chosen track:

- **The track.** A new game's first race is race 0, so its track is the first entry of the table at $00:8216. The code that starts a new game zeroes 001C and looks the track up within the same frame ($00:A123, then $00:8200), so writing 001C cannot pick it; the port writes the chosen layout (plus bit 7 for reverse) into that entry of its own copy of the ROM, and puts the byte back on the start line. Boulder Hill (9) never runs the other way in the table, so its reverse is not offered.
- **Getting to the start line.** From the reset button: Start at the title, Select to join, B three times for the name AAA, Up to EXIT and B, then Right, Down, Down and B in the Speed Shop to go to the race with the stock truck. It takes about 1,400 frames.
- **The computer drivers.** The computer's steering ($00:8885) runs once a frame for each driver whose bit is clear in 0006, so setting the three other bits takes them away from the computer; with no pad of their own they sit still. Each frame of the race they are also held at X 6000, 6800 and 7000, Y 7700 with speed 0: off the track, apart so they don't push each other, and drawn at screen x 290–380, past the right edge (at X 5000 the sprite's x wraps back onto the screen). Clearing red's bit as well gives red to the computer, which tests use to reach the finish.
- **The ghost.** After each frame the port finds red's truck and shadow in the sprite table (tile 0, palettes 0 and 4) and keeps their picture and place. The sprite table read after a frame is the one the next frame shows, so the recording starts a frame late.
- **The time.** 04E5 for red goes to 5 as it finishes, and the race clock stops at the same moment: that is the time, shown in minutes, seconds and hundredths.

## Sound program

The game's program for the sound unit starts at $0400 of its RAM and plays eight tracks, track n on voice n. The main CPU bumps port 0 once a frame to step it, and sends a command in port 2 with a number in port 3: 1 starts a song, 2 starts an effect, 3 fades the volume.

- A song loads all eight tracks, from tables at $0E20 (two tables of pointers per track). Songs 5 to 14 end tracks 6 and 7 at once; only songs 2, 3, 4, 15 and 16 play on them.
- An effect takes over track 6, or 7 when 6 is busy, by priority ($04CE; pointers at $1060 and $1070, priorities at $1080). There are eight effects.
- Each track's place in its data is at $30 + 2·n. The effects' data starts at $434A, past the songs' tracks 6 and 7, so **voices 6 and 7 play an effect while their track's pointer is at or past effect 1's** and everything else is music.

The European and Japanese cartridges have a newer build of the program, the same in both: an effect takes over track 5, 6 or 7 (the routine is at $04BC; pointers at $1460 and $1470, priorities at $1480), so there voices 5 to 7 are the ones to look at.

The port uses this for the Music and Effects volumes, which change only what is heard: the registers, the echo and the RAM stay as they were. `offroad_tests --snes` runs the console whole, with music only and with effects only: the game runs the same, and the two parts add up to the whole within 1 of 32,767 wherever the console's own mix doesn't clip.

## Not mapped

The game keeps no per-truck record of hard landings, wall hits or bumps that the port could find. Wall hits send sound effect 3 to the sound unit (the code at $00:848A), but not which truck made it. So the SNES version rumbles for laps, nitros and wins, not for contact.
