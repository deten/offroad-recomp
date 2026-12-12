#!/usr/bin/env python3
"""Compare two per-frame state dumps (MAME's and ours) and report where they differ.

usage: compare_state.py mame.bin ours.bin

Frame 0 is skipped for the game-RAM check: MAME samples its first frame later in
the boot than we do.

Stack areas (EF00-EFFF on both CPUs) are ignored for the game-RAM check: they hold
whatever the CPUs had on the stack at the sampling moment. A difference that lasts a
single frame in video RAM usually means one side sampled mid-draw.
"""
import sys
import numpy as np

REC = 0x1000 * 2 + 0x10000 + 0x400 + 5
VRAM, PAL, REGS = 0x2000, 0x12000, 0x12400


def load(path):
    return np.memmap(path, dtype=np.uint8, mode="r").reshape(-1, REC)


def game_ram(rec):
    return np.r_[rec[:0xF00], rec[0x1000:0x1F00]]


def visible(rec):
    return rec[VRAM:VRAM + 240 * 256].reshape(240, 256)[:, :160]


def main():
    a, b = load(sys.argv[1]), load(sys.argv[2])
    n = min(len(a), len(b))
    vis = np.array([int((visible(a[i]) != visible(b[i])).sum()) for i in range(n)])
    pal = sum(bool((a[i, PAL:REGS] != b[i, PAL:REGS]).any()) for i in range(n))
    regs = sum(bool((a[i, REGS:] != b[i, REGS:]).any()) for i in range(n))
    first = next((i for i in range(1, n) if (game_ram(a[i]) != game_ram(b[i])).any()), None)
    print(f"frames compared: {n}")
    print(f"palette differs in {pal} frames, scroll/bank in {regs} frames")
    print(f"first game-RAM difference: frame {first}")
    if first is not None:
        rec_a, rec_b = game_ram(a[first]), game_ram(b[first])
        for k in np.nonzero(rec_a != rec_b)[0][:16]:
            cpu, off = ("master", k) if k < 0xF00 else ("slave", k - 0xF00)
            print(f"  {cpu} {0xE000 + off:04X}: mame {rec_a[k]:02X} ours {rec_b[k]:02X}")
    transient = [i for i in range(n - 1) if vis[i] and not vis[i + 1]]
    print(f"visible video RAM differs in {int((vis > 0).sum())} frames "
          f"({len(transient)} of them single-frame)")
    for s in range(0, n, 500):
        c = vis[s:s + 500]
        print(f"  frames {s:5d}-{s + len(c) - 1:5d}: {int((c > 0).sum()):3d} differ, "
              f"median {int(np.median(c))} bytes")


if __name__ == "__main__":
    main()
