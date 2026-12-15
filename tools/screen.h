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
       IN_NAV=0x10001, IN_MEDIA=0x10002, IN_OTHER_KEY=0x10003,      // our own numbers for the keys that open an app in CarPlay
       IN_EJECT=0x10004 };                                             // our own: Back held 5 s (mitm times it): open EJECT

// One standard OBD-II value (mode 01) as the engine computer last gave it: the data bytes after "41 <pid>", kept
// raw so each screen decodes what it shows. n = 0: never read. t: when it arrived, on the same clock as Car.t.
typedef struct { uint8_t n; uint8_t b[11]; double t; } Pid;
// A trouble code: code is the two bytes as sent (top two bits P/C/B/U, then the digits), kind DTC_STORED.., ecu 0 engine, 1 transmission.
// mod: 0 for the OBD-II codes of those two, else the address of the module it came from by UDS 19 (TROUBLE CODES asks
// every module), with ft its failure type byte (what is wrong: 11 short to ground, 87 message missing, ..)
typedef struct { uint16_t code; uint8_t kind, ecu; uint16_t mod; uint8_t ft; } Dtc;
enum { DTC_STORED, DTC_PENDING, DTC_PERMANENT };                 // modes 03, 07, 0A
enum { DTC_IDLE, DTC_BUSY, DTC_DONE, DTC_FAILED };               // Car.dtc_state
#define DTC_MAX 64

// Car-specific values: mode 22 ("read data by identifier") from any module, asked for by index (X_...). XREQ[] in
// screens.c says where each one is read; the answer's data bytes (after "62 <did>") are kept raw in Car.x[] like
// the mode 01 ones. The requests come from OBDb (github.com/OBDb/Mazda-3) and are not all verified on this car.
enum { X_OIL_LEVEL, X_OIL_TEMP, X_OIL_P, X_BATT_SOC, X_BATT_V, X_BATT_I, X_ODO, X_RDIFF_T,   // CAR
       X_TIRE_FL, X_TIRE_FR, X_TIRE_RL, X_TIRE_RR, X_TTEMP_FL, X_TTEMP_FR, X_TTEMP_RL, X_TTEMP_RR,
       X_STEER,                                                      // steering wheel angle (DOOM)
       X_BRAKE_P, X_BRAKE_SW, X_BRAKE_LT, X_BOO, X_BPA,              // brake pedal candidates (DOOM); see XREQ
       X_AC,                                                         // A/C compressor on: not read since 2026-12-14 (FUEL's tips and pie went)
       X_GEAR, X_LEVER, X_LINE_P, X_TURBINE, X_TCC, X_TCC_SLIP, X_TQ_ACT,   // POWER, drivetrain: transmission and torque converter,
       X_COUPLING, X_WH_FR, X_WH_FL, X_WH_RR, X_WH_RL,               //   rear coupling, the four wheel speeds
       X_BOOST_AIR_T, X_CAC_T, X_MCT, X_FAN,                 // POWER, powertrain: the air path and the radiator fan
       X_OUT_T,                                                      // outside air from the bumper sensor (01 46 follows the intake)
       X_YAW, X_LATG, X_LATG2,                                       // BOOST's G meter: ABS module yaw rate, and its lateral g (two candidates)
       X_COUNT };
// module (it answers on tx + 8), identifier (0: not known yet), name for logs, mode: 0 is 22 (two-byte identifier),
// 0x21 is Mazda's older "read data by local identifier" (one byte: the low byte of did)
typedef struct { uint16_t tx, did; const char *what; uint8_t mode; } XReq;
extern XReq XREQ[X_COUNT];

// TESTS > SCAN: one module that answered the scan. tx: the address asked, rx: the address the answer came from,
// code: 0 it answered Tester Present, else the refusal code of its 7F answer (a module is there either way);
// id: what it says it is (a Mazda part number such as "BCKA-67-5X0" where it gives one), "" until asked or if it would not say
typedef struct { uint16_t tx, rx; uint8_t code; char id[16]; } ScanHit;
// RADAR: one alert from the DS1: band as sent, upper case ("K", "KA", "X", a laser band ..), frequency in GHz as sent
// ("24.1230"), strength (1-3 seen so far), loud 1 / 0 muted (by its auto mute, a button, or us)
typedef struct { char band[8], freq[12]; int rssi, loud; } Ds1Alert;
#define DS1_AN 4
#define SCAN_MAX 48
enum { SCAN_IDLE, SCAN_BUSY, SCAN_DONE, SCAN_FAILED, SCAN_NAMING, SCAN_PROBING };   // Car.scan_state; SCAN_NAMING: after the sweep, asking each module found who it is; SCAN_PROBING: reading the values of a few (scan_at: index in scan[] << 12 | step of 512)
enum { T_COOLANT, T_OIL, T_TRANS, T_IAT2, T_COUNT };
enum { STICK_IN_USE, STICK_WAIT, STICK_SAFE, STICK_BUSY, STICK_NONE };   // Car.stick: waiting for read-only; read-only (pull it); still writable after 10 s; no stick
#define SPD_N 32                      /* speed readings kept: pid[0x0D] holds only the last, and speed arrives up to twice a frame */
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
  int dtc_mods;                       // modules that answered the last read's UDS 19 (besides engine and transmission)
  uint64_t xdead;                     // bit i: XREQ[i] was refused 3 times and is not asked again this run
  uint32_t xkey[X_COUNT];             // tx<<16|did of the request that x[i] and xno[i] belong to (XREQ[i] can change)
  uint8_t xno[X_COUNT];               // the last ask of XREQ[i]: 0 answered (or not asked yet), 1 refused, 2 no answer
  int stick;                          // after ACT_EJECT: STICK_.. (0 while not asked)
  int spd_n; double spd_t[SPD_N]; uint8_t spd_kmh[SPD_N];   // every 01 0D answer, oldest first: spd_n so far, the newest at (spd_n-1)%SPD_N
  // RADAR (docs/radar.md): the Radenso DS1 over Bluetooth, while radar = on in settings.txt
  int ds1, ds1_alerts; char ds1_last[48];   // DS1_..; alerts this drive; the newest ("KA 34.712 STRENGTH 5")
  int ds1_n; Ds1Alert ds1_a[DS1_AN];        // the alerts now, as the DS1 lists them (only while DS1_CONNECTED)
  char ds1_cam[12]; int ds1_cam_dist, ds1_cam_limit;   // the etc line: a camera ahead from its GPS database: type ("" none: SPEEDCAM, REDLIGHT, USERMARK, ..), distance and limit as sent (NOVAL unknown)
  char ds1_flag[12];                        // OVERSPEED, LOWBATT or ""
  int ds1_mute, ds1_volume;                 // DS1M_..; the DS1's volume 0-9 (-1 unknown)
  int ds1_set_n; uint8_t ds1_set[128];      // the DS1's settings bytes as last read (81 on firmware 1.21; docs/radar.md), 0 = not read
  // the car's own GPS (NMEA $GPRMC from the head unit, about once a second, through mitm); gps_t on Car.t's clock, <0 never
  double gps_t, gps_lat, gps_lon, gps_kn, gps_course;
  // the phone's song (iAP2 NowPlayingInfo through mitm, ASCII): np_seq counts changes, np_t when the last came, on Car.t's clock (<0 never)
  char np_title[64], np_artist[64]; int np_seq; double np_t;
  int scan_state, scan_at, scan_n; ScanHit scan[SCAN_MAX];   // TESTS > SCAN (ACT_SCAN): SCAN_.., the address being asked (SCAN_NAMING: the index in scan[]), the modules found
  int hu_sweep;                             // the head unit sweep that runs while driving (gauge.c hu_bg): per mille done, 1000 = finished
} Car;
enum { DS1_OFF, DS1_LOOKING, DS1_CONNECTED, DS1_FAILED };   // Car.ds1: radar off in settings; looking for the detector; linked; ds1test missing or quit
enum { DS1M_NONE, DS1M_MUTE, DS1M_VOLUME };                  // Car.ds1_mute: not muted by us; muted with BTreqMUTE; volume turned to 0 until the alerts end

void screen_init(uint8_t *y, uint8_t *u, uint8_t *v);  // I420 planes: SW*SH, then two of (SW/2)*(SH/2)
void screen_input(int code);                           // one commander input (only arrives while we are shown)
void screen_draw(const Car *car);                      // draw the current screen into the planes
const uint8_t *screen_dirty(void);                     // per 16x16 block, (SW/16)*(SH/16) row by row: 1 if drawn into since
void screen_dirty_clear(void);                         //   the last screen_dirty_clear (the encoder skips the rest unseen)
const char *screen_name(void);                         // name of the screen now showing
// A screen cannot run programs itself (this code is also the simulator). It can ask the platform to: the platform
// calls this after each input and after each frame, and acts on a non-zero answer once.
enum { ACT_NONE, ACT_CARPLAY,                          // ACT_CARPLAY: CarPlay back on screen
       ACT_READ_DTC, ACT_CLEAR_DTC,                    // read trouble codes into Car.dtc*; clear them (mode 04), then read again
       ACT_DOOM_START,                                 // start doom again (after it quit, or after a missing WAD was put back)
       ACT_MIRROR,                                     // MIRROR: stop CarPlay on the phone so it can start Screen Mirroring (docs/airplay.md)
       ACT_SETTINGS,                                   // SETTINGS changed one: store screen_settings_save's text, apply what can be applied now
       ACT_EJECT, ACT_EJECT_CANCEL,                    // EJECT: stop writing to the stick and make it read-only, whatever the engine does; and undo that
       ACT_RADAR_MUTE,                                 // RADAR: mute the alerts showing now (as the steering wheel's hang-up button does)
       ACT_RADAR_SET,                                  // RADAR's DETECTOR page: write one DS1 setting (screen_radar_setting says which)
       ACT_RADAR_LOCK,                                 // RADAR: lock the alerts now out (the DS1's mute memory); screens.c has noted the place
       ACT_SCAN };                                     // TESTS > SCAN: ask every 11-bit address 700-7FF which modules are there (Car.scan*)
int screen_action(void);
void screen_mirror_refused(void);                      // ACT_MIRROR was not carried out: no AirPlay receiver is running
void screen_radar_setting(int *num, int *val);         // after ACT_RADAR_SET: the DS1 setting number and its new value
void screen_radar_lock(void);                          // the wheel's hang-up pressed twice during an alert: note the alerts now as locked out
                                                       //   here (the platform asks the DS1 itself; no ACT_RADAR_LOCK follows)
// The area risk map for AREA RISK (tools/risk_map.py), one whole-degree tile at a time: RISK_N x RISK_N scores 0-100,
// row 0 at the south, for the tile whose south-west corner is (lat0, lon0). cells NULL: there is no map there. The
// screens keep a few tiles and drop the one unused longest; screen_risk_has says whether a tile is held (1) or not (0).
#define RISK_N 360
void screen_risk_tile(int lat0, int lon0, const unsigned char *cells);
int screen_risk_has(int lat0, int lon0);
// settings.txt on the stick (docs/stick.md): the platform passes the file's text once at start ("" if there is none),
// and on ACT_SETTINGS stores what screen_settings_save gives (its length; 0 if it did not fit). screen_setting tells
// the platform one value: 1 on, 0 off, -1 no such setting. Settings are on until the file says otherwise.
void screen_settings_load(const char *text);
int screen_settings_save(char *buf, int max);
int screen_setting(const char *key);
// What to read from the car. The platform calls this often (also while CarPlay is showing, with shown = 0) and
// asks only for what is wanted: want[pid] = R_SLOW / R_MED / R_FAST for mode 01 values, xwant[X_..] the same for
// mode 22 values, and the return value adds whole sets (W_BOOST: the boost screen's pressure and four
// temperatures, which need car-specific requests; W_TEMPS: only the four temperatures, slower, for the header). Some values are wanted while hidden too: the fuel totals
// are kept the whole drive. Only ask for values the engine computer offers (Car.sup); every unanswered
// request costs a timeout.
enum { R_OFF, R_SLOW, R_MED, R_FAST };                 // about once a second, about 5 a second, as often as possible (up to 20)
enum { W_BOOST=1, W_TEMPS=2 };
int screen_wants(uint8_t want[256], uint8_t xwant[X_COUNT], int shown);
// Bookkeeping that runs whether or not a screen shows (the fuel totals). Call it with the latest Car every time
// screen_wants is called, and before screen_draw.
void screen_update(const Car *car);
// Totals kept across drives (fuel: trip and tank). The platform passes what it stored last time once at start,
// and every half minute or so asks for new text to store: screen_save returns its length, or 0 if nothing changed.
void screen_load(const char *text);
int screen_save(char *buf, int max);
const char *screen_event(void);                       // a line for the platform's log (a fuel fill-up), or NULL; once each
int screen_select(const char *name);                   // jump to a screen by its name (the simulator uses this after a rebuild)
// DOOM (tools/doom.h). The platform runs the doom process; screens.c turns commander input and the car (steering
// wheel, brake) into DoomIn and draws the picture. Each frame the platform calls screen_doom_in: 1 means
// DOOM wants an exchange (filled in; the platform starts doom first if it is not running), 0 none. It passes
// the latest picture, or NULL with only a status, to screen_doom_out.
enum { DOOM_OFF, DOOM_STARTING, DOOM_RUNNING, DOOM_NO_WAD, DOOM_NO_PROGRAM, DOOM_EXITED };
int screen_doom_in(DoomIn *in, int shown);   // shown: our screen is on the car's display
void screen_doom_out(const DoomOut *o, int status);
#endif
