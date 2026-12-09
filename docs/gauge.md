# Live gauge screen

`tools/gauge.c` runs on the dongle. It reads the engine computer through a Tactrix OpenPort 2.0 on the
USB hub, draws a 1280x480 picture, encodes it with x264 and sends each frame to the injector, which
shows it in place of the phone's video while toggled on.

    car OBD port -- Tactrix -- hub -- dongle:  gauge --(/tmp/gauge.sock)--> mitm --> fakeiOSDevice --> Mazda
                                                                            ^
                                             phone --> hub (ARMadb-driver) -+

## Using it

Stick in the dongle (through the hub, with the Tactrix), then power. `desk.sh car` starts `mitm -T -L` and
`gauge`. Hold the steering-wheel hang-up button 0.7 s, or press it twice, to switch between CarPlay and
the gauges. `gauge_off.txt` on the stick disables the gauge (the toggle then shows the test clip).

Logs on the stick: `logs/carN.log` (injector) and `logs/carN.gauge.log` (adapter, engine computer,
frame rate, readings).

## What it shows

Boost in psi (manifold pressure minus barometric), peak hold, a bar from -10 to +25 psi, the time (the
dongle's clock, which the phone sets when CarPlay connects), and four temperatures in F: coolant, oil,
transmission, and IAT2 (charge air after the intercooler). Top right: OBD readings per second, or why
there are none. A tile shows `--` when the car gives nothing usable for it.

| Value | Request | Status |
|---|---|---|
| Manifold pressure | `01 0B`; wide: `01 87` = (B*256+C)/32 kPa | verified. `0B` is one byte and clips at 255 kPa (~22 psi); the wide one is used while it agrees with `0B` below the clip |
| Barometer | `01 33` | verified |
| Coolant | `01 05` | verified |
| Oil | `22 1310` = (16 bit)/100 - 40 C | verified against the ScanGauge (`01 5C` is not offered) |
| IAT2 | `01 68` sensor 2 = byte C - 40 C (a 9-byte, multi-frame answer) | verified |
| Transmission | `22 1E1C` to the transmission module (7E1 -> 7E9) = signed 16 bit / 16 C | verified. The engine computer refuses the same request (code 31) |
| Oil pressure | unknown | wanted. The ScanGauge III shows it but hides the request it found |

What this car's engine computer offers (2021+ Mazda 3 2.5 Turbo): values 01-20 `fe 7f b8 13`, 21-40
`a0 17 f0 11`, 41-60 `fe d0 8c 81`, 61-80 `67 18 00 01`, 81-A0 `02 04 00 0d`. Refused: `22 F477`, `22 F470`.
The A0 bitmap says A1-C0 exist too; the survey now reads 01 A0 and 01 C0 as well (not yet seen in a log).
Of note for later screens: `0C` rpm, `0D` speed, `2F` fuel level, `42` module voltage, `46` ambient, `9D` engine
fuel rate (g/s, measured, not worked out from airflow).
Tactrix detail that cost a day: ISO 15765 answers arrive as packet type `0x40`, not `0x00`.

The first time the engine computer answers, the gauge runs a survey: it logs the supported-value bitmaps
and the raw answer to every candidate request, then which source it picked for each tile. If a tile has no
source (for example the adapter was replugged and the first questions went unanswered) the survey repeats
every 6 seconds, up to 8 times, keeping what it already found. That block in `logs/carN.gauge.log` is what
to check when a tile reads wrong or stays at `--`.

## FUEL and CAR

**FUEL** works out mpg from `01 0D` (speed) and `01 9D` (engine fuel rate, grams a second, the engine
computer's own figure; this car offers it). Where `9D` is missing it falls back to airflow and commanded lambda
(`01 10`, `01 44`). Gallons are grams / 2820 (gasoline at 0.745 kg/L), times 1.10 (`FUEL_CAL`): on the first
drive (2026-12-08) the trip read 25.1 mpg against the car's 22.8, and outside mpg tools run high on these cars. Each
new sample is integrated against the one before, so the totals do not depend on the frame rate. The screen shows
two columns, TRIP and TANK, with mpg, miles, gallons and coasting miles. Three sets are kept:

- TRIP: since the car started. The dongle starts with the car, so this restarts by itself.
- LAST: the trip before (once it had half a mile, so switching on to sit in the car does not replace it). Not
  shown since 2026-12-08; it still feeds the range when TANK has under 20 miles.
- TANK: since the last fill-up. A fill-up is the smoothed fuel level (`01 2F`, 20 s smoothing) standing 10
  points (about 1.3 gal) above the lowest it has been since the last fill-up, for 20 s while stopped. That
  catches a fill-up with the car off (against the level stored at switch-off) and one with the ignition on.
  Smaller top-ups are missed; press twice to reset by hand.

LAST, TANK and the last fuel level go to `trips.txt` on the stick every 30 s while they change (new
file, sync, rename). If the dongle restarts mid-drive, TRIP starts over and the part before becomes LAST. Range is the fuel level times 12.7 gal (the AWD tank; front-wheel drive is 13.2, `TANK_GAL`)
times the tank's mpg, or the trip's, or 26 until one has 20 miles. Speed and fuel rate are read 5 times a second
and fuel level once a second **also while CarPlay shows**, so the totals cover the whole drive. That is the
first time the gauge asks the car anything while hidden; `fuel_bg_off.txt` on the stick stops it.

FUEL has two pages; turning the knob flips between them. The second, TIPS, shows where this drive's fuel went
(cruising, under boost, idling: they add up to the trip's gallons) and mpg in five speed bands on the left, and one
tip on the right: a headline and a line or two. Tips change every 10 s; a press shows the next one. While there are
tips, the first page's bottom line says how many. Simulator only so far (2026-12-08). The tips:

- Engine still warming up (coolant under 70 C / 158 F). While standing over 30 s: driving warms it faster than idling.
- A low tire: 3 psi or more under the door sticker's 36 (`TIRE_PSI`).
- A/C on below 65 F outside. The A/C is 7E0 `22 099B` (0 off, 1 on), listed by OBDb for the 2023 Mazda 3 but not
  yet seen on this car; the gauge log shows its first answer, or that it was refused.
- Share of the drive's fuel burnt under boost, from 25% on (manifold pressure above the barometer).
- MPG by speed band on this drive, when a band of 65 mph and up is 2 mpg or more worse than a slower one (2 miles in each).
- Share of the drive's fuel spent idling, from 15% on.
- What the A/C costs, in gallons an hour: fuel rate standing still with a warm engine, A/C on against off, 30 s of each.

For the tips the gauge also reads, while CarPlay shows: manifold pressure (`01 0B`) 5 times a second (not while BOOST
shows, which reads its own), the A/C every 3 s or so, coolant every 10 s, outside air and barometer every minute and the
tires every 2 minutes. About 6 more readings a second.

Recommended gear: this car does not offer `01 65` (its answer to `01 60` is `67 18 00 01`), so there is none to show.
It does offer `01 A4`, the gear actually engaged.

**CAR** shows one page of health values and opens CODES on a press. It reads trouble codes once, on the first
visit. Mode 22 requests are in `XREQ[]` in `tools/screens.c`, taken from OBDb's Mazda 3 list
(github.com/OBDb/Mazda-3). Only oil temperature is verified on this car. The first answer to each is logged
(`first answer, tire pressure FL (726 22 d922): ...`); a request refused 3 times is dropped for the run.

| Value | Request | Status |
|---|---|---|
| Tire pressure FL, FR, RL, RR | `22 D922`-`D925` at the body module 726 (answers 72E) = A/5 psi; 254, 255 = no reading | not tried. The gauge adds an adapter filter for 726 the first time |
| Tire temperature | `22 D926`-`D929` at 726 = A - 50 C | not tried |
| Oil level | ENG_OIL_LVL in mm, the same scale as the dipstick (2.5: ~55 min, ~78 max; 2.0: ~49, ~67). Shop manual SM2565849 reads it with ignition on, engine off, through Mazda's M-MDS. The sensor is wired to the engine computer, so 7E0 | **identifier unknown**; not in OBDb, and the manual gives no bytes. A full scan of 7E0 (TESTS > OIL SCAN, 10-15 minutes) was written and removed unrun (2026-12-08); `git log` has it. CAR leaves the tile out until it is found; then it says ENGINE ON while rpm > 0 |
| Oil life | `22 054B` at 7E0 = A % | not tried |
| Oil temperature | `22 1310` at 7E0 | verified |
| Battery | `01 42` volts; charge `22 4028` at 7E0 = A % | `42` offered; `4028` not tried |
| Mileage | `22 DD01` at 7E0 = 24-bit km | not tried |
| Fuel level, outside, coolant | `01 2F`, `01 46`, `01 05` | offered |

## DOOM

See `docs/doom.md`. For the gauge it is one more screen asking for mode 22 values (`XREQ[]`): the steering wheel
fast, five brake candidates about 5 a second (the learned one fast), and speed. A mode 22 request refused 3 times
or unanswered 6 times in a row is dropped for the run (`Car.xdead`).

## Screens and the commander

What is drawn lives in `tools/screens.c`, shared with the desktop simulator (`docs/simulator.md`). While our
screen is showing, the injector holds the commander's inputs back from CarPlay and hands them to the current
screen instead. Home opens the app grid (turn or tilt to pick, press to open, Back goes up a level), press on
BOOST resets the peak, and NAV / MEDIA are there for screens to use. The CARPLAY tile hands the screen back
to the phone, the same as the call-decline toggle. Call answer/decline, track skip and the talk button
always go to the phone; holding call-decline is the way back to CarPlay.

## How the pieces fit

- **Paused unless shown.** While CarPlay is on screen the gauge does not encode, and asks the car only for what
  the screens want in the background: speed, fuel rate and fuel level for the fuel totals.
- **Screens decide what is read.** OBD runs on its own thread. Each frame (every 200 ms while hidden) the main
  thread asks `screen_wants()` and hands the answer over: mode 01 PIDs at about 1/s, 5/s or as fast as possible
  (at most 20/s), plus the boost set (`W_BOOST`: 0B, the wide pressure and one of the five slow values, 10 times
  a second, the same as the frame rate). Every mode 01 answer lands raw in `Car.pid[]` with its time; screens decode what they show. A PID
  that times out is left alone for 2 s. Until the survey has run, a showing screen counts as wanting it.
- **Mode 22 values.** `xwant[X_..]` from `screen_wants()`, at most 4 per pass, 100 ms timeout. A timeout leaves
  the value alone for 5 s.
- **Trouble codes.** A screen asks with `ACT_READ_DTC` / `ACT_CLEAR_DTC`. Reading asks modes 03, 07 and 0A
  (stored, pending, permanent) of the engine (7E0) and transmission (7E1), 500 ms each. Clearing sends 04 to
  both, 3 s each, then reads again. Live values pause meanwhile. Codes and refusals go to the log.
- **Slice headers match the phone.** The injector parses the phone's SPS and tells the gauge the two field
  widths that matter (`frame_num` bits, picture-order-count bits). x264, patched by
  `tools/x264-phone-headers.patch.py`, takes them from the environment. The x264 settings in `gauge.c`
  reproduce the phone's PPS byte for byte (`b_stitchable` pins `pic_init_qp` to 26); the injector compares
  the PPS of every key frame with the phone's and refuses to show a mismatch.
- **No parameter sets are ever sent to the car.** The injector strips SPS/PPS/SEI from each frame.
- **Frame rate.** 10 frames/s by default (`GAUGE_FPS` in `desk.sh`), run at low priority so CarPlay's audio
  keeps its CPU. The dongle manages about 13-16 when idle (docs/testing.md).

## Building

    tools/build_x264_tools.sh     # fetches, patches and builds x264 for ARM, then gauge and encbench
    tools/make_font.py            # only if you want a different font or sizes (regenerates tools/font.h)

On a computer: `gauge -demo -o out.h264 -n 100` writes a playable sample with made-up values.

## Not yet tested in the car

- The OBD thread (boost still read 10 times a second, as before)
- DATA (TESTS > DATA: every offered value) and CODES (read and clear trouble codes; whether the engine computer accepts 04
  with the engine running)
- FUEL (whether `9D` gives sensible numbers; trip mpg against the car's own) and the reading while hidden
- CAR: every mode 22 request, and whether the Tactrix takes a third filter (726)

- Commander inputs held back from CarPlay and passed to the screens
- The survey repeating after a replug
- The second screen, and switching screens by tilting
