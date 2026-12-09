# The USB stick

## Setting it up

Format a stick FAT32, then from the repository:

    stick/make_stick.sh /path/to/the/stick          # macOS: /Volumes/NAME   Linux: /media/you/NAME   Git Bash: /f
    stick/make_stick.sh /path/to/the/stick --no-car # desk use: SSH and logs only, no in-car start
    stick/make_stick.sh /path/to/the/stick --key ~/.ssh/other.pub

It copies the programs from `prebuilt/` (or newer ones from `build/`, after `tools/build_all.sh`), downloads the
SSH server, installs an SSH public key if the stick has none, makes the mirror-test clips if `ffmpeg` is there,
and arms the in-car start. It erases nothing; run it again any time to update a stick.

**In the car** the stick has to be in the dongle before the dongle gets power, because the pass-through has to be
in place before the dongle's two halves connect to each other. With the gauges: dongle -> USB hub -> stick and
Tactrix; Tactrix -> OBD port.

## What is on it

The dongle mounts the stick at `/mnt/UPAN`.

| Path | From | Purpose |
|---|---|---|
| `U2W_AUTOKIT_Update.img` | `prebuilt/` or `stick/build_image.sh` | Runs `once.sh` on the dongle. The dongle's updater starts it, gets an error back and installs nothing |
| `authorized_keys` | you | SSH public keys allowed to log in as root, one per line |
| `ssh/dropbear` | ludwig-v repo, `Custom_Firmware/Scripts/Dropbear/dropbear` | SSH server |
| `tools/mitm`, `gauge`, `airmirror`, `doom`, `desk.sh`, `test.h264`, `hu`, `optest`, `encbench` | `prebuilt/` or `build/` | Copied to `/tmp` on the dongle and run from there |
| `doom1.wad` | you (shareware Doom, never in the repo) | Game data for DOOM (`docs/doom.md`). Read from the stick while playing |
| `mt2.sh`, `mirror_*.h264` | `tools/mirror_test.sh`, made by `make_stick.sh` | The MIRROR TEST screen's experiment and its clips |
| `car_test.txt` | `stick/car_test.txt` | If present, `desk.sh car` starts at power-up: pass-through, gauges, mirroring |

Switches: create an empty file with this name on the stick.

| File | Effect |
|---|---|
| `gauge_off.txt` | No gauge program; the toggle shows the test clip instead |
| `mirror_off.txt` | No AirPlay receiver ("Mazda Mirror" is not advertised) |
| `nav_fix_off.txt` | Pass the car's turn-by-turn claim through unchanged (see `docs/protocol.md`) |
| `fuel_bg_off.txt` | Ask the car nothing while CarPlay shows. FUEL then only counts while our screens show |
| `bench.txt`, `obd_test.txt` | Run the encoder benchmark / the OBD link test once at start (see the files in `stick/`) |

Remove `car_test.txt` to get a stick that only gives SSH and logs.

## What the dongle writes

| Path | Content |
|---|---|
| `ssh.txt` | Result of starting SSH |
| `logs/N/` | One folder per start: `ttyLog_at_insert.txt`, `ttyLog_live.txt` (the dongle's own log, followed while the stick stays in), `dmesg.txt`, `info.txt` |
| `logs/carN.log` | Pass-through log of each in-car start: every message between the dongle's halves except video, audio (one line per audio stream instead), play-position updates and the car's GPS |
| `logs/carN.gauge.log` | Adapter, engine computer, which requests were chosen, frame rate |
| `logs/carN.mirror.log` | AirPlay receiver: connections and stream sizes |
| `trips.txt` | FUEL's TRIP and TANK totals and the last fuel level, rewritten every 30 s while they change |
| `logs/mirrorN.log` | Runs of the MIRROR TEST screen |
| `linkfix.txt` | A line each time the CarPlay launcher had to be restarted |
| `car_attempts` | In-car starts begun but not finished; arming stops at 3. Reset by writing `0`, or re-run `make_stick.sh` |

The logs hold the phone's name, Bluetooth address and GPS positions. Keep them out of the repository.
`probe/` (flash backup, **contains this unit's activation data**) and `unpacked/` (vendor programs) exist only on a
stick that was used for the one-time backup and unpack.

## What happens when the stick is plugged in

1. Tools are copied to `/tmp`; if `car_test.txt` exists, `desk.sh car` starts. `mitm` waits for the car-facing
   program to create its socket and takes its place at once; the gauge program and, 25 s later, the AirPlay receiver
   start beside it.
2. A background loop clears the failed-update marker and keeps the CarPlay launcher alive.
3. The script returns to the updater with a non-zero exit code. Nothing is installed.
4. In the background: SSH server on port 22 (keys only) and log capture.

Plugged into a dongle that is already running, the stick gives SSH and logs but not the pass-through.

## SSH

Join the dongle's Wi-Fi, then:

    ssh root@192.168.50.2

Windows editors that add a BOM, CRLF or UTF-16 to `authorized_keys` are handled. Keys added on the dongle itself
(`echo '<key>' >> /tmp/root/.ssh/authorized_keys`) are gone after a power cycle.

The dongle's Wi-Fi has no internet. A computer whose only internet is a phone hotspot loses it while that phone is
connected to the dongle.
