# Track builder

Draw a track of your own, put jumps, water and rocks on it, and drive it a second later. The game's own code races it, with the same trucks and the same physics as the eight tracks of 1989.

![The track builder with Quarry Run open: the road as it will look in a race, dots to drag, and the pieces beside it](../site/screens/track-builder.png)

It is on the main menu as **Track Builder** when the arcade version's revision 4 (`offroad.zip`) is loaded.

## A first track

1. Pick **New Track**, as wide as the arcade game's own, or **New Widescreen Track**, which fills a 16:9 screen. You start with a small track that is ready to race. Or open one of the examples, Sidewinder, Bow Tie, Quarry Run and Fish Hook: that makes a copy for you to change.
2. Drag the white dots to bend the road. Drag a **+** between two of them to add a corner.
3. Pick a piece on the right and click where you want it.
4. Press **Test Drive**. When you have seen enough, open the pause menu and pick **Back to the Track Builder**.
5. **Save** it. It is now in **Time Trial**, with the game's own eight.

What you see is what you race: the picture in the builder is the one the race uses. The shaded box is where the lap board and the track's name go. The port finds the freest place for it as you draw.

## The controls

| | Mouse and keyboard | Controller |
|---|---|---|
| Point | Mouse | Left stick, or the right trackpad on a Steam Controller or Steam Deck |
| Move a corner, a piece or the start line | Drag it | Hold A and move it, or tap A to pick it up and again to put it down |
| Add a corner | Drag a **+** | The same, with A |
| Choose a piece | Click it, or Tab and Shift+Tab | LB and RB |
| Move it a little | The arrow keys, with it selected | Right stick, with it selected |
| Place it | Click | A. Keep it held to move the piece before you let go |
| Take something away | Right click, Delete or Backspace | X |
| Put the piece away | Right click on bare ground, or Esc | B |
| Change a setting | The arrows beside it, or the wheel over it. With nothing selected, the arrow keys too | D-pad |
| Size, height | Wheel, Shift and wheel, over the piece | D-pad |
| Type a name or a sign | Click its row, or Enter | D-pad right on its row brings up a keyboard. A types, X deletes, Y is a space, Menu keeps it and B leaves it as it was |
| Undo, redo | Ctrl+Z, Ctrl+Y or Ctrl+Shift+Z | View (Back) button; hold it to redo |
| Test drive | T or F5 | Y |
| Save | Ctrl+S | Menu, then Save |
| Hide the dots and lines | H | Press the right stick |
| Menu | Esc | Menu (Start) button |

With a controller, the pointer slows down near the dots and settles on one when you let go of the stick close to it.

On a Steam Controller or a Steam Deck, the right trackpad points as a laptop's does: slide your thumb to move the pointer, lift it near a dot to settle there, and press the pad down as you would A, held to drag or tapped to pick up. A thumb resting on the pad doesn't move anything. With Steam Input on, Steam keeps the trackpads to itself; set the right trackpad to act as a mouse in the controller settings instead, and it points the same way. The buttons are named as on an Xbox controller; the bar at the bottom of the screen shows your own controller's.

## The pieces

| Piece | What it does |
|---|---|
| **Jump** | A ramp across the road that trucks fly off |
| **Dip** | A trench across the road |
| **Raised** | A stretch of road raised up on walls |
| **Whoops** | A row of logs that shakes trucks about |
| **Water** | Water right across the road. It splashes, but doesn't slow a truck |
| **Mound** | A heap of dirt |
| **Rocks** | Stones strewn about |
| **Crater** | A hole with a rim round it |
| **Pool** | A puddle |
| **Hill** | A wide hill, level on top. Good where the road crosses itself |
| **Sign** | A billboard with your own words, up to 10 letters |

Jump, Dip, Raised, Whoops and Water lie across the road and stay on it when you move it. The others stand wherever you put them.

With nothing selected, the rows on the right are the whole track's: its name (up to 12 letters), the screen (Classic or Wide), the road's width, how early its corners begin to bend, and the direction it is driven in. A corner can have a width of its own: select it and change **Width here**.

## What makes a track raceable

The top of the screen says **Ready to race**, or that it can't be raced yet. Then the strip along the bottom says why, and a red ring marks the place if there is one. The rules:

- The lap is 40 to 250 cells long. The number beside **Ready to race** is yours; the game's own world is 44 cells across.
- The whole road is on the screen.
- The start line is on a straight that runs across the screen, and the ground where the trucks wait is level and dry.

You can save a track that isn't ready and finish it later.

The road may cross itself, on the level: there are no bridges.

## Racing your tracks

Your tracks are in **Time Trial**, after the game's own eight and the four examples. Each keeps its own five best times and the ghost of your best run. If you change a track, its times start afresh, as it is another track now.

There is no reverse in Time Trial for them: change **Direction** in the builder, or save a copy that runs the other way.

A test drive is only for trying things out. It keeps no times and no ghost.

With the [HD art](hd-packs.md#the-hd-art) on, your tracks are in HD too. As a track loads, the port paints it in the manner of the HD tracks: packed dirt with tyre marks, rounded red and white walls, grass with bushes, people along the walls and a stadium round the far sides. The 3D trucks drive on it, and the lap board is redrawn. The painting takes about a second and is made on your own computer from the track itself, so a track a friend sends you is in HD as well. Original View shows the arcade's look, which is the builder's picture.

## Sharing

Each track is a small text file in the `tracks` folder of your data folder, the one with `config.ini` in it. Send the file to a friend; they put it in the same folder, and it is in their builder and their Time Trial from then on. If that folder isn't there yet, make it, or save any track once.

A track can be read and changed in a text editor too. One that the port can't read is left out of the lists, and the log says which line is wrong.

```
# Everything after a # is a comment.
name   = Hill Climb
world  = 62              # 62 cells across: widescreen. Leave it out for 44
width  = 3.6             # half the road's width
round  = 3.5             # how far from a corner the road begins to bend
start  = 24 5.4          # the start line: a place on the road
path   = 12.6 5.4, 52 5.4, 49 17, 36 18, 37 28 4.2, 47 31, 42 37.2, 24 37.2, 23 22, 14 22, 11 34, 5.4 30
bump   = 14 2 10
water  = 60 63
mound  = 45 5 1.6 9
hill   = 30 37 7 16
sign   = 15 14 GO!
```

Distances are in cells. The world is 44 cells deep, and 44 or 62 across; the first number of a place runs to the right and the second away from you, up the screen. Heights are in units of an eighth of a cell.

A file with numbers no track could use, such as a place far off the world, is left out of the lists, and the log says which line is wrong. A track has at most 200 corners and 300 pieces, and a heap of rocks is at most 8 cells in radius.

`path` is the road's corners in driving order, with a comma between them. A third number is half the road's width at that corner, where it differs. The rest may be there any number of times:

| Line | Its numbers |
|---|---|
| `bump` | The middle, half its length, its height. A height below 0 makes a dip |
| `table` | Where the raised road begins and ends, its height |
| `whoops` | Where they begin and end, their height |
| `water` | Where it begins and ends |
| `mound`, `rocks`, `hill` | A place (two numbers), the radius, the height |
| `crater` | A place, the radius, the depth |
| `pool` | A place, the radius |
| `sign` | A place, then the words |

For `bump`, `table`, `whoops` and `water`, where something is means how far along the road from the start line.

## Not yet

- Races against the computer trucks or friends, and online play: your tracks are for Time Trial.
- Other versions. The builder is for arcade revision 4.
- On a widescreen track, the ghost isn't drawn on the right-hand quarter of the screen.
- Tracks larger than the screen.

Your times on your own tracks don't go to the shared leaderboards: those are for the game's own.
