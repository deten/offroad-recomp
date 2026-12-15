# RAM map (NES, Ivan "Ironman" Stewart's Super Off Road USA)

What the NES game keeps in its 2 KB of RAM, as far as the port uses it. Each field was found by recording RAM over scripted games, comparing it with the screen at the same frames, and reading the code that writes it. The games covered one to four players, all 16 track layouts, pauses, players quitting at the continue screen, and minutes of the demo. For whole races, the game's own driver was given player 1's truck. The code is in `src/machine/nes/nes_ram.*`, and `offroad_tests --nes <dump>` checks it over the demo and a full race.

Code addresses are bank:address, with the 32 KB bank at $8000.

## Game state

| Address | Meaning | How it was confirmed |
|---|---|---|
| 0000–0001 | Where the interrupt routine jumps, so which screen is up: **$81EF a race**, its countdown included; $80A8 the same, paused; $81CD a race being drawn or just over; $E3A2 everything that isn't a track | Over 45,000 frames it agreed with the race display being on screen, but for 20 frames at the changes |
| 07AC | Set while somebody is playing: from the choice of players until the game is over. **0 on the title and through the whole demo** | The demo's menus and races leave it at 0 |
| 0512 | Set when the choice of one to four players comes up, by Start or by the demo | The code at 3:F1F2. The port tells the two apart by whether Start was just pressed |
| 072D | Players in the game, 1–4. 4 in the demo's menus, 0 in its race | Chosen in the menu, from one to four |
| 07A8 + d | Set once player d has quit | Set at the continue screen; the truck is the computer's from then on |
| 07AF | Race number, from 1; 0 until the first race | Goes up by 1 as each race is announced |
| 0723 | Track layout, set as a race loads (3:F94B, from a 43-entry table at 3:FB69). The low three bits are the track; **8 and up run it the other way** | Every one of the 16 was raced and its name read off the billboard |
| 0737–073A | The race clock's digits: ten seconds, seconds, tenths, hundredths. 0737 goes to 10 at 100 seconds, when the game calls the race off (3:E6C2) | Matches the clock on the screen; it stops as the winner finishes |
| 005A–005D | The four trucks in finishing order, winner first. Valid once the screen is $E3A2 after a race; scratch during one | Matches the podium |

While a race loads, the game unpacks pictures over 0706–0745 for about 14 frames and puts back what was there. 072D reads 175 then, so the port ignores impossible numbers and reads the track only while racing.

| 0723 | Track | 0723 | Track |
|---|---|---|---|
| 0 | Sidewinder | 4 | Wipeout |
| 1 | Huevos Grande | 5 | Fandango |
| 2 | Big Dukes | 6 | Blaster |
| 3 | Hurricane Gulch | 7 | Cliffhanger |

All eight are the arcade's tracks.

## Trucks

Four trucks: red, yellow, blue and grey. Pad n drives truck n, and the computer drives the rest. Each has a $47-byte record from 0300:

| Offset | Meaning | How it was confirmed |
|---|---|---|
| +05–0C | Money in dollars: eight bytes, one decimal digit each, highest first | Matches the shop and the podium |
| +0D–12 | Upgrades; **+10 is the nitros left** | Matches the race display; 25 at the start, down by 1 as B fires one |
| +3C | Money bags picked up in this race, $10,000 each, paid after it | Goes up as a bag is taken |
| +3F | The lap being run, 1–4; 5 once finished | Matches the race display |
| +44 | The next checkpoint. Counts down round the lap, or up on a track run the other way | The code that ranks the trucks (3:D0CC) compares it that way round |
| +46 | 1 while off the ground | Set as the truck's height (009B + d) passes the ground's (074E + d) |

And outside the records, per truck d:

| Address | Meaning | How it was confirmed |
|---|---|---|
| 0083 + d, 008B + d | X and Y on the screen | Follow the truck's sprite |
| 0097 + d | Speed | 0 on the grid, rising as the gas is held |
| 00A3 + d, 00A7 + d | Falling speed, high and low byte, at most $01FF | Zeroed on landing |
| 00DF + d | Set to 3 as the truck is knocked back, then counts down | Set by hard hits on walls and obstacles, and in a truck run into by another |
| 0133 + 4·o + d | Frames trucks d and o have touched, up to 5; 0 when apart | Truck o is the one run into, and gets 00DF as well |

## The port's events

- **Laps** and **nitros** come from the records. The nitro count gives wins without one.
- **Results.** The order and the prizes are in place by the frame the results screen comes up, about 25 frames after the race; the port reads them four frames later.
- **Jump landings** go by time in the air. The trucks hop some 90 times a minute, and most hops already land at the game's top falling speed, so speed doesn't tell them apart. The port reports landings after 17 frames or more off the ground, about 12 a minute.
- **Wall hits** are 00DF going to 3 with no other truck touching. **Bumps** are two trucks starting to touch.
- **The running order** shown in rich presence goes by lap, then checkpoint. Trucks between the same two checkpoints keep the order they came in, where the game goes on to compare distances.

## Time Trial

The port's Time Trial (see `NesMachine::trial_begin`) races red alone on a chosen track:

- **The track.** The races take their layouts in order from the table at 3:FB69, and the code at 3:F94B writes 0723 from it as a race loads. The port puts the chosen layout in the table's first entry, in its own copy of the ROM, and puts the byte back on the start line.
- **Getting to the start line.** From power-on, so that every trial starts from the same state: Start twice for one player, then A and the D-pad through the name, the country and the shop, with the stock truck. It takes about 2,550 frames.
- **The other trucks.** 072D is set to 4, so the computer leaves them alone (3:A983, 3:EDBB), and their pads are kept empty. Each frame their speed is set to 0, X to 40, 120 and 200, and Y to 0. The code that draws the trucks picks the lowest one on the screen each time round and stops at a Y of 0 (3:83AF), so they aren't drawn; they make no sound, and nothing meets them there. Left to the computer at that spot they drive into the edge of the map, and on Cliffhanger the game then loses the picture. Setting 07A8 gives red to the computer, which tests use to reach the finish.
- **The ghost.** A truck is up to four 8x8 sprites, tiles 10 + 4d to 13 + 4d in palette d, whose patterns the game redraws as it turns. The port keeps their picture and place after each frame. In the frame red finishes, the game's sprite table is half made and shows no truck.
- **The time.** Red's lap (+3F) goes to 5 as it finishes, and the clock stops at the same moment: that is the time. The screen's clock and lap catch up within four frames.

How it was checked: in the lab on all 16 layouts with red driven by the computer to the finish, and by `offroad_tests --nes`, which starts all 16 and finishes three.

## Sound program

The sound program is in bank 0, from $F300 or so to $F7FF. It plays music and effects on the same four channels, and keeps a slot for each: for channel n (the two pulses, the triangle and the noise), 0143 + 4·n for the music and **0153 + 4·n for the effect, which isn't 0 while an effect has the channel**. The music goes on being worked out then, but its writes to the channel are left out (0:F512).

So each write to a channel is an effect's or the music's by that byte, and the port keeps two mixes: everything, and the music alone. The effects are the difference. At 100% each the sound is exactly the whole mix. The port checks the code at 0:F512 is there first: a mod with another sound program keeps the one volume.
