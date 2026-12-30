#!/bin/bash
# make_release.sh - puts a playable folder in build/cv4engine and zips it.
# Nothing of the game goes in: play.cmd finds its files on the player's computer.
set -eu
. "$(dirname "$0")/../config.sh"
OUT=$BUILD/cv4engine
FFMPEG=${CV4_FFMPEG:-$DEPS/ffmpeg}
need "$ROOT/cv4_engine/cv4_engine.exe" "run cv4_engine/build.sh first"
need "$ROOT/cv4_modhost/cv4_modhost.exe" "run cv4_modhost/build.sh first"
rm -rf "$OUT"; mkdir -p "$OUT/data" "$OUT/licenses" "$OUT/menu_items"
cd "$ROOT"
strip -s cv4_engine/cv4_engine.exe -o "$OUT/cv4_engine.exe"
cp cv4_modhost/cv4_modhost.exe cv4_modhost/*.py tools/play.cmd tools/find_game.ps1 LICENSE NOTICE THIRD_PARTY.md CHANGELOG.md docs/PLAY.md docs/MAP_LAYERS.md "$OUT/"
cp cv4_modhost/menu_items/*.txt "$OUT/menu_items/"
cp cv4_engine/data/main_menu.xml cv4_engine/data/map_layers.xml "$OUT/data/"
cp -r cv4_engine/maps "$OUT/"; cp -r cv4_engine/mods "$OUT/"; find "$OUT/mods" -type d -name pyc -prune -exec rm -rf {} +          # what is special about single mods: docs/MAP_LAYERS.md
cp "$FFMPEG"/bin/{avcodec-63,avformat-63,avutil-61}.dll "$UCRT"/bin/{SDL3,libstdc++-6,libgcc_s_seh-1,libwinpthread-1}.dll "$OUT/"
L=$OUT/licenses
cp third_party/pugixml/LICENSE.txt "$L/pugixml.txt"
cp third_party/dr_libs/LICENSE.txt "$L/dr_libs.txt"
for d in bgfx bx bimg; do cp "$DEPS/bgfx-src/$d/LICENSE" "$L/$d.txt"; done
cp "$DEPS/bgfx-src/bgfx/3rdparty/dear-imgui/LICENSE.txt" "$L/dear-imgui.txt"
cp "$DEPS/niflib-src/license.txt" "$L/niflib.txt"
cp "$FFMPEG/COPYING.LGPLv2.1" "$L/ffmpeg-LGPLv2.1.txt"
cp tools/build_ffmpeg.sh "$L/ffmpeg-build.sh"
cp "$UCRT/share/licenses/SDL3/LICENSE.txt" "$L/SDL3.txt"
cp "$UCRT/share/licenses/gcc-libs/COPYING3" "$L/gcc-GPLv3.txt"
cp "$UCRT/share/licenses/gcc-libs/COPYING.RUNTIME" "$L/gcc-runtime-exception.txt"
cp "$UCRT/share/licenses/libwinpthread/COPYING" "$L/winpthreads.txt"
ZIP=$BUILD/cv4engine-$(tr -d '\r\n' < "$ROOT/VERSION")-windows.zip
rm -f "$ZIP"
"$PYTHON" - "$(cygpath -m "$OUT")" "$(cygpath -m "$ZIP")" <<'PY'
import os, sys, zipfile
out, name = sys.argv[1:]
with zipfile.ZipFile(name, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for folder, _, files in os.walk(out):
        for f in sorted(files):
            p = os.path.join(folder, f)
            z.write(p, os.path.relpath(p, os.path.dirname(out)))
PY
ls -la "$ZIP"
