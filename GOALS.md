# Goals

Where this is going, roughly in order. Results and dead ends live in `docs/history.md`.

## Done

- [x] Root shell and SSH from a USB stick, nothing written to the dongle's flash
- [x] Full flash backup; vendor programs unpacked
- [x] Hub-to-head-unit protocol decoded; desk stand-in head unit that records real CarPlay video
- [x] Our own video on the Mazda's screen mid-session, decoded correctly, CarPlay handed back cleanly (2026-12-06)
- [x] USB hub works on the dongle (stick + other devices at once)
- [x] Dongle talks to the Tactrix OpenPort 2.0 with no kernel driver (version, voltage, CAN channel open)
- [x] Measured on-dongle H.264 encoding: about 16 frames/s idle, about 13 with phone video flowing

## Next: first car trip

- [x] OBD from the dongle in the car: about 10 readings a second alongside a 10 frames/s picture; wide pressure (PID 87) available
- [x] Capture the commander knob, Back/Home and steering-wheel buttons as they pass through the injector (codes in `docs/protocol.md`)
- [x] Capture full GPS / heading / vehicle-speed messages from the car
- [x] Check the hub + stick + Tactrix run happily off the car's USB port

## Bug to fix: navigation quits

Starting navigation in any app (Apple Maps, Google Maps, Waze) ends by itself about two seconds later
on this dongle, only when the car is stopped. A different dongle in the same car showed a reroute at that
moment instead. Fixing it would make this dongle usable full time.

- [x] Capture a navigation start with the logging on when it happens (2026-12-07, five times in 30 seconds)
- [x] Find which side ends it: the car. About 3 s after the phone takes over turn-by-turn, the Mazda sends a mode change claiming turn-by-turn for itself and the phone gives way (`docs/protocol.md`)
- [ ] Confirm the fix in the car: `mitm -N` (on by default in `desk.sh car`) holds that one message back
- [ ] Find out why the Mazda claims it (a stale destination in the built-in navigation?)

## Then: a live boost gauge

- [x] Live picture: drawn and encoded on the dongle, slice headers laid out for the phone's SPS (patched x264)
- [x] Feed the injector from a live source instead of a file (`mitm -L`)
- [x] Toggle between CarPlay and our screen: hold the hang-up button 0.7 s, or press it twice
- [x] Boost gauge working in the car (2026-12-07), `docs/gauge.md`
- [x] Oil, transmission and IAT2 readings verified against the ScanGauge (requests in `docs/gauge.md`)
- [x] Commander inputs go to our screen, not CarPlay, while it shows (car test pending)
- [x] Desktop simulator for screens (`sim/`, `docs/simulator.md`)
- [ ] Oil pressure: find the request (the ScanGauge III has it but hides it)
- [ ] More gauges: whatever the engine computer offers, plus Mazda-specific values via [havne](https://github.com/erickramer42/havne) signal definitions
- [ ] Use the car's own GPS, heading and speed on our screens

## Next: more apps

- [x] OBD on its own thread; screens say what to read (`screen_wants`), raw mode 01 answers in `Car.pid[]` (2026-12-07)
- [x] DATA: every value the engine computer offers, decoded (simulator; car test pending)
- [x] CODES: read stored / pending / permanent trouble codes, clear with a confirm (simulator; car test pending)
- [x] FUEL: instant mpg, TRIP (this drive) / LAST / TANK totals, range, a bar per minute; read while CarPlay shows, totals in `trips.txt` on the stick (2026-12-08, simulator; car test pending)
- [ ] FUEL: check that a fill-up resets TANK (fuel level up 10 points while stopped)
- [x] FUEL: compare trip mpg with the car's own figure: 25.1 against 22.8, gallons now times 1.10 (`FUEL_CAL`, 2026-12-08)
- [ ] FUEL: check the corrected trip mpg against the car over a few more drives
- [x] FUEL: fewer numbers: LAST column, engine time, average mph and idle gallons dropped (2026-12-08)
- [x] FUEL: WHERE IT GOES page (turn the knob): this drive's fuel by cruising, boost, idling and drivetrain losses, mpg by speed, what the car does now lit up, and the engine's efficiency now on a map of rpm and torque that fills in over drives, with where each gear would put the engine (2026-12-14; replaced the tips)
- [ ] FUEL: check the `engine:` log lines: is `01 62` net of friction (standing in P, is it near `01 8E`?)
- [ ] FUEL: check on the car that 7E0 `22 099B` reads the A/C (gauge log: first answer), and the 36 psi door sticker
- [x] POWER: DRIVETRAIN (torque, gear, converter lock-up and slip, rear coupling, four wheel speeds, front/rear split) and POWERTRAIN (air path temperatures and pressures, radiator fan) pages (2026-12-08, simulator; car test pending, requests from OBDb)
- [x] POWER: wheel speeds at 760 `22 2B06`-`2B09` work (logs/car54-55); shown as rolling tread, not numbers (2026-12-09)
- [x] POWER: lock-up flag 7E1 `22 1E24` (1 locked) drives LOCKED (logs/car57, right in the car)
- [x] BOOST: SHIFT POINTS page (third page; first built on POWER, moved the same day): full-throttle hp per gear against mph, learned over drives, shift rpm where the next gear makes as much power, peak boost per gear to show a low-gear boost cut (2026-12-14, simulator; car test pending)
- [x] POWER: rear coupling 7E0 `22 070C`, compressor outlet `0520`, pre-throttle pressure `0496` (logs/car57)
- [ ] POWER: check the new readings on a drive: coupling % on launches, FROM THE TURBO after boost
- [x] POWER: rear diff temperature: nothing answered (761 silent, 7E0 `070D` refused); CAR shows trans fluid instead (2026-12-09)
- [ ] Outside air: which of 726 / 7E0 / 733 `22 DD05` answers (gauge log `first answer, outside air temp`), and does it match the cluster
- [x] POWER: the transmission lets go at a standstill in D: turbine rises to ~710 of 750 rpm within 2-4 s, torque and fuel drop (logs/car55, 2026-12-09)
- [ ] POWER: measure the rear share instead of guessing it (coupling duty x 0.5)
- [x] TIMER: 0-30, 0-60, 60 ft, 1/8 and 1/4 mile from `01 0D` at up to 20/s, every reading kept (2026-12-09, simulator and desk test; car test pending)
- [ ] TIMER: check the reading rate in the car (developer mode shows OBD/s), and whether the car's `PASCD` speed samples beat OBD
- [ ] LAPS: GPS lap timer. `mitm` passes the car's NMEA (1/s) to `gauge`; interpolate line crossings. Tracks from TrackAddict QR codes: the text is `TRACKADDICT:` + base32 (`+` as padding) of `TTE1`, a byte (1 = segment, probably), name length, name, then 21-byte points (lat f64, lon f64, heading f32 with -1 = none, a byte, 1 so far). A circuit's QR would confirm the rest
- [x] CAR: tires (726 `22 D922`-`D929`), fuel trim (oil life refused, replaced 2026-12-14), oil temp, coolant, battery volts and charge, fuel and range, mileage, outside, check engine light; CODES opens from it (2026-12-08, simulator; car test pending, requests from OBDb)
- [ ] CAR: find the oil level request (ENG_OIL_LVL, mm, dipstick 55-78; shop manual SM2565849 reads it engine off with M-MDS, no bytes given). Not in OBDb. A full scan of 7E0 takes 10-15 minutes; shelved. PROBE (the 137 unnamed identifiers a CX-5 answered) ran one pass in car55 (83 answers) and was removed 2026-12-10 without a before-and-after oil change
- [ ] Oil pressure likely `22 0415` on 7E0 (s16 kPa). Not tried on this car yet
- [x] TESTS > SCAN: which modules answer on this car. Tester Present to every 11-bit address 700-7FF over raw CAN, ~20 s (2026-12-10, simulator; car test pending)
- [x] Run SCAN: car73 (2026-12-11) ran it while driving. The raw CAN channel opened next to the gateway; 28 modules answered Tester Present (706 707 720 721 726 730 733-737 740 741 750 754 760 764 784 7B2 7B7 7C1 7C2 7C4 7C5 7C7 7E0 7E1 7F1, each at its address + 8), and no other frames came. 7DF (every engine-related module answers it at once) is skipped from now on. Which of them is the head unit (CMU) is the next item
- [x] SCAN asks each module found who it is: `22 F113`, `F111`, `F188`, `F197` over raw CAN with our own ISO 15765 framing; the cell shows a name guessed from the part number's group (2026-12-11, simulator; car test pending)
- [x] `module id:` lines (car78, 2026-12-11): F113/F111/F188 answer on 27 modules, F197 nowhere. F113 carries the group, F188 is mostly `xxxx-66Sxx` (software). The head unit is 784 (software `7000C0A-NA06_12016`, Mazda's head unit update format); cluster 720, head-up display probably 7B2
- [x] `module probe:` lines (car81, 2026-12-12): 720, 7B2 and 784 hold only identity in F1xx/DDxx; none knows service 24
- [ ] Head unit map: run SCAN parked once (sessions, services incl. 23/35 memory read and 34/36/37, seed levels), let the driving sweep reach DONE on SCAN, then read the `head unit:` lines: which routines answer 24 to `31 03`, which values answer or say 33 (locked) in session 03. The aim is the backup/restore that MDARS unlocks, and a memory dump if 23 or 35 opens
- [ ] Identifier sweeps of the modules SCAN finds, starting with the head unit: the commander knob's touch sensor (shown in Mazda's developer menu, unused by CarPlay) may be a readable value. Sweep with and without a finger on the knob and compare
- [x] Song banner: title and artist at the top right of our screens for 3 s when the phone's song changes; SETTINGS > BETA > SONG POP-UP, off by default (2026-12-14, simulator)
- [x] Song banner: car test; out of BETA into DISPLAY (FRAME RATE moved to SYSTEM), on by default, shown 4 s (2026-12-15)

## Later

- [ ] Turn-by-turn on our screens (next turn, distance, lanes), as other cars show CarPlay's in the HUD or cluster.
  The phone sends iAP2 route guidance (0x5200-0x5204) only to an accessory that asks for it when it identifies itself.
  The Mazda does not ask, so the dongle switches its route guidance engine off (`docs/protocol.md`). Ideas: find where
  `fakeiOSDevice` / `ARMiPhoneIAP2` build the identification sent to the phone (a config file, or the
  `/var/run/adb-driver` link) and add the route guidance messages, then see what reaches `mitm` and whether the car
  chokes on messages it did not ask for (`mitm` would hold them back). Check Apple Maps first, then whether Google
  Maps sends it at all
- [ ] Purpose-built encoder that only touches the blocks that changed (x264 spends ~54 ms a frame even on a still picture)
- [ ] Screen mirroring / AirPlay onto the Mazda screen: receiver runs on the dongle and is wired to the car path; first car test pending (`docs/airplay.md`)
- [ ] Mirroring: check CarPlay audio keeps playing, shorten the switch, pick the size from our own screen
- [ ] Run without a phone connected at all (needs the link-program side of the hub protocol)
- [ ] Audio: ours instead of, or mixed with, the phone's
- [ ] Find out why killing `fakeiOSDevice` in the car reboots the dongle
- [ ] Persistent install without the stick, only if the stick ever becomes the limit (this means writing flash; so far we never have)

## Radar detector (`docs/radar.md`)

- [x] Dongle Bluetooth can do LE: kernel BlueZ on 3.14, controller 4.2 (2026-12-10)
- [x] DS1 protocol from the Radenso Nexus app: alerts and camera data are text lines on two characteristics
- [x] `ds1test` finds and connects to the DS1 and reads its firmware from the dongle (2026-12-10)
- [x] Pair (DS1 in pairing mode, kernel "Just Works") and reconnect later with the saved key, no pairing mode (2026-12-10)
- [x] TESTS > RADAR: log the DS1 on drives (logs/car77, 2026-12-11: 190 alert lines, K and Ka); replaced by RADAR
- [x] Alerts arrive: bands `K`, `KA`; GHz with four decimals; strength 1-3 so far; id always 00, no direction (logs/car77)
- [x] Etc line: firmware 1.21 groups fields with `&`; heading, speed (mph?), altitude (feet?) and GPS lock decoded (logs/car77)
- [x] CarPlay stays connected while the dongle holds the DS1 link (2026-12-10, desk, 60 s)
- [ ] Does the DS1 still take the phone app while the dongle is connected
- [x] RADAR app on Home: alert, band note, strength, camera ahead, GPS, alerts this drive; `radar = on` in SETTINGS (2026-12-11, simulator; car test pending)
- [ ] Mute from the wheel's hang-up button: which works, `BTreqMUTE` or the volume fallback (`RESULT:` lines in carN.ds1.log)
- [ ] `radar_show`: switches to RADAR for a Ka or laser alert and back (needs a real Ka/laser alert, or the DS1's demo mode)
- [ ] Learn the laser band name, the camera distance unit and what the etc line's last field counts
- [x] RISK score on RADAR: band, police Ka frequencies, strength, instant-on, moving with us, seen here, locked (2026-12-11, simulator)
- [x] Places: alerts noted with the car's GPS (mitm passes `$GPRMC`), kept in `trips.txt`; SEEN HERE lowers RISK (2026-12-11, simulator)
- [x] Lock out: tilt down, or hang-up twice during an alert; asks the DS1 (`BTreqMMEM`) and marks our place (2026-12-11, simulator)
- [x] DETECTOR SETTINGS page on RADAR: the DS1's settings, read and written one at a time (2026-12-11, simulator)
- [ ] Car test: does `BTreqMMEM` answer ACK, and does the DS1 then stay quiet there? Does a setting written from the page stick?
- [ ] Tune the RISK weights against drive logs (and the strength range, so far 1-3)
- [x] AREA RISK between alerts, from our places with HIGH alerts within a mile; alerts in the last 15 min (2026-12-11, simulator)
- [x] Area risk map for the whole US: CCRS + HPMS traffic in California, FARS speeding fatal crashes elsewhere, fines per resident from the Census, `tools/risk_map.py` -> whole-degree tiles on the stick (2026-12-11, simulator)
- [ ] Car test: is AREA RISK HIGH where it should be (Laurel Curve, Hwy 1 at Soquel)? Do the tiles load without a hitch (`risk map: tile` in the log)?
- [ ] Oregon's and Washington's own crash records in place of FARS (we drive CA, OR, WA most), scored like California
- [ ] Washington enforcement corridors for `tools/corridors.txt`: none found yet
- [ ] Time of day / weekday in AREA RISK, from the crash times already downloaded
- Later: a speed camera database of our own, and a map app with alerts and cameras on it

## Goofy

- [x] Doom on the dash (`docs/doom.md`): doomgeneric in its own process, 320x200 shown at 640x400. Knob turns, press fires, tilt up/down sets the walking speed. Runs in the car at 8-9.5 frames/s (2026-12-08)
- [x] Steering wheel turns in DOOM: `730 22 3302` (`docs/doom.md`)
- [x] Brake fires (2026-12-08): learned from the first press; `760 22 2B0D` and `2B00` answer, `7E0 22 280A` is refused
- [ ] Reverse with our screen up rebooted the dongle; `mitm` now hands the screen back when the car borrows it. Confirm in the car

## Not goals

- Modifying the car's own software. Everything here stays inside the dongle.
- Anything that needs attention on the screen while driving.
