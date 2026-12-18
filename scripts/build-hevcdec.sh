#!/bin/bash
# Builds hevcdec.dll (HEVC-only FFmpeg, LGPL) in an MSYS2 MinGW64 shell. Output: build/hevcdec.dll
# Needs: gcc make nasm diffutils curl xz.   FFMPEG_VERSION defaults to 9.1; FFMPEG_SHA256 (optional) pins the source archive.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VER="${FFMPEG_VERSION:-9.1}"
WORK="${RUNNER_TEMP:-/tmp}/ffbuild"
mkdir -p "$WORK" "$ROOT/build"
cd "$WORK"
curl -fsSL -o ffmpeg.tar.xz "https://ffmpeg.org/releases/ffmpeg-$VER.tar.xz"
sha256sum ffmpeg.tar.xz
if [ -n "${FFMPEG_SHA256:-}" ]; then echo "$FFMPEG_SHA256  ffmpeg.tar.xz" | sha256sum -c -; fi
tar xf ffmpeg.tar.xz
mkdir -p obj out
cd obj
"$WORK/ffmpeg-$VER/configure" --prefix="$WORK/out" --arch=x86_64 --target-os=mingw32 \
  --disable-everything --disable-programs --disable-doc --disable-network --disable-autodetect \
  --disable-avdevice --disable-avformat --disable-avfilter --disable-swresample \
  --enable-swscale --enable-avcodec --enable-decoder=hevc --enable-parser=hevc \
  --enable-static --disable-shared --extra-cflags=-O2
make -j"$(nproc)"
make install
cd "$ROOT/src/decoder"
gcc -O2 -shared -static -I"$WORK/out/include" hevcdec.c -o "$ROOT/build/hevcdec.dll" \
  "$WORK/out/lib/libavcodec.a" "$WORK/out/lib/libswscale.a" "$WORK/out/lib/libavutil.a" -lbcrypt -lole32 -luser32
ls -l "$ROOT/build/hevcdec.dll"