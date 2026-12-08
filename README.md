# carlinkit-mazda

Tools and notes for getting our own picture onto a 4th-gen Mazda 3 screen through a
**Carlinkit 3.0 wireless CarPlay dongle**, without modifying the car and without writing
anything to the dongle's flash.

Everything is activated by a USB stick: plug it in and the dongle gets a root SSH server, log
capture and the test tools, all in RAM. Pull the stick and power-cycle, and the dongle is stock.

## Status

| Goal | State |
|---|---|
| Root shell + SSH, no SPI clip, nothing written to flash | Working |
| Full flash backup, protected programs unpacked | Done (kept off this repo) |
| Dongle's internal hub-to-head-unit protocol decoded | Done, see `docs/protocol.md` |
| Desk "head unit" that carries a real CarPlay session and records its video | Working (`hu`) |
| Replace the phone's video with our own, at the desk | Working (`mitm`) |
| Our video on the Mazda's screen, decoded correctly | Working (2026-12-06) |
| Tactrix OpenPort 2.0 on a USB hub, driven from the dongle | Adapter answers at the desk; **not yet tried in the car** |
| On-dongle H.264 encoding speed | Measured: about 13-16 frames/s for a gauge screen |
| Live content (AirPlay mirroring, own UI), running without a phone | Not started |

What comes next is in [`GOALS.md`](GOALS.md). The first car attempt showed a garbled picture; that and its fix are explained in `docs/video-injection.md`.

## The device

Carlinkit 3.0, hardware `UW3082200`, firmware `2024.07.20.0937`, product type `U2W_AUTOKIT`.
i.MX6UL, 16 MB SPI flash, RTL8822BS Wi-Fi/Bluetooth. Web page at `192.168.50.2` on its own Wi-Fi.
Other models and firmware versions will differ; check `docs/device.md` before reusing anything.

## Layout

| Path | What |
|---|---|
| `stick/once.sh` | The script the stick runs on the dongle (SSH, logs, car test, CarPlay keep-alive) |
| `stick/build_image.sh`, `stick/imgtool.sh` | Pack `once.sh` into the encrypted "update" image |
| `tools/hu.c` | Stand-in head unit for desk testing |
| `tools/mitm.c` | Pass-through between hub and head unit that can inject video |
| `tools/gauge.c`, `tools/openport.h` | Live screens on the dongle: OBD through a Tactrix, encoded with x264 (`docs/gauge.md`) |
| `tools/screens.c`, `tools/screen.h`, `tools/font.h` | What is drawn, and how it reacts to the commander. Shared with the simulator |
| `sim/` | Desktop simulator: open `sim/index.html` (`docs/simulator.md`) |
| `tools/airmirror.c`, `tools/build_airmirror.sh` | AirPlay screen-mirroring receiver for the dongle, built on UxPlay's library (GPL-3.0); `docs/airplay.md` |
| `tools/mirror_test.sh` | The parked-car experiment behind the MIRROR TEST screen |
| `tools/optest.c` | OBD link test |
| `tools/desk.sh` | Runs the above on the dongle (`record`, `inject`, `car`, `tidy`, `stop`, `status`) |
| `tools/build.sh` | Cross-compiles `hu` and `mitm` for the dongle |
| `clip/make_clip.sh`, `clip/h264_retarget.py` | Make a clip the car can decode mid-session |
| `clip/phone_ref.h264` | The phone's SPS/PPS, which the clip is prepared for |
| `re/` | Small reverse-engineering helpers (Ghidra headless scripts, cross-reference finder) |
| `prebuilt/` | Ready-built `hu`, `mitm`, `test.h264` and the stick image |
| `docs/` | Device notes, protocol, video injection, test procedures, history |

## Quick start

Build (macOS, Linux or WSL; needs `python3`, `openssl`, `ffmpeg`, and `pip install ziglang`):

    tools/build.sh          # build/hu, build/mitm, build/desk.sh
    clip/make_clip.sh       # build/test.h264
    stick/build_image.sh    # build/U2W_AUTOKIT_Update.img

Or use the files in `prebuilt/`.

Prepare a FAT32 USB stick as described in `docs/stick.md`, then follow `docs/testing.md` for the
desk and car procedures.

## Rules we have kept

- Nothing is written to the dongle's flash. Everything runs from `/tmp` or the stick.
- Never kill or restart `fakeiOSDevice` while the dongle is plugged into a car: the dongle reboots.
- Test video on the dash only while parked.
- The flash backup (`probe/` on the stick) contains this unit's activation data. It, the unpacked
  vendor programs, decompiler output and the logs (phone name, Bluetooth address) stay out of the
  repo; `.gitignore` covers them.

## Credits

The update-image format, keys and the patched UPX come from
[ludwig-v/wireless-carplay-dongle-reverse-engineering](https://github.com/ludwig-v/wireless-carplay-dongle-reverse-engineering).
The hub protocol matches the one documented by pycarplay / node-CarPlay for the wired "Autobox"
dongles.
