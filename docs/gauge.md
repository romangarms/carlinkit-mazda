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
Tactrix detail that cost a day: ISO 15765 answers arrive as packet type `0x40`, not `0x00`.

The first time the engine computer answers, the gauge runs a survey: it logs the supported-value bitmaps
and the raw answer to every candidate request, then which source it picked for each tile. If a tile has no
source (for example the adapter was replugged and the first questions went unanswered) the survey repeats
every 6 seconds, up to 8 times, keeping what it already found. That block in `logs/carN.gauge.log` is what
to check when a tile reads wrong or stays at `--`.

## Screens and the commander

What is drawn lives in `tools/screens.c`, shared with the desktop simulator (`docs/simulator.md`). While our
screen is showing, the injector holds the commander's inputs back from CarPlay and hands them to the current
screen instead. Home opens the app grid (turn or tilt to pick, press to open, Back goes up a level), press on
BOOST resets the peak, and NAV / MEDIA are there for screens to use. The CARPLAY tile hands the screen back
to the phone, the same as the call-decline toggle. Call answer/decline, track skip and the talk button
always go to the phone; holding call-decline is the way back to CarPlay.

## How the pieces fit

- **Paused unless shown.** While CarPlay is on screen the gauge neither polls nor encodes.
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

- Commander inputs held back from CarPlay and passed to the screens
- The survey repeating after a replug
- The second screen, and switching screens by tilting
