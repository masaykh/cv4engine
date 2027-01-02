#!/bin/bash
# build.sh - the 64-bit engine, cv4_engine.exe: SDL3 (window, input, sound), bgfx
# (drawing), Dear ImGui (text and boxes), niflib (models). See docs/BUILD.md.
# usage: build.sh [file.cpp ...]   compile only these files again, then link
set -eu
cd "$(dirname "$0")"
. ../config.sh

BGFX=$DEPS/bgfx-src
BGFX_LIB=$DEPS/bgfx-build/cmake
NIFLIB=$DEPS/niflib-src
FFMPEG=${CV4_FFMPEG:-$DEPS/ffmpeg}
need "$BGFX_LIB/bgfx/shaderc.exe"               "run tools/get_deps.sh first"
need "$DEPS/niflib-build/libniflib_static.a"    "run tools/get_deps.sh first"
need "$FFMPEG/lib/libavcodec.dll.a"             "run tools/build_ffmpeg.sh first"
need "$UCRT/include/SDL3/SDL.h"                 "install the MSYS2 packages listed in docs/BUILD.md"

O=$BUILD/engine
mkdir -p "$O" shaders/build
IMGUI=$BGFX/bgfx/3rdparty/dear-imgui

FLAGS=(-O2 -g -fno-omit-frame-pointer -ffile-prefix-map="$(cygpath -m "$DEPS")"=. -I ../cv4_ipc)
CXX=(clang++ -std=c++20 "${FLAGS[@]}" -Wno-deprecated-declarations -Wno-unused-function -Wno-class-conversion
     -DNIFLIB_STATIC_LINK -DBX_CONFIG_DEBUG=0
     -I "$BGFX/bgfx/include" -I "$BGFX/bx/include" -I "$BGFX/bx/include/compat/mingw" -I "$BGFX/bimg/include"
     -I "$BGFX/bgfx/3rdparty" -I "$BGFX/bgfx/examples/common"
     -I "$NIFLIB/include" -I "$NIFLIB/include/obj" -I "$NIFLIB/include/gen"
     -I "$FFMPEG/include" -I ../third_party/pugixml -I ../third_party/dr_libs)

shader() {      # one file with the three forms the program may need
    local s=$1 kind=${1:0:1} form profile
    for form in "windows s_5_0 dxbc" "linux 130 glsl" "linux spirv spv"; do
        set -- $form
        "$BGFX_LIB/bgfx/shaderc.exe" -f shaders/$s.sc -o shaders/build/${s}_$3.h --type $kind \
            --platform $1 --profile $2 -O 3 --bin2c ${s}_$3 -i "$BGFX/bgfx/src" --varyingdef shaders/varying.def.sc || return 1
    done
    cat shaders/build/${s}_{dxbc,glsl,spv}.h > shaders/build/$s.bin.h
}

SOURCES=(main art_db audio city_layout city_renderer effects fpk_archive hud_renderer layer_overlay live_hud map_layers menu movie
         nif_model nifqhull_stub platform plot_renderer religion_scene settings setup_data shot_capture
         texture_loader theme unit_actors water_renderer world_renderer)
OBJ=("${SOURCES[@]/#/$O/}")
OBJ=("${OBJ[@]/%/.o}")
for n in imgui imgui_draw imgui_tables imgui_widgets bgfx_imgui pugixml cv4_ipc_sock; do OBJ+=("$O/$n.o"); done

if [ $# -gt 0 ]; then
    for f in "$@"; do compile "$O/${f%.cpp}.o" "${CXX[@]}" -c "${f%.cpp}.cpp"; done
    finish
else
    echo "=== shaders ==="
    for s in {vs,fs}_{world,nif,terrain,water,wave,scene}; do
        while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n || true; done
        shader $s & pids+=($!)
    done
    finish
    echo "=== engine ==="
    for f in "${SOURCES[@]}"; do compile "$O/$f.o" "${CXX[@]}" -c $f.cpp; done
    for f in imgui imgui_draw imgui_tables imgui_widgets; do compile "$O/$f.o" "${CXX[@]}" -c "$IMGUI/$f.cpp"; done
    compile "$O/bgfx_imgui.o" "${CXX[@]}" -c "$BGFX/bgfx/examples/common/imgui/imgui.cpp"
    compile "$O/pugixml.o" "${CXX[@]}" -c ../third_party/pugixml/pugixml.cpp
    # the pipe and the socket: cv4_ipc_sock.c takes cv4_ipc_pipe_win.c in
    compile "$O/cv4_ipc_sock.o" clang "${FLAGS[@]}" -c ../cv4_ipc/cv4_ipc_sock.c
    finish
fi

# Version details, a manifest and the icon (see cv4_modhost/build.sh for why).
VER=$(tr -d " \r\n" < ../VERSION); VC=$(echo "$VER" | tr . ,),0
cat > cv4_engine_res.rc <<RC
#include <winver.h>
1 ICON "../tools/cv4engine.ico"
1 24 "cv4_engine.manifest"
VS_VERSION_INFO VERSIONINFO
FILEVERSION $VC
PRODUCTVERSION $VC
FILEOS VOS_NT_WINDOWS32
FILETYPE VFT_APP
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904b0"
    BEGIN
      VALUE "CompanyName", "cv4engine project"
      VALUE "FileDescription", "cv4engine (window, drawing and sound)"
      VALUE "FileVersion", "$VER"
      VALUE "InternalName", "cv4_engine"
      VALUE "LegalCopyright", "Apache License 2.0, https://github.com/masaykh/cv4engine"
      VALUE "OriginalFilename", "cv4_engine.exe"
      VALUE "ProductName", "cv4engine"
      VALUE "ProductVersion", "$VER"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
RC
windres -O coff -i cv4_engine_res.rc -o "$O/cv4_engine_res.o"
OBJ+=("$O/cv4_engine_res.o")

echo "=== cv4_engine.exe ==="
rm -f cv4_engine.exe
# The linker warns about a harmless duplicate in niflib for each of its files.
clang++ -mwindows -o cv4_engine.exe "${OBJ[@]}" \
    -L "$BGFX_LIB/bgfx" -L "$BGFX_LIB/bimg" -L "$BGFX_LIB/bx" -lbgfx -lbimg_decode -lbimg -lbx \
    -L "$DEPS/niflib-build" -lniflib_static -lSDL3 -L "$FFMPEG/lib" -lavformat -lavcodec -lavutil \
    -lgdi32 -lopengl32 -ldxgi -ld3d11 -luser32 -lkernel32 -lpsapi -lcomdlg32 -lws2_32 2>&1 \
  | { grep -v "duplicate section .* has different size" || true; }
[ -f cv4_engine.exe ] || { echo "LINK FAILED"; exit 1; }
cp -u "$FFMPEG"/bin/*.dll "$UCRT"/bin/{SDL3,libstdc++-6,libgcc_s_seh-1,libwinpthread-1}.dll .
ls -la cv4_engine.exe
