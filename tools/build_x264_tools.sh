#!/bin/bash
# Build the two programs that link x264 for the dongle: gauge (tools/gauge.c, the live gauge screen) and
# encbench (tools/encbench.c, the encoder benchmark). x264 is fetched, patched and built here for ARM with NEON.
# Needs git, make, python with `pip install ziglang` (tools/zigenv.sh finds it). Output: build/gauge, build/encbench
set -e
cd "$(dirname "$0")/.."; mkdir -p build/x264-arm; B=$PWD/build
. tools/zigenv.sh; zig_wrappers $B
# x264's configure reads its endian test with `strings`, which Git Bash lacks: a stand-in from tr and grep
if ! command -v strings >/dev/null; then
  cat > $B/strings <<'SH'
#!/bin/sh
for f; do case $f in -*) ;; *) tr -c '[:print:]' '\n' < "$f" | grep -E '.{4,}';; esac; done
SH
  chmod +x $B/strings; export STRINGS=$B/strings
fi
[ -d $B/x264 ] || git clone --depth 1 https://github.com/mirror/x264.git $B/x264
$PYTHON tools/x264-phone-headers.patch.py $B/x264     # lets gauge.c match the phone's slice-header layout
$PYTHON tools/x264-fastskip.patch.py $B/x264          # unchanged blocks skip most of the encoder
# libx264 is built once (about 10 min) and again only when a patch changes; after that gauge relinks in seconds.
# A patch applies to clean x264 sources: after changing one, `git -C build/x264 checkout .` first.
# -mcpu must be given explicitly: x264's configure otherwise adds "-mcpu=cortex-a8", a spelling zig rejects
if [ ! -f $B/x264-arm/lib/libx264.a ] || [ tools/x264-phone-headers.patch.py -nt $B/x264-arm/lib/libx264.a ] \
   || [ tools/x264-fastskip.patch.py -nt $B/x264-arm/lib/libx264.a ]; then
command -v make >/dev/null || { echo "Building libx264 needs make, which Git Bash lacks. Run this once from WSL," \
  "or install make (winget install ezwinports.make). Later runs only relink gauge and need no make." >&2; exit 1; }
(cd $B/x264 &&CC=$B/zcc AR=$B/zar RANLIB=$B/zranlib AS=$B/zcc STRIP=true ./configure --host=arm-linux --enable-static \
   --disable-cli --disable-opencl --disable-avs --disable-swscale --disable-lavf --disable-ffms --disable-gpac --disable-lsmash \
   --bit-depth=8 --chroma-format=420 --disable-interlaced --extra-cflags="-O3 -mcpu=cortex_a7" --extra-asflags="-mcpu=cortex_a7" \
   --prefix=$B/x264-arm && make -j4 && make install)
fi
$B/zcc -O2 -static -s -I$B/x264-arm/include -o $B/encbench tools/encbench.c $B/x264-arm/lib/libx264.a -lm
$B/zcc -O2 -static -s -pthread -Wno-unused-function -I$B/x264-arm/include -o $B/gauge tools/gauge.c tools/screens.c $B/x264-arm/lib/libx264.a -lm
ls -l $B/encbench $B/gauge
