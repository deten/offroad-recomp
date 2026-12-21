#!/usr/bin/env python3
"""Packs the HD art for download and names its parts for the game.

    python tools/hd_art.py <pack folder> <release tag> <output folder>

Writes one zip for each track and screen, and one for the trucks, to the output folder, and
src/core/hd_art_parts.h with their sizes and SHA-256. A part that hasn't changed since the
last time keeps the address it has and isn't written: only what is in the output folder has to
be uploaded. A part that has changed gets a new name, with the next number, as older versions of
the game still fetch the one before. The zips don't depend on when or where they are made.
"""
import hashlib
import io
import pathlib
import re
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
HEADER = ROOT / "src/core/hd_art_parts.h"
ADDRESS = "https://github.com/deten/offroad-recomp/releases/download/"


def zipped(pack, folder):
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_STORED) as z:
        for f in sorted((p for p in folder.rglob("*") if p.is_file()), key=lambda p: p.relative_to(pack).as_posix()):
            info = zipfile.ZipInfo(f.relative_to(pack).as_posix(), (2000, 1, 1, 0, 0, 0))
            info.create_system = 3
            info.external_attr = 0o644 << 16
            z.writestr(info, f.read_bytes())
    return out.getvalue()


def main():
    pack, tag, out = pathlib.Path(sys.argv[1]), sys.argv[2], pathlib.Path(sys.argv[3])
    out.mkdir(parents=True, exist_ok=True)
    old, last = {}, {}  # the address of each file by its SHA-256, and of each part by its name
    if HEADER.exists():
        for name, path, sha in re.findall(r'\{"([^"]+)", "([^"]+)", \d+,\s*"([0-9a-f]{64})"\}', HEADER.read_text(encoding="utf-8")):
            old[sha] = last[name] = path
    folders = [pack / "trucks"] + sorted((pack / "scenes").iterdir())
    rows, whole, new = [], hashlib.sha256(), 0
    for d in folders:
        name = d.name.removeprefix("screen-")
        data = zipped(pack, d)
        sha = hashlib.sha256(data).hexdigest()
        path = old.get(sha)
        if not path:
            before = re.match(re.escape(name) + r"(?:-(\d+))?\.zip$", last[name].split("/")[-1]) if name in last else None
            path = f"{tag}/{name}-{int(before[1] or 1) + 1}.zip" if before else f"{tag}/{name}.zip"
            (out / path.split("/")[-1]).write_bytes(data)
            new += 1
        rows.append((name, path, len(data), sha))
        whole.update(sha.encode())
    text = ("#pragma once\n// Written by tools/hd_art.py: the parts of the HD art this version of the game uses.\n"
            "#include <cstdint>\n\nnamespace offroad {\n\n"
            f'inline constexpr const char* kHdArtAddress = "{ADDRESS}";\n'
            f'inline constexpr const char* kHdArtId = "{whole.hexdigest()[:12]}";\n'
            "struct HdArtPartEntry { const char* name; const char* path; std::uint64_t size; const char* sha256; };\n"
            "inline constexpr HdArtPartEntry kHdArtParts[] = {\n"
            + "".join(f'    {{"{n}", "{p}", {s},\n     "{h}"}},\n' for n, p, s, h in rows)
            + "};\n\n} // namespace offroad\n")
    HEADER.write_text(text, encoding="utf-8", newline="\n")
    print(f"{len(rows)} parts, {sum(r[2] for r in rows) / 1e6:.0f} MB; {new} to upload from {out}")


main()
