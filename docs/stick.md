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
| `tools/mitm`, `gauge`, `airmirror`, `doom`, `desk.sh`, `test.h264`, `hu`, `optest`, `ds1test`, `encbench` | `prebuilt/` or `build/` | Copied to `/tmp` on the dongle and run from there |
| `doom1.wad` | you (shareware Doom, never in the repo) | Game data for DOOM (`docs/doom.md`). Read from the stick while playing |
| `car_test.txt` | `stick/car_test.txt` | If present, `desk.sh car` starts at power-up: pass-through, gauges, mirroring |
| `airmirror.pem` | made by `airmirror` on first use | The AirPlay receiver's key, kept so the phone sees the same receiver every boot |
| `settings.txt` | `stick/settings.txt`, then the SETTINGS app | What is switched on (below) |
| `ds1key.txt` | `ds1test -k` when pairing (never in the repo) | The Radenso DS1's pairing key, so TESTS > RADAR connects without pairing mode (`docs/radar.md`) |

## Settings

`settings.txt` on the stick holds one `name = on` or `name = off` a line (`fps` takes a number). Lines starting with `#` are notes.
A setting that is missing, or the whole file missing, counts as on, except `developer`, `radar`, and `radar_show`, which count as off. `make_stick.sh` puts the default file there
and never overwrites it. In the car, the SETTINGS app (sections Display, CarPlay, System, and Radar in developer mode; press opens one, tilt
left/right goes to the next, turn to pick a row, press to switch; a number is pressed, turned and pressed again) changes all but `gauge` and rewrites the file; it keeps notes and lines it does not know. If a setting breaks something, edit the file on a computer.
New features can get a Beta section while they are tried in the car: off until switched on there, and moved to their
proper section, on by default, once proved. None is in beta now (the song pop-up left it on 2026-12-15).

| Setting | Off means | Takes effect |
|---|---|---|
| `ssh` | No SSH server on port 22 (and no telnet fallback) | At once from SETTINGS; open sessions stay |
| `airplay` | No AirPlay receiver ("Mazda Mirror" is not advertised) | At once from SETTINGS |
| `fuel_background` | Ask the car nothing while CarPlay shows. FUEL then only counts while our screens show | At once |
| `nav_fix` | Pass the car's turn-by-turn claim through unchanged (see `docs/protocol.md`) | Next start |
| `temps` | No coolant/oil/trans/IAT2 at the top of the screens (BOOST still shows them) | At once |
| `clock` | No time at the top of the screens | At once |
| `fps` | A number, not on/off: frames a second on our screens, 10, 15, 20 (default), 25 or 30. In SETTINGS a press selects it, turning changes it (in effect at once, stopping at 10 and 30) and a press or Back stores it. BOOST and POWER top out near 20-23 (docs/gauge.md); lower it if CarPlay audio stutters. `GAUGE_FPS` in `desk.sh`'s environment overrides it | At once |
| `developer` | Off by default. On: RADAR and the TESTS folder (KNOB, DATA, SCAN) on Home, the Radar section in SETTINGS, and OBD readings per second at the top right where the temperatures are not shown | At once |
| `radar` | Off by default, and off whatever the file says unless `developer` is on. On: `gauge` runs `ds1test` for the RADAR app, connecting to the Radenso DS1 with `ds1key.txt` (`docs/radar.md`) and retrying about every 45 s while it is not in the car | At once |
| `radar_show` | Off by default, and off unless `developer` is on. On: a loud Ka or laser alert switches from CarPlay to RADAR, and back 4 s after the last alert unless the knob was touched | At once |
| `song_banner` | No box with the phone's song title and artist at the top right for 4 s when the song changes while our screens show (`docs/gauge.md`) | At once |
| `fades` | No fades: a new screen or page, the selected row in a list and the song pop-up cut in at once instead of blending over 0.16-0.24 s (`docs/history.md` 50-51). Blending costs frames: ~13 a second for the 2-3 frames of a screen change | At once |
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
| `logs/N/` | One folder per start: `ttyLog_at_insert.txt`, `dmesg.txt`, `info.txt`; without `car_test.txt` also `ttyLog_live.txt` (the dongle's own log, followed while the stick stays in) |
| `logs/carN.log.ttylog` | Car mode: the dongle's own log from power-up on, appended once a minute |
| `logs/carN.log` | Pass-through log of each in-car start: every message between the dongle's halves except video, audio (one line per audio stream instead), play-position updates and the car's GPS |
| `logs/carN.gauge.log` | Adapter, engine computer, which requests were chosen, frame rate |
| `logs/carN.mirror.log` | AirPlay receiver: connections, what the phone asked for, stream sizes |
| `logs/carN.ds1.log` | Radar detector, while TESTS > RADAR has it on: connections, every alert line, changes to its GPS line |
| `trips.txt` | FUEL's TRIP and TANK totals and the last fuel level, and RADAR's places (`spot` lines: where alerts were seen, with GPS positions; keep it out of the repo); in car mode copied from RAM once a minute when they changed |
| `linkfix.txt` | A line each time the CarPlay launcher had to be restarted |
| `car_attempts` | In-car starts begun but not finished; arming stops at 3. Reset by writing `0`, or re-run `make_stick.sh` |

**Pulling the stick.** The car keeps the dongle powered, so the stick is pulled with the dongle running, and the
power can go at any moment. A write cut short damages the FAT (2026-12-09: the next drive's logs landed inside
`ssh.txt` and `trips.txt`; 2026-12-10: corrupted again after switching off). Linux also marks a FAT stick "not
properly unmounted" from mount until it is read-only or unmounted, and Windows then offers to repair it.

So in car mode the stick is **read-only nearly all the time** (since 2026-12-10). `mitm`, `gauge` and `airmirror`
log to RAM (`/tmp/log`), `gauge` keeps the fuel totals there, and `desk.sh logsync` makes the stick writable for
about a second once a minute: it appends the new log lines and the dongle's own log (`carN.log.ttylog`), copies
`trips.txt` if it changed, syncs, and remounts read-only. The rest of the minute nothing on the stick is open for
writing. Anything else that must write (a SETTINGS change, `once.sh`'s start-up files and its `car_attempts` reset)
takes the same lock, `/tmp/stick.lock`, through `desk.sh onstick`; logsync clears a lock older than 3 minutes.
If the stick cannot go read-only, `car.log` lists the programs with files open on it. If BusyBox's `tail` cannot
start at a byte offset, the programs log straight to the stick as before (`/tmp/log/direct` exists).

**Engine off.** 5 s after the engine stops (rpm 0, or the engine computer silent) `gauge` creates `/tmp/quiet`:
logsync makes one last copy at once, then writes nothing until the engine runs again. `mitm` and `gauge` also drop
their routine lines meanwhile. Wait about 10 s after switching off, then pull the stick. Without the Tactrix (or
with `gauge = off`) there is no engine reading: then the once-a-minute copies go on, and EJECT is the safe way.

**EJECT, any time.** Holding Back for 5 s (anywhere, CarPlay included; `mitm` times it from the press and release in
`/tmp/ttyLog`, `onButton: 0c, 224`) or the EJECT row on Home opens the EJECT screen. It makes `/tmp/quiet` and
holds it whatever the engine does: logsync writes what was waiting at once, then nothing more. The screen says
FINISHING WRITES, then SAFE TO REMOVE THE STICK (green) once logsync has made that last copy (`/tmp/stick_safe`) and
`/proc/mounts` shows the stick read-only, or NOT SAFE YET (amber) if that has not happened in 10 s. A press on the
screen undoes it; otherwise it lasts until the next start. Without `gauge`, holding Back still makes `/tmp/quiet`,
but nothing shows on screen.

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
