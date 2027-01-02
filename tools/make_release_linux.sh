#!/bin/bash
# make_release_linux.sh - the Linux package (EXPERIMENTAL): the native engine with the
# Windows host that runs under Wine. Run it on Linux (also WSL2) from the source tree,
# after cv4_engine/build_linux.sh there and cv4_modhost/build.sh on Windows (the host is
# a Windows program on every system; its .exe is taken from cv4_modhost/: the one with
# sockets, cv4_modhost_wine.exe, which goes into the package as cv4_modhost.exe).
# Nothing of the game goes in: play.sh finds it on the player's computer.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
L=${CV4_LINUX_OUT:-$ROOT/build/linux}
W=${CV4_LINUX_BUILD:-$HOME/cv4build}
VERSION=$(tr -d '\r\n' < "$ROOT/VERSION")
need() { [ -e "$1" ] || { echo "missing $1: $2"; exit 1; }; }
need "$L/cv4_engine" "run cv4_engine/build_linux.sh first"
need "$ROOT/cv4_modhost/cv4_modhost_wine.exe" "build the host on Windows first (cv4_modhost/build.sh)"
OUT=$W/package/cv4engine
rm -rf "$W/package"; mkdir -p "$OUT/licenses" "$OUT/menu_items"
cd "$ROOT"
strip -s "$L/cv4_engine" -o "$OUT/cv4_engine"
cp -r "$L/data" "$L/maps" "$L/mods" "$OUT/"; find "$OUT/mods" -type d -name pyc -prune -exec rm -rf {} +
cp "$L"/libav*.so.* "$OUT/"
cp cv4_modhost/cv4_modhost_wine.exe "$OUT/cv4_modhost.exe"; cp cv4_modhost/*.py "$OUT/"
cp cv4_modhost/menu_items/*.txt "$OUT/menu_items/"
[ -f docs/LINUX.md ] && D=docs || D=tools/public/docs
[ -f LICENSE ] && P=. || P=tools/public
cp tools/play.sh "$D/LINUX.md" "$D/PLAY.md" "$D/MAP_LAYERS.md" "$P/CHANGELOG.md" "$P/NOTICE" "$P/THIRD_PARTY.md" LICENSE "$OUT/" 2>/dev/null || cp tools/play.sh "$D/LINUX.md" "$D/PLAY.md" "$D/MAP_LAYERS.md" "$P/CHANGELOG.md" "$P/NOTICE" "$P/THIRD_PARTY.md" "$OUT/"
chmod +x "$OUT/play.sh" "$OUT/cv4_engine"
# SDL3 comes along, so that the program does not depend on the system having this version.
SDL=$(ldd "$L/cv4_engine" | sed -n 's/.*libSDL3\.so[^ ]* => \([^ ]*\) .*/\1/p')
[ -n "$SDL" ] && cp -L "$SDL" "$OUT/$(basename "$SDL")"
X=$OUT/licenses
cp third_party/pugixml/LICENSE.txt "$X/pugixml.txt"
cp third_party/dr_libs/LICENSE.txt "$X/dr_libs.txt"
for d in bgfx bx bimg; do cp "$W/deps/bgfx-src/$d/LICENSE" "$X/$d.txt" 2>/dev/null || true; done
cp "$W/deps/bgfx-src/bgfx/3rdparty/dear-imgui/LICENSE.txt" "$X/dear-imgui.txt" 2>/dev/null || true
cp "$W/deps/niflib-src/license.txt" "$X/niflib.txt" 2>/dev/null || true
cp "$L/FFmpeg-COPYING.LGPLv2.1" "$X/ffmpeg-LGPLv2.1.txt"
cp tools/build_ffmpeg.sh tools/get_deps_linux.sh "$X/" 2>/dev/null || true
for c in /usr/share/doc/libsdl3-0/copyright /usr/share/licenses/sdl3/LICENSE.txt; do [ -f "$c" ] && cp "$c" "$X/SDL3.txt" && break; done
T=$ROOT/build/cv4engine-$VERSION-linux-x86_64-experimental.tar.gz
mkdir -p "$ROOT/build"
tar -C "$W/package" -czf "$T" cv4engine
ls -la "$T"
echo "needs: $(ldd "$OUT/cv4_engine" | grep -c '=>') libraries; not found here: $(cd "$OUT" && LD_LIBRARY_PATH=. ldd ./cv4_engine | grep -c 'not found')"
