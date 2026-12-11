# Radar detector (Radenso DS1)

The aim: show the DS1's alerts on the car's screen. The DS1 talks Bluetooth Low Energy (BLE) to Radenso's phone
apps; the dongle has a BLE radio, so the dongle can take the phone's place. Status (2026-12-11): the protocol is
decoded, and `tools/ds1test.c` on the dongle pairs with the DS1, saves its key, reconnects later without pairing
mode, and receives the alert and etc lines. The first logged drive (logs/car77) had 190 alert lines. The RADAR app
on Home shows them, and the steering wheel's hang-up button mutes them (not yet tried in the car).

## The dongle's Bluetooth

Checked over SSH on 2026-12-10, read-only:

- Radio: RTL8822BS, attached by `rtk_hciattach -s 115200 ttymxc2 rtk_h5` through the `rtk_hci_uart` module.
  It shows up as `hci0`.
- Controller: Bluetooth 4.2 (LMP 8). Its feature bits include LE.
- Kernel 3.14 with the kernel's own Bluetooth stack (BlueZ): HCI, L2CAP, RFCOMM and SCO sockets.
- User space: BlueZ 3.36 (`hcid -x -n`, `hciconfig`, `hcitool`). It has no LE commands (`lescan`, `gatttool`).
  `bluetoothDaemon` (the vendor's) pairs the phone over classic Bluetooth.

So `ds1test` does LE itself, with nothing from BlueZ user space. It scans with raw HCI commands (LE Set Scan
Parameters / Enable, read advertising reports) and connects an L2CAP socket on the fixed ATT channel (CID 4) with
an LE address type. The kernel then makes the LE connection. A 20 s scan at the desk saw 40 devices.

## The DS1 protocol

From Radenso Nexus 1.57 for Android (`com.noLimits.TheiaNexus`), class `com.nolimits.ds1library.DS1Service`,
decompiled with jadx. The decompiled source stays out of the repo.

- **Finding it:** the advertised name contains `DS1`. Nexus also accepts names containing `Theia` (an unreleased
  Radenso detector the library was written for).
- **Connecting:** the DS1 advertises as `DS1@` plus the last byte of its address (ours: `DS1@E6`,
  `E0:00:01:00:29:E6`, a static random address; Nexus also matches the `E0:00:01` prefix). It offers an ATT MTU of
  251. The alert line holds several alerts and needs more than the default 23.
- **Pairing:** every DS1 characteristic except Device Information answers error `0x05` (Insufficient
  Authentication) until the link is encrypted. Nexus calls no pairing function; Android pairs by itself on that
  error. See Pairing below.
- **Characteristics:**

| What | Service | Characteristic | Use |
|---|---|---|---|
| Settings | `18424398-7cbc-11e9-8f9e-2a86e4085a59` | `2d86686a-53dc-25b3-0c4a-f0e10c8dee20` | read, notify; binary |
| Alerts | same | `6eb675ab-8bd1-1b9a-7444-621e52ec6823` | read, notify; text |
| Etc | same | `6c290d2e-1c03-aca1-ab48-a9b908bae79e` | read; text |
| (unused by Nexus) | same | `5a87b4ef-…434f`, `15005991-…b917` | |
| Command | `1842467c-7cbc-11e9-8f9e-2a86e4085a59` | `2c86686a-53dc-25b3-0c4a-f0e10c8dee20` | write; text |
| Response | same | `5987b4ef-3bfa-76a8-e642-92933c31434f` | notify; text |
| Firmware | `180a` (Device Information) | `2a28` | read |

- **Alerts** (notified on every change): alerts joined by `&`, each
  `detected,id,band,rssi,raw,freq,dir,unmuted`. `detected` is `0` for an empty slot. `dir` is `F`, `S` or `R`;
  anything else counts as `F`. `unmuted` is `1` unless the alert is muted. Example (made up):
  `1,3,Ka,5,812,34.712,F,1`. With nothing detected, firmware 1.21 sends `0&0&0&0`: four slots.
- **What firmware 1.21 really sends** (logs/car77, 2026-12-11, a 4.5-minute drive): `1,00,K,2,53,24.1230,0,1`.
  The id is `00` for every alert, so `ds1test` tells alerts apart by band and frequency. Bands seen: `K` and `KA`
  (upper case). `freq` is in GHz with four decimals. `rssi` was 1-3, `raw` 20-77. The direction field is always `0`.
  The last field is `1` when an alert starts and `3` about 3 s later: the DS1's own auto mute (setting 61 on,
  starting at setting 62 + 1 = 3). Two K sources at 24.123 and 24.137 GHz showed together for about 30 s, most
  likely door openers or a car's blind-spot sensor; one Ka hit at 33.749 GHz lasted one line. Laser's band name is
  still unseen.
- **Direction:** the DS1 has one forward-facing antenna. The direction field comes from the Theia library.
  Expect it to read `F` almost always. Do not draw arrows until a drive log shows otherwise.
- **Etc** (read on request; Nexus polls it): ten fields split on `&` or `,`:
  `volts x 10, POI, POI distance, POI speed limit, heading, speed, altitude, GPS, flag, scan count`. POI is `0`,
  `USERMARK`, `SPEEDCAM`, `REDLIGHT` or anything else for red light + speed camera. Heading is `N` .. `NW`. GPS
  is `C` when locked. The flag is `OVERSPEED`, `LOWBATT` or `0`. Units of distance, speed and altitude unknown.
  **Firmware 1.21 groups the fields with `&`:** `volts & POI & heading,speed,altitude,GPS & flag & count`, e.g.
  `00.0&0&NE,27,-6,C&0&17` (logs/car77). With no camera the POI group is just `0`; with one it is presumably
  `SPEEDCAM,distance,limit`, which makes the ten fields Nexus expects (Nexus 1.57 rejects fewer). Read on the drive:
  heading followed the roads; speed 0-37 matched town driving, so likely mph; altitude moved in steps of 3, so
  likely feet from whole metres; volts read `00.0` on the car's power too. The count was 15-18 and dropped towards
  0 during alerts. Units of the camera distance are unknown until a camera is passed.
- **Commands:** ASCII written to the command characteristic. Settings are `BTreqSETC:<number>=<value>`; the DS1
  answers `RDrespACK` or `RDrespNAK` on the response characteristic. Other names in the library:
  `BTreqMUTE`, `BTreqMMEM`, `BTreqRLCD`, `BTreqRNSD`, `BTreqSPDD`, `BTreqUMRK` (with `BTrpt...` replies), and
  `BTdn...` for firmware updates. Nexus never sends `BTreqMUTE`, so its form is unknown (Muting, below).

## Pairing

Worked out on 2026-12-10 with DS1 firmware `DS1/121/120/106/110/20260903/000/000/107`.

- **The DS1 pairs only in pairing mode**, which lasts 30-60 s. Outside it, it hangs up (reason `0x13`, remote user
  terminated) on any Pairing Request: the kernel's, and hand-written ones with Secure Connections or Android's
  settings (`ds1test -P`).
- **In pairing mode, legacy "Just Works" pairing works.** The kernel sends `01 03 00 01 10 00 01` (no
  input/output, bonding, legacy). The DS1 answers `02 03 00 0d 10 00 01` (it would like MITM and Secure
  Connections, but accepts legacy) and hands over its long-term key (LTK, `06`) and EDIV/Rand (`07`). All of this
  took under 0.1 s.
- **The kernel needs a nudge to pair.** Kernel 3.14 pairs over LE only with its `HCI_LE_ENABLED` flag set. Modern
  `bluetoothd` sets it through the management interface; `hcid` 3.36 never does. The kernel also sets it when
  Write LE Host Supported (OGF 3, OCF 0x6D) succeeds, so `ds1test` sends that over raw HCI. It lives in RAM until
  the next power-up. The management interface is avoided on purpose: once it is used, the kernel answers classic
  link-key requests itself, which could upset the phone's pairing with `bluetoothDaemon`.
- **The kernel forgets the key at power-up.** It keeps keys in RAM, and only a management listener would store
  them. So `ds1test -k FILE` catches the DS1's key packets with a raw HCI socket and writes them to `FILE` (one
  line: address, LTK, EDIV, Rand, in hex). Later runs with the same file skip pairing: they connect at low
  security and send LE Start Encryption (OGF 8, OCF 0x19) with the saved key themselves. The link encrypts in
  0.4 s, with the DS1 out of pairing mode.
- Keep the key file on the stick, never in the repo. Pairing again (pairing mode plus a run without the file)
  replaces it.

## ds1test

Built by `tools/build.sh`, copied to the stick by `make_stick.sh`. At the desk, with the DS1 powered near the
dongle:

    cat build/ds1test | ssh root@192.168.50.2 'cat > /tmp/ds1test; chmod 755 /tmp/ds1test'   # the dongle has no scp
    /tmp/ds1test                       # scan 20 s, connect, print alerts and changes to the etc line until Ctrl-C
    /tmp/ds1test -k /mnt/UPAN/ds1key.txt   # first time: DS1 in pairing mode; saves its key. Afterwards: uses the key
    /tmp/ds1test -a XX:XX:XX:XX:XX:XX  # skip the scan (-r if the address is random; the DS1's is)
    /tmp/ds1test -v -t 60              # also print every ATT packet, HCI events and pairing packets; stop after 60 s
    /tmp/ds1test -a ADDR -r -P 01030001100001   # experiment: send these pairing (SMP) bytes over raw HCI, log the answer
    /tmp/ds1test -k KEYFILE -R -S /tmp/ds1.state   # what RADAR runs: keep reconnecting, state for the screen
    /tmp/ds1test -selftest             # parser check with made-up lines

It sends Write LE Host Supported first (see Pairing). Without `-c` it writes nothing to the DS1 except pairing and
the switch that turns alert notifications on. `-c "BTreqSETC:n=v"` sends one command and prints the reply. The
stick is read-only most of the time (`docs/stick.md`); for a first pairing, save the key to `/tmp` and copy it over
when the stick is writable. Lines starting `RESULT:` sum up each step.

To check first:
1. It connects and the firmware prints (done 2026-12-10).
2. Pairing, then reconnecting with the saved key outside pairing mode (done 2026-12-10).
3. Alerts arrive (done 2026-12-11, logs/car77: K and Ka on a drive).
4. The phone stays linked through the dongle while `ds1test` is connected (classic and LE on one radio). Done
   2026-12-10: CarPlay stayed up through a 60 s connection at the desk.
5. Whether the DS1 still takes the phone app while the dongle is connected. If it takes only one, the dongle
   costs DS1 Companion's SpotLocks.

## The RADAR app

RADAR is on Home. `radar = on` in SETTINGS > RADAR (off by default, since the detector is not always in this car)
makes `gauge` run `/tmp/ds1test -k /mnt/UPAN/ds1key.txt -R -S /tmp/ds1.state`, with its output in
`/tmp/log/ds1.log`. `desk.sh logsync` copies that to `logs/carN.ds1.log` once a minute. Turning it off stops it.

- `-R` keeps it going: after a failed connect or a lost link it waits 5 s and tries again. A connect attempt to a
  DS1 that is off or out of range ends after 40 s (the kernel's L2CAP connect timeout). So with the detector absent,
  it retries about every 45 s.
- `-S` keeps a small state file, rewritten on every change: link state, alerts this drive, each alert now (band,
  frequency, strength, loud or muted), the decoded etc line, the mute state and the DS1's volume. `gauge` reads it
  4 times a second into `Car.ds1*`.
- The screen: the link (RADAR OFF, LOOKING FOR THE DS1, DS1 CONNECTED, RADAR PROGRAM STOPPED), the DS1's GPS
  (heading, speed, altitude) and volume; the loudest alert in a panel coloured by band (Ka and laser red, K and X
  amber), the frequency in big digits, a line on what the band usually is, five strength bars, MUTED, and other
  alerts at the same time; a camera from the DS1's GPS database (type, distance, limit; red when the DS1 says
  OVERSPEED); the last six alerts this drive with time, peak strength and length.
- The Ka notes (33.8, 34.7, 35.5) are the usual police radar frequencies. K says door openers, car sensors or
  police: the DS1 cannot tell, and car77's K alerts were almost certainly not police.
- With the key file, no scan is needed: the address comes from the file. Without `ds1key.txt` it would scan and
  try to pair, which only works in pairing mode and cannot save the key while the stick is read-only.
- Stopping sends SIGTERM, which breaks a pending connect at once; `gauge` waits at most 0.5 s and then kills it,
  so the picture never stalls.

### Muting

A press on RADAR, or the steering wheel's hang-up button on any screen (also while CarPlay shows), mutes the
alerts showing. `mitm` sends `gauge` an `H` for every hang-up press (code 301); the press still goes to the phone,
so during a call it also hangs up. `gauge` sends `ds1test` SIGUSR1, only while an alert shows. Two quick presses
still switch screens, as before.

Nexus never sends `BTreqMUTE`, so its form is a guess. `ds1test` writes `BTreqMUTE` and checks the alert line a
second later: if the alerts turned muted, it uses that from then on (`RESULT: BTreqMUTE muted the alert`). If they
are still loud, or the DS1 answers `RDrespNAK`, it sets the volume (setting 65, `BTreqSETC:65=0`) to 0 instead
and puts the old volume back 5 s after the last alert, or when it stops. The DS1 keeps that setting through a power
cycle, so if it reads volume 0 at a connect, `ds1test` sets it back (`-V`, default 3; ours was 3). The DS1's own
auto mute (3 s) still runs. Watch for the `RESULT:` lines in `carN.ds1.log`.

### Switching to RADAR by itself

`radar_show = on` (SETTINGS > RADAR, off by default): a loud Ka or laser alert while CarPlay shows makes `gauge`
pick RADAR and send `mitm` an `S`, which shows our screen as the hang-up toggle does. 4 s after the last alert it
goes back to CarPlay, unless the knob was touched meanwhile. Not while the car has the screen (reverse camera).
