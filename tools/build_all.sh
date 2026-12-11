#!/bin/bash
# Build everything from source into build/. Then stick/make_stick.sh <stick> uses these instead of prebuilt/.
# Needs: bash, git, make, perl, python3 with `pip install ziglang`, openssl, and ffmpeg for the test clip.
# The first run downloads and builds x264 and OpenSSL for ARM; allow ten minutes or so.
set -e
cd "$(dirname "$0")/.."
. tools/zigenv.sh                    # picks the Python with ziglang once and exports it to every step
step(){ echo; echo "== $*"; }
step "hu, mitm, optest";             tools/build.sh
step "x264, gauge, encbench";        tools/build_x264_tools.sh
step "airmirror (UxPlay, OpenSSL)";  tools/build_airmirror.sh
step "doom (doomgeneric)";           tools/build_doom.sh
step "simulator";                    sim/build.sh
step "test clip";                    clip/make_clip.sh
step "stick image";                  stick/build_image.sh
echo; echo "Built:"; ls -l build/hu build/mitm build/optest build/gauge build/encbench build/airmirror build/doom build/test.h264 build/U2W_AUTOKIT_Update.img 2>&1 | awk '{print "  "$5, $NF}'
echo "To make these the committed prebuilts: cp build/{hu,mitm,optest,gauge,encbench,airmirror,doom,test.h264,U2W_AUTOKIT_Update.img} prebuilt/"
