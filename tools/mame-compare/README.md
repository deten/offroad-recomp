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

We run the two Z80s in exact instruction-level lockstep: each CPU runs up to its next
I/O instruction and the I/O accesses happen in time order, which is byte-for-byte
the same as stepping both CPUs one instruction at a time. MAME instead runs each CPU
for a whole timeslice in turn, with slice lengths set by its timers, so one CPU can
see the other's work early or late. The real board runs them in parallel. Where the
game's inter-CPU handshakes depend on that ordering, MAME and we can legitimately
differ, and neither is a reference for the real board.

Result with MAME 0.289, 6000 frames from a cold start:

- Visible video RAM, palette and scroll match through boot, the title and the hints
  screen, apart from 1–3 bytes for a single frame where one side sampled mid-draw.
- Game RAM first differs lastingly at frame 432: a counter in the master's mailbox
  poll (E837) that depends on whether the slave's reply lands before the poll.
- The demo race diverges a few seconds after it starts (frame ~1757); the race runs
  normally on both sides.

A finer comparison against MAME is not meaningful beyond this point. Changes to the
CPU cores or the board are checked against our own interpreter instead, which is
exact and deterministic.
