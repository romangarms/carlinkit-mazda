# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

Custom screens, a live OBD boost gauge and AirPlay mirroring on a 2021+ Mazda 3 display, delivered through an
unmodified Carlinkit 3.0 wireless CarPlay dongle (i.MX6UL, one Cortex-A7, 123 MB RAM). A USB stick makes the
dongle run our static ARM binaries from RAM (`/tmp`) next to its own firmware. `README.md` is the overview;
`docs/` holds the detail (`device`, `protocol`, `video-injection`, `gauge`, `simulator`, `airplay`, `doom`, `radar`,
`stick`, `testing`, `history`); `GOALS.md` tracks open items.

## Build

All C is cross-compiled with zig (`pip install ziglang`; override with `ZIG=zig`). Scripts are bash; on
Windows run them from Git Bash or WSL. `tools/zigenv.sh` picks whichever of `python3`, `python`, `py -3` has
ziglang (on Windows `python3` is often the Store Python without it). libx264 is built once and kept; building it
needs `make` (WSL, or `winget install ezwinports.make`), relinking `gauge` afterwards does not.

    tools/build_all.sh          # everything into build/ (first run fetches/builds x264 + OpenSSL, ~10 min)
    tools/build.sh              # hu, mitm, optest only (fast); also native *_host copies if `cc` exists
    tools/build_x264_tools.sh   # gauge + encbench (links x264, patched by tools/x264-phone-headers.patch.py)
    tools/build_airmirror.sh    # airmirror (UxPlay lib, libplist, OpenSSL fetched at pinned versions)
    tools/build_doom.sh         # doom (doomgeneric at a pinned commit) + doom_host for WSL/Linux desk tests
    sim/build.sh                # simulator wasm, one shot
    python3 sim/serve.py        # simulator with rebuild-on-save at http://127.0.0.1:8765/ (`python` on Windows)
    stick/build_image.sh        # pack stick/once.sh into U2W_AUTOKIT_Update.img
    stick/make_stick.sh <stick> # populate a FAT32 stick; prefers build/ over prebuilt/

`prebuilt/` holds committed binaries; refresh them by copying from `build/` (the command is printed at the end of
`build_all.sh`). `gauge -demo -o out.h264 -n 100` renders an encoded stream with made-up values for checking
picture quality off the car.

There is no unit test suite or linter. Verification is: the simulator for screen code, desk tests on a powered
dongle over SSH (`root@192.168.50.2`, `/tmp/desk.sh record|inject|status|stop`), and parked-car runs whose
logs land on the stick. `docs/testing.md` has the procedures and how to read `logs/carN.log`.

## Architecture

Inside the dongle, a "hub" process talks to the phone and `fakeiOSDevice` pretends to be a wired iPhone for the
car; they exchange framed messages over a local Unix socket (`/var/run/phonemirror`, protocol in
`docs/protocol.md`). Everything here hangs off that seam:

- **Stick boot path.** The dongle's own updater runs `U2W_AUTOKIT_Update.img`, which executes `stick/once.sh`
  (starts dropbear SSH, copies tools to `/tmp`, logs to `/mnt/UPAN/logs`) and then fails so nothing is
  installed. If `car_test.txt` is on the stick it runs `desk.sh car`, which waits for `fakeiOSDevice`'s socket
  and slips `mitm` in front of it before the hub connects. That race is why the stick must be in before power-up.
  `settings.txt` on the stick (`ssh`, `airplay`, `gauge`, `nav_fix`, `fuel_background` = on/off) switches features;
  the SETTINGS app rewrites it and `desk.sh apply` starts or stops SSH and AirPlay to match. See `docs/stick.md`.
- **`tools/mitm.c`** is the pass-through and the control centre: forwards all messages, swaps the phone's H.264
  for ours, implements the hold-call-decline CarPlay/our-screens toggle, routes commander input to our screens
  while they show (calls/track skip still reach the phone), holds back the car's turn-by-turn claim (`-N`, the
  navigation fix), and for mirroring replays "phone connected" messages so the car accepts a new stream.
- **Video constraint.** The car only decodes video matching parameter sets it was already given. So `gauge`
  encodes with an x264 patched to emit slices that fit the phone's CarPlay SPS/PPS, and `clip/` retargets test
  clips to a captured session's SPS/PPS (`docs/video-injection.md`).
- **`tools/gauge.c`** reads OBD through a Tactrix OpenPort 2.0 over raw USB (`tools/openport.h`, no kernel
  driver), fills a `Car` struct, calls the screen code, encodes I420 frames with x264 (~10 fps on the dongle).
- **`tools/screens.c`** is pure C with no I/O, behind the interface in `tools/screen.h`. The same file is linked
  into `gauge` on the dongle and compiled to WebAssembly by `sim/sim.c` for the browser simulator. An app is
  `enter()` / `input(code)` / `draw(car)` plus one entry in `APPS[]` (label, sentence, line icon, optional Home
  preview), which also holds folders (TESTS) and actions (CARPLAY). Home and the menus are lists in Mazda Connect's
  look (black, white, red, Source Sans 3 in `font_ui.h`) with a pane on the right; SETTINGS drills down. Screens request platform actions (mirroring, back to
  CarPlay) via `screen_action()` rather than running anything themselves. Drawing is `rect()` and
  `text()` only; text touches luma only, colour comes from the rectangle beneath.
- **`tools/airmirror.c`** is the AirPlay receiver ("Mazda Mirror") on UxPlay's library; its stream is fed to the
  car through `mitm` (`docs/airplay.md`).
- **`tools/doom.c`** is Doom on doomgeneric, a child process of `gauge` for the DOOM screen: one DoomIn (commander
  events, wheel, brake) for one DoomOut (a 320x200 palette picture) per frame over pipes (`tools/doom.h`).
  Never put a WAD in the repo; `doom1.wad` lives on the stick.
- `tools/hu.c` is a stand-in head unit for desk tests, `optest.c` an OBD link test, `encbench.c` an encoder
  benchmark, `ds1test.c` a Bluetooth LE client for the Radenso DS1 radar detector (`docs/radar.md`).

## Conventions and constraints

- After changing `tools/screens.c`, `screen.h`, `font.h`, `font_ui.h` or `sim/sim.c`, rebuild the simulator and commit the
  regenerated `sim/screens.wasm.js` with it (it is committed so `sim/index.html` works from disk after a clone).
- Keep screen code cheap: the dongle encodes ~10 fps and full-screen redraws cost far more than small ones. Draw
  static content in `enter()` and only changes in `draw()`. Things that look fine in the simulator can crawl in
  the car. Pixels are written only through `rect()`, `text()`, `text_kc()` and `doom_blit()`, which mark the
  blocks they touch for the encoder; anything else that writes pixels must call `dirt()` too, or its blocks stay
  stale on the car's screen (`gauge -demo -screen X -mbcheck -o f.h264` on the dongle finds such blocks).
- Controls stop at the ends: turning or tilting through a list, pages, tabs or a value clamps at the first and last,
  never wraps; a value is changed by selecting it and turning, not by pressing again and again. Every item is then
  a fixed number of clicks away.
- Commander codes live in `screen.h`. All four tilts (111-114) are seen in the car; TESTS > KNOB shows what any button sends.
- Never write to the dongle's flash; everything runs from `/tmp` or the stick.
- Never kill or restart `fakeiOSDevice` while the dongle is connected to a car: the dongle reboots. `desk.sh
  record|inject|pausetest` do stop it and are desk-only.
- New video on the dash is tried only while parked.
- Keep flash backups (`probe/`, which contains the unit's activation data), unpacked vendor programs, decompiler
  output, logs and captures (phone name, Bluetooth address, GPS) out of the repo; `.gitignore` covers them.
- Shell scripts must keep LF line endings and their executable bit (`git update-index --chmod=+x` when editing
  on Windows); `stick/once.sh` and `tools/desk.sh` run under the dongle's BusyBox `sh`, so keep them POSIX.
- Commit often, without being asked: after each finished, working step (it builds; the simulator is rebuilt if
  screen code changed), on `main`, with a message that says what changed and why in a short title. Several
  sessions often work in this tree at once, so stage only your own files and hunks (`git add -p` is not
  available; build a patch of your hunks and `git apply --cached` it), and never commit or revert another
  session's half-done edits. Do not push unless asked.
- After a build that changes anything the dongle runs, put it on the stick if one is mounted (`/Volumes/USB32` on the
  Mac): `stick/make_stick.sh <stick>`. It overwrites only the tools and start-up image, never logs or settings.
- Prune every now and then: once a test, experiment or feature has done its job or been replaced, remove its
  code, its tile, its scripts and clips (repo and stick), and its how-to in the docs. Put the result in the docs
  and a line in `docs/history.md`; `git log` keeps the rest. Less dead code makes the current state easier to see.
- Docs are written in short, plain sentences with concrete numbers and dates; match that when updating them.
