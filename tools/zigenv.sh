# Sourced by the build scripts (from the repo root). Sets PYTHON to a Python that has ziglang and ZIG to the
# command that runs zig. On Windows `python3` is often the Microsoft Store Python and `python` another install, and
# only one of them has `pip install ziglang`, so each is tried. Set PYTHON or ZIG yourself to override.
if [ -z "$PYTHON" ]; then
  for p in python3 python "py -3"; do
    if $p -c 'import ziglang' >/dev/null 2>&1; then PYTHON=$p; break; fi
  done
fi
if [ -z "$PYTHON" ] && [ -z "$ZIG" ]; then
  echo "No Python with ziglang found (tried python3, python, py -3). Run: python -m pip install ziglang" >&2
  echo "or set ZIG=zig, or PYTHON=<a python that has it>." >&2
  exit 1
fi
PYTHON=${PYTHON:-python3}          # with ZIG set, Python is still used for the patch scripts
ZIG=${ZIG:-$PYTHON -m ziglang}
export PYTHON ZIG

# zig_wrappers DIR: one-command zcc, zar, zranlib in DIR for configure scripts (x264, OpenSSL, libplist).
zig_wrappers(){
  printf '#!/bin/sh\nexec %s cc -target arm-linux-musleabihf -mcpu=cortex_a7 "$@"\n' "$ZIG" > "$1/zcc"
  printf '#!/bin/sh\nexec %s ar "$@"\n' "$ZIG" > "$1/zar"
  printf '#!/bin/sh\nexec %s ranlib "$@"\n' "$ZIG" > "$1/zranlib"
  chmod +x "$1/zcc" "$1/zar" "$1/zranlib"
}
