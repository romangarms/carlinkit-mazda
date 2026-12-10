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
`-bsf:v filter_units=remove_types=6`. Test script: `tools/mirror_test.sh` (on the stick as `mt2.sh`; removed 2026-12-08 with its screen, see `git log`).

Still open, parked car only: does the Mazda show a clip with different parameter sets after a fake connect,
and what does it do with 1040x480.

## Running the car test

(The MIRROR TEST screen and its script were removed on 2026-12-08, once MIRROR worked. Kept as a record.)

There is no SSH in the car, so the test is started from our own screens: toggle to the gauges, press Home, open
TESTS, then AIRPLAY (the MIRROR TEST screen), press the knob to arm, press again to start (Back cancels). Parked only. It stops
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

## The receiver and the full path (2026-12-07, late)

`tools/airmirror.c` + UxPlay's `lib/` runs on the dongle (`tools/build_airmirror.sh`, 2.5 MB static). An iPhone on the
dongle's Wi-Fi lists it under Screen Mirroring and connects **while CarPlay stays connected**; on the phone the audio
output can still be set to CarPlay. The stream is H.264 High, no B-frames, one NAL per frame, 4-byte start codes:
exactly what the car side needs. The receiver used about 23% of the CPU.

**Sizes.** The phone ignores heights below 720. It keeps the shape of the display we claim and scales it to 720 high.
Portrait is always sent as 332x720. In landscape a mirrored app screen is sent at its own size, limited by the claimed
width; apps that present content themselves (Photos, full-screen video) fill the claimed canvas instead.

**The Mazda does not scale.** It centres the picture and shows the middle 1280x480 (car test with 1560x720 and
332x720 clips: borders gone, outer colour bars half width, strip at full pixel size). So the claim decides what is lost:

| Claim | Mirrored app screen (landscape) | 16:9 video | 4:3 photo |
|---|---|---|---|
| 853x720 | whole, 853x394 | whole, 853x480 | 80 rows off top and bottom |
| **1040x720** (used) | whole, 1040x478 (measured, Safari) | 52 rows off top and bottom | 120 rows off (measured, Photos) |
| 1280x720 | 55 rows off top and bottom | fills the screen, loses a third | 120 rows off |

`MIRROR_SIZE` in `desk.sh` changes it. Portrait loses its top and bottom thirds whatever is claimed.

**How it is wired.** `desk.sh car` starts `airmirror -S /tmp/mirror.sock` 25 s after boot (unless `airplay = off` in
`settings.txt`; SETTINGS starts and stops it while running) and `mitm -M /tmp/mirror.sock`. Mirroring is started and stopped on the phone; holding hang-up also leaves
it. The phone side of CarPlay is no longer stopped. Each time the mirrored stream's SPS/PPS change (start, rotation,
end) `mitm` holds the hub off for about two seconds and tells `fakeiOSDevice` 0x04, then 0x02 + phase 7, then the saved
mode message + phase 8, then sends the frames queued since the key frame that carried the SPS/PPS. While mirroring,
CarPlay's video is dropped, the rest (audio included) passes, commander inputs are kept from CarPlay. On the way back the
phone is asked for a key frame and, if it arrives without SPS/PPS, the saved ones are put in front of it.

Tested only against the simulator so far (CarPlay -> 1040x480 -> 332x720 -> CarPlay, every segment decodes cleanly).
Not yet run against the real `fakeiOSDevice` or in the car. Least certain: whether CarPlay audio keeps playing after the
faked reconnect, and how visible the two-second switch is.

Also fixed: `mitm -W` waits for `fakeiOSDevice`'s socket with inotify and takes its place at once. The shell loop that
did this before lost the race with the hub about one boot in ten (nothing of ours worked until a replug).

## In the car: no picture while CarPlay runs (2026-12-08)

First car try (logs/car46): the phone picked "Mazda Mirror" under Screen Mirroring and showed it as connected, but it
opened only an audio stream, never the video stream, and closed the session after 30 s. No frame reached `mitm`, so the
car kept showing our screens. At the desk the same phone mirrored with CarPlay up, but there the dongle talked to our
stand-in head unit, not the car. So iOS apparently will not mirror while it runs CarPlay in a car.

The way round it is the one the parked MIRROR TEST already proved: stop CarPlay on the phone side first.

- **MIRROR tile** (home screen): press the knob and our screen asks `mitm` (`'M'` from `gauge`) to run
  `/script/phone_link_deamon.sh CarPlay stop`. The car loses CarPlay and our screen goes away. On the phone:
  Control Center, Screen Mirroring, Mazda Mirror. When the stream arrives, `mitm` fakes a connect as before.
- **Back to CarPlay:** when mirroring stops on the phone, when call decline is held, or after 240 s with no mirroring,
  `mitm` tells the car the phone left and starts the phone side again. If CarPlay does not come back, tap the dongle
  on the phone. The phone may leave the dongle's Wi-Fi meanwhile; parked only, so that is fine.
- **Receiver:** the key now lives on the stick (`airmirror.pem`) and the port is fixed at 39300 (39400 for the video),
  so the phone sees the same receiver every boot. `-e` logs everything the library says until 60 mirrored frames have
  arrived (at most 4000 lines), so the next `carN.mirror.log` shows which streams the phone asked for.

Not yet tried in the car.

## First MIRROR try in the car: stale programs (2026-12-09, logs/car55)

Pressing MIRROR did not stop CarPlay, and the phone never listed "Mazda Mirror". Nothing was wrong with the plan:

- `carN.mirror.log` held only `airmirror`'s usage line. The copy on the stick predated `-p` and `-e`, so it exited
  at start. The key file, port and interface were fine: car52 and car53 ran the newer build with the same flags
  (port 39300, key on the stick, `wlan0`, the dongle's own access point that the phone joins for wireless CarPlay).
- `gauge` logged the request at 371.2 s; `mitm` logged "live source went away" 0.2 s later. Its copy predated the
  `'M'` message and took the zero-length frame as a broken connection.

Now `airmirror` connects to `mitm`'s mirror socket at start-up and keeps it open (retrying every 2 s), so "mirror
source connected" in `carN.log` means a receiver is up. On MIRROR, `mitm` stops CarPlay only if one is connected;
otherwise it logs why, leaves CarPlay running and answers `'N'`, and the screen shows NO AIRPLAY RECEIVER RUNNING.
The screen also says AIRPLAY RECEIVER IS OFF when `airplay = off`. `desk.sh` notes in both logs when `airmirror`
exits within 5 s of starting.

Next car run, parked: `carN.mirror.log` should end with "listening on port 39300" and "connected to the
pass-through"; `carN.log` should show "mirror source connected" about 25 s after boot. Then MIRROR: `carN.log`
"mirror: stopping CarPlay on the phone", the car drops CarPlay, and "Mazda Mirror" should appear under Screen
Mirroring. If the phone lists it but no video comes, the `lib[...]` lines in `carN.mirror.log` show which streams
it asked for.

## Ending mirroring (2026-12-09, logs/car56)

Mirroring worked in car56: 1512 frames, the phone rotating twice, and stopping it on the phone brought CarPlay back.
Two loose ends made it feel finicky, both fixed:

- Our screen came back on MIRROR still saying STOPPING CARPLAY. `gauge` now opens MIRROR afresh each time we are
  shown again, since being shown means mirroring is over.
- CarPlay coming back on the phone while it mirrored was dropped with the rest of the phone's video messages, and
  ending mirroring afterwards told the car the phone had left while CarPlay ran. Now the hub's "phone connected"
  ends mirroring at once: `mitm` tells the car side the phone left, passes the hub's message 0.6 s later, and the rest
  of CarPlay's start-up passes untouched.
- A phone that leaves without a TEARDOWN (out of Wi-Fi range, Wi-Fi off) left the last mirrored picture up.
  `airmirror` now ends mirroring when neither video nor the phone's 2-second `/feedback` has come for 15 s, or when
  the library resets the connection, and drops that connection so the phone can connect again.

While the car has the screen (reverse camera), `mitm` sends no mirrored frames and the switch back to CarPlay waits
until the car gives the screen back.
