# DOOM

Doom on the Mazda's screen, played with the commander. The steering wheel turns and the brake fires, once their
requests answer. **Parked only**: when the car moves the game pauses in its menu and the picture is covered.

Status (2026-12-08): runs in the car at 8-9.5 frames/s (x264 72-108 ms a frame). The brake works (second car run).
The steering wheel is not found yet: run TESTS > WHEEL FINDER once.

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
| Steering wheel | | turns: 90 degrees left is a brisk turn left; 4 degrees either side of centre does nothing |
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
in `logs/carN.gauge.log` (`first answer, steering angle (760 22 3302): ...`).

| Control | Request | Status |
|---|---|---|
| Steering wheel | whatever TESTS > WHEEL FINDER picked (kept in `trips.txt`) | to find |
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

WHEEL FINDER (TESTS > WHEEL): engine running, wheel straight, press. It reads every identifier in `PROBE_RANGES`
(760 and 730: `2Bxx`, `33xx`, `EExx`; the DSC module's `2Bxx` holds wheel speeds, yaw and the brake pressure on the
sibling models), about half a minute, and keeps what answers. Then half a turn left and hold, press; half a turn
right and hold, press: those two read only the kept ones, a second or two each. Listed are the values that moved
one way for left and the other for right by similar amounts; pick the one and DOOM uses it. Straight is the centre
and the left reading is +180 degrees, so the scale does not need to be known. All three readings of every answer go
to the log (`760 2b0a  straight .. left .. right ..`), so a miss can be found by hand.

A first try scanned every identifier of four modules while someone turned the wheel continuously. At about 80 reads
a second that is 15 minutes a module of turning a parked car's wheel, so it was dropped.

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
borrows or takes it, and ignores the toggle until the car gives it back. Not yet tried in the car.
