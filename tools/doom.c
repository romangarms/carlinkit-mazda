// doom: Doom (doomgeneric) driven by gauge over two pipes. Protocol and commander mapping in tools/doom.h.
// Built by tools/build_doom.sh against doomgeneric patched by tools/doomgeneric.patch.py.
//
// Every frame doom renders is one exchange: DG_DrawFrame writes the DoomOut and reads the next DoomIn. A normal
// doomgeneric_Tick renders once; a screen wipe (new level, menu to game) renders once per exchange until it is done.
// main() reads the first DoomIn before loading the WAD, so the first DoomOut comes after the WAD has loaded.
// Usage: doom -iwad /path/DOOM1.WAD [doom args]. Config and savegames go to /tmp/doom (dg_config_dir).
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include "doom.h"            // tools/doom.h (quoted includes look next to this file first)
#include "doomgeneric.h"
#include "doomkeys.h"
#include "doomstat.h"
#include "d_event.h"
#include "d_player.h"
#include "d_ticcmd.h"
#include "m_controls.h"
#include "i_video.h"

extern int messageToPrint;                // m_menu.c
extern boolean messageNeedsInput;

#define TURN_CLICK 2730                   // one knob click: 15 degrees (65536 = 360)
#define TURN_STEP  910                    // ... spread over 3 tics
#define STRAFE_TICS 8
static const int gear_fwd[4] = { -0x19, 0, 0x19, 0x32 };          // back, stop, walk, run
static char *gear_msg[4] = { "SPEED: BACK", "SPEED: STOP", "SPEED: WALK", "SPEED: RUN" };   // tilt down / up

const char *dg_config_dir = "/tmp/doom/";   // m_config.c (patched) puts default.cfg and savegames here
static int out_fd = 1;
static DoomIn in;                         // the last DoomIn (flags, turn, move stay live until the next one)
static DoomOut out;
static unsigned frames;

// level-mode input state, used by the ticcmd hooks
static int gear = 1, turn_rem, strafe_tics, strafe_dir, use_tics, fire_held, next_weapon, accel_tics;
static void *last_mo;

// key events for doom's responders; a key's up comes one poll after its down
static struct { unsigned char key, down; unsigned gen; } kq[64];
static int kn;
static unsigned gen;

static void key(int k) {
  if (kn > 62) return;
  unsigned g = kn && kq[kn-1].gen > gen ? kq[kn-1].gen : gen;        // after whatever is queued
  kq[kn].key = k; kq[kn].down = 1; kq[kn++].gen = g;
  kq[kn].key = k; kq[kn].down = 0; kq[kn++].gen = g + 1;
}
static int key_queued(int k) { for (int i = 0; i < kn; i++) if (kq[i].key == k) return 1; return 0; }

int DG_GetKey(int *pressed, unsigned char *k) {
  for (int i = 0; i < kn; i++) if (kq[i].gen <= gen) {
    *pressed = kq[i].down; *k = kq[i].key;
    memmove(kq + i, kq + i + 1, (--kn - i) * sizeof kq[0]);
    return 1;
  }
  gen++;                                  // end of this poll
  return 0;
}

static int level_mode(void) { return gamestate == GS_LEVEL && !menuactive && !demoplayback && !paused; }

int DG_NextWeaponHook(void) { int r = next_weapon && level_mode(); next_weapon = 0; return r; }

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void DG_TiccmdHook(ticcmd_t *cmd) {
  player_t *p = &players[consoleplayer];
  if ((void *)p->mo != last_mo) { last_mo = p->mo; gear = 1; turn_rem = strafe_tics = use_tics = 0; }  // new level, new game, respawn
  if (!level_mode()) {                    // menus, title, intermission: no analog input
    turn_rem = strafe_tics = use_tics = 0;
    if (accel_tics) { accel_tics--; cmd->buttons |= BT_ATTACK | BT_USE; }   // press skips the intermission counts
    return;
  }
  accel_tics = 0;
  int step = clamp(turn_rem, -TURN_STEP, TURN_STEP); turn_rem -= step;
  int turn = cmd->angleturn + step + (in.flags & DF_STEER ? in.turn : 0);
  cmd->angleturn = clamp(turn, -32768, 32767);
  int fwd = gear_fwd[gear];
  if ((in.flags & DF_PEDAL) && in.move) fwd = clamp(in.move, -100, 100) * 0x32 / 100;
  cmd->forwardmove = fwd;
  if (strafe_tics) { strafe_tics--; cmd->sidemove = strafe_dir * 0x28; }
  int fire = fire_held || (in.flags & DF_BRAKE);
  if (fire) cmd->buttons |= BT_ATTACK;
  if (use_tics) { use_tics--; cmd->buttons |= BT_USE; }
  if (fire && p->playerstate == PST_DEAD) cmd->buttons |= BT_USE;            // press respawns
}

static void apply(int ev) {
  int menu = !level_mode(), yn = menuactive && messageToPrint && messageNeedsInput;
  switch (ev) {
  case DK_KNOB_L: if (menu) key(key_menu_up);   else turn_rem += TURN_CLICK; break;
  case DK_KNOB_R: if (menu) key(key_menu_down); else turn_rem -= TURN_CLICK; break;
  case DK_PRESS:
    if (!menu) { fire_held = 1; break; }
    key(yn ? key_menu_confirm : key_menu_forward);
    if (!menuactive && (gamestate == GS_INTERMISSION || gamestate == GS_FINALE)) accel_tics = 2;
    break;
  case DK_RELEASE: fire_held = 0; break;
  case DK_BACK:   if (menu) key(yn ? key_menu_abort : key_menu_activate); else use_tics = 2; break;
  case DK_TILT_L: if (menu) key(key_menu_left);  else { strafe_tics = STRAFE_TICS; strafe_dir = -1; } break;
  case DK_TILT_R: if (menu) key(key_menu_right); else { strafe_tics = STRAFE_TICS; strafe_dir = 1; } break;
  case DK_TILT_U: case DK_TILT_D:
    if (menu) { key(ev == DK_TILT_U ? key_menu_up : key_menu_down); break; }
    gear = clamp(gear + (ev == DK_TILT_U ? 1 : -1), 0, 3);
    players[consoleplayer].message = gear_msg[gear];
    break;
  case DK_NAV:   if (!menu) key(key_map_toggle); break;
  case DK_MEDIA: if (!menu) next_weapon = 1; break;
  case DK_PAUSE:
    if (gamestate == GS_LEVEL && !menuactive && !demoplayback && !key_queued(key_menu_activate)) key(key_menu_activate);
    fire_held = 0;
    break;
  }
}

static void io_all(int fd, void *buf, size_t n, int wr) {
  char *p = buf;
  while (n) {
    ssize_t r = wr ? write(fd, p, n) : read(fd, p, n);
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) {
      if (r < 0) fprintf(stderr, "doom: pipe %s: %s\n", wr ? "write" : "read", strerror(errno));
      exit(0);                            // gauge went away
    }
    p += r; n -= r;
  }
}

static void read_in(void) {
  io_all(0, &in, sizeof in, 0);
  if (in.magic != DOOM_IN_MAGIC) { fprintf(stderr, "doom: bad DoomIn magic %08x\n", in.magic); exit(1); }
  if (in.n > DOOM_EV_MAX) in.n = DOOM_EV_MAX;
}

void DG_DrawFrame(void) {
  player_t *p = &players[consoleplayer];
  int lvl = gamestate == GS_LEVEL && !demoplayback;
  out.magic = DOOM_OUT_MAGIC;
  out.state = (!level_mode() ? DS_MENU : 0) | (lvl ? DS_LEVEL : 0) | (lvl && automapactive ? DS_AUTOMAP : 0)
            | (lvl && p->playerstate == PST_DEAD ? DS_DEAD : 0);
  out.gear = gear;
  out.health = lvl ? clamp(p->health, 0, 255) : 0;
  for (int i = 0; i < 256; i++) { out.pal[3*i] = colors[i].r; out.pal[3*i+1] = colors[i].g; out.pal[3*i+2] = colors[i].b; }
  memcpy(out.pix, I_VideoBuffer, sizeof out.pix);
  io_all(out_fd, &out, sizeof out, 1);
  frames++;
  read_in();
  for (int i = 0; i < in.n; i++) apply(in.ev[i]);
}

void DG_Init(void) {}
void DG_SetWindowTitle(const char *title) { (void)title; }
void DG_SleepMs(uint32_t ms) { usleep(ms * 1000); }
uint32_t DG_GetTicksMs(void) {
  struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

int main(int argc, char **argv) {
  out_fd = dup(1);                        // DoomOut goes here; everything doom prints goes to stderr
  dup2(2, 1);
  setvbuf(stdout, NULL, _IOLBF, 0);
  mkdir("/tmp/doom", 0755);
  char **av = calloc(argc + 4, sizeof *av); int ac = 0, mb = 0;
  for (int i = 0; i < argc; i++) { av[ac++] = argv[i]; if (!strcmp(argv[i], "-mb")) mb = 1; }
  av[ac++] = "-nogui";                    // I_Error would otherwise try zenity
  if (!mb) { av[ac++] = "-mb"; av[ac++] = "12"; }
  read_in();                              // the first DoomIn; its events come before doom exists and are dropped
  doomgeneric_Create(ac, av);             // loads the WAD, then renders (and answers) the first frame
  for (;;) {
    unsigned f = frames;
    doomgeneric_Tick();
    if (f == frames) DG_DrawFrame();      // nothing rendered: answer anyway
  }
}
