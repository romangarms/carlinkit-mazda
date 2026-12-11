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
| `car_test.txt` | `stick/car_test.txt` | If present, `desk.sh car` starts at power-up: pass-through, gauges, mirroring |
| `airmirror.pem` | made by `airmirror` on first use | The AirPlay receiver's key, kept so the phone sees the same receiver every boot |
| `settings.txt` | `stick/settings.txt`, then the SETTINGS app | What is switched on (below) |

## Settings

`settings.txt` on the stick holds one `name = on` or `name = off` a line. Lines starting with `#` are notes.
A setting that is missing, or the whole file missing, counts as on, except `developer`, which counts as off. `make_stick.sh` puts the default file there
and never overwrites it. In the car, the SETTINGS app switches all but `gauge` and rewrites
the file; it keeps notes and lines it does not know. If a setting breaks something, edit the file on a computer.

| Setting | Off means | Takes effect |
|---|---|---|
| `ssh` | No SSH server on port 22 (and no telnet fallback) | At once from SETTINGS; open sessions stay |
| `airplay` | No AirPlay receiver ("Mazda Mirror" is not advertised) | At once from SETTINGS |
| `fuel_background` | Ask the car nothing while CarPlay shows. FUEL then only counts while our screens show | At once |
| `nav_fix` | Pass the car's turn-by-turn claim through unchanged (see `docs/protocol.md`) | Next start |
| `temps` | No coolant/oil/trans/IAT2 at the top of the screens (BOOST still shows them) | At once |
| `clock` | No time at the top of the screens | At once |
| `developer` | Off by default. On: the TESTS folder (KNOB, DATA, PROBE) on Home, and OBD readings per second at the top right where the temperatures are not shown | At once |
| `gauge` | No gauge program; the toggle shows the test clip instead. File only: off, SETTINGS is gone too | Next start |

`stick/once.sh` and `tools/desk.sh` read the file with the same small `setting` function; `gauge` reads it at start
and, after a change, writes it (to `settings.txt.new`, then renamed) and runs `desk.sh apply`, which starts or stops
`dropbear` and `airmirror` to match. Before 2026-12-08 these were empty files (`gauge_off.txt`, `mirror_off.txt`,
`nav_fix_off.txt`, `fuel_bg_off.txt`); `make_stick.sh` turns any it finds into settings once and removes them.

One-time runs: an empty `bench.txt` or `obd_test.txt` runs the encoder benchmark / the OBD link test once at start
(see the files in `stick/`).

Remove `car_test.txt` to get a stick that only gives SSH and logs.

## What the dongle writes

| Path | Content |
|---|---|
| `ssh.txt` | Result of starting SSH |
| `logs/N/` | One folder per start: `ttyLog_at_insert.txt`, `ttyLog_live.txt` (the dongle's own log, followed while the stick stays in), `dmesg.txt`, `info.txt` |
| `logs/carN.log` | Pass-through log of each in-car start: every message between the dongle's halves except video, audio (one line per audio stream instead), play-position updates and the car's GPS |
| `logs/carN.gauge.log` | Adapter, engine computer, which requests were chosen, frame rate |
| `logs/carN.mirror.log` | AirPlay receiver: connections, what the phone asked for, stream sizes |
| `trips.txt` | FUEL's TRIP and TANK totals and the last fuel level, rewritten every 30 s while they change |
| `linkfix.txt` | A line each time the CarPlay launcher had to be restarted |
| `car_attempts` | In-car starts begun but not finished; arming stops at 3. Reset by writing `0`, or re-run `make_stick.sh` |

**Pulling the stick.** The car keeps the dongle powered, so the stick is pulled with the dongle running, and a
write cut short damages the FAT (2026-12-09: after the reverse-gear reboot, the next drive's logs landed inside
`ssh.txt` and `trips.txt`; the stick had to be reformatted). So once the engine has run and then been off for 5 s
(rpm 0, or the engine computer silent), `gauge` saves the fuel totals, flushes, and creates `/tmp/quiet`. While it
exists, nothing routine is written: `ttyLog_live.txt` pauses, `mitm` drops its message and audio lines, `gauge` its
status lines and totals, `desk.sh` its log copies. Only events (a toggle, the car taking the screen, an error) are
still logged. Everything resumes when the engine runs. Wait about 10 s after switching off, then pull the stick.
Without the Tactrix (or with `gauge = off`) there is no engine reading and no quiet mode.

**EJECT, any time.** Holding Back for 5 s (anywhere, CarPlay included; `mitm` times it from the press and release in
`/tmp/ttyLog`, `onButton: 0c, 224`) or the EJECT tile on Home opens the EJECT screen. It makes `/tmp/quiet` whatever
the engine does and holds it, so the stick goes read-only as above, and it says when: FINISHING WRITES, then SAFE TO
REMOVE THE STICK (green, `/proc/mounts` shows it read-only), or NOT SAFE YET (amber) if it is still writable after
10 s. A press on the screen undoes it; otherwise it lasts until the next start. Without `gauge`, holding Back still
makes `/tmp/quiet`, but nothing shows on screen.

Stopping the writes was not enough: Linux marks a FAT stick "not properly unmounted" when it mounts it and clears
the mark only on unmount or a switch to read-only, so Windows still offered to repair the stick (2026-12-10). So in
car mode `mitm`, `gauge` and `airmirror` log to RAM (`/tmp/log`), and `desk.sh logsync` appends what is new to the
stick every 3 s. With `/tmp/quiet` it makes a last copy and remounts the stick read-only, which clears the mark;
`car.log` says "the stick is read-only (clean), safe to pull". If a program still has a file open on the stick it
cannot, and `car.log` lists who. When the engine runs, the stick is made writable and the copies catch up. A
SETTINGS change with the engine off makes it writable just for the save. If BusyBox's `tail` cannot start at a byte
offset, the programs log straight to the stick as before (`/tmp/log/direct` exists).

The logs hold the phone's name, Bluetooth address and GPS positions. Keep them out of the repository.
`probe/` (flash backup, **contains this unit's activation data**) and `unpacked/` (vendor programs) exist only on a
stick that was used for the one-time backup and unpack.

## What happens when the stick is plugged in

1. Tools are copied to `/tmp`; if `car_test.txt` exists, `desk.sh car` starts. `mitm` waits for the car-facing
   program to create its socket and takes its place at once; the gauge program and, 25 s later, the AirPlay receiver
   start beside it.
2. A background loop clears the failed-update marker and keeps the CarPlay launcher alive.
3. The script returns to the updater with a non-zero exit code. Nothing is installed.
4. In the background: SSH server on port 22 (keys only, unless `ssh = off`) and log capture.

Plugged into a dongle that is already running, the stick gives SSH and logs but not the pass-through.

## SSH

Join the dongle's Wi-Fi, then:

    ssh root@192.168.50.2

Windows editors that add a BOM, CRLF or UTF-16 to `authorized_keys` are handled. Keys added on the dongle itself
(`echo '<key>' >> /tmp/root/.ssh/authorized_keys`) are gone after a power cycle.

The dongle's Wi-Fi has no internet. A computer whose only internet is a phone hotspot loses it while that phone is
connected to the dongle.
