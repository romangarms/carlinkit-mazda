# Test procedures

## At the desk (dongle powered from a computer or charger, no car)

SSH in, then on the dongle:

    /tmp/desk.sh record 300      # stand-in head unit; connect the phone; video goes to /tmp/hu_video.h264
    /tmp/desk.sh inject 120      # same, with the phone's video replaced by /tmp/test.h264 after 60 frames
    /tmp/desk.sh status
    /tmp/desk.sh stop            # give the socket back to the real fakeiOSDevice
    /tmp/desk.sh tidy            # remove duplicate CarPlay launcher loops

    /tmp/desk.sh pausetest       # does borrowing the screen pause the phone's video? result -> pausetest.txt on the stick

`record`, `inject` and `pausetest` stop `fakeiOSDevice`. **Desk only.** Afterwards, power-cycle the dongle.

**Audio under load.** With `record` running, the phone linked and music playing, `hu.log` gets a line every 10 s:
`audio gaps: 167 frames in 10 s, mean 60.0 ms, longest 64 ms; over 60 ms: .., over 120: 0, over 250: 0`. Audio
frames come every 60 ms, so "over 60" is normal jitter; gaps over 120 or 250 ms are stalls. To load the CPU like
the car, run the gauge offline at its target rate and priority:

    nice -n 10 /tmp/gauge -demo -screen boost -pace -f 20 -o /dev/null -n 600   # ends with the frame rate it got

2026-12-10: no gap over 120 ms with the gauge at 10, 15, 20, 25 fps or flat out (docs/gauge.md, Frame rate).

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
| `audio hub->HU: run started, len N: ...` / `run ended: ...` | one stream of `AudioFrame`s (type 0x07): its first 32 bytes, then messages, bytes, lengths and the loudest 16-bit sample. `HU->hub` is the car's microphone |
| `audio ...: short message` | an `AudioFrame` of 32 bytes or less, probably a stream start or stop |
| `N play position updates` / `N car GPS messages so far (not printed)` | counted, not logged (since 2026-12-08); the first of each is still printed in full |

`logs/carN.log.ttylog` is the dongle's own log for the same run, from power-up on (appended once a minute).

To change the test (duration, clip), edit the `desk.sh car` line in `stick/once.sh`:
`desk.sh car [seconds] [clip] [show-seconds]`, then rebuild the image.
