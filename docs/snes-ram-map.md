# RAM map (SNES, Super Off Road USA)

What the SNES game keeps in WRAM (bank $7E), as far as the port uses it. Each field was found by recording WRAM over scripted games, comparing it with the screen at the same frames, and then reading the code that writes it. The scripted games covered one and two players, a nitro fired and bought, a lost race with its continue screen, game over, eleven minutes of the title's demo races, and races forced onto each track. The code is in `src/machine/snes/snes_ram.*`, and `offroad_tests --snes <dump>` prints the events it reads over its scripted game.

The test runner does the recording. `OFFROAD_SNES_PRESSES` scripts both pads (`frame:buttons:frames[:pad]`), and `OFFROAD_SNES_NOGAS` leaves out its usual held accelerator. `OFFROAD_SNES_FRAMES` sets the length, `OFFROAD_SNES_TRACE` writes WRAM after every frame, `OFFROAD_SNES_WRAM` writes it at each checkpoint, and `OFFROAD_SNES_POKE` writes bytes at chosen frames.

## Game state

| Address | Meaning | How it was confirmed |
|---|---|---|
| 0083 | The screen running. **$1F while a race is on**, paused too; 5 for the results and the screens after them; $15 for name entry, the Speed Shop and the continue screen | Constant through every race; pausing shows STOP! and leaves it at $1F |
| 0558 | A bit per driver a player has joined as (1 with one player, 3 with two); **0 on the title and in its demo** | Set by Select on each pad; cleared at game over |
| 0006 | A bit per driver a player races in this race, set as it loads; 0 in the demo | 1 with one player, 3 with two. The demo's code stores 0, and the code that sends sound effects skips them while it is 0 |
| 001C | Race number in the championship, from 0 (up to 63) | The code after each race adds 1 and looks up the track |
| 001B | Track layout, 0–15, from a 64-entry table at $00:8216 indexed by the race number | Writing the race number before a race loads gives the table's track, checked for all 16 |
| 00D0 | 1 when the race runs the track the other way (bit 7 of the table entry) | Race 8 starts on Blaster from the other side of the line, trucks facing the other way |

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
| 0439 + 2d | X on screen, 16 bits | Equal to the x of the driver's sprite in the sprite table copy (0340 + 4d) through a race (correlation 1.0) |
| 0479 + d | Y of the truck on the ground | The sprite's y (0341 + 4d) is this plus or minus up to 7 as the truck bounces and jumps (correlation 1.0) |
| 0340 + 4d | The driver's sprite in the copy of the sprite table: x, y, tile, attributes | The tile and attributes give the picture for its facing |

## When a race ends

0083 leaves $1F when the first truck finishes its fourth lap and the checkered flag has shown. The running order is then the finishing order. Two frames later each prize is added into one digit of the money without carrying (15 in the hundred-thousands for +$150,000), and the digits are carried over the following frames. About two seconds later the computer drivers' money is cleared. The port reads the results 30 frames after the race ends, so the money includes the prize. A digit borrowing during a purchase reads as −1 for a frame, and counting it signed keeps the total right.

## Not mapped

The game keeps no per-truck record of hard landings, wall hits or bumps that the port could find. Wall hits send sound effect 3 to the sound unit (the code at $00:848A), but not which truck made it. So the SNES version rumbles for laps, nitros and wins, not for contact.
