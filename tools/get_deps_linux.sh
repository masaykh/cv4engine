#!/bin/bash
# get_deps_linux.sh - Linux: fetch and build bgfx, niflib and the small FFmpeg, at the same
# versions as the Windows build (tools/get_deps.sh, tools/build_ffmpeg.sh). SDL3 comes from
# the distribution (libsdl3-dev). The packages to install first are listed in docs/BUILD.md.
# Everything goes to $CV4_LINUX_BUILD/deps (default ~/cv4build/deps): keep that folder on a
# Linux file system, also when the sources are on a Windows drive (WSL).
set -eu
. "$(dirname "$0")/../config.sh"
LBUILD=${CV4_LINUX_BUILD:-$HOME/cv4build}
DEPS=$LBUILD/deps
mkdir -p "$DEPS"; cd "$DEPS"

fetch() {   # <folder> <url> <commit>
    [ -d "$1/.git" ] || git clone "$2" "$1"
    git -C "$1" checkout -q "$3"
}
fetch bgfx-src https://github.com/bkaradzic/bgfx.cmake.git 668550dc7c47c71860a39c5ef4c162e79294c93f
git -C bgfx-src submodule update --init --recursive
fetch niflib-src https://github.com/niftools/niflib.git e29166183e23c3477fb7e08d4523dd111440947e
# Without qhull (a submodule we do not need), and "byte" made clear for today's compilers.
sed -i '/src\/nifqhull.cpp/d' niflib-src/CMakeLists.txt
sed -i 's/vector<byte>/vector<Niflib::byte>/' niflib-src/src/obj/bhkMoppBvTreeShape.cpp
# A skin may name a bone that is not there; freeing another skin of the same skeleton then read through it
# (the engine died without a word when such a model was loaded: the Mazatl commander of Ashes of Erebus).
sed -i 's/^\(\s*\)bones\[i\]->SetSkinFlag(true);/\1if ( bones[i] != NULL ) bones[i]->SetSkinFlag(true);/' niflib-src/src/obj/NiNode.cpp

MAP=-ffile-prefix-map=$DEPS=.      # no folder names of this computer in the program
GCC=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++)
# The same switches as on Windows. bgfx finds X11, Wayland, OpenGL and Vulkan by itself.
# bgfx's own limits (4096 pictures, 4096 meshes) are too low for a long game on a huge map with a large mod:
# past them new art is not drawn (units without skins, buttons without pictures).
LIMITS="-DBGFX_CONFIG_MAX_TEXTURES=16384 -DBGFX_CONFIG_MAX_VERTEX_BUFFERS=16384 -DBGFX_CONFIG_MAX_INDEX_BUFFERS=16384 -DBGFX_CONFIG_MAX_FRAME_BUFFERS=512"
cmake -S bgfx-src -B bgfx-build "${GCC[@]}" -DCMAKE_C_FLAGS="$MAP" -DCMAKE_CXX_FLAGS="$MAP $LIMITS" -DBGFX_BUILD_EXAMPLES=OFF -DBGFX_BUILD_TESTS=OFF -DBGFX_INSTALL=OFF \
    -DBGFX_BUILD_TOOLS=ON -DBGFX_BUILD_TOOLS_SHADER=ON -DBGFX_BUILD_TOOLS_GEOMETRY=OFF -DBGFX_BUILD_TOOLS_TEXTURE=OFF \
    -DBGFX_LIBRARY_TYPE=STATIC -DBGFX_OPENGL_VERSION=41 -DBGFX_CUSTOM_TARGETS=OFF
cmake --build bgfx-build -j "$JOBS"
cmake -S niflib-src -B niflib-build "${GCC[@]}" -DCMAKE_CXX_STANDARD=14 -DCMAKE_CXX_FLAGS="-w $MAP" -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build niflib-build -j "$JOBS" --target niflib_static

# The smallest FFmpeg that plays the game's films (Bink), as LGPL 2.1 shared libraries: the
# same version and switches as tools/build_ffmpeg.sh. CV4_FFMPEG=system skips this; the
# engine's build then takes the distribution's libav*-dev packages (pkg-config).
if [ "${CV4_FFMPEG:-}" != system ]; then
    V=9.1
    [ -f ffmpeg-$V.tar.xz ] || curl -fLO https://ffmpeg.org/releases/ffmpeg-$V.tar.xz
    [ -d ffmpeg-$V ] || tar xf ffmpeg-$V.tar.xz
    mkdir -p ffmpeg-build; cd ffmpeg-build
    ../ffmpeg-$V/configure --prefix="$DEPS/ffmpeg-build/out" --cc=gcc \
      --disable-autodetect --disable-everything --disable-programs --disable-doc --disable-network \
      --disable-avdevice --disable-avfilter --disable-swscale --disable-swresample --disable-x86asm \
      --enable-shared --disable-static --disable-debug \
      --enable-demuxer=bink --enable-decoder=bink,binkaudio_dct,binkaudio_rdft --enable-protocol=file
    make -j "$JOBS"
    make install
    rm -rf "$DEPS/ffmpeg"; mv out "$DEPS/ffmpeg"
    cp ../ffmpeg-$V/COPYING.LGPLv2.1 "$DEPS/ffmpeg/"
fi
echo "=== the libraries are in $DEPS ==="
