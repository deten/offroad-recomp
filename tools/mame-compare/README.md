# MAME state comparison

Checks the emulation against MAME frame by frame. Both sides write the same record
once per frame: master and slave RAM, video RAM, palette RAM, scroll and bank registers.

```
DUMP_OUT=mame.bin DUMP_FRAMES=6000 mame offroad -rompath <dir with offroad.zip> \
    -autoboot_script tools/mame-compare/dump_state.lua \
    -video none -sound none -nothrottle -seconds_to_run 200 -nvram_directory <empty dir>

OFFROAD_STATEDUMP=ours.bin offroad-headless offroad.zip 6000 <outdir> 0

python tools/mame-compare/compare_state.py mame.bin ours.bin
```

Start both from empty NVRAM so the EEPROM defaults are the same.

## What to expect

MAME runs the three CPUs in turn, with slice lengths set by its timers. We use fixed
slices of 1/64 of a scanline. The real board runs them in parallel. A difference in
the game's inter-CPU handshakes is therefore not by itself a bug on either side.

Result with MAME 0.289, 6000 frames from a cold start:

- Palette, scroll and bank registers match on every frame.
- Visible video RAM matches through the title, hints screen and the start of the demo
  race, apart from 1–3 bytes for a single frame where one side sampled mid-draw.
- Before frame 1849 the only game-RAM differences are working variables of the
  drawing code during boot and the title screen, which agree again within a few frames.
- Game RAM first differs persistently at frame 1849 (about 28 s): a sound command parameter off by
  one, caused by when the master sees the sound board's reply. From there the demo race
  differs in one bonus item on the track; the cars stay the same.
