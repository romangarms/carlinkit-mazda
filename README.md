# carlinkit-mazda

---
### WIP - use with caution!

This project is still under development. The gauge used to keep asking the car for data all night, which kept the car awake and drained the battery. Since 2026-12-21 it goes quiet 2 minutes after the car is switched off (not yet tested in the car), but the Tactrix still draws a little power from the OBD port while plugged in. Until that is measured, unplug the Tactrix if the car will sit for more than a day or two.

---

Custom screens, a live boost gauge, fuel economy monitor and iPhone screen mirroring on a 4th-gen Mazda 3 display, through a
**Carlinkit 3.0 wireless CarPlay dongle**. The car is not modified and nothing is written to the
dongle's flash.

![HOME, the list of our apps with a live preview of the selected one, as the simulator draws it](docs/img/home.png)

Everything is activated by a USB stick. With the stick in, the dongle runs our programs from RAM next to
its own; CarPlay works as before. Pull the stick and power-cycle, and the dongle is stock.

## What it does

| | State |
|---|---|
| CarPlay as usual, with our pass-through sitting between the dongle's two halves | Working in the car |
| Hold call-decline on the steering wheel: switch between CarPlay and our own screens | Working in the car |
| Live boost gauge, peak hold, coolant / oil / transmission / charge-air temperatures and a clock, read through a Tactrix OpenPort 2.0 on the OBD port | Working in the car; 20 frames/s at the desk since the encoder speed-up (2026-12-10) |
| FUEL (instant and average mpg, trip and tank, range), CAR (tires, oil, battery, mileage, check-engine light), POWER (torque, gear, lock-up, AWD split), trouble codes read and clear | Working in the car |
| Commander knob, Back, Home, NAV and MEDIA drive our screens while they show; calls and track skip still reach the phone | Working in the car |
| 0-60, 60 ft, 1/8 and 1/4 mile timer from OBD speed (`docs/gauge.md`) | Simulator and desk test; **not yet run in the car** |
| Desktop simulator for writing screens (`sim/index.html`) | Working |
| DOOM, parked: commander knob, plus the steering wheel to turn and the brake to fire (`docs/doom.md`) | Runs in the car at about 9 frames/s; steering wheel and brake work |
| AirPlay screen mirroring: pick "Mazda Mirror" on the phone, see the phone on the car's display | Working in the car (2026-12-09) |
| Fix for "navigation quits two seconds after it starts" on this dongle | Cause found (the car claims turn-by-turn); fix is on by default, **not yet confirmed** |
| Root shell over SSH, flash backup, protocol notes | Done |

Open items and ideas are in [`GOALS.md`](GOALS.md).

## Screens

Drawn by the desktop simulator from the same `tools/screens.c` the dongle runs (`node sim/shots.js` renders
these again). In the car they are the same 1280x480 picture, encoded on the dongle.

| | |
|---|---|
| ![BOOST: boost in psi with peak hold, and the four temperatures](docs/img/boost.png) | ![FUEL: instant mpg, trip and tank totals, range](docs/img/fuel.png) |
| **BOOST**: boost with peak hold and the four temperatures; turn for HP, torque, G and RPM | **FUEL**: instant and average mpg, trip and tank totals, range |
| ![CAR: tires, oil, battery, fuel, mileage and the check-engine light](docs/img/car.png) | ![POWER: engine torque, gear, torque converter lock-up and the AWD split](docs/img/power.png) |
| **CAR**: tire pressures and temperatures, oil, battery, mileage, check-engine light | **POWER**: torque and HP, gear, lock-up, rear coupling and the front/rear split |
| ![TROUBLE CODES: read and clear](docs/img/codes.png) | ![SETTINGS: switches kept in settings.txt on the stick](docs/img/settings.png) |
| **TROUBLE CODES**: read and clear, engine and transmission | **SETTINGS**: switches kept in `settings.txt` on the stick |

## Quick start

You need the dongle, a FAT32 USB stick, and for the gauges a USB hub and a Tactrix OpenPort 2.0.

    stick/make_stick.sh /path/to/the/stick

That copies the ready-built programs from `prebuilt/`, fetches the SSH server, installs your SSH public
key and arms the in-car start. Then plug the stick into the dongle (through the hub) **before** the dongle
gets power, and start the car. Details and the on/off switches: [`docs/stick.md`](docs/stick.md).

In the car:

- **CarPlay** comes up as usual.
- **Hold call-decline** for most of a second to switch to our screens and back.
- Our screens open on BOOST. **Home** opens a list of apps in Mazda Connect's look (BOOST, FUEL, CAR, POWER, 0-60,
  MIRROR, DOOM, CARPLAY, SETTINGS, EJECT; RADAR and TESTS in developer mode), with a live preview of the selected
  one on the right: **turn** the knob to pick, **press** to open, **Back** to go up a level. On BOOST, press resets the peak. Call buttons, track skip and Siri still go to the phone.
- **Screen mirroring:** about half a minute after start, "Mazda Mirror" appears under Screen Mirroring on the
  phone. Use it parked. Landscape is the orientation that fits; see `docs/airplay.md` for what gets cropped.

To build everything from source instead (macOS, Linux or WSL; `python3` with `pip install ziglang`, `git`,
`make`, `perl`, `openssl`, `ffmpeg`):

    tools/build_all.sh
    stick/make_stick.sh /path/to/the/stick      # now takes the fresh files from build/

## How it works, in one paragraph

Inside the dongle a "hub" program talks to the phone and a second program pretends to be an iPhone on a
cable for the car. They exchange framed messages over a local socket. The stick's start-up script (run by
the dongle's own updater, which then installs nothing) slips `mitm` between them. `mitm` passes everything
through, and can swap the phone's video for ours: frames encoded on the dongle by `gauge`, or the phone's
mirrored screen from `airmirror`. The car only decodes video whose parameter sets it has been given, so
`gauge` produces slices that fit the phone's CarPlay stream, and for mirroring `mitm` replays the "phone
connected" messages so the car side accepts a new stream. More in `docs/`.

## The device

Carlinkit 3.0, hardware `UW3082200`, firmware `2024.07.20.0937`, product type `U2W_AUTOKIT`.
i.MX6UL (one Cortex-A7 core), 123 MB RAM, 16 MB SPI flash, RTL8822BS Wi-Fi/Bluetooth. Web page at
`192.168.50.2` on its own Wi-Fi. Car: 2021+ Mazda 3 2.5 Turbo, 1280x480 display. Other dongle models,
firmware versions and cars will differ; read `docs/device.md` before reusing anything.

## Layout

| Path | What |
|---|---|
| `stick/make_stick.sh` | Set up the USB stick in one command |
| `stick/once.sh`, `stick/build_image.sh`, `stick/imgtool.sh` | The script the stick runs on the dongle, and how it is packed into the "update" image |
| `tools/mitm.c` | The pass-through: video injection, the CarPlay/our-screen toggle, input handling, navigation fix, mirroring |
| `tools/gauge.c`, `tools/openport.h` | OBD through the Tactrix and the x264 encoder (`docs/gauge.md`) |
| `tools/doom.c`, `tools/doom.h`, `tools/build_doom.sh` | Doom on doomgeneric, run by `gauge` for the DOOM screen (`docs/doom.md`) |
| `tools/screens.c`, `tools/screen.h`, `tools/font.h`, `tools/font_ui.h` | What is drawn and how it reacts to the commander; shared with the simulator |
| `sim/` | Desktop simulator: `python3 sim/serve.py` rebuilds and reloads it on every save, or open `sim/index.html` (`docs/simulator.md`); `node sim/shots.js` renders the README screenshots into `docs/img/` |
| `tools/airmirror.c` | AirPlay screen-mirroring receiver, built on UxPlay's library (`docs/airplay.md`) |
| `tools/desk.sh` | Starts and stops the above on the dongle (`car`, `record`, `inject`, `stop`, `status`) |
| `tools/hu.c`, `tools/optest.c`, `tools/encbench.c` | Stand-in head unit for desk tests, OBD link test, encoder benchmark |
| `tools/build_all.sh` and the `build*.sh` beside it | Build from source |
| `clip/` | Make a test clip the car can decode in the middle of a CarPlay session |
| `re/` | Small reverse-engineering helpers (Ghidra headless scripts, cross-reference finder) |
| `prebuilt/` | Ready-built programs, test clip and stick image |
| `docs/` | `device`, `protocol`, `video-injection`, `gauge`, `simulator`, `airplay`, `stick`, `testing`, `history` |

## Rules we have kept

- Nothing is written to the dongle's flash. Everything runs from `/tmp` or the stick.
- Never kill or restart `fakeiOSDevice` while the dongle is plugged into a car: the dongle reboots.
- Try new video on the dash only while parked.
- The flash backup contains this unit's activation data. It, the unpacked vendor programs, decompiler
  output and the logs (phone name, Bluetooth address, GPS positions) stay out of the repo; `.gitignore`
  covers them.

## Licences and credits

- The update-image format, keys, the patched UPX and the `dropbear` build come from
  [ludwig-v/wireless-carplay-dongle-reverse-engineering](https://github.com/ludwig-v/wireless-carplay-dongle-reverse-engineering).
- The hub protocol matches the one documented by [pycarplay](https://github.com/electric-monk/pycarplay) /
  [node-CarPlay](https://github.com/rhysmorgan134/node-CarPlay) for the wired "Autobox" dongles.
- [Havne](https://github.com/erickramer42/havne) (Eric) helped with the Mazda side: a list of the identifiers a
  CX-5 2.5T answers (shared privately, not in this repo), the tip that the car answers several values in one
  request, and the idea behind the simulator's drive loop (its mock drive cycle). Ideas only; no Havne code or data
  is included.
- `prebuilt/gauge` and `prebuilt/encbench` contain [x264](https://www.videolan.org/developers/x264.html) (GPL-2.0-or-later).
- `prebuilt/doom` contains [doomgeneric](https://github.com/ozkl/doomgeneric) (GPL-2.0), from id Software's Doom
  source. No game data is included; the shareware `doom1.wad` goes on the stick.
- `prebuilt/airmirror` contains [UxPlay](https://github.com/FDH2/UxPlay)'s library (GPL-3.0),
  [libplist](https://github.com/libimobiledevice/libplist) (LGPL-2.1), OpenSSL (Apache-2.0) and Apple's
  mDNSResponder client stub (Apache-2.0 / BSD). `tools/build_airmirror.sh` fetches the exact sources.
