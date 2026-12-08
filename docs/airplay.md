# AirPlay screen mirroring: investigation (2026-12-07)

Goal: mirror the iPhone's own screen onto the Mazda display, through the dongle. Nothing here is built
yet; this is what was found and what has to be tested first.

## The shape of it

    iPhone --AirPlay mirror (Wi-Fi, the dongle's own network)--> receiver on the dongle
           --decrypted H.264--> mitm --> fakeiOSDevice --> Mazda

The dongle cannot transcode. Its encoder manages ~10 frames/s on a mostly still gauge picture and 4 on
full-screen motion (docs/testing.md), before decoding anything. So the phone's H.264 has to go to the car
untouched, with the phone's own SPS/PPS. Everything below is about whether that is possible.

## Car side: getting a different SPS/PPS to the Mazda

Until now the rule was "the car gets the phone's CarPlay SPS/PPS once, later ones are dropped", which is why
the gauge encoder imitates the phone's headers. Reading `fakeiOSDevice` (VideoSource.c, the function at
0x41fe0 and `VideoSource_control` at 0x415d0) shows the rule is narrower than that:

- There is a "needs config" flag. While it is clear, SPS/PPS from the hub are dropped (`Don't need spspps,
  drop it!`). While it is set, ordinary frames are dropped (`Need Keyframe!`) and the next SPS/PPS is sent to
  the car as a new VideoConfig, with the width and height from the frame header.
- If that SPS/PPS differs from the last one by more than one byte and video is running, it logs `spspps is
  different, need restart screen session!` and redoes the screen stream SETUP with the car.
- The flag is set by: `forcekeyframe` (the car asking for a key frame), the first `startvideo` after a
  `stopvideo`, `startLinkVideo` / `stopLinkVideo` (phone video starting and ending, driven by the hub's phase
  message, type 0x03: value 7 = prepare, 8 = start), and `changeVideoSource`.
- It already happens at every connect: the dongle's own "connecting" picture is encoded by an x264 built
  into `fakeiOSDevice`, then the phone's stream takes over. The car log shows `spspps diffByte: 30` followed by
  `VideoConfig! w=1280 h=480`, and the Mazda carries on. So the Mazda has been seen accepting a change of
  parameter sets, at least at that moment.
- The Mazda never sent `forcekeyframe` in the two logged drives, so we cannot wait for the car to open the door.

What is not known:

1. Whether we can set the flag from the pass-through. Candidate: replay the hub's phase messages (stop, 7, 8)
   toward `fakeiOSDevice` while the real phone session carries on behind the pass-through. Which hub message
   means "stop" is not confirmed (type 0x04, or phase 0), and the stop path also tears down more than video.
2. Whether the Mazda accepts a new config in the middle of a drive, not just at connect.
3. What the Mazda does with a picture that is not 1280x480 (a mirrored phone screen will not be).

If 1 and 2 work, the gauge no longer has to imitate the phone's headers either.

## Phone side: the receiver

- [UxPlay](https://github.com/FDH2/UxPlay) (GPL-3.0) is the open AirPlay-mirror receiver. Its `lib/` does the
  pairing, FairPlay and decryption and hands decrypted H.264 (with SPS/PPS) to a callback; the GStreamer
  rendering is separate and we would not use it. It needs OpenSSL, libplist and a Bonjour service.
- The dongle already runs Apple's `mdnsd` (wireless CarPlay needs it), and during wireless CarPlay the phone
  is already on the dongle's Wi-Fi, so a receiver on the dongle is reachable in principle.
- Decryption of a few Mbit/s is cheap next to encoding. Memory and flash are not a problem if it runs from
  the stick like everything else.
- The receiver states a display size and the phone fits its screen inside it, keeping its own aspect
  ratio. Portrait and landscape arrive as different sizes with new SPS/PPS each time the phone rotates.

What is not known:

4. Whether iOS will start Screen Mirroring to a second receiver while a wireless CarPlay session is running
   on the same Wi-Fi, and what happens to CarPlay audio when it does (mirroring normally takes the audio too).
5. DRM video apps will not mirror (black picture); that is a limit of this route, not something to fix.

## Tests, cheapest first

| # | Test | Needs | Answers |
|---|---|---|---|
| A | UxPlay on the laptop, laptop joined to the dongle's Wi-Fi, phone in CarPlay at the desk; start Screen Mirroring | laptop, dongle, phone | 4, and the real stream sizes for a requested 1280x480 |
| B | Pass-through replays stop/prepare/start phases, then injects a clip with different parameter sets at 1280x480 | parked car | 1 and 2 |
| C | Same with a clip that is not 1280x480 | parked car | 3 |

B and C carry the usual risk: if `fakeiOSDevice` falls over, the dongle reboots. A can be done first and
costs nothing.

## Aside: Apple's own "AirPlay video in the car"

iOS 26.4 added video playback on the CarPlay screen while parked, for cars whose makers support it. Here the
"car" the phone talks to is the dongle's `AppleCarPlay` program, so in principle the dongle could claim
support. That is a closed program and a new protocol feature; not looked into further.

## Desk results (2026-12-07 evening)

Decided with Roman: mirroring replaces CarPlay while it runs (either/or), entered and left while parked,
and reconnecting CarPlay by tapping the dongle on the phone afterwards is fine.

1. **Stopping only the phone side works.** `/script/phone_link_deamon.sh CarPlay stop` ends `AppleCarPlay`
   and `ARMiPhoneIAP2`; nothing relaunches them; hub, `fakeiOSDevice`, Wi-Fi and `mdnsd` stay up; the phone
   stays on the dongle's Wi-Fi. The hub tells the head-unit side type 0x04 (unplugged), then 0x26. Starting
   again needs the hub's `PATH` (`/tmp/bin:/sbin:/usr/sbin:/bin:/usr/bin`) and the phone does not come back
   by itself: the dongle drops Bluetooth and waits, so tap it on the phone.
2. **The pass-through can play the hub.** `mitm` puppet mode (commands in `/tmp/mitm.cmd`, see the comment in
   `tools/mitm.c`): hold the real hub off, send 0x02 `0300000001000000`, 0x03 `07000000`, 0x03 `08000000`.
   The real `fakeiOSDevice` logs the same phases as a real connect (2, 4, 5: prepareStartLinkVideo,
   startLinkVideo), reads the clip's own SPS/PPS (`SPSPPS: 01 64 00 1f ... 67 64 00 1f ac b4 02 80 ...`) and
   stays up through two connect/unplug rounds (1280x480, then 1040x480). At the desk the frames are then
   dropped (`prepared(0)`), because there is no car to send them to.
3. **Start codes must be 4 bytes.** `fakeiOSDevice` splits a video message only at `00 00 00 01`. An ffmpeg
   clip had `00 00 01` before the key frame, so the PPS "contained" the 18 KB key frame, overflowed the
   header buffer and crashed the program (signal 11; in a car that is a dongle reboot). The pass-through now
   rewrites every start code to 4 bytes. A receiver feeding mirrored video must do the same, and must keep a
   message to at most 32 NALs (the offset table has 32 slots).

Test clips: `ffmpeg -f lavfi -i testsrc2=size=1040x480:rate=30:duration=8 ... -c:v libx264 -profile:v high
-level 3.1 -bf 0 -refs 1 -g 60 -b:v 1500k -x264-params aud=0:repeat-headers=1:threads=1`, then
`-bsf:v filter_units=remove_types=6`. Test script: `tools/mirror_test.sh` (on the stick as `mt2.sh`).

Still open, parked car only: does the Mazda show a clip with different parameter sets after a fake connect,
and what does it do with 1040x480.

## Running the car test

There is no SSH in the car, so the test is started from our own screens: toggle to the gauges, tilt right
twice to MIRROR TEST, press the knob to arm, press again to start (Back cancels). Parked only. It stops
CarPlay, fakes a connect with the 1280x480 clip for 10 s, fakes an unplug, repeats with the 1040x480 clip,
then starts the phone side again; tap the dongle on the phone to get CarPlay back. The log goes to
`logs/mirrorN.log` on the stick, written line by line in case the dongle reboots.

What to note for each clip: nothing / the dongle's connect screen / a clean moving test pattern with a
frame counter / a garbled picture; and for the 1040 one, whether it is centred, stretched or cut off.

## Car result (2026-12-07, parked)

Started from the MIRROR TEST screen. Both clips played cleanly on the Mazda with their own SPS/PPS, after a
faked connect, with no reboot:

- 1280x480: fills the screen.
- 1040x480: shown at its own shape, centred, black bars left and right. Same height as the screen, so this
  does not yet say whether the Mazda scales a picture of a different height (up or down) or only centres it.
- CarPlay reconnected by itself afterwards, without tapping the phone.
- Also confirmed on this drive: commander inputs are kept from CarPlay while our screen shows, tilt switches
  screens, and a screen can start a program on the dongle.

So the car side of mirroring works: stop the phone side, fake a connect, send H.264 with 4-byte start codes.
The gauge encoder no longer has to imitate the phone's headers either. Next: the receiver on the dongle
(UxPlay's `lib/`), then audio.
