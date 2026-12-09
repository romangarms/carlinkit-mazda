#!/bin/bash
# Set up the USB stick in one go.
#   stick/make_stick.sh <path to the stick>            e.g. /Volumes/USB32   /media/you/STICK   /f  (Git Bash: F: drive)
#   stick/make_stick.sh <path> --key ~/.ssh/id_ed25519.pub     use this SSH public key instead of looking for one
#   stick/make_stick.sh <path> --no-car                do not arm the in-car start (desk use: SSH and logs only)
# The stick must already be formatted FAT32. Nothing is erased: logs and anything else on it are left alone.
# Uses the ready-built files in prebuilt/ (or newer ones in build/ if you ran tools/build_all.sh).
set -e
cd "$(dirname "$0")/.."; ROOT=$PWD
S=${1:?usage: stick/make_stick.sh <path to the stick> [--key file.pub] [--no-car]}; shift || true
KEY=""; CAR=1
while [ $# -gt 0 ]; do case "$1" in --key) KEY=$2; shift;; --no-car) CAR=0;; *) echo "unknown option $1"; exit 2;; esac; shift; done
[ -d "$S" ] || { echo "$S is not a folder. Plug the stick in and give its path."; exit 1; }
touch "$S/.write_test" 2>/dev/null && rm -f "$S/.write_test" || { echo "cannot write to $S"; exit 1; }
pick(){ if [ -f "build/$1" ] && [ "build/$1" -nt "prebuilt/$1" ]; then echo "build/$1"; else echo "prebuilt/$1"; fi; }
put(){ cp "$1" "$2" && echo "  $(basename "$2")"; }

echo "Stick: $S"
mkdir -p "$S/tools" "$S/ssh" "$S/logs"
echo "start-up image and tools:"
put "$(pick U2W_AUTOKIT_Update.img)" "$S/U2W_AUTOKIT_Update.img"
for f in hu mitm gauge airmirror optest encbench doom test.h264; do put "$(pick $f)" "$S/tools/$f"; done
put tools/desk.sh "$S/tools/desk.sh"
put tools/mirror_test.sh "$S/mt2.sh"

# SSH server: a static dropbear from ludwig-v's repository (not ours to redistribute, so it is fetched)
if [ ! -s "$S/ssh/dropbear" ]; then
  URL=https://github.com/ludwig-v/wireless-carplay-dongle-reverse-engineering/raw/master/Custom_Firmware/Scripts/Dropbear/dropbear
  echo "SSH server:"
  if curl -fsSL -o "$S/ssh/dropbear" "$URL" && [ -s "$S/ssh/dropbear" ]; then echo "  dropbear (downloaded)"
  else rm -f "$S/ssh/dropbear"; echo "  COULD NOT DOWNLOAD dropbear. Copy Custom_Firmware/Scripts/Dropbear/dropbear from"; echo "  github.com/ludwig-v/wireless-carplay-dongle-reverse-engineering to $S/ssh/dropbear yourself. Without it there is no SSH; everything else works."; fi
fi

# SSH key: never overwrite a key file that is already there
if [ -s "$S/authorized_keys" ]; then echo "SSH keys: keeping the $(grep -c 'ssh-\|ecdsa-' "$S/authorized_keys") already on the stick"
else
  [ -z "$KEY" ] && for k in ~/.ssh/id_ed25519.pub ~/.ssh/id_ecdsa.pub ~/.ssh/id_rsa.pub; do [ -f "$k" ] && { KEY=$k; break; }; done
  if [ -n "$KEY" ] && [ -f "$KEY" ]; then cp "$KEY" "$S/authorized_keys"; echo "SSH keys: installed $KEY"
  else echo "SSH keys: none found. Put your public key in $S/authorized_keys (one per line), or make one with: ssh-keygen -t ed25519"; fi
fi

# clips for the MIRROR TEST screen (optional; needs ffmpeg): a test pattern with a white border and a running frame counter
if command -v ffmpeg >/dev/null 2>&1; then
  echo "mirror test clips:"
  clip(){ [ -s "$S/$5" ] && { echo "  $5 (already there)"; return; }
    ffmpeg -hide_banner -loglevel error -y -f lavfi -i "testsrc2=size=$1x$2:rate=30:duration=8" \
      -vf "drawbox=x=0:y=0:w=iw:h=ih:color=white:t=6" -c:v libx264 -profile:v high -level $4 -pix_fmt yuv420p -bf 0 -refs 1 -g 60 -b:v 1500k \
      -x264-params "aud=0:repeat-headers=1:threads=1" -bsf:v filter_units=remove_types=6 -f h264 "$S/$5" && echo "  $5" || { rm -f "$S/$5"; echo "  $5 FAILED (the MIRROR TEST screen will skip it)"; }; }
  clip 1280 480 44 3.1 mirror_1280.h264; clip 1560 720 64 4.0 mirror_1560x720.h264; clip 332 720 40 3.1 mirror_332x720.h264
else echo "mirror test clips: skipped (no ffmpeg). Only the MIRROR TEST screen needs them."; fi

if [ $CAR = 1 ]; then cp stick/car_test.txt "$S/car_test.txt"; rm -f "$S/car_running"; echo 0 > "$S/car_attempts"; echo "in-car start: armed (car_test.txt)"
else rm -f "$S/car_test.txt"; echo "in-car start: not armed"; fi
sync 2>/dev/null || true
cat <<'TXT'

Done. Eject the stick properly, then:
  In the car   stick into the dongle (through the hub, with the Tactrix if you have one) BEFORE the dongle gets power.
               CarPlay comes up as usual. Hold call-decline to switch to our screens; "Mazda Mirror" appears under
               Screen Mirroring on the phone after about half a minute.
  At a desk    power the dongle, join its Wi-Fi, then: ssh root@192.168.50.2
Switches (empty files on the stick): gauge_off.txt  mirror_off.txt  nav_fix_off.txt   Details: docs/stick.md
TXT
