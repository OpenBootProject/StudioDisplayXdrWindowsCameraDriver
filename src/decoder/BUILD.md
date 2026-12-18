# Building hevcdec.dll

`hevcdec.dll` is `hevcdec.c` linked statically against an HEVC-only build of FFmpeg's `libavcodec` (plus `libswscale`, `libavutil`).
No external DLL dependencies, about 18 MB. Exports: `hevc_create`, `hevc_decode_nv12`, `hevc_decode_stream`, `hevc_destroy`.

Used: FFmpeg 9.1 source, MSYS2 MinGW64 gcc 16, `nasm`, `make`. The setup is **LGPL** (no `--enable-gpl`, no external codecs).

```sh
# in an MSYS2 MinGW64 shell; FFSRC = FFmpeg source tree, OUT = install prefix
FFSRC=/c/ffsrc/ffmpeg-9.1 ; OUT=/c/ffbuild/out
mkdir -p /c/ffbuild && cd /c/ffbuild
$FFSRC/configure --prefix=$OUT --arch=x86_64 --target-os=mingw32 \
  --disable-everything --disable-programs --disable-doc --disable-network --disable-autodetect \
  --disable-avdevice --disable-avformat --disable-avfilter --disable-swresample \
  --enable-swscale --enable-avcodec --enable-decoder=hevc --enable-parser=hevc \
  --enable-static --disable-shared --extra-cflags=-O2
make -j && make install

# then, in src/decoder of this repository
gcc -O2 -shared -static -I$OUT/include hevcdec.c -o hevcdec.dll \
  $OUT/lib/libavcodec.a $OUT/lib/libswscale.a $OUT/lib/libavutil.a -lbcrypt -lole32 -luser32
```

`hevctest.c` is a small harness (feeds an Annex-B `.hevc` file through `hevc_decode_stream`). A 1080p 10-bit test stream:
`ffmpeg -f lavfi -i testsrc2=size=1920x1080:rate=30 -frames:v 90 -c:v libx265 -pix_fmt yuv420p10le -x265-params keyint=30:repeat-headers=1 -f hevc test10.hevc`.

**LGPL note.** If you distribute the DLL, ship FFmpeg's license text and the exact source you built (or an offer for it), and keep the library replaceable.
Check FFmpeg's license checklist for your use. This repository does not ship any binary.
