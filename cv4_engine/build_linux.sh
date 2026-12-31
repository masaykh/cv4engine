#!/bin/bash
# build_linux.sh - the engine as a native Linux program, cv4_engine. See docs/BUILD.md, "Linux".
# usage: build_linux.sh [file.cpp ...]   compile only these files again, then link
#
# Sources are read from this folder; objects and the program go to $CV4_LINUX_BUILD
# (default ~/cv4build, a Linux file system: fast, also when the sources are on a Windows
# drive under WSL). The finished program, with the files it needs beside it, is copied to
# build/linux in the source tree (CV4_LINUX_OUT names another place).
set -eu
cd "$(dirname "$0")"
. ../config.sh
LBUILD=${CV4_LINUX_BUILD:-$HOME/cv4build}
DEPS=$LBUILD/deps
OUT=${CV4_LINUX_OUT:-$ROOT/build/linux}

BGFX=$DEPS/bgfx-src
BGFX_LIB=$DEPS/bgfx-build/cmake
NIFLIB=$DEPS/niflib-src
need "$BGFX_LIB/bgfx/libbgfx.a"                 "run tools/get_deps_linux.sh first"
need "$DEPS/niflib-build/libniflib_static.a"    "run tools/get_deps_linux.sh first"
pkg-config --exists sdl3 || { echo "missing: SDL3 (install libsdl3-dev, docs/BUILD.md)"; exit 1; }
# FFmpeg: the small one of tools/get_deps_linux.sh, or the distribution's with CV4_FFMPEG=system.
if [ "${CV4_FFMPEG:-}" = system ]; then
    AV_INC=($(pkg-config --cflags libavformat libavcodec libavutil))
    AV_LIB=($(pkg-config --libs libavformat libavcodec libavutil))
else
    need "$DEPS/ffmpeg/lib/libavcodec.so"       "run tools/get_deps_linux.sh first"
    AV_INC=(-I "$DEPS/ffmpeg/include")
    AV_LIB=(-L "$DEPS/ffmpeg/lib" -lavformat -lavcodec -lavutil)
fi
# The link to the host on Linux is a socket: one file implements all of cv4_ipc.h.
IPC=${CV4_IPC_SOURCE:-../cv4_ipc/cv4_ipc_sock.c}
need "$IPC"                                     "the socket transport (cv4_ipc/cv4_ipc_sock.c) is not there"

O=$LBUILD/engine
GEN=$LBUILD/shadergen           # shader headers made here, when the source tree has none
mkdir -p "$O"
IMGUI=$BGFX/bgfx/3rdparty/dear-imgui

FLAGS=(-O2 -g -fno-omit-frame-pointer -ffile-prefix-map="$DEPS"=. -ffile-prefix-map="$ROOT"=. -I ../cv4_ipc)
# No Direct3D form of the shaders on Linux: the headers may or may not hold one.
# CV4_WRAP_FOPEN with the linker's --wrap below: every fopen of the program goes through
# nativePath (platform.cpp), so a file the mod names in another case is still found.
CXX=(clang++ -std=c++20 "${FLAGS[@]}" -Wno-deprecated-declarations -Wno-unused-function -Wno-class-conversion
     -DNIFLIB_STATIC_LINK -DBX_CONFIG_DEBUG=0 -DBGFX_PLATFORM_SUPPORTS_DXBC=0 -DCV4_WRAP_FOPEN
     -I "$BGFX/bgfx/include" -I "$BGFX/bx/include" -I "$BGFX/bx/include/compat/linux" -I "$BGFX/bimg/include"
     -I "$BGFX/bgfx/3rdparty" -I "$BGFX/bgfx/examples/common"
     -I "$NIFLIB/include" -I "$NIFLIB/include/obj" -I "$NIFLIB/include/gen"
     "${AV_INC[@]}" $(pkg-config --cflags sdl3) -I ../third_party/pugixml -I ../third_party/dr_libs -I "$GEN" ${CV4_CXXFLAGS:-})

SHADERS=({vs,fs}_{world,nif,terrain,water,wave,scene})
shader() {      # one file with the two forms a Linux program may need (OpenGL, Vulkan)
    local s=$1 kind=${1:0:1} form
    for form in "130 glsl" "spirv spv"; do
        set -- $form
        "$BGFX_LIB/bgfx/shaderc" -f shaders/$s.sc -o "$GEN/shaders/build/${s}_$2.h" --type $kind \
            --platform linux --profile $1 -O 3 --bin2c ${s}_$2 -i "$BGFX/bgfx/src" --varyingdef shaders/varying.def.sc || return 1
    done
    cat "$GEN/shaders/build/${s}"_{glsl,spv}.h > "$GEN/shaders/build/$s.bin.h"
}
# The Windows build (build.sh) writes shaders/build/*.bin.h with the Direct3D, OpenGL and
# Vulkan forms; they serve here as they are. This script never writes there: a tree without
# them (a Linux-only checkout) gets its own in $GEN, which the compiler finds through -I.
shaders() {
    local s stale=0 have=0
    for s in "${SHADERS[@]}"; do
        [ -f shaders/build/$s.bin.h ] || continue
        have=1
        [ shaders/build/$s.bin.h -nt shaders/$s.sc ] && [ shaders/build/$s.bin.h -nt shaders/varying.def.sc ] || stale=1
    done
    if [ $have = 1 ]; then
        [ $stale = 0 ] || { echo "shaders/build is older than the shader sources: run build.sh on Windows again,"
                            echo "  or remove shaders/build so that this script makes its own"; exit 1; }
        echo "=== shaders: from shaders/build (made by build.sh) ==="
        return
    fi
    need "$BGFX_LIB/bgfx/shaderc"               "run tools/get_deps_linux.sh first"
    echo "=== shaders ==="
    mkdir -p "$GEN/shaders/build"
    for s in "${SHADERS[@]}"; do
        while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n || true; done
        shader $s & pids+=($!)
    done
    finish
}

# The list of our own files is the one in build.sh, so that the two cannot drift apart.
eval "$(sed -n '/^SOURCES=(/,/)$/p' build.sh)"
OBJ=("${SOURCES[@]/#/$O/}")
OBJ=("${OBJ[@]/%/.o}")
for n in imgui imgui_draw imgui_tables imgui_widgets bgfx_imgui pugixml cv4_ipc_sock; do OBJ+=("$O/$n.o"); done

if [ $# -gt 0 ]; then
    for f in "$@"; do compile "$O/${f%.cpp}.o" "${CXX[@]}" -c "${f%.cpp}.cpp"; done
    finish
else
    shaders
    echo "=== engine ==="
    for f in "${SOURCES[@]}"; do compile "$O/$f.o" "${CXX[@]}" -c $f.cpp; done
    for f in imgui imgui_draw imgui_tables imgui_widgets; do compile "$O/$f.o" "${CXX[@]}" -c "$IMGUI/$f.cpp"; done
    compile "$O/bgfx_imgui.o" "${CXX[@]}" -c "$BGFX/bgfx/examples/common/imgui/imgui.cpp"
    compile "$O/pugixml.o" "${CXX[@]}" -c ../third_party/pugixml/pugixml.cpp
    finish
fi
compile "$O/cv4_ipc_sock.o" clang "${FLAGS[@]}" -c "$IPC"
finish

echo "=== cv4_engine ==="
rm -f "$O/cv4_engine"
# Libraries beside the program are found first ($ORIGIN): the FFmpeg ones are copied there.
clang++ -o "$O/cv4_engine" "${OBJ[@]}" \
    -L "$BGFX_LIB/bgfx" -L "$BGFX_LIB/bimg" -L "$BGFX_LIB/bx" -lbgfx -lbimg_decode -lbimg -lbx \
    -L "$DEPS/niflib-build" -lniflib_static $(pkg-config --libs sdl3) "${AV_LIB[@]}" \
    -lGL -lEGL -lX11 -lwayland-egl -lwayland-client -ldl -lpthread -lm -Wl,-rpath,'$ORIGIN' -Wl,--wrap=fopen -Wl,--wrap=fopen64
[ -f "$O/cv4_engine" ] || { echo "LINK FAILED"; exit 1; }

# The program with what it reads from its own folder, laid out as tools/make_release.sh does.
mkdir -p "$OUT/data"
cp "$O/cv4_engine" "$OUT/cv4_engine.new" && mv -f "$OUT/cv4_engine.new" "$OUT/cv4_engine"     # also while an older one runs
cp data/main_menu.xml data/map_layers.xml "$OUT/data/"
rm -rf "$OUT/maps" "$OUT/mods"
cp -r maps mods "$OUT/"; find "$OUT/mods" -type d -name pyc -prune -exec rm -rf {} +
if [ "${CV4_FFMPEG:-}" != system ]; then
    for f in "$DEPS"/ffmpeg/lib/lib{avformat,avcodec,avutil}.so.*; do      # the name the program asks for: libavcodec.so.63
        case ${f##*.so.} in *.*) ;; *) cp -L "$f" "$OUT/" ;; esac
    done
    cp "$DEPS/ffmpeg/COPYING.LGPLv2.1" "$OUT/FFmpeg-COPYING.LGPLv2.1"
fi
ls -la "$OUT/cv4_engine"
