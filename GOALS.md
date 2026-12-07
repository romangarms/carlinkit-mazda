# Goals

Where this is going, roughly in order. Results and dead ends live in `docs/history.md`.

## Done

- [x] Root shell and SSH from a USB stick, nothing written to the dongle's flash
- [x] Full flash backup; vendor programs unpacked
- [x] Hub-to-head-unit protocol decoded; desk stand-in head unit that records real CarPlay video
- [x] Our own video on the Mazda's screen mid-session, decoded correctly, CarPlay handed back cleanly (2026-12-06)
- [x] USB hub works on the dongle (stick + other devices at once)
- [x] Dongle talks to the Tactrix OpenPort 2.0 with no kernel driver (version, voltage, CAN channel open)
- [x] Measured on-dongle H.264 encoding: about 16 frames/s idle, about 13 with phone video flowing

## Next: first car trip

- [ ] OBD from the dongle in the car: does the engine computer answer, and how many manifold-pressure readings per second?
- [ ] Capture the commander knob, Back/Home and steering-wheel buttons as they pass through the injector
- [ ] Capture full GPS / heading / vehicle-speed messages from the car
- [ ] Check the hub + stick + Tactrix run happily off the car's USB port

## Then: a live boost gauge

- [ ] Live picture: draw into a buffer, encode on the dongle, rewrite slice headers for the phone's SPS/PPS on the fly (today `clip/h264_retarget.py` does this offline)
- [ ] Feed the injector from a live source instead of a file
- [ ] Toggle between CarPlay and our screen from the commander (pick a gesture, swallow it so the phone never sees it)
- [ ] Boost gauge: manifold pressure minus barometric, as fast as the bus allows (the ScanGauge it replaces updates slowly)
- [ ] More gauges: whatever the engine computer offers, plus Mazda-specific values via [havne](https://github.com/erickramer42/havne) signal definitions
- [ ] Use the car's own GPS, heading and speed on our screens

## Later

- [ ] Purpose-built encoder that only touches the blocks that changed (x264 spends ~54 ms a frame even on a still picture)
- [ ] Screen mirroring / AirPlay onto the Mazda screen
- [ ] Run without a phone connected at all (needs the link-program side of the hub protocol)
- [ ] Audio: ours instead of, or mixed with, the phone's
- [ ] Find out why killing `fakeiOSDevice` in the car reboots the dongle
- [ ] Persistent install without the stick, only if the stick ever becomes the limit (this means writing flash; so far we never have)

## Goofy

- [ ] Doom on the dash, played with the commander knob. Rotate to turn, press to shoot, tilt to move. Full-screen motion encodes at about 4 frames/s today, so this wants the purpose-built encoder or a low internal resolution. Parked only.

## Not goals

- Modifying the car's own software. Everything here stays inside the dongle.
- Anything that needs attention on the screen while driving.
