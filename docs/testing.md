# Test procedures

## At the desk (dongle powered from a computer or charger, no car)

SSH in, then on the dongle:

    /tmp/desk.sh record 300      # stand-in head unit; connect the phone; video goes to /tmp/hu_video.h264
    /tmp/desk.sh inject 120      # same, with the phone's video replaced by /tmp/test.h264 after 60 frames
    /tmp/desk.sh status
    /tmp/desk.sh stop            # give the socket back to the real fakeiOSDevice
    /tmp/desk.sh tidy            # remove duplicate CarPlay launcher loops

    /tmp/desk.sh pausetest       # does borrowing the screen pause the phone's video? result -> pausetest.txt on the stick

`record`, `inject` and `pausetest` stop `fakeiOSDevice`. **Desk only.**

Encoder benchmark: put `stick/bench.txt` on the stick; it runs once, 20 s after the stick is read,
and appends to `bench_result.txt`. First result (2026-12-06, phone linked but sending no video):
16 frames/s for a gauge screen at x264 `ultrafast`, 54 ms even for an unchanged picture, 1 ms to draw.

Copy a recording off the dongle from the computer:

    ssh root@192.168.50.2 'cat /tmp/hu_video.h264' > capture.h264
    ffmpeg -i capture.h264 -c copy capture.mp4

If the phone will not connect: `desk.sh tidy`, toggle the phone's Wi-Fi, or power-cycle the dongle.
A stray `ARMiPhoneIAP2` that ignores SIGTERM needs the power cycle.

What the desk cannot test: `fakeiOSDevice` only talks to a real car, so anything it does to the
video (see `video-injection.md`) and anything the car's decoder does is invisible here.

DOOM at the desk (no car, no phone needed): `/tmp/gauge -demo -parked -screen doom -wad /mnt/UPAN/doom1.wad -o
/tmp/doom.h264 -n 300` runs doom with made-up car values and writes 300 encoded frames; the log line at the end gives
the encode time per frame. Copy it off as above and play it with ffmpeg.

## Finding the oil level (parked)

The CAR screen's oil level tile needs the engine computer's identifier for ENG_OIL_LVL, which no public list
has. TESTS > OIL SCAN finds it. It sends only `22` (read by identifier) to the engine computer (7E0): nothing
that writes, clears or resets.

1. Drive at least 10 minutes, park, switch the engine off, then the ignition on without the brake (the
   dongle restarts with the car; wait for it).
2. Open TESTS > OIL SCAN at once and press. It reads all 65536 identifiers, about 10-15 minutes; the ranges
   where Mazda keeps engine values (0000-1FFF, 4000-40FF, D900-DDFF, F400-F4FF) go first, in about 2 minutes.
3. Stay on the screen. Answers that could be an oil level in mm (a byte of 40-95, or two bytes of 40-95,
   400-950 or 4000-9500) are kept, up to 200, and read again: every 15 s during the scan, every 5 s after.
   The ones that rose most are listed first. After a drive the oil level should rise a few mm over 10-20
   minutes as oil drains back into the pan; temperatures fall.
4. The log (`logs/carN.gauge.log`) has every answer (`DID 7e0 xxxx: ...`) and every change (`now .. (was ..)`).
   A second scan with the car cold (overnight) gives a log to compare: the oil level is the value that sits a
   few mm higher cold than right after the drive.

Then put the identifier in `XREQ[X_OIL_LEVEL]` in `tools/screens.c` (and its scaling in `car_draw`). CAR leaves
the oil level tile out while the identifier is 0 and shows it once it is set.

## Finding the steering wheel angle (parked)

TESTS > WHEEL, engine running (power steering). Wheel straight, press: about half a minute of reading. Half a turn
left, hold, press. Half a turn right, hold, press. Pick the value that moved and press; DOOM shows the angle under
| `audio hub->HU: run started, len N: ...` / `run ended: ...` | one stream of `AudioFrame`s (type 0x07): its first 32 bytes, then messages, bytes, lengths and the loudest 16-bit sample. `HU->hub` is the car's microphone |
| `audio ...: short message` | an `AudioFrame` of 32 bytes or less, probably a stream start or stop |
| `N play position updates` / `N car GPS messages so far (not printed)` | counted, not logged (since 2026-12-08); the first of each is still printed in full |
WHEEL from then on. If nothing is listed, the gauge log has every reading (`wheel finder: ...`). Details in
`docs/doom.md`.

## In the car (parked)

1. Make sure `car_test.txt` is on the stick and `car_attempts` is `0` or missing.
2. Plug the stick into the dongle **first**, then the dongle into the car.
3. CarPlay comes up as usual. After 150 phone video frames (a few seconds of activity on screen)
   the clip replaces it for 20 s, then CarPlay returns.
4. Leave it running four minutes so the logs are written, then take the stick back.

If anything misbehaves: unplug the dongle, remove the stick, plug the dongle back in. It is stock
again.

Plugging the stick in after the dongle has booted gives SSH and logs but no injection.

### Reading the result

`logs/carN.log`, in order:

| Line | Meaning |
|---|---|
| `socket appeared after N polls ... pass-through started` | the watcher saw `fakeiOSDevice` come up |
| `RESULT: hub is connected through the pass-through` | it won the race against the hub |
| `clip was prepared for SPS ... PPS ...` | what the clip expects |
| `phone video seen (N frames), SPS/PPS match the clip; switching to injected video` | injection started |
| `NOT injecting: this phone session uses SPS ... PPS ...` | re-run `clip/make_clip.sh` against a capture of that session |
| `injection window over ...` / `phone key frame arrived` | hand-back |

`logs/N/ttyLog_live.txt` is the dongle's own log for the same run.

To change the test (duration, clip), edit the `desk.sh car` line in `stick/once.sh`:
`desk.sh car [seconds] [clip] [show-seconds]`, then rebuild the image.
