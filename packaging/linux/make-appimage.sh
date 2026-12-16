#!/bin/sh
# Packs an installed release folder (cmake --install) as an AppImage of the same files, plus
# AppRun, a .desktop entry and the icon. RecompLauncher unpacks it and runs AppRun from the
# folder; a player can also run the AppImage itself.
#   packaging/linux/make-appimage.sh <installed folder> <output .AppImage> [appimagetool] [runtime file]
# Without a runtime file, appimagetool downloads the newest one.
set -eu
src=$1
out=$2
tool=${3:-appimagetool}
runtime=${4:-}
here=$(cd "$(dirname "$0")" && pwd)
appdir=$(mktemp -d)
trap 'rm -rf "$appdir"' EXIT

cp -a "$src"/. "$appdir"/
install -m 755 "$here/AppRun" "$appdir/AppRun"
install -m 644 "$here/offroad-recomp.desktop" "$appdir/offroad-recomp.desktop"
install -m 644 "$here/../icon-512.png" "$appdir/offroad-recomp.png"
ln -sf offroad-recomp.png "$appdir/.DirIcon"
test -f "$appdir/recomplauncher.json"
test -x "$appdir/offroad-recomp"

# No FUSE in containers: appimagetool runs from its own unpacked copy.
ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 "$tool" --no-appstream ${runtime:+--runtime-file "$runtime"} "$appdir" "$out"
