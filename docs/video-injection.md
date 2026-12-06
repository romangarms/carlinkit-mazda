# Video injection

## How it works

`mitm` sits between the hub and `fakeiOSDevice` on `/var/run/phonemirror`. It passes every message
through in both directions. After a set number of phone video frames it starts dropping the
phone's VideoFrame messages and sends frames from an H.264 file instead, reusing the phone's last
20-byte video header with the length replaced. After the injection window it asks the phone for a
key frame (CarPlayControl 12) and drops phone frames until that key frame arrives, so the car
never sees a P frame without its reference.

At the desk, `fakeiOSDevice` can be restarted to let `mitm` in. **In a car it cannot** (the dongle
reboots), so `desk.sh car` works at power-up instead: it waits for `fakeiOSDevice` to create its
socket (about 12-14 s after power-up), renames it to `phonemirror.real` and starts `mitm` on the
original name before the hub's next two-second connect retry. Nothing is stopped or restarted.
This only works if the stick is in the dongle when it powers up; if the socket already exists the
script does nothing.

## The parameter-set problem (first car result, 2026-12-06)

First picture on the Mazda: a band of coloured blocks across the top quarter, the normal CarPlay
screen below it, flickering.

Cause: `fakeiOSDevice` sends the phone's SPS/PPS to the car **once**, when the screen session is
set up. Every later SPS/PPS is discarded; its log prints

    [VideoSource] Don't need spspps, drop it!

once a second during the injection, which is our clip's key-frame interval. (Strings in the
program suggest that if it ever did accept a different SPS/PPS it would restart the whole screen
session: `spspps is different, need restart screen session!`)

So the car decodes injected slices with the phone's parameter sets. The old clip differed:

| | Phone | Old clip |
|---|---|---|
| `log2_max_frame_num` | 12 | 4 |
| Picture order count | type 0, 13 bits | type 2 |
| Default reference count | 1 | 3 |
| Weighted prediction | off | on |
| Chroma QP offset | 0 | -2 |

Slice headers are laid out according to those values, so the decoder misreads each one, loses
sync partway through the frame and conceals the rest with the previous picture.

It was not lag or timing: the injector delivered 601 frames in 20 s, 4-16 KB each.

## The fix

1. Encode so that everything affecting macroblock syntax equals the phone's PPS
   (`clip/make_clip.sh`: CABAC, 8x8 transform, psy off so the chroma offset is 0, no weighted
   prediction, one reference, no B-frames, one slice per frame). The resulting PPS is byte-for-byte
   the phone's.
2. Rewrite every slice header for the phone's SPS (`clip/h264_retarget.py`): 12-bit `frame_num`,
   13-bit picture-order count, both recomputed from the frame's distance to the last IDR. With
   CABAC the slice data starts on a byte boundary, so it is copied unchanged behind the new header.
3. `mitm` never sends SPS/PPS. It keeps the clip's pair only to compare with the pair the phone
   sent in the live session, and **refuses to inject if they differ**, logging the phone's values
   so the clip can be prepared again.

Checks that pass offline:

- The rewritten clip decodes to exactly the same pictures as its source.
- A stream made of real phone frames followed by the rewritten slices, with no SPS/PPS in between
  (what the car sees), decodes cleanly. The old clip in the same test makes the decoder
  conceal errors in 286 of its 300 frames.
- The whole chain (fake hub replaying the phone capture -> `mitm` -> `hu`) shows phone picture,
  then the clip, then the phone picture again.

Not yet known: whether the Mazda's hardware decoder accepts it. The phone's SPS/PPS may also
change with iOS versions or settings; `mitm` will say so in the car log if it does.

## Making your own clip

    clip/make_clip.sh clip/phone_ref.h264 my_video.mp4

Any 1280x480 content works. To prepare against a different phone session, pass a capture of that
session (from `desk.sh record`) as the first argument.

## Towards live content

The dongle has no hardware encoder and a small CPU, so live frames should be encoded elsewhere
(laptop, or the phone itself via an AirPlay receiver that passes H.264 through) and sent to `mitm`
over Wi-Fi. Whatever produces them has to meet the same constraints, or its slice headers have to
be rewritten on the fly the way `h264_retarget.py` does.
