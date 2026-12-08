// Simulator side of tools/screens.c: compiled to WebAssembly by sim/build.sh and driven by sim/index.html.
// It owns the picture planes, feeds the screen a Car made of whatever the page's sliders say, and
// converts the result to RGBA for a canvas. No encoder and no OBD here: this shows what a screen draws.
#include <string.h>
#include "../tools/screen.h"
#define EXPORT(n) __attribute__((export_name(#n)))
static uint8_t Y[SW*SH],U[SW*SH/4],V[SW*SH/4],RGBA[SW*SH*4];
static Car car;
EXPORT(sim_init) void sim_init(void){ memset(&car,0,sizeof car); for(int i=0;i<T_COUNT;i++)car.tile[i]=NOVAL; screen_init(Y,U,V); }
// field: 0 have, 1 boost psi, 2..5 the four temperatures (deg F, or -9999), 6 clock_ok, 7 hour, 8 minute
EXPORT(sim_set) void sim_set(int field,double v){ if(field==0)car.have=v!=0; else if(field==1)car.boost_psi=v; else if(field>=2&&field<2+T_COUNT)car.tile[field-2]=(int)v;
  else if(field==6)car.clock_ok=v!=0; else if(field==7)car.hour=(int)v; else if(field==8)car.minute=(int)v; }
static char status[48]; EXPORT(sim_status_buf) char*sim_status_buf(void){ return status; }       // page writes a C string here, then calls sim_frame
static int last_action; EXPORT(sim_input) void sim_input(int code){ screen_input(code); int a=screen_action(); if(a)last_action=a; }
EXPORT(sim_action) int sim_action(void){ int a=last_action; last_action=0; return a; }      // what the screen asked the platform to do, if anything
EXPORT(sim_name) const char*sim_name(void){ return screen_name(); }
static uint8_t clamp(int v){ return v<0?0:v>255?255:v; }
EXPORT(sim_frame) uint8_t*sim_frame(double t){ car.t=t; memcpy(car.status,status,sizeof car.status); car.status[sizeof car.status-1]=0; screen_draw(&car);
  for(int j=0;j<SH;j++)for(int i=0;i<SW;i++){ int y=Y[j*SW+i]-16,u=U[(j/2)*(SW/2)+i/2]-128,v=V[(j/2)*(SW/2)+i/2]-128; uint8_t*p=RGBA+4*(j*SW+i);
    p[0]=clamp((298*y+409*v+128)>>8); p[1]=clamp((298*y-100*u-208*v+128)>>8); p[2]=clamp((298*y+516*u+128)>>8); p[3]=255; }
  return RGBA; }
// After a live rebuild the page asks to return to the screen it was showing: it writes the name to sim_scratch(), then
// calls sim_select(), which tilts through the screens until the name matches. Returns 1 if it got there.
static char scratch[64]; EXPORT(sim_scratch) char*sim_scratch(void){ return scratch; }
EXPORT(sim_select) int sim_select(void){ scratch[sizeof scratch-1]=0; for(int i=0;i<64&&strcmp(screen_name(),scratch);i++)screen_input(IN_TILT_RIGHT);
  screen_action(); return !strcmp(screen_name(),scratch); }
