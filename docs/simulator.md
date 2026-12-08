# Simulator and writing screens

What is drawn on the Mazda's display lives in one file, `tools/screens.c`. It is plain C with no I/O, so
the same file runs in two places:

    tools/screens.c --+-- tools/gauge.c   on the dongle: OBD values in, x264 out, commander inputs from mitm
                      +-- sim/sim.c       on a computer: compiled to WebAssembly, shown by sim/index.html

## Running it

Open `sim/index.html` in a browser (double-click; no server needed). The canvas is the car's 1280x480
picture. Below it are the commander (buttons, or arrow keys to tilt, `,` `.` or the mouse wheel to turn,
Enter to press, Backspace for Back) and sliders for the values the dongle would read from the car.

After editing `tools/screens.c`:

    sim/build.sh        # needs python3 and `pip install ziglang`; rewrites sim/screens.wasm.js
    (reload the page)

`sim/screens.wasm.js` is committed, so the page works straight after a clone.

## Adding a screen

A screen is three functions and one line in `APPS[]` at the bottom of `screens.c`:

| Function | When | What to do |
|---|---|---|
| `enter()` | the screen becomes current | draw everything that never changes (background, labels) |
| `input(code)` | a commander input or the Home / NAV / MEDIA key arrives | return 1 if used. Unused tilt left/right moves to the previous/next screen; unused Home goes to the first screen |
| `draw(car)` | every frame | redraw only what changes |

`car` (`Car` in `tools/screen.h`) holds boost, the four temperatures (`NOVAL` when the car gives nothing),
the status text, the clock and a running time for animation. Drawing is `rect()` and `text()` with the
three sizes in `tools/font.h`; text only touches brightness, so it is white or grey, and colour comes from
the rectangle under it.

Three screens exist: `boost` (press resets the peak), `commander` (shows what the knob sends; the
smallest example of a screen that uses input) and `mirror test` (asks the dongle to run an experiment,
through `screen_action()`; the simulator only reports that it was asked).

## What differs from the car

- **Speed.** The dongle encodes about 10 frames a second and a full-screen change costs far more than a
  small one (docs/testing.md). The simulator runs at 10 by default; anything that redraws the whole screen
  every frame will look fine here and crawl in the car.
- **Inputs.** Screens get the knob, press, Back, tilt, Home, NAV and MEDIA. Call answer/decline, track skip
  and the talk button always go to the phone; holding call-decline toggles CarPlay. Tilt right and tilt up (112, 113) are assumed codes: only left (111) and down (114)
  have been seen in a log.
- **Picture quality.** No H.264 here. `gauge -demo -o out.h264 -n 100` on a computer shows the encoded result.
- **Clock.** The page uses the computer's time; the dongle's clock is set by the phone.
