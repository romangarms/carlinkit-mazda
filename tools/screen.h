// What a screen ("app") on the Mazda's display is given, and what it must provide.
// screens.c is plain C with no I/O, so the same file runs on the dongle (tools/gauge.c) and in the
// desktop simulator (sim/, compiled to WebAssembly). The screens and the Home grid are in screens.c.
#ifndef SCREEN_H
#define SCREEN_H
#include <stdint.h>
#define SW 1280
#define SH 480
#define NOVAL (-9999)                 /* "the car gave nothing usable": drawn as -- */

// commander inputs, as the car sends them (docs/protocol.md). Tilt right and up are guesses until seen in a log.
enum { IN_LEFT=100, IN_RIGHT=101, IN_PRESS=104, IN_RELEASE=105, IN_BACK=106,
       IN_TILT_LEFT=111, IN_TILT_RIGHT=112, IN_TILT_UP=113, IN_TILT_DOWN=114, IN_HOME=200,
       IN_NAV=0x10001, IN_MEDIA=0x10002, IN_OTHER_KEY=0x10003 };   // the last three are our own numbers for the keys that open an app in CarPlay

enum { T_COOLANT, T_OIL, T_TRANS, T_IAT2, T_COUNT };
typedef struct {
  int have;                           // engine data is arriving
  double boost_psi;                   // manifold pressure minus barometric
  int tile[T_COUNT];                  // temperatures in degrees F, or NOVAL
  char status[48];                    // short text for the top right corner
  int clock_ok, hour, minute;         // wall clock (24 h), valid only if clock_ok
  double t;                           // seconds since start, for animation
} Car;

void screen_init(uint8_t *y, uint8_t *u, uint8_t *v);  // I420 planes: SW*SH, then two of (SW/2)*(SH/2)
void screen_input(int code);                           // one commander input (only arrives while we are shown)
void screen_draw(const Car *car);                      // draw the current screen into the planes
const char *screen_name(void);                         // name of the screen now showing
// A screen cannot run programs itself (this code is also the simulator). It can ask the platform to: the platform
// calls this after each input and acts on a non-zero answer once.
enum { ACT_NONE, ACT_MIRROR_TEST, ACT_CARPLAY };       // ACT_MIRROR_TEST: run the mirroring experiment (tools/mirror_test.sh)
int screen_action(void);                               // ACT_CARPLAY: put CarPlay back on screen (as the call-decline toggle does)
int screen_select(const char *name);                   // jump to a screen by its name (the simulator uses this after a rebuild)
#endif
