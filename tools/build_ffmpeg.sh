#!/bin/bash
# build_ffmpeg.sh - the smallest FFmpeg that plays the game's films (Bink), as LGPL 2.1 DLLs.
# Needs the MSYS2 packages make and diffutils besides the compiler.
set -eu
. "$(dirname "$0")/../config.sh"
# Another MSYS (Git Bash) does not mix with MSYS2's make.
[ "$MSYS_ROOT/usr/bin/bash" -ef /usr/bin/bash ] || exec "$MSYS_ROOT/usr/bin/bash" "$0" "$@"
V=9.1
OUT=$DEPS/ffmpeg
mkdir -p "$DEPS/ffmpeg-build/tmp"
T=$(cygpath -m "$DEPS/ffmpeg-build/tmp")     # gcc is a Windows program: it needs a Windows path
export MSYSTEM=UCRT64 PATH=$MSYS_ROOT/usr/bin:$PATH TMPDIR=/tmp TMP=$T TEMP=$T
export PATH=$UCRT/bin:$PATH
cd "$DEPS"
[ -f ffmpeg-$V.tar.xz ] || curl -fLO https://ffmpeg.org/releases/ffmpeg-$V.tar.xz
[ -d ffmpeg-$V ] || tar xf ffmpeg-$V.tar.xz
cd ffmpeg-build
../ffmpeg-$V/configure --prefix=out --target-os=mingw64 --arch=x86_64 --cc=gcc \
  --disable-autodetect --disable-everything --disable-programs --disable-doc --disable-network \
  --disable-avdevice --disable-avfilter --disable-swscale --disable-swresample --disable-x86asm \
  --enable-shared --disable-static --disable-debug --extra-ldflags=-static-libgcc \
  --enable-demuxer=bink --enable-decoder=bink,binkaudio_dct,binkaudio_rdft --enable-protocol=file
make -j "$JOBS"
make install
rm -rf "$OUT"; mv out "$OUT"
cp ../ffmpeg-$V/COPYING.LGPLv2.1 "$OUT/"
