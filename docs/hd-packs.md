# HD packs

A pack can hold two things: **tiles**, the game's own building blocks redrawn larger, for all three versions, and **scenes**, whole tracks and screens drawn as one picture each, with 3D trucks ([below](#scenes-whole-tracks-and-screens)). The port can download one, the [HD art](#the-hd-art) for the arcade, NES and SNES versions; everything else here is for using and making others.

An HD tile pack redraws the game's tiles (the track, the Speed Shop, the title screens) at a higher resolution. The game itself is unchanged: it still makes its original picture, and the pack only changes how it looks in the Enhanced view. Original View (F1 or L1) always shows the original picture.

Packs work with every arcade romset (rev 4, rev 3 and the Track-Pak) and with the SNES and NES versions. In the arcade version a pack redraws the background; in the console versions it redraws the backgrounds and the sprites. One pack folder can hold tiles for all three: their names go by the tile's picture and colours.

## Optional arcade colours

Set the environment variable `OFFROAD_ARCADE_HD=1` before starting the game to try a different look for HD race scenes. Remove it and restart to restore the pack's usual colours.

The renderer samples the original ground palette when uploading a track background. It uses a brown fallback when the palette is dark or has no suitable ground colour. Trucks get a darker inside edge and stronger contact shadows. Dust, splashes and nitro pickups also change slightly. The lap board, Original View and pack files are left alone. This requires a scene pack and does not apply to tile-only packs.

## The HD art

The arcade version (revisions 4 and 3) and the SNES and NES versions offer their HD art before the first game, and have it under Options, **HD Art**: every track of each and the trucks. The other screens stay as the game draws them.

- It comes from this project's GitHub releases, in 42 parts, about 980 MB in all, and only when you ask for it. Nothing is asked of GitHub otherwise: each version of the port knows which art it goes with.
- It downloads while you play, can be stopped and carries on where it was, also after the port was closed. Every part is checked against its fingerprint (SHA-256) before it is used. It switches on by itself when it is complete.
- It is installed as a pack, `hd-packs/Super Off Road HD` in the data folder, so updating the port leaves it alone. When a newer port has newer art, it offers the update, and only the parts that changed download.
- Tracks you make in the [track builder](track-builder.md) are in HD with it too. No pack has their pictures: the port paints each one as it loads, in the same manner, and the trucks and their colours come from the pack's scene of Wipeout, the layout a custom track stands in for.
- **Remove** on the same page deletes it. Changes you make inside that folder are lost with the next update of the art; copy the folder under another name to change it.

## Using a pack

1. Put the pack's folder in `hd-packs` in your data folder. The data folder is the one RecompLauncher gives the game, the one given with `--data`, or `recompdata` next to the executable.
2. In Options, Display, choose it under **HD Pack**. Each press goes to the next folder in `hd-packs`, then back to Off.

The CRT look draws the original picture; turn it off to see a pack. Scaling, filters, scanlines, colour settings and frame blending all work with a pack.

## Making a tile pack

### 1. Dump the tiles

In Options, Display, turn on **Dump Tiles for Packs** and play. Every tile the game shows is written once, at its original 8x8 size, to `hd-dump` in the data folder. SNES tiles and NES sprites keep their transparent pixels. Turn it off to see how many were written. Play everything you want the pack to cover: the title screens, the initials, the Speed Shop, every track, the podium and the high scores.

The headless tool does the same from a scripted run: `OFFROAD_HD_DUMP=<folder> offroad-headless <romset> <frames> <outdir>`.

### 2. Redraw them

Draw each tile larger, at one scale for the whole pack: 2x (16x16), 3x (24x24), 4x (32x32), up to 8x (64x64). Save each as a PNG under the same file name. Files of another size than the pack's first tile are skipped, and the log says how many.

### 3. Name them

A file name says which tile it replaces:

| Name | Replaces |
|---|---|
| `<tile>_<colours>.png` | that tile when drawn in those colours (the name the dump gives) |
| `<tile>.png` | that tile in any colours, wherever no `<tile>_<colours>` file matches |

`<tile>` is 16 hex digits, a hash of the tile's 64 colour numbers, so the same picture has the same name in any romset. `<colours>` is 8 hex digits, a hash of the palette colours it is drawn in: the arcade's eight, the SNES's 3, 15 or 255 (colour 0 is transparent there and left out), or the NES's 4 for a background tile and 3 for a sprite. The game reuses a tile in several colours (a crowd shirt, a flashing sign, the four player colours), so each comes out of the dump as its own file. When one drawing suits every colour, keep a single copy named `<tile>.png`.

Files whose names aren't tile names (a read-me, a preview picture) are left alone.

A pixel less than half opaque in a pack's tile shows the original picture there. That matters for SNES tiles and NES sprites, whose transparent pixels show what's behind them: a pack tile can only redraw the pixels the original tile covers, so leave the rest transparent or any colour.

## What a tile pack can't change

- **The foreground.** The board draws trucks, the scores, text and the race's moving parts into a second layer on top of the tiles. Wherever that layer has ink, the original pixel shows, enlarged. Only the background tiles are replaced.
- **SNES colour effects.** Where the SNES blends a tile with what's behind it (shadows, translucent windows) or clips it, the original pixel shows. Fades are kept: pack pixels dim with the line, as the console dims its own. Mode 7 and mosaic pictures aren't redrawn.
- **Colour changes the game makes over time.** A pack's tiles are pictures, not palettes. When the game changes a tile's colours (flashing, fades), the tile's `<colours>` changes too: dump those moments and draw each one, or use a `<tile>.png` and accept the same picture throughout.

- **NES tiles that change.** The NES game keeps its tiles in memory it redraws as it plays: each truck's tiles are redrawn as it turns, so every angle comes out of the dump as tiles of its own. The truck picture is cut at 8 pixels, wherever the game put it.

## How it works

Each frame the machine records which tile, row and colours it drew along each line (`TileSpan` in `src/machine/machine.h`). It works these out from each line's scroll and tile bank, which save states keep, so rewind and states show the right tiles. The presenter then draws the frame N times larger: the original pixels enlarged, with the pack's tiles over every background pixel (`HdPack::compose` in `src/present/hd_pack.cpp`).

The SNES version draws a line at a time, each pixel from one of several layers with effects over them, so it records which tile each pixel shows, where in the tile, and how it's mirrored, and only when the pixel shows the tile's colour as is (`PixelTiles`). The presenter draws each such pixel from the pack (`HdPack::compose_pixels`). The NES version records the same way, dot by dot as its picture is made. An NES background tile is recorded whole, its backdrop-coloured pixels too, as nothing but sprites is ever behind them. Recording only runs while a pack or the dump is on.

`offroad_tests --romset <romset>` checks this on a real romset, and `offroad_tests --snes <dump>` and `--nes <dump>` on the console versions, the SNES's fades included. It dumps a run's tiles and loads them back as a 1x pack and as a 3x pack enlarged by whole pixels. Both must give back the original frames exactly. A pack of solid tiles must change every background pixel and no foreground one.

## Scenes: whole tracks and screens

A scene replaces a whole screen of the arcade version, or a track of the NES or SNES version. The game still runs and draws its own frame; the Enhanced view shows the scene in its place, and the Original View button flips between the two at any moment. On the arcade's tracks the port draws the lap board and the track's name itself, at the screen's resolution and with what the game's own board says; a pack has nothing to supply for them. The scores and the rest of the text stay the game's own, drawn on top.

Each scene is a folder under `scenes` in the pack, with a `scene.txt` of `name = value` lines (`#` starts a comment) and the files it names:

```
hd-packs/My Pack/scenes/wipeout/scene.txt
hd-packs/My Pack/scenes/wipeout/background.png
hd-packs/My Pack/scenes/wipeout/depth.png
hd-packs/My Pack/trucks/truck.obj
```

### A track

| Line | What it is |
|---|---|
| `view` | Which track this is, from the table below |
| `background` | The whole screen as one 4:3 picture, as large as you like: 3840x2880 fills a 4K screen |
| `depth` | A picture of the same view, any size, for what stands in front of a truck. Red and green hold the height of what each pixel shows, in track units: red x 256 + green = (height + 128) x 256. Blue is how much sun falls there, 0-255 |
| `truck` | A Wavefront `.obj` with its `.mtl`: +x forward, +z up, one unit to a track unit, wheels resting on z = 0. Objects named `wheel...` turn. A material named `team...` takes the truck's colour |
| `money`, `nitro` | The pickups, as `.obj` files standing on z = 0 |
| `puff` | A row of square pictures of a puff, for dust, smoke and spray |
| `team_red`, `team_yellow`, `team_blue`, `team_grey`, `dust`, `smoke`, `splash`, `flag` | Colours: three numbers from 0 to 1, linear |
| `sun` | Towards the sun: x right, y up the screen, z up |
| `sun_light`, `sky_light`, `bounce_light`, `exposure`, `saturation` | How the trucks are lit |
| `bottom` | The line of the game's screen where the track's corner sits at height 0: 241 unless given |
| `left` | The column of the game's screen where that corner sits: -71 unless given. A point x, y at height h shows at `left + x + 0.33203125 * y`, `bottom - 0.6640625 * y - 0.75 * h` |
| `light` | How bright the game's colours are when the screen is fully lit, for its fades |

| Track | `view` | `bottom` |
|---|---|---|
| Big Dukes | `05c365e92dfd5451` | 241 |
| Blaster | `83b54af741c5130b` | 242 |
| Cliffhanger | `368e7b85e81a8658` | 209 |
| Fandango | `b14c883e32b8bc08` | 241 |
| Huevos Grande | `7878c054d477c23a` | 241 |
| Hurricane Gulch | `49d44c2cf85b8614` | 241 |
| Sidewinder | `e702dbf5a97be3c6` | 241 |
| Wipeout | `951c0f8381eb1f8b` | 241 |

The Track-Pak's eight tracks are the SNES version's other eight, and its screen sits a little otherwise, so their scenes give `left` too. Its pictures stand about four lines higher than its trucks do; these views follow the trucks, so that what the game still draws, its dune buggy among them, stands on the scene's ground:

| Track | `view` | `left` | `bottom` |
|---|---|---|---|
| Boulder Hill | `5050b6ed2dc55804` | -68 | 242.5 |
| Cutoff Pass | `fad9fc459ad47829` | -71 | 241.5 |
| Leapin' Lizards | `059f1748a906d12c` | -68 | 242.5 |
| Pig Bog | `d787bfa42b939e2f` | -68 | 242.5 |
| Pig Bog, the other way round: its 2 and 4 swap places | `3e79cdf9e85945fe` | -68 | 242.5 |
| Redoubt-about | `549dac0927587eba` | -68 | 242.5 |
| Rio Trio | `fd9062ab8f9711a5` | -68 | 242.5 |
| Shortcut | `b5889f857170d0c9` | -68 | 242.5 |
| Volcano Valley | `0b3c97439da35ef7` | -68 | 242.5 |

Trucks are drawn from the positions and angles in the game's memory, so they turn, pitch and roll freely where the original picks from a set of pictures. That is known for revisions 4 and 3, whose tracks are the same but for the shading of the ground in Big Dukes and Wipeout: a scene made for revision 4's view shows in both. It is known for the Track-Pak too; its dune buggy stays as the game draws it.

### An NES track

An NES track's scene has the same lines, with `camera = nes`. Its `background` is the NES screen, 256x240 pixels as wide as a TV shows them, so 8:7: 3510x2880 fills a 4K screen's height. The NES looks straight up its tracks: a point x, y at height h shows at the screen's x, 271 - y - h, and y is 256 less the game's own. `settle`, how much lower than their height the trucks stand, is 0 unless given. The race's top lines, with the track's name, the laps and the clock, stay as the game draws them, and so do the sprites that aren't trucks. The tracks of the USA and European cartridges are the same, and so are their views:

| Track | `view` |
|---|---|
| Sidewinder | `4e45530000000000` |
| Huevos Grande | `4e45530000000001` |
| Big Dukes | `4e45530000000002` |
| Hurricane Gulch | `4e45530000000003` |
| Wipeout | `4e45530000000004` |
| Fandango | `4e45530000000005` |
| Blaster | `4e45530000000006` |
| Cliffhanger | `4e45530000000007` |

### A SNES track

A SNES track's scene has the same lines, with `camera = snes`. Its `background` is the SNES screen, 256x224 pixels as wide as a TV shows them, so 8:7: 3510x2688 fits a 4K screen. The SNES shows its tracks the arcade's way round, narrower and flatter, and sets each track's view a little differently: a point x, y at height h shows at the screen's `left + x_scale * x + 0.265625 * y`, `bottom - y_scale * y - h / 2`. x and y are the game's own divided by 32, and h is the game's own less 64, so the first eight tracks have the arcade's units and heights. Each scene gives its track's `x_scale`, `y_scale`, `left` and `bottom` from the table. `settle` is 0 unless given. The lap board, the track's name, the starter and the rest of the game's own pictures stay as the game draws them, and the game's dust and splashes are drawn as puffs over the scene. The tracks of the USA, European and Japanese cartridges are the same, and so are their views:

| Track | `view` | `x_scale` | `y_scale` | `left` | `bottom` |
|---|---|---|---|---|---|
| Blaster | `534e455300000000` | 0.804688 | 0.523438 | -56 | 207 |
| Big Dukes | `534e455300000001` | 0.804688 | 0.53125 | -56 | 207 |
| Sidewinder | `534e455300000002` | 0.804688 | 0.523438 | -57 | 207 |
| Cliffhanger | `534e455300000003` | 0.804688 | 0.554688 | -58 | 186 |
| Fandango | `534e455300000004` | 0.804688 | 0.539062 | -58 | 205 |
| Hurricane Gulch | `534e455300000005` | 0.804688 | 0.523438 | -56 | 205 |
| Huevos Grande | `534e455300000006` | 0.789062 | 0.546875 | -56 | 206 |
| Wipeout | `534e455300000007` | 0.804688 | 0.53125 | -56 | 205.5 |
| Cutoff Pass | `534e455300000008` | 0.804688 | 0.539062 | -58 | 191 |
| Boulder Hill | `534e455300000009` | 0.8125 | 0.546875 | -53 | 207 |
| Redoubt-about | `534e45530000000a` | 0.804688 | 0.53125 | -56 | 201 |
| Rio Trio | `534e45530000000b` | 0.804688 | 0.53125 | -56 | 200 |
| Leapin' Lizards | `534e45530000000c` | 0.804688 | 0.53125 | -56 | 200.688 |
| Shortcut | `534e45530000000d` | 0.804688 | 0.546875 | -56 | 207 |
| Pig Bog | `534e45530000000e` | 0.804688 | 0.53125 | -53 | 200 |
| Volcano Valley | `534e45530000000f` | 0.804688 | 0.53125 | -56 | 200 |

### The other screens

The title, the Speed Shop, the winners and the scores work from pictures too: a background, and parts shown while the game's own picture has certain colours in certain places. The comment at the top of [`src/present/hd_screen.h`](../src/present/hd_screen.h) lists every line.
