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

RADAR is on Home in developer mode only (`developer = on`); without it the row and the SETTINGS > Radar section are hidden and
`radar` and `radar_show` count as off, whatever the file says. `radar = on` in SETTINGS > RADAR (off by default, since the detector is not always in this car)
makes `gauge` run `/tmp/ds1test -k /mnt/UPAN/ds1key.txt -R -S /tmp/ds1.state`, with its output in
`/tmp/log/ds1.log`. `desk.sh logsync` copies that to `logs/carN.ds1.log` once a minute. Turning it off stops it.

- `-R` keeps it going: after a failed connect or a lost link it waits 5 s and tries again. A connect attempt to a
  DS1 that is off or out of range ends after 40 s (the kernel's L2CAP connect timeout). So with the detector absent,
  it retries about every 45 s.
- `-S` keeps a small state file, rewritten on every change: link state, alerts this drive, each alert now (band,
  frequency, strength, loud or muted), the decoded etc line, the mute state and the DS1's volume. `gauge` reads it
  4 times a second into `Car.ds1*`.
- Two pages: ALERTS, and tilt right for the detector's settings. Those drill down like SETTINGS: five sections (Sound,
  Bands, Filters, GPS, Lockouts), press opens one, tilt left/right goes to the next, Back or tilt left on the
  sections returns to ALERTS. At most 6 rows a section, so nothing scrolls. The pane shows a picture that follows
  the value and one sentence. Without a DS1 link it says DS1 not connected and the values show `--` (2026-12-15).
- ALERTS: the link (RADAR OFF, LOOKING FOR THE DS1, DS1 CONNECTED, RADAR PROGRAM STOPPED) and the DS1's volume.
  During an alert: the loudest one in a panel coloured by band (Ka and laser red, K and X amber), the band, a
  crossed-out speaker when muted, the frequency in big digits, and a RISK box (the score 0-100 in big digits, LOW / MEDIUM / HIGH
  under it, green / amber / red). No sentences on screen: it is read while driving (2026-12-11); the reasons are here. Between alerts: ALL CLEAR, the
  alerts in the last 15 minutes, and an AREA RISK box. A camera panel shows at the right only while the DS1's GPS
  database has a camera ahead (type, distance, limit; red when the DS1 says OVERSPEED). The DS1's heading, speed and
  altitude are not shown: the car has them.
- The Ka notes (33.8, 34.7, 35.5) are the usual police radar frequencies. K says door openers, car sensors or
  police: the DS1 cannot tell, and car77's K alerts were almost certainly not police.
- With the key file, no scan is needed: the address comes from the file. Without `ds1key.txt` it would scan and
  try to pair, which only works in pairing mode and cannot save the key while the stick is read-only.
- Stopping sends SIGTERM, which breaks a pending connect at once; `gauge` waits at most 0.5 s and then kills it,
  so the picture never stalls.

### Risk

One score, 0-100, for how likely the alert is police: LOW under 30 (green), MEDIUM under 60 (amber), HIGH (red).
Only the score and its level show on screen. The weights are a first guess, to be tuned against drive logs.

| What | Points | Why |
|---|---|---|
| Band | laser 90, Ka 65, MRCD 55, K 25, X 10, other 30 | almost nothing but police sends Ka or laser; K is mostly door openers and other cars' blind-spot sensors |
| Ka near 33.8, 34.7 or 35.5 GHz (within 0.1) | +10 | the usual police Ka frequencies |
| Strength | +8 a step above 1, at most +24 | closer, or aimed at us |
| Instant-on: strength 3 or more in its first line (not laser, which always is) | +20 | a gun switched on at a car starts strong; a fixed source rises slowly as we near it |
| K or X lasting 20 s with the car at 15 mph or more the whole time | -25 | it moves with us: another car's sensor |
| Seen at this place before (2 or more times) | -10 a time for K/X, -5 for Ka/laser, at most 4 times | a fixed source; police rarely park at the same spot |
| Locked out here (by us) | -50 | we said it is false |

Frequency alone does not separate K police radar from door openers and car sensors: they share 24.05-24.25 GHz,
and guns may drift �100 MHz from 24.125 or 24.150. So K starts low and the behaviour decides.

### Area risk

Between alerts, AREA RISK = the area risk map's score at this point x 0.9 (at least 10), plus 40 x the sum over our
places within a mile where an alert once scored HIGH (60+) and that are not locked out, each weighted by
(1 - distance / 1 mile) x its highest risk / 100; at most 100. Worked out once a second; it needs the car's GPS.

**The area risk map** covers the whole US. `tools/risk_map.py` makes it on a computer (the dongle has no internet in
the car) from four public sources, downloaded once into `build/` (about 3 GB, mostly HPMS):

- **CCRS**, CHP's California Crash Reporting System on data.ca.gov: every reported California crash with its
  position and primary collision factor. We take those blamed on speed (Vehicle Code 22350 unsafe speed,
  22348/22349/22356 over the limit, 22406 trucks, 23103/23104 reckless): 680,000 in 2019-2025.
- **FARS**, NHTSA's Fatality Analysis Reporting System: every fatal crash in the US with its position. We take those
  where a driver was speeding (SPEEDREL 2-5): 114,000 in 2013-2024, about 10,000 a year. 2025 is not out yet.
- **HPMS**, FHWA's Highway Performance Monitoring System 2024: traffic (AADT) on every road segment, all states,
  one 2.6 GB file geodatabase. Read with `pyogrio` and `shapely` (pip). The national feature service has the same
  data but times out on filtered queries.
- **Census of Governments 2022**: every local government's fines and forfeits (item U30) and parking charges
  (A60), with the Gazetteer for where each one is and how big. 1,548 towns, townships and counties score on fines.
- **Enforcement corridors**, hand-kept in `tools/corridors.txt` from published sources (below).

Each 309 m cell gets a crash part and a fines part:

- California: the higher of two scores, both from speed crashes smoothed over a mile. The count,
  100 x sqrt(crashes / the state's busiest 1% of road cells), says where many speed crashes happen; on its own it
  follows traffic. The rate, crashes per vehicle-km against the state's rate (shrunk toward it where traffic is
  light), says where speeding crashes are out of proportion to traffic: 50 x log2(rate). Most roads are near the
  state's rate (90% under 1.7 times it).
- Elsewhere: FARS crashes smoothed over 3 miles, 100 x sqrt(heat / the busiest 1% of road cells). Too few for a rate:
  divided by traffic, FARS agreed with the CCRS rate only 0.1-0.25 (rank correlation) in California, against 0.56-0.60
  for plain counts.
- Fines: 40 x log2($ a resident / 50) inside a disc as large as the town's land area plus half a mile ($100 a year
  scores 40, $200 80); counties 0.6 of that. The top: Linndale OH, McCook IL, Mounds IL, Newburgh Heights OH,
  Sycamore GA, Lenox GA, Valley Brook OK. The Census does not split parking from traffic fines. Two rules keep
  parking out: a government whose parking meters and garages take in at least a quarter of its fines is left out
  (918 of them: Beverly Hills 5x its fines, Santa Monica 3x, Del Mar, beach towns from Rehoboth to Ocean City;
  Morrison CO at 0.16x and Bal Harbour FL at 0.12x stay), and the score fades with population, whole up to 10,000
  residents and gone at 100,000 (Chicago fines its own residents, mostly for parking; its meters are leased out, so
  the first rule misses it). Most California cities collect little anyway: the courts keep traffic fines.

The sum is then stretched by driving: over all vehicle-km, 70% of driving scores under 34, 20% 34-66 and the
riskiest 10% 67-100, separately for California and the rest. Times 0.9 that is LOW / MEDIUM / HIGH for 70 / 20 / 10%
of driving. Without the stretch a third of all driving came out HIGH: city roads all beat the busiest 1% of cells.
HIGH driving is mostly city freeways (New York, Chicago, Houston, Dallas, Phoenix, Los Angeles) and fine-heavy towns.

Last, **enforcement corridors** put a floor under the score within about 300 m of the road. Each line of
`tools/corridors.txt` is a state, an HPMS route id, a stretch in HPMS measures (California odometer miles from the
route's start, Oregon ODOT mileposts, which HPMS keeps under the ODOT highway number: 161 is OR 211), a floor and a
source. Only corridors with extra enforcement go in; CalSTA's 2025 State Priority Safety Corridors (SR-91, Avalon
Blvd, Varner Road) are engineering projects and stay out.

| Corridor | Stretch | Floor | Why |
|---|---|---|---|
| Hwy 17 | Hwy 1 to Hwy 9 (Los Gatos), measure 0-19.6 | 70 | Safe on 17: a safety corridor since about 2005, CHP enforcement paid by the Santa Cruz and Bay Area SAFEs; 6,567 citations in 2025 (CHP Santa Cruz 2,086 + 930 overtime, San Jose 3,281 + 270), about 250 a mile |
| PCH in Malibu | Tuna Canyon Rd to Leo Carrillo, 67.3-87.8 | 60 | Go Safely PCH (2024): increased speed enforcement on the 21 miles |
| OR 211 | Molalla to S Moon Ridge, MP 14-22 | 50 | ODOT safety corridor (2021) |
| OR 22W | Buell to Dallas, MP 5-15 | 50 | ODOT safety corridor (2020) |
| OR 140 | Lake of the Woods, MP 29-47 | 50 | ODOT safety corridor (2005) |

Not in: Marion County's McKay-Yergen-Ehlen Rds (county roads HPMS does not name). Washington: no current list of
corridors with enforcement found. The run of 2026-12-11, at points snapped onto the road (`SPOTS` in the script):
Hwy 17 summit 70 and Laurel Curve 70 (both the corridor's floor), Hwy 1 at Soquel 46,
I-880 in Oakland 42, I-405 at Sepulveda 50, Big Sur 0, I-5 at the Grapevine 19 and Coalinga 7, PCH in Malibu 60,
Beverly Hills 26; I-75 at Lenox GA 100, Valley Brook OK 100, I-95 at Darien GA 82, I-80 in Wyoming 20, Chicago's
Loop 88, I-5 in Seattle 76 and Portland 71, OR 140 at Lake of the Woods 50.

The map is whole-degree tiles, `build/risk/<lat>_<lon>.rsk` named by the south-west corner: 360 x 360 cells of 1/360
degree, row 0 at the south, one byte each, run-length coded after "RSK1" as pairs (run 1-255, score). 973 tiles,
28 MB; a run takes about 80 s once the downloads and `build/hpms/exposure.npz` (traffic per cell, 10 million cells)
are there, `--check` prints the places above only. `make_stick.sh` copies the tiles to `risk/` on the stick. Once a
second while the GPS is fresh, `gauge` reads the 3 x 3 tiles around the car that it does not hold yet
(`risk map: tile 37_-122 read in N ms`); `screens.c` keeps 12, about 1.5 MB, and looks a score up by row and column.
The raw downloads stay in `build/ccrs/speed-<year>.json` (position, county, time, weekday, cited, cause, road,
freeway, injured, killed) and `build/fars/speed-<year>.json` (position, state, hour, weekday, road class), for other
cuts later, such as by time of day.

Speed crashes are not tickets: they show where people speed and crash, which is where police have reason to patrol
(Hwy 17 has its own CHP enforcement program, yet its speed-crash rate per vehicle-km is about the state's: hence the
corridor list). Ticket locations are not public in California: the
state's stop data (RIPA) gives only the closest city. Highway Radar's road risk comes from crowdsourced police
reports, which its documentation says are read from Waze by pointing it at waze.com, against Waze's terms.

### Places (seen here before)

The car's GPS (NMEA `$GPRMC` from the head unit, once a second) reaches `gauge` through `mitm` (`G` messages).
When an alert starts, `screens.c` looks for a place within 200 m with the same band and a frequency within
12 MHz; it adds one or counts the visit (at most once per 10 minutes). Up to 400 places; when full, the least seen
unlocked one goes. They are kept with the fuel totals in `trips.txt` on the stick as
`spot <lat> <lon> <band> <GHz> <times> <locked> <highest risk>`. These are real positions: keep `trips.txt` out of the repo.
DETECTOR SETTINGS > LOCKOUTS > FORGET OUR PLACES (press twice) empties the list.

### Lockouts (mute memory)

Tilt down on RADAR during an alert, or press the wheel's hang-up button twice during an alert, locks it out.
`mitm` knows an alert shows because `gauge` tells it (`A` / `a`); two presses within 0.6 s then send `L`. Two
things happen:
- The DS1 is asked to remember it: `ds1test` writes `BTreqMMEM` ("mute memory"; the DS1's lockouts are its own
  GPS database, settings 45, 46 and 69). Nexus never sends it, so the form is a guess; the log shows
  `RESULT: BTreqMMEM answered "..."` or `got no answer in 2 s`. If the DS1 refuses it, the next step is to try forms
  like `BTreqMMEM:1`.
- We mark the place locked in our own list, so RISK drops by 50 there whatever the DS1 does.
Both presses also mute it.

### Detector settings

The DS1 sends its settings as one byte each (81 on firmware 1.21); byte n is setting n, and `BTreqSETC:n=v` writes
it (from Nexus 1.57). The DETECTOR SETTINGS page shows these and writes one at a time: `gauge` puts `set <n> <v>`
in `/tmp/ds1.state.cmd` and sends `ds1test` SIGUSR2; `ds1test` writes it and reads the settings back 0.5 s later.
A value waiting for the read-back shows white, with "Sending to the DS1" under the sentence. On/off rows switch with
a press; number rows are picked with a press, turned, and written with a second press (Back cancels). Forget our
places also shows how many of our places there are and how many are locked.

| n | Setting | Ours (2026-12-11) |
|---|---|---|
| 0 | mode: 0 auto/city, 1 custom | 1 |
| 3 / 79 / 72 | low speed mute below (units as the DS1's), Ka, MRCD | 40 / 0 / 40 |
| 4 | overspeed warning above (0 off) | 0 |
| 5-9 | laser, Ka, MRCD, K, X on | 1 1 0 0 0 (K was off until switched on on the DS1 mid-drive) |
| 10, 11 | POP Ka, POP K | 0 0 |
| 12-14 | Ka, K, X sensitivity (range unknown, not on the page) | 5 0 1 |
| 15, 16 | Ka, K width: 0 wide, 1 narrow, 2 segments | 2 1 |
| 17-25 | Ka segments 1-9 | |
| 26, 27, 28 | Ka filter, K filter, TSR filter | 0 1 1 |
| 29-37 | brightness, colours, idle and sub display | |
| 38-42 | laser, Ka, MRCD, K, X tone (0-9) | |
| 43, 44 | GPS, GPS announcements | 1 1 |
| 45, 46 | auto lockout, lockout limit (x 50) | 1 0 |
| 47 | write 1: set home | |
| 48, 49, 50 | red light, speed, red light + speed cameras | 1 1 1 |
| 51 | camera alert distance | 0 |
| 52 | red light camera auto mute | 0 |
| 53, 54 | write 1: delete user marks, delete lockouts | |
| 55 | region | 0 |
| 56-59 | GMT offset, DST, 24 h, standard units | 4 0 0 0 |
| 60 | power off (x 15 min) | 1 |
| 61, 62, 63 | auto mute, after (+1), auto mute volume (x 10%) | 1 2 1 |
| 65 | volume 0-9 | 3 |
| 67, 68 | K notch, K notch display | 3 0 |
| 69 | lockout bands: 0 K and X, 1 all | 0 |
| 70-80 | Ka voice, signal priority, MRCD low speed mute, bogey tone, Gatso, advanced lockout, auto speed, red speed chime, auto learn lockout, Ka low speed mute, auto all bands | |

The settings characteristic notifies changes, so a setting changed on the DS1's own buttons shows on the page
and in the log (`setting n: a -> b (changed on the DS1)`). car77 read K off at connect because it was switched on
on the DS1 during the drive, before this was followed.

### Muting

A press on RADAR, or the steering wheel's hang-up button on any screen (also while CarPlay shows), mutes the
alerts showing. `mitm` sends `gauge` an `H` for every hang-up press (code 301); the press still goes to the phone,
so during a call it also hangs up. `gauge` sends `ds1test` SIGUSR1, only while an alert shows. Switching screens
is a hold only (0.7 s) since 2026-12-11; two presses never switch.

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
