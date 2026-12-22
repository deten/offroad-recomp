# Changelog

Notable changes, newest first.

## [0.17.1] - 2026-12-22

- Fixed: on the SNES version the computer's trucks never used a nitro, and Ironman's grey truck never got its extra speed, so he often came in last. The game makes its random numbers from whatever a console's memory holds when it is switched on, and the port's was all zeros. They now race as they do on a console, which is a good deal harder. Saved games from earlier releases are put right as they load. Time Trial is unchanged, so your best times still count
- On the SNES and NES versions the nitro button no longer presses the gas as well during a race. In the menus it still picks
- A folder with a large collection in it: the game is found by its name wherever it is, also in the folders inside. Before, only the first 500 files were looked at
- The log now has your settings and buttons, and every truck's place and nitros after each race. Your home folder's name and the addresses of online games stay out of it
- Reporting a problem on GitHub now has a form that asks for what helps
- Online: all players need this release. Older ones are told so

## [0.17.0] - 2026-12-21

- Online play without port forwarding in most homes. The host reads out a short code, such as `SC07-2190-450F`, and friends type it to join. The game asks the home router to let them in, and when it won't, the host types the friend's code too. [docs/online-play.md](docs/online-play.md) says what is asked of whom, and what to do on the networks that still keep friends out. It was tested with pretend routers and between copies on one computer, and has yet to meet two real homes: if a code doesn't work for you, the guide says what to try. All players need this release: older ones are told so
- Online: a guest that drops out gets its own seat back, strangers can no longer hold up a race or use a host to flood somebody else, and one side crashing no longer stalls the other
- A controller that is unplugged or runs flat keeps its player's seat, and the game pauses and says whose it was. Before, the players behind it all moved up a seat in the middle of the race
- The menus work with the left stick, and a held direction goes on by itself. Addresses, codes and passwords can be typed with a controller
- The race's pause menu has Main Menu. Ending a game, restarting it as another version, switching a mod and saving over a used slot ask first
- Menu Size works on the main menu and its pages, long lines there no longer overlap, and Exit is in sight with all three versions loaded
- Wheels: the pull to the middle and the shake together now stay within half of the wheel's strength, as the guide always said; both at full could reach nearly all of it. The pull comes in over a second. Pedals that share an axis work, and turning the wheel skips a question in the setup
- The HD view takes about half the processor time it did, and well under half on a 4K screen
- With Scale on Stretch, the HD view's trucks, flags and lap board stay where the ground is
- HD: far fewer white specks around the trucks, and no flash of the original picture after a state is loaded
- The game goes on after a graphics driver restarts, and a shader that stops working says so and is let go
- Your own tracks: a road that runs past where trucks can drive is refused, with the corner it is at. Changing to another track no longer waits for the last one's HD picture
- Loading a saved game keeps the arcade's high scores and settings as they are now, instead of going back to those of the day it was saved. Where the saved game can't go on without its own, the message says so
- A damaged save state is refused and the game stays as it was, instead of stopping or hanging. States from earlier releases still load; earlier releases can't load the new SNES and NES ones
- Your own tracks run on recompiled code nearly throughout, as the game's own do
- Fixed: with run-ahead on, the sound wasn't quite the same as without it, and a bit of the sound from before a load was heard after it
- A disk too full for the arcade's high scores is reported, and they are written as soon as there is room
- The controller test shows every button, stick and trigger, and goes back to the paused race it was opened from
- Fixed: best times on your own tracks were lost the next time the game started
- Fixed: a full disk could replace good saves, settings and best times with empty files
- Fixed: files and folders with unusual characters in their names could stop the game
- Fixed: the chosen sound output being unplugged left the game silent until it was started again
- Fixed: motion of a gyro or trackpad during a pause steered the truck as the game went on
- Fixed: a Time Trial on the SNES or NES version reset a game paused in the arcade version
- Fixed: the comma key couldn't be given an action; a nitro on the right shoulder also changed the steering; a wheel set to another player did nothing online and in Time Trial; a small zip that unpacks to an enormous mod is refused

## [0.16.0] - 2026-12-21

- Steering wheels and pedals, on every version of the game. A MOZA R12 and CRP2 pedals are recognised by name, with the pedals plugged into the base or into the computer: steering, gas and the shift paddles (nitro) work at once. So do MOZA's other bases. Any other wheel is set up in a minute under Options > Controls > Wheel and Pedals, where every button can be given an action. Turning the wheel a little turns the truck a little, on the SNES and NES too. This was made with pretend devices that describe themselves as these do, and has yet to meet a real wheel: if yours misbehaves, the controller test (F3) shows what the game sees
- Force feedback: the wheel pulls back to the middle and shakes on bumps, landings and nitros. It starts gentle, never asks for more than half of a wheel's strength, and can be switched off
- The controller test (F3) shows wheels and pedals too
- Fixed: RecompLauncher's backups and cloud saves left out your best times, ghosts and save states on arcade revision 4, the tracks you built, and the saves of modded games. They now hold all of them
- Fixed: a damaged or badly written track file could crash the game or freeze it. One with numbers no track could use is now skipped, and the log says which line is wrong

## [0.15.0] - 2026-12-21

- Your own tracks in HD. With the HD art on, a track from the track builder is painted in the manner of the HD tracks as it loads, in about a second on your own computer, and the 3D trucks drive on it in test drives and Time Trial: packed dirt with tyre marks, rounded red and white walls, grass with bushes, people along the walls and a stadium round the far sides. Nothing is downloaded for it, so a track a friend sends you is in HD too, and Original View still shows the arcade's look
- On your own tracks, the lap board is redrawn in HD as on the game's own
- The eight NES tracks are repainted in HD, much closer to the original: thinner walls, and its ruts, ramps and mounds where it has them, with more to see around the track
- The NES version's HD trucks are as long as the original's and cover as much of the track. They were almost twice as large
- A track has the same grass and dirt in HD on every system. The SNES's eight tracks are painted right to the edges of the picture, and Shortcut, Rio Trio and Redoubt About have grass inside too, on the SNES and in the arcade Track-Pak
- If you have the HD art, the game offers the new parts: about 525 MB
- Fixed: with HD art, the NES version never showed the nitros and money bags on the track, the dust, the nitro smoke or the numbers over the trucks. The pickups are now 3D models, the dust and smoke soft clouds, and the numbers as the game draws them
- Fixed: with HD art, the NES version sometimes drew a truck in front of a wall that should hide it, or hid one that should be in sight. Walls now hide just what they hide in the original

## [0.14.0] - 2026-12-20

- A track builder, on the main menu of the arcade version (revision 4). Drag the road into shape, put jumps, dips, raised road, whoops, water, mounds, rocks, craters, pools, hills and billboards on it, and press Test Drive: a second later you are on it, with the game's own trucks and physics. It works with a mouse and keyboard, or with a controller alone: the pointer settles on what you aim at, the right stick nudges it, a Steam Controller's or Steam Deck's right trackpad points as a laptop's does, and names are typed on a keyboard on the screen. The picture you draw is the one you race
- Widescreen tracks: a track can be as wide as the arcade game's own, or fill a 16:9 screen
- Time Trial has your own tracks after the game's eight, and four examples: Sidewinder, Bow Tie, Quarry Run and Fish Hook. Each has its own best times and ghost. They don't count for the shared leaderboards
- A track is a small text file in the `tracks` folder of your data folder: send it to a friend, or write one by hand. [docs/track-builder.md](docs/track-builder.md) has the guide and the file's format
- The arcade Track-Pak in HD: its eight tracks, from Cutoff Pass to Volcano Valley, painted to the Track-Pak's own view of them, with 3D trucks driven by the game's own physics in races and in Time Trial. Pig Bog raced the other way round has a picture of its own, with its 2 and 4 swapped as the game has them. The lap board and the track's name are redrawn as on revision 4, and the dune buggy stays as the game draws it
- The HD art download now holds the Track-Pak's tracks too, in 9 new parts. Who already has the art fetches only those
- HD packs: [docs/hd-packs.md](docs/hd-packs.md) has the views of the Track-Pak's tracks

## [0.13.0] - 2026-12-17

- The SNES version in HD: all sixteen tracks newly painted, each to the SNES's own view of it, with 3D trucks driven by the cartridge's own physics, for the USA, European and Japanese cartridges. Eight are the arcade's tracks; the other eight, from Cutoff Pass to Volcano Valley, are in HD for the first time. The lap board, the track's name, the starter and the rest of the game's own pictures stay as they were, the dust and splashes become soft clouds, the picture fades in and out with the console's, and Original View still flips back
- The HD art download now holds the SNES tracks too, in 16 new parts of about 360 MB. Who already has the art fetches only those. The SNES version offers it the first time you press Play, and has Options, HD Art like the others
- HD packs: a scene can be made for the SNES's camera, with `camera = snes`, and `x_scale`, `y_scale` and `left` set its track's view. [docs/hd-packs.md](docs/hd-packs.md) has the views of the SNES tracks

## [0.12.0] - 2026-12-16

- The NES version in HD: all eight tracks newly painted to the NES layouts, with 3D trucks driven by the cartridge's own physics, for the USA and European cartridges. The lap boards along the top and the rest of the game's own pictures stay as they were, and Original View still flips back
- The HD art download now holds the NES tracks too. Who already has the arcade art fetches only the new parts. The NES version offers it the first time you press Play, and has Options, HD Art like the arcade
- HD packs: a scene can be made for the NES's camera, with `camera = nes`. [docs/hd-packs.md](docs/hd-packs.md) has the views of the NES tracks

## [0.11.1] - 2026-12-16

- SNES and NES versions: the Up arrow is gas in a race, as on the arcade. On the name, flag and shop screens it still moves the cursor
- HD art: each track's picture and the 3D trucks are ready the moment a race starts. The port loads the next track while you are still in the menus and the Speed Shop, instead of showing the original for a moment first

## [0.11.0] - 2026-12-16

- Arcade revision 3 and the Track-Pak now have what revision 4 has: rumble, achievements, presence, Time Trial with ghosts and best times, Up and Down on the game's own menus, control hints, and separate music and effects volumes. The Track-Pak's Time Trial has its own eight tracks
- The HD tracks and trucks work with revision 3 as well
- Tested with real copies: arcade revision 3 and the Track-Pak, the SNES version from Europe and Japan and the NES version from Europe. Only the two-player Track-Pak still waits for someone who has it
- European and Japanese SNES cartridges: separate music and effects volumes. Their sound program is a newer one, which the port now knows too
- Options, Gameplay has a Cartridge choice when the folder your dump is in holds more than one release of it, like the choice of arcade revision. The port remembers it, also when it is started with a whole folder
- The port finds `offroad3.zip`, `offroadt.zip` and `offroadt2p.zip` next to it or in its `roms` folder by itself, as it did `offroad.zip`, and prefers the USA cartridge when there are several
- Leaderboards take times and winnings from arcade revision 4 and the USA cartridges only: the other releases race at another pace. Every version keeps its own best times and ghosts
- The README and the project page have a feature chart: every version of the game, what works in it, and what comes next
- The Linux AppImage is put together with fixed, checked releases of the AppImage tools. One virus scanner of 64 took the 0.10.1 AppImage for a threat by mistake: its game files are the same as in the `.tar.gz`, which no scanner flagged, and the rest is the standard AppImage starter

## [0.10.1] - 2026-12-16

- HD tracks: the lap board and the eight track names are redrawn to match. They look the same and sit where they did, but are drawn at your screen's own resolution instead of being enlarged from the 1989 pixels, and trucks driving over the board no longer rub holes in it. No new download is needed

## [0.10.0] - 2026-12-16

- The arcade version in HD, from its own menu: all eight tracks and the trucks. The title, the Speed Shop, the winners and the scores stay as they were in 1989. It is offered the first time you press Play, and is under Options, HD Art, from then on
- The HD art is a separate download of about 210 MB from this project's GitHub releases. It comes while you play, carries on where it was after a stop or a lost connection, is checked part by part and switches on by itself. Original View still flips back to 1989
- It stays through updates of the port. When a newer version has newer art, only the parts that changed download. Remove deletes it
- The 3D trucks need the revision 4 arcade set; the HD art isn't offered for other sets, or for the SNES and NES versions

## [0.9.0] - 2026-12-16

- The menus and hints show the keys and buttons themselves instead of their names: key caps with what is printed on your keyboard, and each controller's own buttons, for Xbox 360, Xbox One and Series, PlayStation 3, 4 and 5, Switch, GameCube and the Steam Deck and Steam Controller. They follow whatever you used last, and a connected controller's show from the start. Everywhere a control is named: the main menu, the pause menu, How to Play, the pages for changing keys and buttons, and the bar of hints in the game
- HD packs can now redraw whole tracks and screens of the arcade version, not only tiles: a track as one picture of any size, with 3D trucks driven by the game's own positions and angles, dust, splashes and pickups, and the title, Speed Shop, winners and scores screens. The Original View button flips to the 1989 picture and back in the middle of a race. The trucks need the revision 4 romset. No such pack comes with the port yet; [docs/hd-packs.md](docs/hd-packs.md) has the format for making one, and the launcher has a button that opens the packs folder
- Bring any one version. The arcade romset isn't needed any more: an SNES or NES cartridge dump on its own is enough to play, in the app and with `--game`. Add others when you like
- European and Japanese cartridges: the SNES version's Europe and Japan releases and the NES version's Europe release are recognised by name. European ones run at 50 frames a second, as on a European console, with the sound at its own rate
- The port finds the parts of the game it needs by the fingerprints of their code. When a cartridge's match, rumble, Time Trial, presence and achievements work on it with nothing else to set up; when they don't, those switch off and the game still plays
- Give the port a whole folder: drop it on the window, or name it with `--game`. It finds every version inside, by what is in the files
- Each cartridge keeps its own saves, best times and ghosts. Times and prize money from cartridges that haven't been tested yet stay off the leaderboards, and online play checks that everyone has the same version
- `--arcade` names the arcade romset when `--game` is another version, and `--verify` checks cartridge dumps too
- Not tried yet: a real European or Japanese cartridge dump. The 50 Hz consoles were tested with the USA games made over to run on them
- Fixed: with more than one version's files set up, the arcade or SNES version could be left on the slower interpreter after starting, adding a game file or switching a mod, although its recompiled code had been built
- Fixed: the NES version's choice of players took only Start; it now takes the usual pick buttons and Enter as well
- Fixed: after one controller was unplugged and another connected, the hints went back to the keyboard's
- Fixed: a long message on the "bring your game" screen ran off the edge of the window

## [0.8.0] - 2026-12-15

- Time Trial on the NES version: its eight tracks, each way, alone in a stock truck, with best times, the ghost of your best run and a leaderboard per track and direction (16 more, drafted into the achievement list). The NES game stops any race at 100 seconds; a trial that gets there goes back to the start line
- Four players on the NES version, as its cartridge allows through the Four Score. The Players page has a fourth seat, 8 on the keyboard is player 4's Start, and online play takes a host and three guests. For the NES version everyone online needs this release; the arcade and SNES versions still connect to 0.7.0
- Mods for the NES version: `nes.ips` or `nes.bps` in a mod's folder, made from the `.nes` file. One mod can hold patches for all three versions
- Music and Effects volumes work on the NES version too
- HD tile packs and the tile dump work on the NES version, for its backgrounds and its sprites
- Recompiled Code is in the NES version's options, as in the others'
- The NES version rumbles: on nitros, laps and wins, and on jump landings, wall hits and bumps, which the SNES version can't do. Each player feels only their own truck
- The NES version has rich presence (the track, lap and place), its own achievements and a prize money leaderboard. The achievements are drafts until RecompLauncher has reviewed the list
- The NES version's code is recompiled like the other versions': translated to C and compiled on your PC as the game starts, with code met while playing added as it is found. It plays exactly as before, and Recompiled Code in Options turns it off
- The NES version needs less than half the processor time it did, with or without recompiled code, which leaves more room for run-ahead and online play on slower machines
- Not tried yet on the NES version: real controllers, four real computers online, its sound by ear, and a person driving its Time Trial. It has been tested with scripted controls and automated checks

## [0.7.0] - 2026-12-15

- The NES version, a third base game beside the arcade and SNES versions. Add your own dump of *Ivan "Ironman" Stewart's Super Off Road* (USA), `.nes` or a zip holding one, as an optional file in RecompLauncher, with Add NES Version on the main menu, with `--nes`, or by dropping it onto the window; a dump next to the arcade romset is found by itself. It plays from title to podium with picture and sound, up to three players, save states, rewind, run-ahead and online play for three, and keeps its own saves
- The main menu offers each of the other versions, and the Version line in the pause menu goes through all three. `--edition nes` starts on the NES version
- Not on the NES version yet: recompiled code (it runs on the interpreter), rumble, Time Trial, achievements, HD packs, mods, separate music and effects volumes, and the fourth player the cartridge allows. It has been tested with scripted controls; playing it by hand, with controllers and by ear, has not been tried yet
- The SNES dump next to the romset is now recognised by what's in the file rather than by its name alone

## [0.6.0] - 2026-12-15

- Online play for three on the arcade version. The third player can join at any time, even in a race: the game stops for a moment while everyone gets the host's copy, then goes on. If a guest leaves or drops out, the others race on and the seat is free again. Only the host needs a forwarded port. Everyone needs this release: it can't connect to earlier ones
- Online: the Online Play page lists the players with their pings, and the game says who joined, who left and who it is waiting for
- Online: a guest's controller rumbled for player 1's truck instead of their own, and any player's win counted for everyone's achievements. Both now follow your own truck
- Music and Effects volumes, on Options, Sound and the launcher's settings page, under the main volume and shared by both versions. Each can be turned down or off on its own; at 100% the sound is exactly as before. On the arcade they need the revision 4 romset, whose sound program the port knows
- Time Trial leaderboards: every finished run posts its time to the track's board through RecompLauncher, one board per track and direction (16 for the arcade, 31 for the SNES), in milliseconds, lower is better. They are drafted into the achievement list (`packaging/achievements.json`, `docs/achievements.md`) for RecompLauncher's review
- Time Trial's ghost: a new best time keeps the run as the track's ghost, and later runs on that track race it, a faint copy of your truck going round as it did then, in both versions and every view, shader and HD pack. Ghost On/Off is on the Time Trial page (on to start with); the ghosts go in a `ghosts` folder beside `best-times.txt`, about 25-50 KB each

## [0.5.5] - 2026-12-14

- Time Trial, on the main menu of both versions: pick a track (the arcade's eight, the SNES's sixteen) and a direction, then race four laps alone in a new player's stock truck, so times can be compared. The time is the game's own, from its race clock, as its results screen shows it. The results offer Race Again (straight back to the start line), another track or the main menu; the pause menu has Restart Run. The five best times on each track and direction are kept, with their dates, on the Time Trial page and a Best Times page, in `best-times.txt` in the data folder. A trial plays at the game's own speed, without rewind, coins or other players, and doesn't count toward achievements. The arcade's own player and track records are set aside during a trial and left as they were. The arcade needs the rev 4 romset. On the SNES, Boulder Hill runs forward only, as in the game

## [0.5.4] - 2026-12-14

- A new main menu: big slanted bars down the left (Play, Online Play, How to Play, Options, Mods, the other version, Exit), with the game's own title page and demo playing in a TV at the top right. Under the TV are meters for volume, rumble and scanlines; a red and white kerb stripe carries a line of help for the highlighted choice; the keys or buttons to use are along the bottom. The SNES version has it in purple. Up/Down (arrows or D-pad) moves, Enter or A chooses, Play is picked whenever the menu comes back, and the coin button still starts a game straight away. Back on the main menu moves to Exit
- The pages the main menu opens (Options and its pages, Online Play, How to Play, Mods) keep its layout, with the demo playing on beside them; a setting with a range shows its meter under the TV. The pause menu during a game is unchanged
- Left alone for a minute, the main menu rests: the demo fills the screen until a button is pressed
- Online Play and Mods opened from the main menu go back to it with Back, rather than to Options
- Add Mods, on the Mods page: copies a mod into the game from a USB stick, an SD card or the Downloads folder, with the controller. It finds a mod's folder, a .zip of one, or a lone .ips or .bps patch (which becomes an SNES mod unless it's named for an arcade ROM file). Made for the Steam Deck and Steam Machine's Gaming Mode, where there's no file manager; there, Open Mods Folder is left off the page
- A mod's .zip put straight into the mods folder is unpacked into a folder of its own the next time the mods are listed
- The row of buttons along the bottom of the title screen is gone: the launch menu replaces it
- Arcade birth year: years 00-29 (born 2000 or later) can be picked. The game always took them, but its list opens on 30-99 and Up on a controller or the arrow keys stopped at 30; now Up goes on past it and the list scrolls. The hint bar on the year screen and How to Play say so. The year is two digits, as the game keeps it: 05 is 1905 or 2005 alike, since the game only uses the birthdate to recognise a returning player
- Up and Down on the arcade's own menus (initials, birthdate, country, Speed Shop) jump straight to the place above or below, as Left and Right do. The game can only move its cursor one place at a time, so the port still takes those steps, but now within a single frame: the cursor no longer slides along the row, and the year list's scroll happens out of sight

## [0.5.3] - 2026-12-14

- A Play button on the title screen starts a game. It's picked whenever the title appears, so A (or Enter) starts at once, and the hint bar begins with that button's name, "A  Play". It puts a coin in for player 1, and in the SNES version keeps pressing Start until the game begins, as the SNES ignores Start during its opening credits. Before, starting needed the coin button, which wasn't on screen
- The log records the first 40 controller presses (button, stick or trigger direction), to see what a controller sends

## [0.5.2] - 2026-12-13

- The first full release, so RecompLauncher offers it to everyone: the same code as 0.5.2-beta.1. Every release before it was a pre-release. Their sections in CHANGELOG.md, from 0.5.2-beta.1 back to 0.1.0-beta.1, list what's in it and what hasn't been tried yet

## [0.5.2-beta.1] - 2026-12-13

- Controllers can use the title screen's buttons (How to Play, Options, the other version, Exit): Left/Right on the D-pad picks one, A presses it, B lets go. Before, only the mouse could, so on a Steam Machine the D-pad and A seemed to do nothing there
- On a Steam Controller or Steam Deck the hints name the buttons as printed on them: View (coin and start), Menu, L1, R1, L2, R2 and the back grips L4, R4, L5, R5. They said Back and Start, names those controllers don't show
- A folder chosen as the romset can hold `offroad.zip` (or a clone's zip) rather than its unzipped files, as a ROMs folder does. Before, the game looked only for loose files there and said all 24 were missing
- docs/steam-deck.md lists the coin button, View, which its controls table left out

## [0.5.1-beta.1] - 2026-12-13

- RecompLauncher: the game's page has an Open Mods Folder button, and the launcher knows where the mods folder is
- Otherwise the same as 0.5.0-beta.1: this release is for testing it, and its list of what hasn't been tried still stands

## [0.5.0-beta.1] - 2026-12-13

- RetroAchievements (phase 8), optional: the SNES version can earn RetroAchievements' achievements for the game, in casual mode, with your account. Turn it on in Options, RetroAchievements, restart, and sign in there; only RetroAchievements' token is kept. The rules wait while the arcade version runs or a mod is on. Tried against a stand-in server, not yet the real one. docs/retroachievements.md explains it
- Long messages at the top of the screen are drawn smaller rather than cut off
- Slang shaders (phase 8): RetroArch's `.slangp` presets, put in the data folder's `shaders` folder and chosen in Options, Display (a folder, then a preset). They draw the Enhanced view at the size it's shown, through librashader with Direct3D 11 on Windows or OpenGL on Linux. The Windows package includes librashader; on Linux bring your own `librashader.so`. Tried with test presets, not yet with libretro's collection. docs/shaders.md explains it
- HD tile packs for the SNES version: its backgrounds and sprites, from the same pack folders and tile dump as the arcade's. Fades dim pack tiles as the console dims its own; where the console blends colours, the original pixel shows
- Mods (phase 8): IPS and BPS patches in the data folder's `mods` folder, switched on and off in Options, Mods. They're applied to the game's own copy of your romset or SNES dump each time it loads; your files aren't changed. A modded game keeps its own saves and states, its achievements count as Casual, and online play pairs only players with the same mods. docs/mods.md explains using and making them
- Online play (phase 8): race a friend on another computer, in the arcade or the SNES version. Options, Online Play hosts a game or joins one by address; `--host` and `--join` do it from the command line. Rollback keeps the controls immediate over a slow connection, and the two copies check each other once a second. docs/online-play.md explains it
- HD tile packs (phase 8): redraw the arcade version's background at 2x to 8x. Options, Display has an HD Tile Pack choice and a Dump Tiles switch that writes every background tile shown, ready to redraw. The trucks, text and the rest of the foreground stay as the game draws them. docs/hd-packs.md explains making a pack; a test of the romset checks that a pack of the game's own tiles gives back its picture exactly
- Save states made from now on record each line's scroll, so states and rewind show a pack's tiles right; older states still load
- Arcade version: Up and Down work on the game's own menus. They move a row on the initials and birthdate grids, a place on the country list, and up or down a column in the Speed Shop
- The SNES version runs in about 57% of the time it took (the picture is drawn faster, unchanged to the pixel), leaving room for run-ahead on slower PCs and the Steam Deck
- SNES version: between races the hint bar says how to finish a name (pick EXIT, one Up from the top row of letters) and how to leave the shop (Start Next Race)
- Not yet tried: online play between two computers over the internet (it has run over 127.0.0.1, and with a simulated slow, lossy link), RetroAchievements with retroachievements.org and a real account, libretro's shader collection, slang shaders on Linux, and phase 8's features on a Steam Deck

## [0.4.0-beta.1] - 2026-12-13

- The SNES version (Super Off Road, USA) plays in the window, from your own cartridge dump (.sfc, .smc or a zip of one) given with `--snes`, dropped on the window or kept next to the executable. The pause menu's Version line and a title-screen button switch between it and the arcade instantly; with only one of them, the other's entry says to add it. Settings are shared, saves are kept apart, and save states, rewind and run-ahead work there too. `--edition snes` starts in it
- The SNES version's 65816 code is recompiled too, like the arcade's Z80s, and matches the interpreter cycle for cycle (the public 65816 test suite and a scripted game, frame by frame). Recompiled Code in Options covers both versions, and each keeps its own code map
- The SNES version reads its own RAM: rumble for laps, nitros and wins, rich presence with track, lap and place, and its own draft achievements and leaderboard (events with `snes_` in front, all bonus achievements). Its 16 tracks are named, reversed ones included
- Loading a state or rewinding marks achievements Casual in the SNES version too
- RecompLauncher asks for the SNES dump as an optional add-on
- 60 Hz Lock runs at 60.00 frames a second instead of 60.02
- Title-screen buttons stay on screen in narrow windows
- Keys and buttons can be changed: Options > Controls has Keyboard Keys (steer, gas, nitro, coin, rewind) and Controller Buttons (gas, nitro, coin, rewind, view; triggers, shoulders and back paddles all work). The menu keys and Start stay fixed. Hints and How to Play show the keys in use
- The menu cursor no longer stops on How to Play's read-only lines
- Linux releases are built in the Steam Linux Runtime 3.0 SDK, so they run on glibc 2.31 and later (SteamOS, Ubuntu 20.04, Debian 11 and newer) instead of needing a 2024 system, and come as an AppImage as well as a tarball
- `--version` prints the version and exits
- config.ini is grouped and commented: each setting says what values it takes
- Gamma setting in Display, and Colour-Blind Filter: Protan (red-weak), Deutan (green-weak) or Tritan (blue-weak) shifts the colours that eye confuses toward ones it can tell apart. The filter stays on in Original View
- Output setting in Sound picks the audio device; the system default is used if that device is unplugged
- A window resized or moved under a still mouse pointer no longer moves the menu's selection
- Frame Limit: Screen Rate, Game Rate (66 Hz: each game frame drawn once, smoothest with VRR and easiest on a battery) or Off. With vsync off the game no longer draws hundreds of frames a second
- Sound options: Cabinet character (the amp and speaker's roll-off of the 8-bit hiss) or Clean, mono-safe Wide stereo, and Audio Latency (40, 60 or 100 ms)
- Blurred border: the bars beside the picture on wide screens, such as the Steam Deck's, can show a dim blur of the game instead of black
- Left and Right move one place per tap in the game's own menus (initials, birthdate, country and the Speed Shop), repeating at a steady pace when held, instead of racing through the choices. Steering in races is unchanged
- Not yet tried: the SNES version played by hand on a controller (its rumble, a win and its achievement events have only run in scripted games), and a Steam Deck. Achievements unlock once RecompLauncher has reviewed the list

## [0.3.0-beta.1] - 2026-12-12

- Game events read from the game's RAM: race start and track, laps, nitro, finishing place and money (docs/ram-map.md)
- Rumble on nitro, jump landings (harder landings rumble harder), wall hits, truck bumps, laps (a short buzz) and wins, with a strength setting; each player feels only their own truck
- Rich presence text (track, lap and place), shown in the stats overlay
- Other arcade versions: MAME's rev 3 (offroad3), Track-Pak (offroadt) and two-player Track-Pak (offroadt2p) sets are recognised and run with their board differences, each keeping its own saves; with more than one in the romset folder, Options has a Game Version choice. Untested until someone runs them with those romsets
- Split and merged MAME romsets: clone zips are read together with the parent zip next to them
- Recomp Achievements: the library is built in, sending events, a prize-money leaderboard and rich presence to RecompLauncher; the list (docs/achievements.md, packaging/achievements.json) is a draft for review
- Options split into Display, Sound, Controls, Players and Gameplay pages
- CRT Look: an arcade monitor's colour stripes with soft scanlines; Brightness, Contrast and Colour controls
- Sharp pixel filter, now the default: crisp pixels that stay even at any window size (Nearest and Smooth remain)
- Menu Size setting; menus that would not fit the screen shrink to fit, and hints wrap
- Players page: pick which controller is player 1, 2 or 3 by pressing a button on it, or swap seats
- Menu hints name the buttons of the controller in use (A/B, Cross/Circle) or the keys
- Pause in Background: the pause menu opens when the game loses focus (Steam overlay, Quick Access menu, alt-tab, sleep)
- Steam Deck and Steam Machine guide: docs/steam-deck.md
- Control hints: a bar names the keys (or the controller's buttons) for the screen you are on: how to insert a coin on the title screen, how to pick initials and upgrades in the Speed Shop, and the driving controls for the first seconds of each race. Turn it off with Control Hints in Gameplay
- How to Play page, in the pause menu, in Options and as a button on the title screen
- Not yet tried: a Steam Deck, and the rev 3 and Track-Pak romsets. Achievements unlock once RecompLauncher has reviewed the list

## [0.2.0-beta.1] - 2026-12-12

- Project page at deten.github.io/offroad-recomp
- RecompLauncher support: Easy Setup for your romset, a settings page, saves and logs
- `--game` names the romset; logs move to a `logs` folder that keeps the last five runs
- The two Z80 CPUs now run in exact instruction order, and faster than before
- Recompiled code: the game's Z80 code is translated to C and compiled on your PC when the game starts (TinyCC, shipped as `libtcc`), with the interpreter for anything not yet found; code found while playing is kept in `codemap.txt` for the next start. Turn it off with Recompiled Code in the Advanced settings
- Pause menu (Esc or the controller's Start button): resume, save and load states in four slots, options, controller test, exit
- Options menu with every setting from the F-keys, plus steering sensitivity, gyro inversion and recompiled code
- Options and Exit buttons on the title screen, for the mouse
- Rewind: hold R or the left trigger to go back up to about 18 seconds
- Run-ahead of one or two frames to cut input lag (off by default)

## [0.1.0-beta.1] - 2026-12-12

- First test release, for Windows and Linux
- Sound board: 80186 CPU, timers, DACs and the AY-8910; the game runs at full speed with sound
- Frame-by-frame comparison tools against MAME

## [0.0.0] - 2026-12-11

- Main board: the game boots to attract mode and plays the demo race
- Z80 core shared by the interpreter and the future recompiler
- Runtime: romset check, arcade-speed clock, Original View and Enhanced view
