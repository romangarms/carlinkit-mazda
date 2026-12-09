// What gauge and the doom process say to each other. gauge (tools/gauge.c) starts `doom` (tools/doom.c, built on
// doomgeneric) when the DOOM app opens and talks to it over two pipes: DoomIn on doom's stdin, DoomOut on its
// stdout. Doom's own text output goes to stderr, which lands in the gauge log.
//
// One exchange per frame: gauge writes a DoomIn, doom applies it, runs the game tics that are due (35 a second of
// wall time; several per exchange at the car's ~8 frames/s), renders, and writes one DoomOut. gauge waits up to
// 60 ms for the answer, then shows the previous picture until it has arrived, and writes the next DoomIn only
// after it has the answer to the last. Doom loads the WAD before its first answer, so that one takes a second or two;
// events in that first DoomIn are dropped. A screen wipe (level start, new game) takes several exchanges.
// Doom exits on Quit from its menu or on a fatal error; gauge sees the pipe close and starts it again when asked.
//
// The commander mapping lives in doom.c, because it depends on what doom is showing (menu or level):
//   in a menu, the title screen or between levels: knob = up/down, press = Enter, Back = Escape,
//                                                   tilt left/right = left/right (sliders), tilt up/down = up/down;
//                                                   in a yes/no prompt (Quit?) press = yes, Back = no
//   in a level: knob = turn (a click is a fixed turn), press/release or the brake = fire, Back = use (doors, switches),
//               tilt up/down = walking speed up/down: BACK STOP WALK RUN (gear 0-3; shown as a doom message),
//               tilt left/right = a short strafe, MEDIA = next weapon, NAV = automap; gear goes back to N when a
//               level starts or the player respawns; when dead, press respawns
//   DK_PAUSE (sent when the DOOM app is left, or the car moves) opens the menu, which pauses the game.
// The steering wheel comes pre-scaled from tools/screens.c in DoomIn.turn, the brake as DF_BRAKE. DoomIn.move (the
// accelerator) is supported but not sent: the engine runs while playing, for the power steering.
#ifndef DOOM_PROTO_H
#define DOOM_PROTO_H
#include <stdint.h>
#define DOOM_W 320
#define DOOM_H 200
#define DOOM_IN_MAGIC  0x31494744u          /* "DGI1" */
#define DOOM_OUT_MAGIC 0x314F4744u          /* "DGO1" */
enum { DK_NONE, DK_KNOB_L, DK_KNOB_R, DK_PRESS, DK_RELEASE, DK_BACK, DK_TILT_L, DK_TILT_R, DK_TILT_U, DK_TILT_D,
       DK_NAV, DK_MEDIA, DK_PAUSE };
#define DOOM_EV_MAX 16
typedef struct {
  uint32_t magic;                  // DOOM_IN_MAGIC
  uint8_t  n, ev[DOOM_EV_MAX];     // commander events since the last exchange (DK_*), oldest first
  uint8_t  flags;                  // DF_* below
  int16_t  turn;                   // steering wheel: added to every tic's angleturn (doom units, 65536 = 360 deg; + = left)
  int8_t   move;                   // accelerator: -100..100 percent of running speed forward; 0 = leave it to the gears
  uint8_t  pad[3];
} DoomIn;                          // 28 bytes: magic 0, n 4, ev 5-20, flags 21, turn 22, move 24, pad 25
enum { DF_STEER=1, DF_PEDAL=2, DF_BRAKE=4 };   // turn / move are live (the car sends them; the knob still turns too); DF_BRAKE: the brake pedal is down, fire is held (as well as the knob press)
typedef struct {
  uint32_t magic;                  // DOOM_OUT_MAGIC
  uint8_t  state;                  // DS_* below
  uint8_t  gear;                   // walking speed set by tilting: 0 back, 1 stop, 2 walk, 3 run
  uint8_t  health;                 // player's health, clamped to 0..255 (0 outside a level)
  uint8_t  pad;
  uint8_t  pal[768];               // the palette in use now: 256 x r,g,b
  uint8_t  pix[DOOM_W*DOOM_H];     // the picture, one palette index a pixel, rows top to bottom
} DoomOut;                         // 64776 bytes
enum { DS_MENU=1, DS_LEVEL=2, DS_AUTOMAP=4, DS_DEAD=8 };
#endif
