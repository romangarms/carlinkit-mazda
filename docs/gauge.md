# Live gauge screen

`tools/gauge.c` runs on the dongle. It reads the engine computer through a Tactrix OpenPort 2.0 on the
USB hub, draws a 1280x480 picture, encodes it with x264 and sends each frame to the injector, which
shows it in place of the phone's video while toggled on.

    car OBD port -- Tactrix -- hub -- dongle:  gauge --(/tmp/gauge.sock)--> mitm --> fakeiOSDevice --> Mazda
                                                                            ^
                                             phone --> hub (ARMadb-driver) -+

## Using it

Stick in the dongle (through the hub, with the Tactrix), then power. `desk.sh car` starts `mitm -T -L` and
`gauge`. Hold the steering-wheel hang-up button 0.7 s to switch between CarPlay and
the gauges. `gauge = off` in `settings.txt` on the stick disables the gauge (the toggle then shows the test clip).

Logs on the stick: `logs/carN.log` (injector) and `logs/carN.gauge.log` (adapter, engine computer,
frame rate, readings).

**Parked (since 2026-12-21).** The car keeps the dongle powered after it is switched off, and `gauge` used to go on
asking: one `01 00` probe every 0.2 s while the engine computer was silent, and full reading plus the head unit sweep
whenever it answered. Requests on the OBD port can wake the car's modules, and the car went flat overnight (too dead to
unlock). Now the car counts as on while the engine turns (`01 0C` rpm > 0 or `01 0D` speed > 0; rpm is read every 5 s if
no screen asks for it) or the head unit sends anything through `mitm` (its GPS about once a second, commander input,
hang-up, now playing). After 2 min of neither, nothing goes to the car: one `01 0C` probe every 30 s for the first
10 min (a quick restart), then silence until the head unit speaks again or a screen asks for codes or a scan. The
status reads `CAR OFF: OBD QUIET`. Log lines: `car looks off ...` and `car is on again (...)`. The Tactrix itself has
no sleep mode and still draws its idle current from pin 16; measure it before trusting a week parked.

## What it shows

Boost in psi (manifold pressure minus barometric), peak hold, a bar from -10 to +25 psi, the time (the
dongle's clock, which the phone sets when CarPlay connects), and four temperatures in F: coolant, oil,
transmission, and IAT2 (charge air after the intercooler). Top right: OBD readings per second, or why
there are none. A tile shows `--` when the car gives nothing usable for it.

Every other screen shows the same four temperatures at the top right, each with an icon (thermometer, oil can, gear,
intercooler fins) coloured by how warm it is (`temps` in settings.txt turns them off; `clock` the time). BOOST keeps
the top right for OBD readings per second, shown only in developer mode; why there is no data always shows. They are read
about every 2 s while a screen other than BOOST shows (`W_TEMPS`). Colours, F, with 3 F of give so a value on a
limit does not flicker (`TLIM` in `tools/screens.c`):

| | Blue (too cold for a full-boost pull) | Grey (ready; all grey = go) | Amber (getting warm) | Red (stop) |
|---|---|---|---|---|
| Coolant | under 160 (the thermostat opens about 180-195) | | from 220 (the cluster's needle starts to move) | from 235 |
| Oil | under 170 | | from 250 | from 270 |
| Trans | under 140 (fluid likes 150-200; the transmission computer may shift gently while cool) | | from 220 (Mazda's runs hot) | from 235 |
| IAT2 | never | | from 105 (timing starts to come out) | above 130 |

| Value | Request | Status |
|---|---|---|
| Manifold pressure | `01 0B`; wide: `01 87` = (B*256+C)/32 kPa | verified. `0B` is one byte and clips at 255 kPa (~22 psi); the wide one is used while it agrees with `0B` below the clip |
| Barometer | `01 33` | verified |
| Coolant | `01 05` | verified |
| Oil | `22 1310` = (16 bit)/100 - 40 C | verified against the ScanGauge (`01 5C` is not offered) |
| IAT2 | `01 68` sensor 2 = byte C - 40 C (a 9-byte, multi-frame answer) | verified |
| Transmission | `22 1E1C` to the transmission module (7E1 -> 7E9) = signed 16 bit / 16 C | verified. The engine computer refuses the same request (code 31) |
| Oil pressure | unknown | wanted. The ScanGauge III shows it but hides the request it found |

What this car's engine computer offers (2021+ Mazda 3 2.5 Turbo): values 01-20 `fe 7f b8 13`, 21-40
`a0 17 f0 11`, 41-60 `fe d0 8c 81`, 61-80 `67 18 00 01`, 81-A0 `02 04 00 0d`. Refused: `22 F477`, `22 F470`.
`22 F4xx` is mode 01 PID xx asked through mode 22, so `F446` (answers) is the outside air and the refusals are only
PIDs 77 and 70 not being offered. `01 68` gives two sensors: 1 matches `01 0F` (the air filter), 2 is IAT No.2 on the
intake manifold, after the 2.5T's water-cooled intercooler (built into the manifold, per Mazda's technical report).
The A0 bitmap says A1-C0 exist too; the survey now reads 01 A0 and 01 C0 as well (not yet seen in a log).
Of note for later screens: `0C` rpm, `0D` speed, `2F` fuel level, `42` module voltage, `46` ambient, `9D` engine
fuel rate (g/s, measured, not worked out from airflow).
Tactrix detail that cost a day: ISO 15765 answers arrive as packet type `0x40`, not `0x00`.

The first time the engine computer answers, the gauge runs a survey: it logs the supported-value bitmaps
and the raw answer to every candidate request, then which source it picked for each tile. If a tile has no
source (for example the adapter was replugged and the first questions went unanswered) the survey repeats
every 6 seconds, up to 8 times, keeping what it already found. That block in `logs/carN.gauge.log` is what
to check when a tile reads wrong or stays at `--`.

### HP, TORQUE AND G, BOOST or RPM (BOOST's second page)

Turn the knob or tilt right on BOOST (turning on goes to VIRTUAL DYNO). Two dials after BMW's sport displays, hp 0-400 and lb-ft 0-480, 48 lit
segments each, the peak as a white segment and a number below, and a third gauge that tilting down or up steps
through, stopping at either end: the G meter, boost (-10 to 25 psi, the same reading and colours as the first page, 20 a second) and rpm
(0-7000, amber from 5000, red from 5800, 20 a second). Only that gauge and the page title are redrawn on a tilt.
Press resets all three peaks; boost's and rpm's start over when the gauge changes. Torque is the engine computer's
own figure, `01 62` (actual, % of reference) x `01 63` (reference torque), else the transmission's 7E1 `22 1EE4`
(/50 Nm); hp = Nm x rpm / 7121. Read as fast as the bus allows and smoothed over 0.25 s so one odd answer does not
set the peak.

How far to trust it: the figure is the engine computer's model of crank torque from the air it meters, so it rises
with boost, and it is crank, not wheel (AWD and the 6-speed automatic take roughly 15-20%). A tune can bend it: many
tunes leave the torque model alone, others lower it so the transmission does not limit torque. car57 read 356 Nm
(262 lb-ft) at 10 psi and 2100 rpm through 1EE4. Expected on this tune at 22 psi: about 515 Nm (380 lb-ft) and
330-340 hp at the crank for the tuner's ~280 at the wheels. A flat top while boost still climbs means the model is
capped. The simulator's torque is a made-up model of this car (515 Nm at 22 psi, less above 4000 rpm), not data.

First drive with the page (2026-12-09): peak 357 lb-ft but only 261 hp, where DRtuned's stock-boost tune alone gives
232 whp (about 270 at the crank). To tell a low torque model from a real top-end fall-off, `gauge` logs a `pull:`
line per torque reading whenever the model says over 200 Nm above 2000 rpm: rpm, torque, hp, airflow `01 10` with
the hp it implies (1.25-1.35 hp per g/s at full load, independent of the torque model), timing `01 0E`, throttle
`01 11`, IAT2 (the engine computer pulls timing above about 105 F), and boost while the third gauge shows it. Do
one pull in 3rd to redline on the BOOST page 2, from a cool IAT2 (under 100 F) if possible.

The page reads rpm as often as torque (it was 5 a second) and asks for both in one request, `01 62 0C`, so hp is not
the product of two readings 25-50 ms apart (see "Several values per request" below). A MazdaEdit log of the same tune (2026-12-09, two pulls) agrees with the page: about
200-210 hp at the wheels from the acceleration, about 240 at the crank from airflow (187 g/s peak), boost falling from
20 psi at 3800 rpm to 5-7 psi above 5600 with the wastegate opening, and IAT2 102-124 F.

The G meter's dot shows the force felt: up braking, down accelerating, right in a left turn; rings at 1, 2 and 3 g
(3 g at the edge since 2026-12-09; it was 1.25). Along the car: the slope of the speed readings (`01 0D`, whole km/h, up to 20 a second) fitted over
0.6 s. Across: yaw rate x speed, yaw from the ABS module 760 `22 2B0B` (signed / 5 deg/s, left positive, per OBDb's
other Mazdas). Both smoothed over 0.3 s; over 3.5 g is dropped as a bad reading. Not checked on this car: the yaw
rate's scale and sign, and 760 `22 2B11` / `22 3A51`, the module's own lateral g. `gauge` logs all three raw with the
speed every 0.5 s while the page shows and the car moves (`g:` lines), to check against: a steady 90-degree turn
at a known speed and radius, or the two lateral g candidates against yaw x speed.

### VIRTUAL DYNO (BOOST's third page)

Turn right from HP AND TORQUE. Where to shift for the most pull, learned from the car's own full-throttle runs. At the same road
speed the wheels' pull is the engine's power over that speed, whatever the gear, so the best gear is the one making the
most power there. So shift from one gear to the next where the next gear, at the rpm it lands on (rpm x the ratio of
the two), makes as much power as this one does now.

The chart is drawn like a MazdaEdit virtual dyno: crank hp in red and lb-ft in blue against rpm, both on one 0-400
scale, from the best any gear made at each rpm. Their peaks sit on badges at the bottom right. A gear more than 8 hp
under that curve (a boost cut) gets a thin line of its own in its colour. Each shift is a white line down from the
curve at its rpm to a label (`2-3`), and a grey line to a dot in the next gear's colour where it lands. The
engine now shows as a grey dotted line at its rpm, from the bottom up to the learned curve, with a
red dot at its hp and a blue one at its lb-ft (live at any throttle, smoothed over 0.25 s like HP AND TORQUE). The
page asks for rpm and torque as fast as the link allows while it shows. (Named SHIFT POINTS until 2026-12-15, when
the rpm was only a mark under the chart; the first version plotted one line per gear against mph.) The table on the right gives each gear's shift rpm and its peak boost. A shift rpm with a `+` means the gear was
still ahead at the highest rpm the next gear has been seen at, so shift at that rpm or later (usually: hold it to the
limiter). `--` means the two gears have not yet been seen at the same speed. A peak boost on amber is 3 psi or more under
the best gear's, which is how a boost cut in 1st or 2nd shows. A cut also lowers that gear's line and moves its shift.

- Learning runs on every drive, also while CarPlay shows. A reading counts when the pedal (`01 49`) is within 4 points of
  floored, the gear (7E1 `22 1E12`) has held for 0.6 s (torque is cut through a shift), the car is above 5 mph and the
  coolant at 70 C or more. "Floored" is the highest pedal reading ever seen (kept on the stick, and logged as
  `shift points: pedal (01 49) highest seen` each time it rises). Nothing is learned until it reaches 75%, so part
  throttle stays out; the owner expects about 93%. The hunt logs of early December only reached 64% (not a pull). Each torque reading
  (`01 62` x `01 63`, with `TQ_CAL`) goes into a 250 rpm bin of its gear, by the rpm interpolated to that moment, with
  boost from `01 87` (it reads past `01 0B`'s 255 kPa, about 22 psi). A bin averages its last 8 readings, so it follows a
  tune or the season. Lines bridge up to 3 empty bins.
- While the pedal is floored, and for 3 s after, rpm and torque are asked for as often as the link allows, and boost,
  speed and gear 5 times a second. The pedal itself is read 5 times a second all the time.
- Gear ratios: 3.552, 2.022, 1.452, 1.000, 0.708, 0.599. Torque on the chart is hp x 5252 / rpm.
- The bins and the floored pedal are kept in `trips.txt` on the stick (`sh` and `shp` lines).
- Converter slip is not modelled. In 1st from a standstill the converter multiplies torque, so the low end of 1st's
  hp understates its pull. That does not affect the shift points, which are all above 3000 rpm.
- Shift rpm is the engine rpm before the shift. To use it, hold the gear in M mode (paddles) until that rpm. In D at
  full throttle the transmission picks its own points.

## FUEL and CAR

**FUEL** works out mpg from `01 0D` (speed) and `01 9D` (engine fuel rate, grams a second, the engine
computer's own figure; this car offers it). Where `9D` is missing it falls back to airflow and commanded lambda
(`01 10`, `01 44`). Gallons are grams / 2820 (gasoline at 0.745 kg/L), times 1.06 (`FUEL_CAL`): on the first
drive (2026-12-08) the trip read 25.1 mpg against the car's 22.8, so it was 1.10; on 2026-12-15 a tank read 20.8
against the car's 21.6, so 1.06. Each
new sample is integrated against the one before, so the totals do not depend on the frame rate. The screen shows
two columns, TRIP and TANK, with mpg, miles and gallons. Three sets are kept:

- TRIP: since the car started. The dongle starts with the car, so this restarts by itself.
- LAST: the trip before (once it had half a mile, so switching on to sit in the car does not replace it). Not
  shown since 2026-12-08; it still feeds the range when TANK has under 20 miles.
- TANK: since the last fill-up. A fill-up is the smoothed fuel level (`01 2F`, 20 s smoothing) 25 points
  (a quarter tank, about 3.2 gal) above the level when the engine stopped: at start against the level stored at switch-off, or
  with the ignition on, engine off and the car standing, for 20 s. Never with the engine running: on 2026-12-10 a
  stop at a light on a slope tipped the fuel to the sender and reset TANK 1.1 miles into a drive. Smaller
  top-ups (under a quarter tank, `FILL_PTS`) are missed; press twice to reset by hand. Each reset puts a `fuel: TANK reset` line in the gauge log.
- RECENT: the last 200 miles, across fill-ups. Not shown; it is the range's mpg.

LAST, TANK, RECENT and the last fuel level go to `trips.txt` on the stick every 30 s while they change (new
file, sync, rename). If the dongle restarts mid-drive, TRIP starts over and the part before becomes LAST. Range is the fuel level times 12.7 gal (the AWD tank; front-wheel drive is 13.2, `TANK_GAL`)
times RECENT's mpg. Until RECENT has 20 miles: TANK, LAST or TRIP, whichever has 20, else 24 (`USUAL_MPG`, this
car's usual average). Until 2026-12-10 it used TANK's mpg, else 26: right after a reset TANK has a few miles, so
the range read 168 miles at half a tank against about 120 at the 19 mpg being driven. Speed and fuel rate are read 5 times a second
and fuel level once a second **also while CarPlay shows**, so the totals cover the whole drive. That is the
first time the gauge asks the car anything while hidden; `fuel_background = off` (SETTINGS, or `settings.txt`) stops it.

FUEL's first page also has the mpg of each minute of the trip, newest at the right, on a 0-60 mpg scale; green at
or above the trip's average, amber below. Coasting miles were dropped on 2026-12-14 (older `trips.txt` lines with
the sixth figure still load).

FUEL has two pages; turning right shows the second, left the first. The second, WHERE IT GOES, replaced the tips on
2026-12-14 (the owner did not find them useful). Left, averages: where this drive's fuel went, as a bar and percents.
Standing still is IDLING; on the move, the share the drivetrain lost (see below) is DRIVETRAIN, and the rest is BOOST
(manifold above the barometer by 0.5 psi) or CRUISING. They add up to the trip's gallons. Under it, mpg in five speed
bands (40-50, 50-60, 60-70, 70-80, 80+ mph; under 40 is not counted). What the car is doing now is lit: a white frame
round its legend square (DRIVETRAIN too while it costs 3% or more) and a white bar under the speed band.

Right, now: ENGINE EFFICIENCY, the crank's power (`01 62` x `01 63` x rpm) over the fuel's (`01 9D` with `FUEL_CAL`,
x 43.4 kJ/g), smoothed over 1 s, on a badge. Colours run in whole points from red at 8% through amber (16%), olive (22%) and
light green (28%) to green from 34% (this engine's best is about 38%); until 2026-12-14 they were five 6-point bands,
which painted most cruising cells the same. Under it a map of rpm (500 a column, to 6500) and torque (40 lb-ft a row, to 320): each
cell is coloured by the efficiency measured there, dark until it has 60 kJ of fuel (a few seconds), and a dot shows
where the engine is. The map is kept on the stick (`em` lines in `trips.txt`), so it fills in over drives.
Only a warm engine is mapped (coolant `01 05` at 70 C / 158 F or more): warming up it runs rich and with more
friction, and short trips would drag the town cells down. A cell keeps at most 30,000 kJ of fuel (about 7 minutes
cruising, `EM_CAP`); past that both totals are scaled down, so new readings keep moving it and the map follows the
season, the fuel or a new tune within a drive or two. Idling
reads 0% (no work at the crank); light throttle in town reads low; a steady 2000 rpm with some load reads best.
Gears: while driving in a known gear (7E1 `22 1E12`), each gear is a numbered disc on the map where it would put
the engine at this speed and power: rpm by the ratios (3.552, 2.022, 1.452, 1.000, 0.708, 0.599), torque by the same
power over that rpm. Each disc is coloured by the map there (grey: not measured yet), the current gear white, and
the best measured one ringed in white when it beats the current one by 2 points. Gears under 1000 or over 6300 rpm,
or past the map's torque, are left out. It shows when a higher gear with more boost beats a lower one with less, for
the paddles or M mode. Without the gear it is a plain dot.
NO FUEL while the engine computer cuts fuel coasting in gear. Until 2026-12-14 this side was a pie, then a ring, of
where the fuel goes (wheels, friction, enrichment, alternator, A/C, ...): too many estimates, too much to read.

DRIVETRAIN's share (`engine_update` in `tools/screens.c`): the converter loses torque x slip (rpm minus turbine speed
7E1 `22 1E13`), nothing while 7E1 `22 1E24` says locked, and all of the crank's power while standing in gear. The
rear drive loses 10% of what the coupling sends back (the DRIVETRAIN page's share estimate). That loss over the
crank's power plus friction (`01 8E`, % of `01 63`; 30 Nm if missing or below 0) is the share of the fuel.
Not checked yet: that `01 62` is net of friction. The gauge logs an `engine:` line every 60 s with the raw values;
standing in P, `01 62` close to `01 8E` means it is the cylinders' figure, and the efficiency reads high.

Extra reads, also while CarPlay shows: manifold pressure (`01 0B`) 5 times a second (not while BOOST shows, which
reads its own); about once a second coolant, the barometer, torque, friction, rpm, turbine speed, lock-up, coupling and gear;
5 a second for torque, friction, rpm and the transmission's values while the page shows.

Recommended gear: this car does not offer `01 65` (its answer to `01 60` is `67 18 00 01`), so there is none to show.
It does offer `01 A4`, the gear actually engaged.

**CAR** shows one page of health values and opens CODES on a press. It reads trouble codes once, on the first
visit. Mode 22 requests are in `XREQ[]` in `tools/screens.c`, taken from OBDb's Mazda 3 list
(github.com/OBDb/Mazda-3) and from the CX-5 2.5T sweep (`ref/`, see POWER). Only oil temperature is verified on this
car. The first answer to each is logged
(`first answer, tire pressure FL (726 22 d922): ...`); a request refused 3 times is dropped for the run.

| Value | Request | Status |
|---|---|---|
| Tire pressure FL, FR, RL, RR | `22 D922`-`D925` at the body module 726 (answers 72E) = A/5 psi; 254, 255 = no reading | not tried. The CX-5's body module does not answer them, so expect `--`. The gauge adds an adapter filter for 726 the first time |
| Tire temperature | `22 D926`-`D929` at 726 = A - 50 C | not tried |
| Oil level | ENG_OIL_LVL in mm, the same scale as the dipstick (2.5: ~55 min, ~78 max; 2.0: ~49, ~67). Shop manual SM2565849 reads it with ignition on, engine off, through Mazda's M-MDS. The sensor is wired to the engine computer, so 7E0 | **identifier unknown**; not in OBDb, and the manual gives no bytes. PROBE (removed 2026-12-10, see history) did not find it. CAR leaves the tile out until it is found; then it says ENGINE ON while rpm > 0, and OUTSIDE drops off (8 slots) |
| Fuel trim | `01 07` long term, `01 06` now, (A-128)/1.28 % | the engine computer's learnt fuel correction; past about +-10% points to a leak, a sensor or an injector. Took OIL LIFE's tile on 2026-12-14: 7E0 `22 054B` is refused (code 31, logs/car83 and car90) and this car has no oil life |
| Oil temperature | `22 1310` at 7E0 | verified |
| Oil pressure | `22 0415` at 7E0 = (A*256+B)/100 bar, shown in psi under the oil temperature | not tried; answers on the CX-5 |
| Battery | volts `22 402A` at 726 = (A*256+B)/1000, else `01 42`; charge `22 4028` at 726 = A %; current `22 402B` at 726 = (A<<16\|B<<8\|C)/1000 - 2000 A | not tried; 4027-402B answer at the body module on the CX-5 (4028 was asked at 7E0 before). Which sign is charging: see the first log |
| Mileage | `22 DD01` at 7E0 = 24-bit km | not tried |
| Trans fluid | the header's transmission temperature (W_TEMPS: 7E1 `22 1E1C`) | works. It replaced the rear diff temperature on 2026-12-09: 761 `22 1943` (CX-5) is silent and 7E0 `22 070D` refused on this car, so that is no longer asked |
| Fuel level, outside, coolant | `01 2F`, `01 46`, `01 05` | offered |

## DOOM

See `docs/doom.md`. For the gauge it is one more screen asking for mode 22 values (`XREQ[]`): the steering wheel
fast, five brake candidates about 5 a second (the learned one fast), and speed. A mode 22 request refused 3 times
or unanswered 6 times in a row is dropped for the run (`Car.xdead`).

## POWER

Two pages in the manner of the Prius energy monitor, both with the front of the car at the left; turning right shows the
second, left the first. Requests are from OBDb's Mazda 3 list (github.com/OBDb/Mazda-3), checked against a sweep of every
identifier a CX-5 2.5T (same generation) answered, which a Havne developer shared (`ref/`, gitignored, kept locally).
None is verified on this car yet (2026-12-08). A value the car does not give shows `--`; the gauge log shows the first
answer to each, or that it was refused.

**Searched-for values.** The outside air sits at different modules on different Mazdas,
so it has a list of places to ask (`WALKS` in `tools/screens.c`). A place that stays silent 6 times or refuses 3 times (about 30 s) is
given up and the next is asked. Until one answers it is asked about once a second in the background, whatever screen
shows. The one that answers is written to `trips.txt` on the stick as a `found` line, so the next start asks it first.

**How the coupling, compressor outlet and pre-throttle requests were found** (2026-12-09). Every published request
failed on this car (761 silent; 7E0 `1E63`, `1E7A`, `070D`, `1723`, `0341`, `033E` and 7E1 `1E7A` refused; a Mazda
bulletin puts the Mazda 3's AWD control inside the engine computer). A one-off scan asked 7E0 `1E00`-`1EFF`,
`1940`-`194F`, `0700`-`070F`, 7E1 `1E00`-`1EFF` and a few named ones, then logged the 41 that answered every 2 s
through a 15-minute drive (logs/car57). The coupling is 7E0 `070C`, which follows launches; the compressor outlet
`0520`, which climbs after each boost and cools slowly; the pre-throttle pressure `0496`, which tops the manifold
under boost. `033F`, first taken for the pre-throttle pressure, does not move under boost: it is the barometer. The
scan has been removed; `git log` keeps it.

**DRIVETRAIN.** The car from above, nose to the left, so its left side is at the bottom (FL bottom left). The AWD
Mazda 3 has no transfer case: a take-off on the front diff turns the prop shaft all the time, and an electronic coupling
ahead of the rear diff decides how much torque goes back. Shafts move as on an energy monitor: engine to
transmission whenever the engine runs (a fresh rpm over 300; the engine-off rpm is not kept); down to the prop shaft,
forward to the front wheels and back to the coupling whenever the car moves in gear (not in N or P); past the coupling to the rear wheels only while it is at 10% or more (`COUPLING_ON`; below that
the rear counts as not driven: i-ACTIV keeps a small preload, 3% cruising in logs/car57).
Mazda red driving (green until 2026-12-15), blue and backwards when engine braking (rolling in gear with 0 torque: the engine computer reports 0, never less, on a fuel cut). Icons, as outlines: engine, a gear for the transmission, the converter
(a cross through it when locked), the coupling's clutch plates (pressed together from 10%), both diffs.

| Box | Value | Request |
|---|---|---|
| Wheels | FR, FL, RR, RL, A km/h each, shown as tread rolling forward, faster with speed (no numbers) | ABS module 760 `22 2B06`-`2B09` (OBDb CX-30 and CX-5; all four answer 00 parked on this car). 7B0 `21 03` (older Mazdas) is silent here (logs/car52) |
| Rear coupling | 7E0 `22 070C` = A*256+B, unit unknown; shown as % of 1500 | about 4 at idle, 46-52 cruising, 150-550 pulling away, 1000-1480 on hard pulls (logs/car57). NO ANSWER if it is given up |
| Engine | torque (`01 62` x `01 63`, else 7E1 `22 1EE4`), hp from torque x rpm | mode 01 |
| Transmission | gear 7E1 `22 1E12` (else `01 A4`), lever 7E0 `22 1E23` | the CX-5 answers gear at 7E1, not 7E0. Lever is refused here; `1E12` itself gives `3C` in R, `46` in P and the N code in N (the lever's codes; N checked in the car 2026-12-09), shown as R, N and P |
| Converter | slip = rpm minus turbine speed 7E1 `22 1E13` = (A*256+B)/4 rpm, both about 5 a second, rpm interpolated to the moment of the turbine reading. Smoothed (0.6 s); LOCKED once the smoothed slip stays under 150 rpm or 6% of rpm, whichever is more, plus 0.3 s of the rpm's rate of change, for 1 s; OPEN again above 1.5 times that. On the road the lock-up holds hard (it feels locked while up to 200 rpm showed, 2026-12-09); that 200 rpm is the two modules sampling at different moments, so the deadzone grows with how fast rpm moves. An open converter slips 500+ rpm. LOCKED comes from the lock-up flag 7E1 `22 1E24` (1 locked, 0 open; in logs/car57 it is 1 whenever rpm and turbine agree on the move, and looked right in the car); the slip rule above is used only without it. Standing still it is never LOCKED; in D with the turbine near engine speed the line says IN D: LET GO. The bottom line shows the transmission's own slip 7E1 `22 11B8` = (A*256+B)/1.6385 rpm as TCM, to compare. | `22 1E14` (slip) does not answer on the CX-5; `11B8` answers at the CX-5's 7E1 (OBDb says 7E0) |
| Split | rear share = coupling % x 0.5 (`COUPLING_SHARE`), 0 under 10%, times engine hp | i-ACTIV sends at most about half to the rear, so a full coupling shows 50%. A guess until measured |

A wheel 2.5 mph or more faster than the slowest turns amber (spinning). Wheel speed resolution is only 0.6 mph (1 km/h).
The tread moves at most 9 px a frame (half its 20 px pitch at 10 frames/s), so above about 40 mph all wheels look alike;
spin shows by colour. Dropped on 2026-12-09: the four mph figures.
Dropped on 2026-12-08 to make room: rpm, gear ratio, line pressure (still logged at stops).

**POWERTRAIN.** A picture of the intake: cone filter (right) -> turbo -> along the top to the intercooler at the front ->
back to the throttle -> engine; exhaust through the turbine to the catalyst; the radiator with its fan. Temperatures sit
on coloured badges and the pipes take the same colours:

- Intake (`01 0F`) against the outside air: green within 10 F, amber to 25 F above, red beyond. Outside air is the
  bumper sensor, searched for at 726 `22 DD05` (body module, which the sensor is wired to), 7E0 `DD05`, 733 `DD05`,
  each A - 40 C (Ford's identifier; the cluster 720 refuses it). Until one answers, `01 46`, which on this car
  stays near the intake temperature and well above the cluster's outside figure (2026-12-09). CAR's OUTSIDE tile and
  FUEL's tips used the same value.
- Charge air: green under 105 F (where the engine starts pulling timing), amber, red above 130 F (where the
  air-to-water intercooler's pump runs at its maximum). FROM THE TURBO: compressor outlet, 7E0 `22 0520` = A - 40 C
  (58-64 C cruising in a warm engine bay, 87 C after 13 psi, logs/car57).
  INTERCOOLER OUT: `01 68` sensor 2 (IAT No.2, on the manifold after the intercooler). `22 0461` and `22 03CA` are
  refused.

The real 2.5T intake, which the picture simplifies: air filter and MAF/IAT No.1 -> turbo compressor -> boost
sensor and boost air temperature (compressor outlet, `0520`) -> throttle -> intake manifold
with the water-cooled intercooler built in -> IAT No.2 (`01 68` sensor 2, intercooler out) -> engine. The picture
keeps a front intercooler ahead of the throttle because that fits the screen; the order of the readings is what matters.
- The turbo's wheel turns red while there is boost (`01 87` minus `01 33`); in vacuum it stands still. The boost badge is red to 18 psi,
  amber from 18 to 21 (stock peaks about 17; this car's tune reaches 21), white above. BOOST's bar is white in vacuum, red to 18, amber, white past 22.
- Throttle: opening `01 11` (the plate turns with it, the % beside it). PRE-THROTTLE (7E0 `22 0496`, the pressure
  before the throttle) was removed on 2026-12-14: it read like boost plus a little and told the owner nothing.
- Engine torque and hp, catalyst `01 3C`, coolant `01 05`, fan duty `22 03B9` (answers on the CX-5).

Dropped on 2026-12-08: airflow, boost target, wastegate duty.

**The stop-light question.** Whether the automatic lets go of the drive at a standstill in D, and how that would show
(probably not as a gear change). For the first 3 minutes of each stop (once the car has moved), the gauge asks for
rpm, load and the transmission values about once a second, also while CarPlay shows, and logs them raw every 2 s
(the values below are made up):

    stop: standing with the engine running; the transmission every 2 s for 3 minutes
    stop  12s: rpm 652 load 18% fuel 0.21g/s 1e12=01 1e23=28 1e1a=00c8 1e13=0000 1e24=00 1ee4=0154
    stop: moving again after 41 s

Signs of letting go: line pressure (`1e1a`) and torque (`1ee4`) dropping some seconds into the stop, load and fuel rate
dropping, and turbine speed rising toward engine rpm (slip falling) with the car still.

**Answer (logs/car55, 2026-12-09): it lets go.** At each stop in D, turbine speed is 0-50 rpm for the first moment and
within 2-4 s rises to about 710 rpm against 750 engine rpm. Meanwhile torque (`1ee4`) falls from +23 to about -4 Nm,
load from 26 to 18% and fuel from 0.34 to 0.22 g/s. The gear stays 1; line pressure sits at `00c8` (400 kPa as scaled here). In R
with the brake held the turbine stays at 0.

## 0-60

**0-60** (on HOME) times 0-30 mph, 0-60 mph, 60 ft, 1/8 mile and 1/4 mile from a standing start, with the
speed at the 1/8 and 1/4. It asks only for `01 0D` (whole km/h) as fast as the bus allows, at most 20 a second. The
gauge keeps every answer with its time in `Car.spd_*` (32 deep), so readings between frames are not lost.

- Standing still for 1 s arms it (READY); the first reading above 0 starts the clock. The car moves before it reads
  1 km/h, so the start is put where the line through the first two moving readings meets 0.
- Distance is speed integrated reading to reading. Each mark is interpolated between the readings either side.
- A run ends at the 1/4 mile, on a lift (5 km/h below its top speed), on a stop, or after 1.5 s without readings.
  It becomes LAST only if it got to 30 mph, so creeping in traffic keeps the last run. BEST is this drive's, not
  stored. Press clears both.
- No rollout. Drag strips and magazines start the clock about a foot in, which takes 0.2-0.3 s off a 0-60.
- Against an exact launch curve at 10-20 readings a second, with timing jitter and either rounding of km/h, the
  times come out within 0.05 s (desk test, 2026-12-09). On the car the bus rate, a slope and wheelspin (`01 0D`
  follows the wheels) matter more.

## Screens and the commander

What is drawn lives in `tools/screens.c`, shared with the desktop simulator (`docs/simulator.md`). While our
screen is showing, the injector holds the commander's inputs back from CarPlay and hands them to the current
screen instead. Home opens the list of apps (turn or tilt to pick, press to open, Back goes up a level), press on
BOOST resets the peak, and NAV / MEDIA are there for screens to use. The CARPLAY row hands the screen back
to the phone, the same as the call-decline toggle. Call answer/decline, track skip and the talk button
always go to the phone; holding call-decline is the way back to CarPlay.

With SETTINGS > DISPLAY > SONG POP-UP on (the default), when the phone's song changes while one of our screens
shows, a small box with the title and artist sits at the top right, over the header, for 4 s. `mitm` reads them from the phone's now-playing messages
(`docs/protocol.md`) and passes them to `gauge`. A song that changes while CarPlay shows brings no banner later.

## How the pieces fit

- **Paused unless shown.** While CarPlay is on screen the gauge does not encode, and asks the car only for what
  the screens want in the background: speed, fuel rate and fuel level for the fuel totals.
- **Screens decide what is read.** OBD runs on its own thread. Each frame (every 200 ms while hidden) the main
  thread asks `screen_wants()` and hands the answer over: mode 01 PIDs at about 1/s, 5/s or as fast as possible
  (at most 20/s), plus the boost set (`W_BOOST`: 0B, the wide pressure and one of the five slow values, 10 times
  a second, the same as the frame rate). Every mode 01 answer lands raw in `Car.pid[]` with its time; screens decode what they show. A PID
  that times out is left alone for 2 s. Until the survey has run, a showing screen counts as wanting it.
- **Mode 22 values.** `xwant[X_..]` from `screen_wants()`, at most 4 requests per pass, 100 ms timeout. A timeout
  leaves the value alone for 5 s.
- **Several values per request** (since 2026-12-10). The engine (7E0) and transmission (7E1) computers answer
  several mode 01 or mode 22 values in one request, in the order asked; the ABS module (760) refuses (code 31).
  Measured in the car (logs/car69, three rounds each, one combined request against the same values one by one):
  7E0 oil temp + wide MAP (8-byte answer) 13 ms against 21; 7E0 four values (16 bytes) 34 against 33; 7E0 six
  (22 bytes) 49 against 58; 7E1 temp, gear, turbine, lock-up (15 bytes) 28 against 37. An answer of one or two CAN
  frames (up to 13 bytes, `BUNDLE_MAX`) costs little more than a single value; past that the adapter and module trade
  a frame for every 7 bytes and the saving is gone. So each request takes along the other wanted values of the same
  module that are due or nearly due (30% of their interval early) while the answer stays within 13 bytes: up to 6
  mode 01 values, up to 4 mode 22. Only values that answered alone before go in a bundle, so the answer can be split
  by their known lengths. Torque and rpm always go together; on BOOST the manifold pressure (`0B`) and the wide
  pressure (`87`) are one request 20 times a second. A module that refuses a bundle, or whose bundles fail 3 times
  in a row, is asked one value at a time for the rest of the run (`gauge` logs it). OBD/s at the top right counts
  values, so it rises with bundling. Values read together are also read at the same moment.
- **Only answers, no bus traffic.** The OBD port's CAN pins (6/14) sit behind a gateway: everything we get is
  an answer to something we asked. `optest`'s raw listen on 2026-12-07 (stick `obd_result.txt`) opened a
  pass-everything filter with the engine running (pin 16 at 14.2 V) and heard 0 frames in 1.5 s; a broadcast
  `01 00` right after was answered by 7E8 and 7E9 within 10 ms. An open powertrain bus carries thousands of
  frames a second. So paddles, wheel buttons, lamps and the like can only come from mode 22 polling.
- **Trouble codes.** A screen asks with `ACT_READ_DTC` / `ACT_CLEAR_DTC`. Reading asks modes 03, 07 and 0A
  (stored, pending, permanent) of the engine (7E0) and transmission (7E1), 500 ms each. Clearing sends 04 to
  both, 3 s each, then reads again. Live values pause meanwhile. Codes and refusals go to the log.
  Since 2026-12-15 a read then asks every other module for its own codes, which a generic OBD reader never does:
  UDS `19 02 0D` (codes failing now, pending or confirmed) over raw CAN like SCAN, to the last SCAN's modules or
  else the 26 that answered in car90, then ISO 15765 again: about 2-5 s more. Each code is 3 bytes plus status;
  the screen shows `B1D02-15` (the third byte is the failure type), the module's name and address, red when
  confirmed, amber when pending, 8 a page (tilt for more). Logged as `trouble codes, 726: 1` and `  B1D02-15 status
  2f`. CLEAR ENGINE still clears only engine and transmission; clearing other modules (`14`) is not sent. Not yet
  tried on the car.
- **Module scan** (TESTS > SCAN, `ACT_SCAN`, added 2026-12-10). Which diagnostic addresses answer on this car, as
  the starting point for identifier sweeps (the head unit, for the commander's touch sensor). The adapter swaps the
  ISO 15765 channel for raw CAN (`ato5`, a pass filter for 700-7FF, as `optest`'s raw listen did on 2026-12-07),
  sends Tester Present (`02 3E 00`) to each address 700-7FF and waits 80 ms: about 20 s. Any frame back counts,
  a refusal too; the port is otherwise silent, so the frame belongs to the address just asked. Addresses already
  seen answering are skipped (they are answer addresses). 7DF is skipped too: every engine-related module answers
  it at once. Every answer is logged raw: `module scan: 7e0 -> answer from 7e8: ...`. The first run (car73,
  2026-12-11, driving) found 28 modules, each answering at its address + 8, and no other frames.
  Then each module found is asked who it is, still over raw CAN: `22 F113`, `F111`, `F188` and `F197` (part numbers,
  software number, system name; a CX-5's modules answered the first three, `ref/`). `gauge` does the ISO 15765
  framing itself (single frame out; first frame, our flow control `30 00 00`, consecutive frames back), so no
  adapter filter per module is needed. Each frame is waited for 150 ms: 28 modules take 2-17 s. Every answer is
  logged raw and as text: `module id: 726 F113 -> "BCKA-67-5X0" (raw 62 f1 13 ...)`, or `refused (code 31)`, or
  `no answer`. The first answer that looks like a Mazda part number (4 letters or digits, then the 2-digit group:
  18 engine, 21 transmission, 32 steering, 43 brakes, 51 lamps, 55 instrument cluster, 57 airbags, 61 air
  conditioning, 66 audio, 67 body electrics) goes to the screen, which names the cell after the group. Then ISO
  15765 again, with only the 7E0 and 7E1 filters (other modules get theirs back when next asked).
  car78 (2026-12-11) answered `F113`, `F111` and `F188` on 27 modules; all refused `F197`, 7F1 refused all four.
  `F113` is the hardware part number with a real group (720 `BFWM-55430` cluster, 737 `BHAA-57K30` airbags, 760
  `BCKA-437A0` brakes, 7E0 `PX4L-18881`). `F188` is the software number and mostly reads `xxxx-66Sxx`, so its 66 says
  nothing. The head unit is 784 (`BGMC-669C0`, software `7000C0A-NA06_12016`, the format of Mazda's head unit
  updates). The head-up display is probably 7B2 (`BGKP-55HU0`). 707, 726 and 750 share `DN4J-67560-D` (body control).
  FORScan does not support this car and the head unit's update packages are encrypted, so the way to the values of
  these modules is OBD. car81 (2026-12-12) read `F100-F1FF` and `DD00-DDFF` from 720, 7B2 and 784: identity only.
  The cluster gave 10 answers (part numbers, boot software `DFR5-554K6`, serial), the HUD 8, the head unit 35
  (part numbers of seven sub-parts in `F117`-`F11D`, serials in `F141`-`F147`; `DD00`-`DD1B` all zero, so no
  odometer or outside air there). None knows UDS `24` (scaling). The head unit is now mapped, to find what MDARS uses for its backup/restore. Everything only asks;
  nothing is written, started, reset or erased, and no security key is sent. Parked, after naming, SCAN asks in
  about 10 s which sessions open (`10 03`-`7E`, never `02`), which services exist (each sent with no parameters,
  the flashing ones `34 36 37` included: "wrong length" means there), and which security levels give a seed.
  While driving, the gauge sweeps in the background: `31 03` (a routine's results: runs nothing; an existing
  routine that was not started answers 24) for `0000-FFFF`, then `22` for `0000-FFFF`, in session 03, through a
  filter for 784 next to its own requests (1 a pass while our screen shows, 3 while hidden). Where it is goes into
  trips.txt as a `husweep` line every 30 s, so each drive goes on from the last; SCAN shows the percentage, bottom
  right. At ~22 ms a request, expect a few hours of driving. Logged as `head unit: ...`.
  car90 (2026-12-14, parked): session 03 opens (`50 03 00 32 01 f4`), 04-7E do not. Services in both sessions: only
  `10 19 22 27 31 3E`; `23 35` (memory read), `2E` (write), `34 36 37` (flashing) and `2F` are all "not supported".
  Security level 23 gives a seed in session 03 (in the default session 27 says 7F); 27/2B/2F say 24, the rest 7E.
  The sweep so far (car84): no routine answers `31 03` (all 31, a few 12/24); values `0202`, `032B`, `D100`, `D111`
  answer one byte each. From car84 to car92 it sat at `22 D901`: no answer and no Tester Present after it, retried
  every 20 s for ever. Since 2026-12-15 the retry waits 2 s (a long answer) and an id silent 3 times is skipped.
- **Slice headers match the phone.** The injector parses the phone's SPS and tells the gauge the two field
  widths that matter (`frame_num` bits, picture-order-count bits). x264, patched by
  `tools/x264-phone-headers.patch.py`, takes them from the environment. The x264 settings in `gauge.c`
  reproduce the phone's PPS byte for byte (`b_stitchable` pins `pic_init_qp` to 26); the injector compares
  the PPS of every key frame with the phone's and refuses to show a mismatch.
- **No parameter sets are ever sent to the car.** The injector strips SPS/PPS/SEI from each frame.
- **Only what changed is encoded** (since 2026-12-10). Every function that writes pixels in `screens.c` (`rect`,
  `text`, `text_kc`, `doom_blit`) marks the 16x16 blocks it touches (`screen_dirty`). `gauge` compares only the
  marked blocks with the last frame encoded and flags the rest as unchanged to x264 (`X264_MBINFO_CONSTANT`,
  `analyse.b_mb_info`), which codes them as skipped without analysing them. x264 runs at a constant quantizer (QP
  22) instead of CRF 24: CRF estimates every frame's cost on a half-size copy of the whole picture, and its moving
  quantizer stops x264 trusting the flags. QP 22 looks the same and the SPS and PPS are byte for byte unchanged.
  Measured on the dongle (`gauge -demo -screen X -o f.h264 -n 150`), encode plus marking per frame, before and
  after: BOOST 61 -> 40 ms, POWER 65 -> 41, FUEL 57 -> 33, HOME 58 -> 31; frames are also 20-30% smaller. The
  flags alone gained little (BOOST 61 -> 58), the quantizer alone some (BOOST 54); the two together are needed.
  Comparing whole frames instead of marking cost 9-17 ms (musl's `memcmp` goes a byte at a time). `-nomb` turns
  the flags off, `-mbcheck` compares every block and logs any that changed without being marked (none on any
  screen, 2026-12-10); such a block would stay stale on the car's screen.
- **Unchanged blocks skip most of x264** (since 2026-12-15). Profiling on the dongle showed stock x264 still spends
  ~31 ms a frame on a screen where nothing changed: it walks all 2400 blocks through the neighbour caches, copies
  the source in, starts an analysis and motion-compensates, only to decide "skip". `tools/x264-fastskip.patch.py`
  takes a flagged block straight to that decision when it is certain (skip vector 0: the left or top neighbour is
  missing or still) and writes what x264 would have left behind; one copy of the reference per run of such blocks
  in a row. The first block of each row still goes the normal way (x264 sets the row's motion limits there). The
  stream is byte for byte what stock x264 makes: `gauge -demo -o f.h264 -screen X -fastcheck` encodes every frame
  both ways and compares (0 differences on all 13 screens, and 1200 frames of BOOST, POWER, DATA and FUEL).
  Encode per frame, stock -> patched: HOME 33 -> 13 ms, BOOST 36 -> 16, POWER 41 -> 23, DATA 36 -> 14; flat out
  BOOST goes from 22 to 39 frames/s, HOME from 29 to 71. `-nofast` turns it off. What is left on a still frame:
  copying our picture into x264 (~3.5 ms), the run copies (~3 ms), the per-block bookkeeping.
- **Frame rate.** 20 frames/s by default since 2026-12-10 (was 10), set by `fps` in `settings.txt` (SETTINGS > FRAME
  RATE: 10, 15, 20, 25, 30, 40, 50, 60 since 2026-12-15, applied at once; `-f` or `GAUGE_FPS` override it), run at
  `nice 10` so CarPlay's audio keeps its CPU. At the desk with music playing through the stand-in head unit
  (docs/testing.md), every screen held 20 (BOOST 18-19, the others 19-20); asked for 25-30, BOOST got 19-21, POWER
  23-27, HOME 23-29. Alone, BOOST and POWER top out near 23, the rest near 30. The audio frames (one every 60 ms)
  never ran late, even with the gauge flat out: the low priority does its job. 20 also matches BOOST's 20 pressure
  readings a second. In the car (logs car81-95, before the fast path) it fell short: set to 20, 16-18.5 frames/s,
  most often 17.5. Even a screen with nothing changing took 37-38 ms to encode there (31 at the desk), because
  `fakeiOSDevice` and the phone link share the one core; that alone capped it at ~18.7.

## Building

    tools/build_x264_tools.sh     # fetches, patches and builds x264 for ARM, then gauge and encbench
    tools/make_font.py <dir>      # only for other sizes: tools/font.h and font_ui.h from Source Sans 3's TTFs in <dir>

On a computer: `gauge -demo -o out.h264 -n 100` writes a playable sample with made-up values.

## Not yet tested in the car

- Parked: the `car looks off` line about 2 min after switching off, no OBD lines after it, `car is on again` on the
  next start, and fuel totals still counting on that drive. Then the parasitic draw with the car asleep, with and
  without the Tactrix plugged in
- VIRTUAL DYNO: whether `01 49` reads near its top when floored (the gauge log's `shk` line has it), whether readings
  land during pulls in 1st and 2nd, and whether a boost cut shows in the amber psi

- The song banner: `now playing:` lines in carN.log, the banner on a track skip, and that the screen under it comes back
- BOOST read 20 times a second (was 10 until 2026-12-09): whether music still plays smoothly
- SCAN (TESTS > SCAN, `docs/gauge.md` How the pieces fit): whether the adapter opens a raw CAN channel (`ato5`) and
  takes the pass filter, which modules answer, and that ISO 15765 reading resumes after it
- DATA (TESTS > DATA: every offered value) and CODES (read and clear trouble codes; whether the engine computer accepts 04
  with the engine running)
- FUEL (whether `9D` gives sensible numbers; trip mpg against the car's own) and the reading while hidden
- CAR: every mode 22 request, and whether the Tactrix takes a third filter (726)
- EJECT (`docs/stick.md`): Back held 5 s during CarPlay brings up our screens on EJECT, and the stick goes read-only
  with the engine running
- Several values per request in normal reading: the `mode 01: several values per request: works` line, OBD/s
  against the 15-18 of logs/car69, and nothing in the log about bundles failing or a module being asked one at a time
  (760 is expected to be)

- Commander inputs held back from CarPlay and passed to the screens
- The survey repeating after a replug
- The second screen, and switching screens by tilting
- G meter: looks right in the car (2026-12-09); the `g:` lines can still check the yaw scale exactly
- HP AND TORQUE: whether `01 62`/`01 63` answer, and how they compare with 1EE4 and the tuner's figures
- HP AND TORQUE: a `pull:` log, torque-model hp against airflow hp across the rpm range
