#!/bin/bash
# Build encbench (tools/encbench.c) for the dongle. It links x264, built here for ARM with NEON.
# Needs git, make, python3 with `pip install ziglang`. Output: build/encbench
set -e
cd "$(dirname "$0")/.."; mkdir -p build/x264-arm; B=$PWD/build
printf '#!/bin/sh\nexec python3 -m ziglang cc -target arm-linux-musleabihf -mcpu=cortex_a7 "$@"\n' > $B/zcc
printf '#!/bin/sh\nexec python3 -m ziglang ar "$@"\n' > $B/zar
printf '#!/bin/sh\nexec python3 -m ziglang ranlib "$@"\n' > $B/zranlib
chmod +x $B/zcc $B/zar $B/zranlib
[ -d $B/x264 ] || git clone --depth 1 https://github.com/mirror/x264.git $B/x264
# -mcpu must be given explicitly: x264's configure otherwise adds "-mcpu=cortex-a8", a spelling zig rejects
(cd $B/x264 && CC=$B/zcc AR=$B/zar RANLIB=$B/zranlib AS=$B/zcc STRIP=true ./configure --host=arm-linux --enable-static \
   --disable-cli --disable-opencl --disable-avs --disable-swscale --disable-lavf --disable-ffms --disable-gpac --disable-lsmash \
   --bit-depth=8 --chroma-format=420 --disable-interlaced --extra-cflags="-O3 -mcpu=cortex_a7" --extra-asflags="-mcpu=cortex_a7" \
   --prefix=$B/x264-arm && make -j4 && make install)
$B/zcc -O2 -static -s -I$B/x264-arm/include -o $B/encbench tools/encbench.c $B/x264-arm/lib/libx264.a -lm
ls -l $B/encbench
