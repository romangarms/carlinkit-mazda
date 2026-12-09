#!/bin/bash
# Build doom (tools/doom.c on doomgeneric) for the dongle, plus doom_host (x86_64 Linux, static) for desk tests.
# doomgeneric (GPL-2) is fetched at a pinned commit into build/ and patched by tools/doomgeneric.patch.py.
# Needs git, python3 with `pip install ziglang` (override with ZIG=..., PYTHON=...). Output: build/doom, build/doom_host
set -e
cd "$(dirname "$0")/.."; mkdir -p build; B=$PWD/build
ZIG=${ZIG:-python3 -m ziglang}; PYTHON=${PYTHON:-python3}
REV=e257a09527062bfb986b6e5e0780839b6cbd5b71
D=$B/doomgeneric
[ -d $D ] || git clone -q https://github.com/ozkl/doomgeneric.git $D
git -C $D checkout -q -- . && git -C $D checkout -q $REV     # clean sources, then patch
$PYTHON tools/doomgeneric.patch.py $D/doomgeneric
# the Makefile's file list, minus the X11 front end
SRC=$(sed -n 's/^SRC_DOOM = //p' $D/doomgeneric/Makefile | tr ' ' '\n' | grep -v '^doomgeneric_xlib.o$' | sed "s|\.o\$|.c|; s|^|$D/doomgeneric/|")
FLAGS="-O2 -static -s -w -fno-strict-aliasing -fno-sanitize=undefined -DNORMALUNIX -DLINUX -D_DEFAULT_SOURCE -DCMAP256
       -DDOOMGENERIC_RESX=320 -DDOOMGENERIC_RESY=200 -I$D/doomgeneric"
$ZIG cc -target arm-linux-musleabihf -mcpu=cortex_a7 $FLAGS -o $B/doom tools/doom.c $SRC -lm
$ZIG cc -target x86_64-linux-musl $FLAGS -o $B/doom_host tools/doom.c $SRC -lm
ls -l $B/doom $B/doom_host
