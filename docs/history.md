# What was tried, in order

Kept because the dead ends save time.

1. **`U2W.sh` on the stick**: never ran. That hook exists only in ludwig-v's custom firmware.
2. **`U2W_Update.img`**: ignored. This unit wants `U2W_AUTOKIT_Update.img`.
3. **Image with only `tmp/once.sh`, exiting 1**: works. Root code execution, nothing installed.
   Used first to dump the flash to the stick, then for telnet, then SSH (dropbear from the stick,
   root's home redirected to RAM with a bind-mounted copy of `/etc/passwd`).
4. **CarPlay would not connect after using the stick**: the aborted update leaves
   `/tmp/update_status`. Fixed by deleting it shortly afterwards.
5. **Stand-in head unit got no video**: tried CarPlayControl 500 (only requestUI) and a 24-byte
   type-0x10 message (ignored). Ghidra on `fakeiOSDevice` / `AppleCarPlay` gave the 44-byte
   AirPlayModeChanges message. Alternating unborrow and untake undid it; one unborrow per session
   is right.
6. **Duplicate launchers**: every head-unit reconnect makes the hub start another launcher loop.
   `desk.sh tidy`.
7. **Injection at the desk**: worked first time once the above was sorted.
8. **Car attempt 1 (2026-12-04)**: reboot loop every ~25 s. `desk.sh car` restarted
   `fakeiOSDevice`, which reboots the dongle when a car is attached, and the stick re-ran it on
   every boot. Replaced by the power-up watcher that restarts nothing, plus a retry limit.
9. **Car attempt 2 (2026-12-04)**: pass-through got in cleanly, but the phone would not link.
   With the stick in at power-up the launcher starts during the fake update, quits, and is never
   restarted (item 4 was not enough: at the desk the stand-in's reconnects had been restarting it).
   `once.sh` now returns immediately and restarts the launcher.
10. **Car attempt 3 (2026-12-06)**: everything ran; the Mazda showed our frames as a garbled band.
    Parameter-set mismatch, see `video-injection.md`. Clip and injector fixed, untested in the car.

11. **Car attempt 4 (2026-12-06)**: worked. The re-headed clip showed correctly for 20 s and CarPlay came back.
12. **Encoder benchmark (desk)**: x264 `ultrafast` at 1280x480 on the dongle: 16 frames/s for a gauge screen with
    no phone video, 13 with heavy phone video, 4 for full-screen motion. A still picture costs 54 ms, so the cost is
    per frame, not per change. Drawing is 1 ms.
13. **Pause test (desk)**: sending a screen "borrow" did not stop the phone's video in the test (which also asked
    for key frames twice a second, so it is not conclusive). Since video only costs ~3 frames/s, not pursued.
14. **Hub + Tactrix (desk)**: a USB 2 hub works. The OpenPort 2.0 (0403:cc4d) is a CDC-ACM device with no driver
    on this kernel; `tools/optest.c` drives it through usbfs. Version, pin voltage, CAN open and filter all answered.

15. **Gauge in the car (2026-12-07)**: works, about 10 frames/s with 10 OBD readings/s. First attempts got no
    answer because ISO 15765 replies come from the Tactrix as packet type 0x40 and were being discarded.
    Boost needed the wide value (PID 87): the standard one clips at 22 psi.
16. **Navigation bug found**: logged five times in 30 s. The car claims turn-by-turn ~3 s after the phone takes
    it (`docs/protocol.md`). `mitm -N` holds the claim back; untested in the car.
17. **Screens split from the platform**: `tools/screens.c` holds what is drawn and runs both on the dongle and in
    a browser simulator (`sim/`). Commander inputs are held back from CarPlay while our screen shows.
18. **DOOM in the car (2026-12-08)**: runs at 8-9.5 frames/s, x264 72-108 ms a frame. Neither steering request
    known for the Mazda 3 answered (`7B3 22 1004` silent) and the brake pressure was refused (`7E0 22 280A`, code 31).
    A scan for the steering angle while turning the wheel would take 15 minutes a module: dropped for requests from
    OBDb's MX-30 / CX-90 / CX-30 files. Shifting into reverse with DOOM up rebooted the dongle: the car borrows the
    screen for the camera while `mitm` kept sending our frames.
19. **DOOM, second run (2026-12-08)**: the brake fires (requests from OBDb's sibling Mazdas; `760 22 2B0D` answers).
    `760 22 3302`, the siblings' steering angle, is a constant 780.0 here. Next: WHEEL FINDER (three readings).
20. **Steering found (2026-12-08)**: WHEEL FINDER's three readings (logs/car46) showed `730 22 3302` moving
    `1ED7` straight, `2221` half left, `1AF4` half right. It is now fixed in the code; WHEEL FINDER and OIL SCAN
    (a 10-15 minute scan for the oil level, never run) were removed.
    The first steering setting (linear, 1100 a tic at 90 degrees) spun far too fast for a few degrees of wheel; it is
    now a curve with a 6 degree dead zone. TESTS > AIRPLAY (the mirroring experiment) was removed now that MIRROR
    works, and DATA moved into TESTS.
21. **Settings (2026-12-08)**: the empty `*_off.txt` switch files became `settings.txt` on the stick, plus a SETTINGS
    app that switches SSH, AirPlay, fuel-while-CarPlay and the navigation fix. SSH and AirPlay follow at once
    (`desk.sh apply`), the rest at the next start. Not yet tried in the car.
22. **CX-5 sweep applied to CAR (2026-12-08)**: a sweep of every identifier a CX-5 2.5T answered moved the battery
    requests to the body module (726, plus voltage and current), added oil pressure (`7E0 22 0415`) and the rear diff
    temperature (`761 22 1943`), and showed that the tire (`726 D922`-`D929`) and oil life (`7E0 054B`) requests
    probably will not answer. TESTS > PROBE asks its 137 unnamed engine and cluster identifiers in one pass, to find
    oil level and life without a 15-minute scan. Simulator only so far.
23. **POWER, first drive (2026-12-09, logs/car52)**: gear, turbine speed, lock-up, torque and line pressure answer at
    7E1. The rear coupling (761 `22 1E7A`) and wheel speeds (7B0 `21 03`) got no answer at all: no module at either
    address on this car. Wheel speeds moved to the ABS module 760 `22 2B06`-`2B09` (OBDb's CX-30, which WHEEL FINDER
    had already seen answer); the coupling now tries 761, 7E1 and 7E0 in turn. The converter read as slipping up to
    200 rpm while accelerating locked: turbine speed was read once a second against rpm five times a second. Both are
    now read five times a second, lined up in time, with a 75 rpm threshold for LOCKED. The coupling and rear diff
    requests became searches over several modules (OBDb's general Mazda list has the AWD clutch at the engine
    computer, 7E0 `22 1E63`); what answers is kept on the stick.
24. **Home button hold (2026-12-09, logs/car54)**: holding the car's Home button to go to the Mazda screens sends a
    screen take (`{1, 500, 500, 100, ...}`). `mitm` stopped our picture, as it should, but then waited for an untake
    that never comes: going back to CarPlay shows only as a 0x08 value 3 from the car and the hub's mode state
    turning from 2 (car owns the screen) to 1. Every later toggle was "ignored: the car has the screen" until the
    dongle was replugged. `gauge` was alive the whole time. `mitm` now also treats that mode state change as the
    screen coming back.
25. **MIRROR did nothing (2026-12-09, logs/car54, car55)**: both halves ran stale programs. `prebuilt/mitm` dated
    from before the MIRROR screen, read its "stop CarPlay" request as a broken connection and dropped `gauge`, so
    CarPlay was never stopped. `prebuilt/airmirror` (2026-12-07) did not know `-p` or `-e`, printed its usage and
    exited, so the phone had no "Mazda Mirror" to pick. `build/` had neither program, so `make_stick.sh` took the
    stale copies. Both rebuilt. `airmirror` now connects to `mitm` at start-up; `mitm` stops CarPlay only while a
    receiver is connected and otherwise tells the MIRROR screen, which says so in red. `desk.sh` logs it when
    `airmirror` exits within 5 s.
26. **POWER, second and third drive (2026-12-09, logs/car54, car55)**: wheel speeds work. Every coupling and rear diff
    request failed (761 silent; 7E0 `1E63`, `1E7A`, `070D`, 7E1 `1E7A` refused), as did 7E0 `1723`, `033E`, `0461`
    and `03CA`. A Mazda bulletin puts the AWD control inside the engine computer on the Mazda 3 and CX-30. The gauge
    now hunts: about 560 identifiers once per start, then logs the ones that answer while driving. The `22 F446`
    the survey called "boosted air temp" is mode 01 PID 46 (outside air) asked through mode 22. The transmission lets
    go at a standstill in D: turbine speed rises to within 40 rpm of the engine within 2-4 s of stopping.
27. **The hunt settles POWER (2026-12-09, logs/car57)**: AirPlay mirroring works in the car. The hunt's 15 minutes of
    driving gave the rear coupling (7E0 `070C`: 4 at idle, ~50 cruising, up to 1480 on hard pulls), the compressor
    outlet temperature (`0520`, A - 40 C, rises after boost and cools over 10-20 s) and the pre-throttle pressure
    (`0496`, A kPa, 201 with 169 in the manifold). `033F`, guessed for that pressure, is the barometer. The lock-up
    flag 7E1 `1E24` is 1 whenever rpm and turbine agree, and looked right in the car, so it now decides LOCKED. The
    hunt is removed, the MANIFOLD line (the same as boost) dropped, and the wheels roll instead of showing mph.
28. **False fill-up (2026-12-10, logs/car67)**: TANK reset itself 1.1 miles into a drive, with no press: a stop at a
    light on a slope read as a 10-point rise. TANK then showed 40 mpg on a downhill few miles, and with TANK under 20
    miles the range fell back to 26 mpg: 168 miles at half a tank. A fill-up now needs the engine off and a quarter tank (was 10 points), and the range
    uses the last 200 miles (RECENT) across fill-ups.
29. **Stick corrupted again (2026-12-10, car69)**: switched off with the stick in, no EJECT on it yet. `once.sh` was
    appending the dongle's log to the stick and syncing every 2 s, and logsync copied every 3 s, so the power often
    went mid-write. Now the stick is read-only except for about a second once a minute (desk.sh logsync), the fuel
    totals live in RAM between copies, and EJECT (Back held 5 s) writes what is waiting, then holds it read-only.
    car69's car and gauge logs never reached the stick.
30. **PROBE removed (2026-12-10)**: PROBE asked the 137 identifiers a CX-5 answered that nobody had named, to find
    oil level and life. One pass ran (logs/car55, 83 answers); the before-and-after oil change that would single out
    the level never happened.
31. **Several values per request (2026-12-10, logs/car69)**: a one-off test (TESTS > MODE 22, removed the same day)
    asked sets of 2-6 mode 22 values in one request. 7E0 and 7E1 answer all of them in order; 760 refuses. Answers of
    up to two CAN frames save time, longer ones do not (numbers in docs/gauge.md). Eric (Havne) pointed out that
    MazdaEdit's once-a-second rate is that tool's limit, not the car's. `gauge` now bundles values per module up to a
    13-byte answer, mode 01 and mode 22 alike; the log read 15-18 OBD requests a second before.
32. **Encoder 35-45% faster (2026-12-10)**: x264 analysed all 2400 macroblocks of every frame though a few numbers
    changed. Now the screen code marks the blocks it draws, the unchanged ones are flagged to x264 (its built-in
    mb_info; no patch), and x264 runs at a constant quantizer instead of CRF. Measured on the dongle at the desk:
    BOOST 61 -> 40 ms a frame, HOME 58 -> 31. A hand-written encoder (raw blocks in a P frame) was considered and
    dropped: full redraws would be too big, and mixing it with x264 would drift.
33. **20 frames a second (2026-12-10)**: with the faster encoder every screen holds 20 at the desk with music
    playing through the stand-in head unit, and the audio never ran late, even with the gauge flat out. Default
    raised from 10 to 20. `hu` now logs audio gaps; `gauge -pace` loads the CPU like the car without one.
34. **RADAR app (2026-12-11, logs/car77)**: the first logged drive with the DS1 gave 190 alert lines (two K door
    openers or car sensors at 24.123 and 24.137 GHz, one Ka at 33.749) and decoded firmware 1.21's etc line. TESTS >
    RADAR LOG became RADAR on Home, switched on by `radar` in SETTINGS; the wheel's hang-up button mutes.
35. **RADAR risk, places, lockouts and detector settings (2026-12-11)**: one RISK score from band, strength,
    instant-on, a source moving with us and places seen before (from the car's GPS, now passed on by `mitm`); hang-up
    twice during an alert locks it out; a second RADAR page reads and writes the DS1's own settings.
36. **AREA RISK from crash data (2026-12-11)**: between alerts RADAR scores the road itself, from CHP's public crash
    records (every California crash blamed on speed since 2019, smoothed on a 300 m grid) plus our own high-risk places.
37. **Area risk map for the whole US (2026-12-11)**: `tools/risk_map.py` replaced `crash_heat.py` and risk.txt. California
    adds FHWA traffic counts (HPMS) to CHP's crashes; elsewhere NHTSA's fatal crashes with a speeding driver (FARS);
    everywhere, towns and counties that collect a lot of fines per resident (Census of Governments). Whole-degree
    tiles on the stick, the 3 x 3 around the car in RAM.
38. **Parking fines out, enforcement corridors in (2026-12-11)**: towns whose parking charges reach a quarter of
    their fines, and big cities, no longer score on fines; `tools/corridors.txt` (Hwy 17, PCH in Malibu, Oregon's
    three active safety corridors) puts a floor under the map where police are known to be.
39. **No hour limit in car mode (2026-12-12, logs/car80)**: the dongle rebooted mid-drive. It had stayed powered
    for 58 minutes with the car off and parked, and `desk.sh car` ran `mitm` for 3600 s: when that ran out, the hub
    lost its socket and the dongle rebooted at 11:01, two minutes into the drive. Car mode now runs until power-off.
40. **Identity sweep done, head unit map next (2026-12-12, logs/car81)**: `F100-F1FF` and `DD00-DDFF` of the cluster,
    HUD and head unit held only part numbers, serials and versions, and none knows service 24. The 720 and 7B2
    probes were removed. SCAN now maps the head unit's sessions, services and seed levels parked (~10 s); its routines
    and values are swept in the background while driving, resumed from trips.txt, since 50 minutes parked was too long.
41. **FUEL tips out, a fuel pie in (2026-12-14)**: the owner did not find the tips useful. FUEL's second page now
    shows a live pie of where the fuel goes (wheels, engine friction, enrichment, alternator, A/C, converter slip,
    AWD), and the drive's bar gained a DRIVETRAIN share. Coasting miles, POWER's PRE-THROTTLE and CAR's OIL LIFE
    (refused by this car) went; CAR shows the fuel trim in its place.
    Later the same day the pie (then a ring with ENGINE in the middle) gave way to an engine efficiency map: the pie was
    mostly engine friction, which the driver cannot change, and leaned on estimates (alternator, A/C, road load).
42. **Song banner; no route guidance to be had (2026-12-14, car90)**: the phone's NowPlayingInfo already passed through
    `mitm` (title, artist, album in a binary plist). `mitm` now passes title and artist to `gauge`, and any of our
    screens shows them for 3 s on a song change. Turn-by-turn text would need iAP2 route guidance, which the phone
    sends only when asked; the Mazda's identification does not ask, so the dongle turns its route guidance off.
43. **No more text left behind (2026-12-14)**: text only touches luma, and many screens cleared just the new string's
    width, so a value going from 3 digits to 2 left the old last digit on screen. `screens.c` now keeps the background
    luma `rect()` drew (BGY, 600 KB) and remembers each text call's box by font, anchor and baseline; when the same spot
    is drawn again, whatever the old box had beyond the new one is put back from BGY. Screens need no change.
44. **SHIFT POINTS (2026-12-14)**: the owner asked for a 3D graph of rpm, hp and boost on POWER. Those three are tied
    (hp = torque x rpm), and what they wanted was where to shift: power falls off at the top and 1st and 2nd seem to have
    a boost cut. BOOST's third page (first put on POWER, moved there the same day) learns full-throttle hp per gear
    and rpm and gives the shift rpm where the next gear makes as much power, with each gear's peak boost. Its chart
    first showed a line per gear against mph; the same day it became an hp and torque curve against rpm, red and blue
    like MazdaEdit's virtual dyno, with the shifts marked on it. On 2026-12-15 it was renamed VIRTUAL DYNO and got a
    live cursor: a dotted line at the engine's rpm up to the curve, with dots at its hp and lb-ft at any throttle. The
    chart is kept as drawn (about 600 KB) so the cursor's strip is copied back instead of the chart being redrawn.
45. **Menus in Mazda Connect's look (2026-12-15)**: the owner wanted our menus to blend in with the car's own. After
    browser mockups (a knob carousel, a list with a preview, a quieter grid; tabs or a drill-down for settings) they
    chose a list with a preview pane and a drill-down, in black and white with red accents (the car's interior is red).
    The 4 x 2 tile grid and its coloured icons went. Home is a list in Source Sans 3 (`font_ui.h`) in front of a thin
    arc; the pane shows a live preview of the selected app. SETTINGS and RADAR's detector page drill down, each setting
    with a picture that follows its value (Mazda draws a sun for headlight sensitivity) and one sentence of at most
    two lines. A new screen dips through black; new pane content fades in. The data screens keep their own look for now.
46. **The apps in the same skin (2026-12-15)**: the owner liked the apps' layouts, so they kept them and changed only the
    look: Source Sans in place of DejaVu Bold at the same cap height, sentence case through `mz()` as text is drawn,
    corners of 4 px, the menus' header, outline icons on Drivetrain. All-white for "normal" was tried first and lost
    cues the screens need (the drivetrain's flow, tire colours), so green stayed for good states and Mazda red marks
    what is working now (drivetrain flow, boost); blue is left for cold and vacuum.
47. **No fades (2026-12-15)**: screen changes dipped through black and the list's selection cross-faded, a few frames
    each, done once in `screen_draw` with two frame copies (1.8 MB). At 20 fps on the dongle they looked slow and
    stuttery in the car, so they were taken out; everything changes at once.
48. **x264 fast path for unchanged blocks (2026-12-15)**: car logs showed 20 frames/s was never reached (16-18.5);
    a profile on the dongle put the cause in x264, which spent ~31 ms walking 2400 blocks it then skipped, not in
    our drawing (1-5 ms). `tools/x264-fastskip.patch.py` skips them past the encoder; the stream is unchanged byte
    for byte (`-fastcheck`). A first version also skipped each row's first block and changed later blocks' motion
    search, which `-fastcheck` caught at once. Still screens 33 -> 13 ms a frame, BOOST 36 -> 16.
49. **BOOST redraws only what changed (2026-12-15)**: with the encoder faster, BOOST's own work showed: it repainted
    the number, the bar, the peak strip and the tiles every frame, marking 49% of the screen for the 2% that
    changed, then compared it all back (4 ms drawing, 5 ms comparing). It now keeps what it last drew and repaints
    the parts that differ, each bar segment on its own: 5% marked, 1 ms. Pixel for pixel the same as before over
    600 simulator frames. `gauge -o` now also prints draw time and the share of blocks marked, to find the next one.
50. **Lists fade their selection (2026-12-15)**: with frames cheaper there was room for some motion. Moving the
    selection now fades the old row's band, text and icon out and the new row's in over 0.16 s; only those two rows
    are redrawn. On the dongle, turning 4 times a second on HOME: 19.0 frames/s at the 20 setting with or without
    the fade, 25.6 against 25.8 at 30. A fading frame costs ~6 ms of drawing and ~32 ms of encoding against ~2 and
    ~20 for a plain step. The pane still cuts over: a step that changes it already costs ~60 ms, and a fade repeats that.
51. **Screens cross-fade (2026-12-15)**: H.264's own fade (weighted prediction) is off in the phone's PPS, which we
    must match, so each in-between frame is coded for real. But both screens are mostly black, and a block that is the
    same in both stays the same while they blend, so the encoder skips it. Opening an app, a page flip (anything that
    clears the screen) now blends old into new over 0.24 s, only the blocks that differ. On the dongle a blended frame
    costs ~75 ms (11 drawing, 12 marking, 53 encoding; ~30% of blocks), so the fade plays as 2-3 frames at ~13
    frames/s, then back to normal; with a screen change every second at the 20 setting, 16.6 frames/s against 18.4.
    Still screens cost the same as before. The song pop-up fades in and out over 0.2 s (its box is 5% of the screen).
52. **Parked: no OBD traffic with the car off (2026-12-21)**: the battery went flat overnight, too dead to unlock. The
    dongle stays powered with the car off, and `gauge` probed the engine computer 5 times a second all night (and read
    everything whenever it answered), which can keep the car's modules awake. Now it stops asking 2 min after the engine
    stops and the head unit goes quiet (`docs/gauge.md` Using it). The Tactrix's own idle draw on pin 16 is not measured yet.
53. **SCAN and the head unit sweep out (2026-12-22)**: a friend asked a module on his CX-5 something during a sweep of
    every module and identifier, and it kept sending on the bus with the car off, through ignition cycles and a start.
    So TESTS > SCAN (Tester Present to 700-7FF, naming, the head unit's sessions, services and seed levels) and the
    background sweep of the head unit's `31 03` and `22` ids while driving are gone. What they found is in
    `docs/gauge.md` (How the pieces fit). Old `husweep` lines in trips.txt are dropped on the next save.
    `gauge -o -hop n` opens an app from HOME and goes back every n frames, to time it.

## Open questions

- Is the dongle reboot on `fakeiOSDevice` death its own doing or the car cutting USB power?
- Can injection start without a phone session at all? Needs the link-program side of the hub
  protocol (`/var/run/adb-driver`).
- Audio: untouched so far. During injection the phone's audio keeps playing.
- [CatPlay](https://github.com/catplay-labs/catplay) is an open Rust CarPlay firmware; its
  i.MX6ULL port was "in queue" with no build when last checked. Possible fallback.
