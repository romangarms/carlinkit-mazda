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
| Manifold pressure | `01 0B`; wide: `01 87` or `01 70` (1/32 kPa) | `0B` verified. It is one byte and clips at 255 kPa (~22 psi); the wide one is used only while it agrees with `0B` below the clip |
| Coolant | `01 05` | standard |
| Oil | `01 5C` if offered, else `22 1310` = (16 bit)/100 - 40 C | Mazda request unverified |
| IAT2 | `01 77` (charge air cooler temp) sensor 2 or 1, else `01 68` sensor 2 | which sensor is post-intercooler on this car is unverified |
| Transmission | `22 1E1C` to the transmission module (7E1 -> 7E9), else to the engine computer | unverified on this generation. Two scalings circulate, /16 and /80 C; the one nearer coolant temperature is chosen at the first reading |

The Mazda-specific requests come from community lists (a gist by agronick, mazdas247 threads). The first
time the engine computer answers, the gauge runs a survey: it logs the supported-value bitmaps and the raw
answer to every candidate above (and a few alternatives), then logs which source it picked for each tile.
That block in `logs/carN.gauge.log` is what to check when a tile reads wrong or stays at `--`.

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

The whole live path has only run in simulation (replayed phone capture, injector, gauge with demo values,
stand-in head unit, decoded with ffmpeg). Unknown until tried: the frame rate with CarPlay running,
whether audio stays clean, which wide pressure value this engine computer offers, and the OBD rate.
