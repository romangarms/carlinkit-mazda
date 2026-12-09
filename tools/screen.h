// What a screen ("app") on the Mazda's display is given, and what it must provide.
// screens.c is plain C with no I/O, so the same file runs on the dongle (tools/gauge.c) and in the
// desktop simulator (sim/, compiled to WebAssembly). The screens and the Home grid are in screens.c.
#ifndef SCREEN_H
#define SCREEN_H
#include <stdint.h>
#include "doom.h"
#define SW 1280
#define SH 480
#define NOVAL (-9999)                 /* "the car gave nothing usable": drawn as -- */

// commander inputs, as the car sends them (docs/protocol.md). Tilt right (112) is a guess until seen in a log; up (113) was seen 2026-12-08.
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

// Car-specific values: mode 22 ("read data by identifier") from any module, asked for by index (X_...). XREQ[] in
// screens.c says where each one is read; the answer's data bytes (after "62 <did>") are kept raw in Car.x[] like
// the mode 01 ones. The requests come from OBDb (github.com/OBDb/Mazda-3) and are not all verified on this car.
enum { X_OIL_LEVEL, X_OIL_LIFE, X_OIL_TEMP, X_BATT_SOC, X_ODO,
       X_TIRE_FL, X_TIRE_FR, X_TIRE_RL, X_TIRE_RR, X_TTEMP_FL, X_TTEMP_FR, X_TTEMP_RL, X_TTEMP_RR,
       X_STEER,                                                      // steering wheel angle (DOOM): set by WHEEL FINDER
       X_BRAKE_P, X_BRAKE_SW, X_BRAKE_LT, X_BOO, X_BPA, X_COUNT };   // brake pedal candidates (DOOM); see XREQ
typedef struct { uint16_t tx, did; const char *what; } XReq;   // module (it answers on tx + 8), identifier (0: not known yet), name for logs
extern XReq XREQ[X_COUNT];                            // constant except XREQ[X_STEER], which WHEEL FINDER sets

// Identifier scan (TESTS > OIL SCAN), to find the oil level: the platform reads every mode 22 identifier of the
// engine computer once (7E0, read-only), likely ranges first (scan_did), logs each answer, and keeps those that could
// be an oil level in mm (scan_match). While the scan screen shows (W_SCAN) the kept ones are read again, every 15 s
// during the scan and every 5 s after it: after a drive the oil level creeps up as oil drains back into the pan.
enum { SCAN_IDLE, SCAN_RUNNING, SCAN_WATCHING };
#define SCAN_MAX 200
typedef struct { uint16_t did; uint8_t n; uint8_t b[2], b0[2]; } ScanHit;   // answer length; the value now and when found
int scan_match(const uint8_t *b, int n);              // could these data bytes be an oil level in mm? (shared rule)
int scan_did(int pos);                                // the identifier to read pos'th (0..65535): likely ranges first

// WHEEL FINDER (TESTS): reads every mode 22 identifier in PROBE_RANGES with the wheel straight (reading 0), keeps the
// answers, then reads those again with the wheel half a turn left (1) and right (2). The platform logs all three.
#define PROBE_MAX 200
#define PROBE_NR 6
typedef struct { uint16_t tx, lo, hi; } ProbeRange;   // module and identifiers lo..hi
extern const ProbeRange PROBE_RANGES[PROBE_NR];
typedef struct { uint16_t tx, did; uint8_t n; uint8_t b[3][8]; } ProbeHit;   // answer length (up to 8 kept), data bytes of each reading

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
  Pid x[X_COUNT];                     // mode 22 values (XREQ[]), the same way
  int dtc_state, dtc_seq;             // trouble codes: state of the last read; dtc_seq counts finished reads
  int dtc_clear;                      // result of the last clear: 0 none since the last plain read, 1 accepted, -1 no answer, else -(refusal code)
  int dtc_n; Dtc dtc[DTC_MAX];
  int scan_state, scan_pos, scan_answers, scan_n;    // identifier scan: state, how many read (scan_did order), answered, kept
  ScanHit scan[SCAN_MAX];
  uint32_t xdead;                     // bit i: XREQ[i] was refused 3 times and is not asked again this run
  int probe_busy, probe_done, probe_pos, probe_n;   // WHEEL FINDER: a read is running; readings finished (0-3); identifiers read so far; kept
  ProbeHit probe[PROBE_MAX];
} Car;

void screen_init(uint8_t *y, uint8_t *u, uint8_t *v);  // I420 planes: SW*SH, then two of (SW/2)*(SH/2)
void screen_input(int code);                           // one commander input (only arrives while we are shown)
void screen_draw(const Car *car);                      // draw the current screen into the planes
const char *screen_name(void);                         // name of the screen now showing
// A screen cannot run programs itself (this code is also the simulator). It can ask the platform to: the platform
// calls this after each input and after each frame, and acts on a non-zero answer once.
enum { ACT_NONE, ACT_MIRROR_TEST, ACT_CARPLAY,         // ACT_MIRROR_TEST: run the mirroring experiment (tools/mirror_test.sh); ACT_CARPLAY: CarPlay back on screen
       ACT_READ_DTC, ACT_CLEAR_DTC,                    // read trouble codes into Car.dtc*; clear them (mode 04), then read again
       ACT_SCAN, ACT_SCAN_STOP,                        // start the identifier scan; stop it (or, when done, stop watching)
       ACT_DOOM_START,                                 // start doom again (after it quit, or after a missing WAD was put back)
       ACT_PROBE0, ACT_PROBE1, ACT_PROBE2 };           // WHEEL FINDER: reading 0 (every identifier in PROBE_RANGES), 1 and 2 (the ones that answered)
int screen_action(void);
// What to read from the car. The platform calls this often (also while CarPlay is showing, with shown = 0) and
// asks only for what is wanted: want[pid] = R_SLOW / R_MED / R_FAST for mode 01 values, xwant[X_..] the same for
// mode 22 values, and the return value adds whole sets (W_BOOST: the boost screen's pressure and four
// temperatures, which need car-specific requests). Some values are wanted while hidden too: the fuel totals
// are kept the whole drive. Only ask for values the engine computer offers (Car.sup); every unanswered
// request costs a timeout.
enum { R_OFF, R_SLOW, R_MED, R_FAST };                 // about once a second, about 5 a second, as often as possible (up to 20)
enum { W_BOOST=1, W_SCAN=2 };                          // W_SCAN: read the identifier scan's candidates again
int screen_wants(uint8_t want[256], uint8_t xwant[X_COUNT], int shown);
// Bookkeeping that runs whether or not a screen shows (the fuel totals). Call it with the latest Car every time
// screen_wants is called, and before screen_draw.
void screen_update(const Car *car);
// Totals kept across drives (fuel: trip and tank). The platform passes what it stored last time once at start,
// and every half minute or so asks for new text to store: screen_save returns its length, or 0 if nothing changed.
void screen_load(const char *text);
int screen_save(char *buf, int max);
int screen_select(const char *name);                   // jump to a screen by its name (the simulator uses this after a rebuild)
// DOOM (tools/doom.h). The platform runs the doom process; screens.c turns commander input and the car (steering
// wheel, brake) into DoomIn and draws the picture. Each frame the platform calls screen_doom_in: 1 means
// DOOM wants an exchange (filled in; the platform starts doom first if it is not running), 0 none. It passes
// the latest picture, or NULL with only a status, to screen_doom_out.
enum { DOOM_OFF, DOOM_STARTING, DOOM_RUNNING, DOOM_NO_WAD, DOOM_NO_PROGRAM, DOOM_EXITED };
int screen_doom_in(DoomIn *in, int shown);   // shown: our screen is on the car's display
void screen_doom_out(const DoomOut *o, int status);
#endif
