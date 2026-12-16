# Simulator and writing screens

What is drawn on the Mazda's display lives in one file, `tools/screens.c`. It is plain C with no I/O, so
the same file runs in two places:

    tools/screens.c --+-- tools/gauge.c   on the dongle: OBD values in, x264 out, commander inputs from mitm
                      +-- sim/sim.c       on a computer: compiled to WebAssembly, shown by sim/index.html

## Running it

    python3 sim/serve.py        # needs `pip install ziglang`; on Windows use `python` if `python3` lacks it

This builds the screens, opens http://127.0.0.1:8765/ and keeps watching. Saving `tools/screens.c`,
`tools/screen.h`, `tools/font.h`, `tools/font_ui.h` or `sim/sim.c` rebuilds in under a second and swaps the new code into the
open page. The page stays on the same screen and keeps the slider values. What the screen code itself
remembers (the boost peak, the knob count) starts over. A failed build shows the compiler's messages above
the picture while the last good build keeps running. A crash in the screen code (for example a write
outside the picture) stops the picture until the next build. **Rebuild** or Ctrl+B forces a build, and
saving `sim/index.html` reloads the page. Options: `--port N`, `--no-open`. The server only listens on
127.0.0.1.

The canvas is the car's 1280x480 picture. Below it are the commander (buttons, or left/right arrows or the
mouse wheel to turn, up/down arrows to tilt up/down, `,` `.` to tilt left/right, Enter to press, Backspace for Back) and sliders for the values the dongle
would read from the car.

Without the server, open `sim/index.html` straight from disk (double-click). It runs the build stored in
`sim/screens.wasm.js`. After editing, run `sim/build.sh` (one build, no watching) and reload. The server
also rewrites `sim/screens.wasm.js` after each successful build, but only when the WebAssembly changed. It
is committed, so the page works straight after a clone; commit it together with your screen changes.

`node sim/shots.js` renders the README screenshots from `sim/screens.wasm.js` into `docs/img/` (no packages
needed). Run it after `sim/build.sh` when a pictured screen changes.

## How the screens are organised

The car starts on BOOST. **Home** opens HOME, a list in Mazda Connect's look: five rows, 74 px apart, show at a time in front of
a thin arc (on Home only, as on Mazda's, the selected row's label is larger, 54 px against 42, when it fits; other lists only highlight it), and a red piece on the arc shows which part of the list is in view. Turning the knob or tilting up/down
moves the selection and stops at the ends; the highlight fades from row to row over 0.16 s (3 frames at 20 frames/s)
rather than jumping, in every list. Press opens the row; a new screen or page cross-fades in over 0.24 s. The pane right of the arc shows the selected app:
a small live preview where the app has one (the Boost ring, trip mpg, tire pressures, gear and torque, the best
0-60, the radar, the stick), else its icon and one sentence. A row is one of:

- an **app**: a screen of its own (BOOST, KNOB, DATA);
- a **folder**: another list (TESTS holds KNOB, DATA and SCAN);
- an **action**: asks the dongle to do something and stays on the list (CARPLAY hands the screen back to the phone).

Back leaves an app for the list it came from, and a folder for its parent. Home or Back on HOME goes to its first
row. Everything changes at once: fades were tried and taken out, since the dongle could not keep up with them.

SETTINGS and RADAR's detector page drill down the same way: a list of sections, then a section's settings. Tilt
left/right in a section goes to the one before or after. The pane shows a picture of the selected setting that
follows its value (the speedometer of a speed mute, the frames of the frame rate) and one sentence of at most two
lines; a third line is not drawn, and a red bar under the second marks the mistake.

## Adding an app

An app is three functions and one line in `APPS[]` at the bottom of `screens.c`. The line gives its name (for
logs), its label in the list, its sentence for the pane, kind (`APP`, `MENU` or `ACTION`), which folder it sits in
(`A_HOME`, `A_TESTS`, ...), its line icon (`LI_...`, drawn by `line_icon()`) and its functions. A folder needs only
a line.

| Function | When | What to do |
|---|---|---|
| `enter()` | the app becomes current | draw everything that never changes (background, labels) |
| `input(code)` | a commander input or the Home / NAV / MEDIA key arrives | return 1 if used. Unused Back goes up a level; unused Home opens HOME |
| `draw(car)` | every frame | redraw only what changes |
| `pv(car, full)`, `pw(want, xw)` | while the app is selected on Home (optional) | `pv` draws its preview in the pane (centred on `PX`; `full`: the pane was just cleared), `pw` asks for what it needs, as `wants` |
| `wants(want, xw)` | often, while the app shows (optional) | set `want[pid]` to `R_SLOW`, `R_MED` or `R_FAST` for the mode 01 values drawn, `xw[X_..]` the same for mode 22 values (`XREQ[]` in `screens.c` says which module and identifier), return `W_BOOST` for the boost set. The dongle reads only what is wanted; requests for values the engine computer does not offer are dropped |

Work that must go on while CarPlay shows (the fuel totals) goes in `screen_update()`, which the dongle calls
every frame and every 200 ms while hidden, and its reads in `screen_wants()` outside the app's `wants`. Totals
that outlive a drive go through `screen_save()` / `screen_load()`: the dongle keeps the text in `trips.txt` on
the stick, the simulator in the browser's localStorage.

`car` (`Car` in `tools/screen.h`) holds boost, the four temperatures (`NOVAL` when the car gives nothing),
the status text, the clock and a running time for animation. Drawing is `rect()` and `text()`; the data screens
use the three sizes in `tools/font.h`, the menus six in `tools/font_ui.h`, all Source Sans 3
(`FONT_ROW`, `FONT_LST`, `FONT_SEL`, `FONT_TXT`, `FONT_N64`, `FONT_NUM`). Text only touches brightness, so it is white or grey, and colour
comes from what is under it. The menus also draw anti-aliased lines, arcs and dots (`aa_line`, `aa_arc`, `aa_dot`).

The apps so far: `boost` (press resets the peak), `fuel` (instant mpg, TRIP / LAST / TANK totals, range, a bar
for each minute; press twice to reset TANK), `car` (tires, oil, battery, fuel, mileage,
check engine light; press opens `trouble codes`, which reads codes on entry and clears them after two presses),
`engine data` (TESTS > DATA: every mode 01 value the engine computer offers, 14 a page, decoded in `pid_decode()`),
`commander` (TESTS > KNOB: shows what every knob and button sends; the
smallest example of an app that uses input). For actions, the simulator only reports what was asked, except EJECT, RADAR (TESTS > RADAR: "connects" after 3 s,
then a made-up alert every 15 s), SCAN (TESTS > SCAN: 20 s, seven made-up modules) and reading and clearing trouble codes, which it answers itself: the "Car has trouble codes" box gives P0301, P0420 and a transmission P0700, plus six made-up codes from other modules that a clear leaves, and a clear is refused
(code 22) while RPM is above 0. It also makes up every value this Mazda offers from the Speed, RPM, boost, fuel level
and tire sliders (mode 22 values too; Lever sets the gear lever, auto is P with RPM at 0, else D), and shows under the status line what the screen is asking the car for.
FUEL counts real time: at 60 mph a mile takes a minute.

**Drive loop** plays a scripted 6.5-minute drive and moves the sliders for you: a cold start, a parking lot, town
with lights and turns, a floored on-ramp, highway cruise at 75 with a kick-down pass, a back road with bends and a
hairpin, parking, and 10 s with the engine off. Then it starts again, warm. **Next ▸** skips to the next part.
**warm start** skips the 3-minute warm-up: coolant 194 F, oil 207 F, transmission 187 F from the first second
(ticking it mid-drive jumps them there).
Behind it is a small model of the 2.5T and its 6-speed (it lives in `sim/index.html`, no rebuild needed): rpm
follows speed and gear (75 mph in 6th is 2130 rpm), shift points rise with the pedal, boost builds to about
19 psi past 2400 rpm with turbo lag, a lift cuts fuel (-11 psi), the cold idle hunts near 1400 rpm for 20 s,
coolant reaches the thermostat after about 3 minutes with oil and transmission behind it, and IAT2 climbs to
about 110 F after the pulls. It borrows ideas, not data, from Havne's mock drive cycle
(`core/src/mock_drive_cycle.h` in github.com/erickramer42/havne). That one is a 4.5 L manual drag car and is
synthetic too. Neither has a real logged drive. The loop passes its gear to the sim (field 20), so POWER and BOOST's SHIFT POINTS
agree with it; with the sliders the gear comes from speed alone. It also passes the foot (field 21), so the pedal `01 49` reads 15% up and 93% floored; without the loop it is
made up from load. The loop cuts boost to 14 psi in 1st and 2nd (a guess,
so SHIFT POINTS has a low-gear cut to show). The A/C box answers 7E0 `22 099B`, which nothing shows since FUEL's tips went. Fuel rate (`01 9D`) comes from a made-up efficiency, best near 2200 rpm and lower under
heavy boost, with friction on top, so FUEL's engine map shows a spread of colours.

## What differs from the car

- **Speed.** The simulator runs at the frame rate set in SETTINGS > FRAME RATE (20 by default), as the dongle
  does. The dongle holds that only while few blocks change: a still frame costs it 13 ms to encode, a full-screen
  change far more (docs/gauge.md). Anything that redraws the whole screen every frame will look fine here and
  crawl in the car.
- **Inputs.** Screens get the knob, press, Back, tilt, Home, NAV and MEDIA. Call answer/decline, track skip
  and the talk button always go to the phone; holding call-decline toggles CarPlay. Tilt right and tilt up (112, 113) are assumed codes: only left (111) and down (114)
  have been seen in a log. The menus work with the knob alone (turn, press, Back), so they do not depend on them.
- **Picture quality.** No H.264 here. `gauge -demo -o out.h264 -n 100` on a computer shows the encoded result.
- **Clock.** The page uses the computer's time; the dongle's clock is set by the phone.
- **DOOM.** There is no game in the simulator. A stand-in draws a striped room that turns, moves and flashes the
  way doom would be told to, so the controls, walking speed and side panels can be tried. The Steering and Brake
  controls feed the made-up car: its wheel answers `730 22 3302` the way the car does and its brake `760 22 2B0D`
  (tick it once so it is learned).
