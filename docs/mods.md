# Mods

A mod changes the game itself: its text, tracks, graphics, rules or anything else in its program. Mods for this port are patches in the IPS or BPS format, the usual formats for ROM hacks. The game applies them to its own copy of your romset or SNES or NES dump each time it loads, after checking your files. Your files are never changed.

## Using mods

1. Open Mods (on the main menu, or in Options), and pick **Open Mods Folder**. It's the `mods` folder in your data folder (next to `config.ini`).
2. Put each mod in its own folder there, as its author gives it: `mods/Faster Trucks/`, `mods/New Tracks/`. A mod's `.zip` can go there as it is: the game unpacks it into a folder of its own the next time it lists the mods.
3. Back in Mods, switch the mod On. The game restarts with it.

**With a controller, or on a Steam Deck or Steam Machine in Gaming Mode**, pick **Add Mods...** on the Mods page instead. It looks in your Downloads folder and on any USB stick or SD card plugged in (two folders deep), and lists the mods it finds: a mod's folder, a `.zip` of one, or a lone `.ips` or `.bps` patch. Pick one and it's copied into the mods folder, ready to switch on. Only a mod's `mod.ini` and patches are copied. A lone patch named for an arcade ROM file (`03-22121-04.u58t.ips`) is kept as it is; any other lone patch is taken as one for the SNES or the NES version, by the size it was made for where the patch tells, then by its name, and otherwise for the version you are playing. Plug a stick in while the page is open and pick **Look Again**. In Gaming Mode, Open Mods Folder isn't on the page, since there's no file manager to open it in.

Switch it Off the same way. With more than one mod on, they apply in the order of their folder names.

A modded game keeps its high scores, settings, save states and code cache in its own folder, `modded/<version>-<code>`, so the unmodded game's are left alone. The code changes with the mods switched on. Achievements count as Casual while a mod is on. Online play only pairs players with the same mods on.

If a patch can't be applied, the mod's other patches still are; the Mods page lists what failed and why, and so does the log.

## Making a mod

A mod is a folder holding patches and, optionally, a `mod.ini`:

```
mods/
  Faster Trucks/
    mod.ini
    03-22121-04.u58t.ips
    snes.bps
```

**Arcade patches** are named after the MAME romset file they patch, with `.ips` or `.bps` added: `03-22121-04.u58t.ips` patches that file of the `offroad` (rev 4) set. A patch applies to whichever loaded version has a file of that name; a mod for rev 4's program files won't apply to rev 3, whose files are named differently. MAME's source (`leland.cpp`) lists every file of each set and where it sits in the board's memory. A patch must keep its file the same size.

**SNES patches** are named `snes.ips` or `snes.bps`. They apply to the ROM without a copier header (a 512-byte header, if your dump has one, is removed first). A BPS patch may change the ROM's size.

**NES patches** are named `nes.ips` or `nes.bps`. They apply to the `.nes` file as it is, 16-byte header included, which is what ROM hacking tools work on. A BPS patch made from the ROM without its header works too.

BPS is the safer format: it records the checksum of the file it was made from, so a patch made for another version or a headered dump is refused with a message instead of damaging the game. IPS has no such check. Tools such as Floating IPS (`flips`) make both from an original and a changed file.

**mod.ini** gives the mod's name and details for the Mods page. Every line is optional:

```
name = Faster Trucks
author = Your Name
version = 1.2
description = Top speed up by a third.
```

Without it, the page shows the folder's name.

### Notes for makers

- The game's code is recompiled from the patched program each time it starts, so changed code runs as fast as the original.
- Some of the port's extras read the game's memory: rumble, the control hints, Up and Down on the game's menus, rich presence and achievements. A mod that moves those variables may confuse them. [ram-map.md](ram-map.md), [snes-ram-map.md](snes-ram-map.md) and [nes-ram-map.md](nes-ram-map.md) list what they read.
- Say in `description` which version you made and tested the mod on.
