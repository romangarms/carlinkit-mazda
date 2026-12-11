# Radar detector (Radenso DS1)

The aim: show the DS1's alerts on the car's screen. The DS1 talks Bluetooth Low Energy (BLE) to Radenso's phone
apps; the dongle has a BLE radio, so the dongle can take the phone's place. Status (2026-12-10): the protocol is
decoded. `tools/ds1test.c` finds the DS1, connects, lists its characteristics and reads its firmware version from
the dongle. Alerts need a paired (encrypted) link, and the DS1 has so far hung up on every pairing attempt
(see Pairing).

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
  error.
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
  `1,3,Ka,5,812,34.712,F,1`. Unknown so far: the band names, the units of `freq`, and the range of `rssi`.
- **Direction:** the DS1 has one forward-facing antenna. The direction field comes from the Theia library.
  Expect it to read `F` almost always. Do not draw arrows until a drive log shows otherwise.
- **Etc** (read on request; Nexus polls it): ten fields split on `&` or `,`:
  `volts x 10, POI, POI distance, POI speed limit, heading, speed, altitude, GPS, flag, scan count`. POI is `0`,
  `USERMARK`, `SPEEDCAM`, `REDLIGHT` or anything else for red light + speed camera. Heading is `N` .. `NW`. GPS
  is `C` when locked. The flag is `OVERSPEED`, `LOWBATT` or `0`. Units of distance, speed and altitude unknown.
- **Commands:** ASCII written to the command characteristic. Settings are `BTreqSETC:<number>=<value>`; the DS1
  answers `RDrespACK` or `RDrespNAK` on the response characteristic. Other names in the library:
  `BTreqMUTE`, `BTreqMMEM`, `BTreqRLCD`, `BTreqRNSD`, `BTreqSPDD`, `BTreqUMRK` (with `BTrpt...` replies), and
  `BTdn...` for firmware updates. Nexus never sends `BTreqMUTE`, so its form is unknown.

## Pairing

What happened on 2026-12-10 (DS1 firmware `DS1/121/120/106/110/20260903/000/000/107`):

- Without encryption the link stays up and service discovery works. Every DS1 read and the alert subscription get
  `0x05`.
- Kernel 3.14 pairs over LE (SMP, "Just Works") only when its `HCI_LE_ENABLED` flag is set. Modern `bluetoothd`
  sets it through the management interface; `hcid` 3.36 never does. The kernel also sets it when Write LE Host
  Supported (OGF 3, OCF 0x6D) succeeds, so `ds1test` sends that over raw HCI. It lives in RAM until the next
  power-up. The management interface is avoided on purpose: once it is used, the kernel answers classic link-key
  requests itself, which could upset the phone's pairing with `bluetoothDaemon`.
- With the flag on and the socket at security level 2, the kernel sends a Pairing Request
  (`01 03 00 01 10 00 01`: no input/output, bonding, legacy pairing). The DS1 disconnects at once (reason
  `0x13`, remote user terminated) without answering.
- The same happens to hand-written requests sent over raw HCI (`ds1test -P`): with Secure Connections
  (`01 03 00 09 10 03 03`) and Android-style (`01 04 00 0d 10 07 07`). So the DS1 refused pairing as such, not
  one method. It had been put in pairing mode some minutes earlier; the window had probably closed.
- Kernel 3.14 has only legacy pairing (Secure Connections came in 3.19). If the DS1 turns out to need Secure
  Connections, pairing has to be done in our own code (P-256 and AES-CMAC over raw HCI) or not at all.
- The kernel keeps the key in RAM only (no management listener stores it). After a power-up the dongle has
  forgotten the bond while the DS1 has not; whether the DS1 then wants pairing mode again is open.

## ds1test

Built by `tools/build.sh`, copied to the stick by `make_stick.sh`. At the desk, with the DS1 powered near the
dongle:

    cat build/ds1test | ssh root@192.168.50.2 'cat > /tmp/ds1test; chmod 755 /tmp/ds1test'   # the dongle has no scp
    /tmp/ds1test                       # scan 20 s, connect, print alerts and changes to the etc line until Ctrl-C
    /tmp/ds1test -a XX:XX:XX:XX:XX:XX  # skip the scan (-r if the address is random)
    /tmp/ds1test -v -t 60              # also print every ATT packet, HCI events and pairing packets; stop after 60 s
    /tmp/ds1test -a ADDR -r -P 01030001100001   # experiment: send these pairing (SMP) bytes over raw HCI, log the answer
    /tmp/ds1test -selftest             # parser check with made-up lines

It sends Write LE Host Supported first (see Pairing). Without `-c` it writes nothing to the DS1 except pairing and
the switch that turns alert notifications on. `-c
"BTreqSETC:n=v"` sends one command and prints the reply. Lines starting `RESULT:` sum up each step.

To check first:
1. It connects and the firmware prints (done 2026-12-10). The settings bytes print once paired.
2. Pairing completes with the DS1 freshly in pairing mode.
3. Alerts arrive. The DS1 has a demo mode; a K-band door opener or radar gun works too.
4. The phone stays linked through the dongle while `ds1test` is connected (classic and LE on one radio).
5. Whether the DS1 still takes the phone app while the dongle is connected. If it takes only one, the dongle
   costs DS1 Companion's SpotLocks.

## How it would show

Our screens cannot draw over CarPlay; while CarPlay shows, the picture is the phone's. So alerts can show on our
screens (a strip on BOOST, CAR and the others, or a RADAR screen), or a strong Ka/laser alert or a camera ahead
could switch to a RADAR screen and back, the way the hold-to-toggle does. The camera data (type, distance,
limit) comes from the DS1's GPS database and does not depend on the antenna.
