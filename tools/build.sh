#!/bin/bash
# Cross-compile hu and mitm as static ARM binaries for the dongle (i.MX6UL, Cortex-A7, old glibc ->
# static musl avoids any library dependency). Uses zig as the C cross-compiler:
#   pip install ziglang        (or install zig and set ZIG="zig")
# Also builds native copies (hu_host, mitm_host) for testing on this computer if cc exists.
set -e
cd "$(dirname "$0")/.."; mkdir -p build
ZIG=${ZIG:-python3 -m ziglang}
for t in hu mitm optest; do
  $ZIG cc -target arm-linux-musleabi -mcpu=cortex_a7 -Os -static -s -o build/$t tools/$t.c
  command -v cc >/dev/null && cc -O1 -o build/${t}_host tools/$t.c 2>/dev/null || true
done
cp tools/desk.sh build/desk.sh
ls -l build
