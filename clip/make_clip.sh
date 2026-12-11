#!/bin/bash
# Make the injectable test clip: build/test.h264 (1280x480, 30 fps, 10 s).
#   clip/make_clip.sh [reference.h264] [input video]
# reference.h264: any capture of the phone's stream; default clip/phone_ref.h264 (SPS+PPS only).
# input video:    optional; default is a generated test pattern. Anything ffmpeg can read works,
#                 it is scaled to 1280x480 and cut to 10 s.
# Needs ffmpeg with libx264, and python3.
#
# The x264 options matter. The car decodes injected frames with the PHONE's SPS/PPS
# (docs/video-injection.md), so the encode must agree with the phone's PPS on everything that
# changes macroblock syntax: CABAC, 8x8 transform, chroma QP offset 0 (needs psy off), no weighted
# prediction, one reference frame, no B-frames, one slice per frame. h264_retarget.py then
# rewrites the slice headers (frame_num / POC widths) and refuses anything that does not fit.
set -e
cd "$(dirname "$0")/.."; mkdir -p build
REF=${1:-clip/phone_ref.h264}
X="bframes=0:ref=1:weightp=0:keyint=30:min-keyint=30:scenecut=0:slices=1:psy=0:chroma-qp-offset=0:cabac=1:8x8dct=1:aud=0:sliced-threads=0:threads=1"
ENC="-c:v libx264 -profile:v high -level 3.1 -preset medium -crf 24 -maxrate 1500k -bufsize 750k -x264-params $X -bsf:v filter_units=remove_types=6"
if [ -n "$2" ]; then
  ffmpeg -hide_banner -loglevel error -y -i "$2" -t 10 -an -vf "scale=1280:480:force_original_aspect_ratio=decrease,pad=1280:480:(ow-iw)/2:(oh-ih)/2,fps=30,format=yuv420p" $ENC build/src.h264
else
  ffmpeg -hide_banner -loglevel error -y -f lavfi -i testsrc2=size=1280x480:rate=30 -t 10 \
    -vf "drawtext=text='INJECTED BY THE DONGLE':fontsize=64:fontcolor=white:box=1:boxcolor=black@0.7:boxborderw=14:x=(w-text_w)/2:y=150,drawtext=text='frame %{n}':fontsize=44:fontcolor=yellow:box=1:boxcolor=black@0.7:boxborderw=10:x=(w-text_w)/2:y=290,format=yuv420p" \
    $ENC build/src.h264
fi
${PYTHON:-python3} clip/h264_retarget.py build/src.h264 "$REF" build/test.h264
# self-check: the re-headed clip must decode to exactly the same pictures as the source
a=$(ffmpeg -hide_banner -loglevel error -i build/src.h264 -f md5 -); b=$(ffmpeg -hide_banner -loglevel error -i build/test.h264 -f md5 -)
[ "$a" = "$b" ] && echo "check passed: build/test.h264 decodes identically to the source" || { echo "CHECK FAILED: decoded pictures differ"; exit 1; }
rm build/src.h264
