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
for f in hu mitm gauge airmirror optest ds1test encbench doom test.h264; do put "$(pick $f)" "$S/tools/$f"; done
put tools/desk.sh "$S/tools/desk.sh"
# RADAR's area risk map, if tools/risk_map.py made one (public data; regenerate rather than commit): the tiles
# replace whatever map is there; risk.txt is the old California-only map
if ls build/risk/*.rsk >/dev/null 2>&1; then
  rm -rf "$S/risk" "$S/risk.txt"; mkdir -p "$S/risk"; cp build/risk/*.rsk "$S/risk/"
  echo "  risk map: $(ls "$S/risk" | wc -l | tr -d ' ') tiles"
fi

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

# Settings: never overwrite the file, it may hold the user's own choices. The empty switch files used before
# settings.txt existed are turned into its settings once, then removed.
if [ -f "$S/settings.txt" ]; then echo "settings: keeping settings.txt"
else
  cp stick/settings.txt "$S/settings.txt"; echo "settings: settings.txt (everything on)"
  for m in gauge:gauge mirror:airplay nav_fix:nav_fix fuel_bg:fuel_background; do
    f="$S/${m%%:*}_off.txt"; k=${m#*:}
    [ -f "$f" ] && { sed "s/^$k = on/$k = off/" "$S/settings.txt" > "$S/settings.new" && mv "$S/settings.new" "$S/settings.txt"; rm -f "$f"; echo "  $k = off (was ${m%%:*}_off.txt)"; }
  done
fi

if [ $CAR = 1 ]; then cp stick/car_test.txt "$S/car_test.txt"; rm -f "$S/car_running"; echo 0 > "$S/car_attempts"; echo "in-car start: armed (car_test.txt)"
else rm -f "$S/car_test.txt"; echo "in-car start: not armed"; fi
sync 2>/dev/null || true
cat <<'TXT'

Done. Eject the stick properly, then:
  In the car   stick into the dongle (through the hub, with the Tactrix if you have one) BEFORE the dongle gets power.
               CarPlay comes up as usual. Hold call-decline to switch to our screens; to mirror the phone (parked),
               open MIRROR on our home screen and press the knob first: iOS will not mirror during CarPlay.
  At a desk    power the dongle, join its Wi-Fi, then: ssh root@192.168.50.2
Settings (SSH, AirPlay, ...): settings.txt on the stick, or the SETTINGS app in the car.   Details: docs/stick.md
TXT
