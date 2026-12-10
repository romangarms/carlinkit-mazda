# DOOM

Doom on the Mazda's screen, played with the commander. The steering wheel turns and the brake fires, once their
requests answer. **Parked only**: when the car moves the game pauses in its menu and the picture is covered.

Status (2026-12-08): runs in the car at 8-9.5 frames/s (x264 72-108 ms a frame). The brake works (second car run).
The steering wheel is `730 22 3302`, found with a three-reading test (logs/car46).

## Setting it up

- Put the shareware `doom1.wad` in the top folder of the stick. It is not in the repo and must never be.
- `stick/make_stick.sh` copies `doom` with the other tools; `once.sh` copies it to `/tmp`.
- Home > DOOM. The first start loads the WAD (a second or two). Doom's title and demo play; press opens the menu.
- Engine running: the wheel is too heavy to turn without the power steering. That is also why the accelerator
  is not used (it would rev the engine).

## Controls

| Input | In a menu | In a level |
|---|---|---|
| Knob turn | up / down | turn, 15 degrees a click |
| Knob press | Enter (Yes in a yes/no prompt) | fire while held; respawn when dead |
| Back | Escape (No in a prompt) | use: doors, switches |
| Tilt up / down | up / down | walking speed up / down: BACK, STOP, WALK, RUN. Shown left of the picture and as a doom message. It stays until changed |
| Tilt left / right | left / right | strafe for a moment |
| MEDIA | | next weapon |
| NAV | | automap |
| Home | leaves DOOM; the game pauses in its menu | the same |
| Steering wheel | | turns, + = left. Nothing within 6 degrees of centre, then a curve: 20 degrees turns about 5 degrees a second, 45 about 25, 90 about 80, 180 (half a turn) 250, doom's own running turn (`ST_DEAD`, `ST_FULL`, `ST_MAXT`). The first, linear setting spun far too fast for a few degrees of wheel |
| Brake | | fire while pressed |

Walking speed goes back to STOP at each level start and respawn. Tilt up (113) was seen in the car on 2026-12-08;
each tilt is followed by a 105 (release), which DOOM ignores.

## How it fits together

    gauge (main thread) --DoomIn, 28 bytes-->  doom (child process, stdin)
                        <--DoomOut, 64776 bytes--             (stdout; its text goes to stderr, the gauge log)

- `tools/doom.c` is the doomgeneric platform. Each frame doom renders is one exchange: it writes the picture (320x200,
  one palette index a pixel, plus the palette) and reads the next DoomIn. The commander mapping is there because it
  depends on what doom shows. Wheel and brake go straight into the game's ticcmd through a hook patched into
  `G_BuildTiccmd`.
- `tools/screens.c` (the DOOM app) turns commander input and the car into DoomIn, and draws the picture at twice its
  size, 640x400, in the middle of the screen, with the walking speed, health, wheel angle and brake beside it. Only the
  picture changes from frame to frame.
- `tools/gauge.c` starts `doom` (next to `gauge`, i.e. `/tmp/doom`) the first time DOOM wants a frame, waits up to
  60 ms for each answer, and starts it again after Quit only when asked (press on DOOM QUIT). `-doom` and `-wad`
  override the paths; the WAD is looked for as `doom1.wad`, `DOOM1.WAD` or `doom/doom1.wad` on the stick.
- doomgeneric (GPL-2) is fetched at a pinned commit by `tools/build_doom.sh` and patched by
  `tools/doomgeneric.patch.py`: the two ticcmd hooks, up to 9 tics built ahead (otherwise at 8 frames/s the game
  runs at about 70 % speed), `I_Quit` that exits, and settings in `/tmp/doom`. Nothing is written to the stick.
- Memory: a 12 MB zone plus the 0.5 MB program. Lumps are read from the WAD on the stick as needed.

## The car's controls

All are mode 22 requests in `XREQ[]` (`tools/screens.c`), read while DOOM shows. A request refused 3 times or
unanswered 6 times in a row is dropped for the run; the side panel then says NOT FOUND. The first answer to each is
in `logs/carN.gauge.log` (`first answer, steering angle (730 22 3302): ...`).

| Control | Request | Status |
|---|---|---|
| Steering wheel | `730 22 3302` (power steering), 16 bit: straight `1ED7`, half a turn left `2221`, right `1AF4` | works. Degrees = (value - 1ED7) x 180 / (2221 - 1ED7), + = left (`ST_CENTRE`, `ST_LEFT`) |
| | `760 22 3302` (OBDb: MX-30 and CX-90, same platform) | answers a constant `1E 78` (780.0 at 0.1 degree): not the angle |
| | `7B3 22 1004`, signed, 1.5 degrees (OBDb: older Mazda 3s) | no answer from 7B3 (2026-12-08) |
| Brake | `760 22 2B0D`, pressure, raw count (CX-30, CX-5, CX-90, MX-30) | answers (`00 00` at rest); brake works |
| | `760 22 2B00`, brake light switch (MX-30) | answers (`20 00 00 00` at rest) |
| | `726 22 DA05`, brake switch (CX-30 lists 2023) | refused, code 31 |
| | `7E0 22 1101` and `22 A211`, bit 6 from the top (CX-30, CX-5) | refused, code 31 |
| | `7E0 22 280A`, brake fluid pressure (listed for the 2023 Mazda 3) | refused, code 31 (2026-12-08) |

Which brake request is real is learned from the first presses: a switch counts once it has shown two values (the
one it shows most is "off"), the pressure once it has risen 100 counts above its lowest. Until then the panel says
PRESS IT ONCE. Any learned one that is on fires.

The steering request was found by WHEEL FINDER (removed 2026-12-08): it read every identifier in `2Bxx`, `33xx` and
`EExx` on 760 and 730 with the wheel straight, then the ones that answered with the wheel half a turn left and half
a turn right. `730 22 3302` was the only value that moved one way for left and the other for right.

## Testing

- Engine on a computer: `tools/build_doom.sh` also makes `build/doom_host` (x86_64 Linux). Under WSL,
  `python3 tools/doom_drive.py <outdir> build/doom_host -iwad DOOM1.WAD` plays a scripted session and saves PNGs.
  Measured there: a first answer, WAD load included, in 0.13 s; then exchanges of 0.2 ms median.
- Screen: the simulator. A stand-in replaces doom (`docs/simulator.md`).
- Dongle: `gauge -demo -parked -screen doom -o /tmp/doom.h264 -n 300` (`docs/testing.md`).
- Car (2026-12-08): 8.2-9.5 frames/s, x264 72-108 ms a frame, OBD 20 readings/s alongside.

## Reverse gear

Shifting into reverse while DOOM (or any of our screens) showed rebooted the dongle (2026-12-08, `logs/car42`). The
car borrows the screen for the camera (AirPlayModeChanges screen type 3), and `mitm` kept sending our frames.
With CarPlay showing, reverse works (car19). `mitm` now hands the screen back to the phone the moment the car
borrows or takes it, and ignores the toggle until the car gives it back. That worked in car52, car55 and car57,
but reverse after 18 s of our screen rebooted the dongle once more (2026-12-09, car59). Since then `mitm` also writes no
frame of ours while the car has the screen, and no longer asks the phone for a key frame at the moment of the borrow (the
hub was still handling that request while it tore its screen stream down); it asks only if none has come 1 s after the
screen is back. Not yet tried in the car.
