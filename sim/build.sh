#!/bin/bash
# Build the simulator once: tools/screens.c -> WebAssembly, wrapped in sim/screens.wasm.js so sim/index.html works
# when opened straight from disk (browsers will not fetch a .wasm from file://).
#   sim/build.sh          then open sim/index.html, or just reload it
# For rebuild-on-save and in-place reloads, run `python3 sim/serve.py` instead.
# Needs python3 with `pip install ziglang` (the same compiler the dongle builds use), or ZIG=<command>.
set -e
cd "$(dirname "$0")/.."
. tools/zigenv.sh
exec $PYTHON sim/serve.py --build
