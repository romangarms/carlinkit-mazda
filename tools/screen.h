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

// One standard OBD-II value (mode 01) as the engine computer last gave it: the data bytes after "41 <pid>", kept
// raw so each screen decodes what it shows. n = 0: never read. t: when it arrived, on the same clock as Car.t.
typedef struct { uint8_t n; uint8_t b[11]; double t; } Pid;
// A trouble code: code is the two bytes as sent (top two bits P/C/B/U, then the digits), kind DTC_STORED.., ecu 0 engine, 1 transmission
typedef struct { uint16_t code; uint8_t kind, ecu; } Dtc;
enum { DTC_STORED, DTC_PENDING, DTC_PERMANENT };                 // modes 03, 07, 0A
enum { DTC_IDLE, DTC_BUSY, DTC_DONE, DTC_FAILED };               // Car.dtc_state
#define DTC_MAX 32

enum { T_COOLANT, T_OIL, T_TRANS, T_IAT2, T_COUNT };
typedef struct {
  int have;                           // engine data is arriving
  double boost_psi;                   // manifold pressure minus barometric
  int tile[T_COUNT];                  // temperatures in degrees F, or NOVAL
  char status[48];                    // short text for the top right corner
  int clock_ok, hour, minute;         // wall clock (24 h), valid only if clock_ok
  double t;                           // seconds since start, for animation and for the age of Pid values
  int sup_n; uint8_t sup[7][4];       // which mode 01 values the engine computer offers: answers to 01 00, 01 20, .. 01 C0 (sup_n of them)
  Pid pid[256];                       // mode 01 values, by PID number
  int dtc_state, dtc_seq;             // trouble codes: state of the last read; dtc_seq counts finished reads
  int dtc_clear;                      // result of the last clear: 0 none since the last plain read, 1 accepted, -1 no answer, else -(refusal code)
  int dtc_n; Dtc dtc[DTC_MAX];
} Car;

void screen_init(uint8_t *y, uint8_t *u, uint8_t *v);  // I420 planes: SW*SH, then two of (SW/2)*(SH/2)
void screen_input(int code);                           // one commander input (only arrives while we are shown)
void screen_draw(const Car *car);                      // draw the current screen into the planes
const char *screen_name(void);                         // name of the screen now showing
// A screen cannot run programs itself (this code is also the simulator). It can ask the platform to: the platform
// calls this after each input and after each frame, and acts on a non-zero answer once.
enum { ACT_NONE, ACT_MIRROR_TEST, ACT_CARPLAY,         // ACT_MIRROR_TEST: run the mirroring experiment (tools/mirror_test.sh); ACT_CARPLAY: CarPlay back on screen
       ACT_READ_DTC, ACT_CLEAR_DTC };                  // read trouble codes into Car.dtc*; clear them (mode 04), then read again
int screen_action(void);
// What to read from the car. The platform calls this often (also while CarPlay is showing, with shown = 0) and
// asks only for what is wanted: want[pid] = R_SLOW / R_MED / R_FAST for mode 01 values, and the return value
// adds whole sets (W_BOOST: the boost screen's pressure and four temperatures, which need car-specific requests).
// Only ask for values the engine computer offers (Car.sup); every unanswered request costs a timeout.
enum { R_OFF, R_SLOW, R_MED, R_FAST };                 // about once a second, about 5 a second, as often as possible (up to 20)
enum { W_BOOST=1 };
int screen_wants(uint8_t want[256], int shown);
int screen_select(const char *name);                   // jump to a screen by its name (the simulator uses this after a rebuild)
#endif
