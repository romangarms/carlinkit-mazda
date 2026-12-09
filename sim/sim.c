// Simulator side of tools/screens.c: compiled to WebAssembly by sim/build.sh and driven by sim/index.html.
// It owns the picture planes, feeds the screen a Car made of whatever the page's sliders say, and
// converts the result to RGBA for a canvas. No encoder and no OBD here: this shows what a screen draws.
// It also plays the engine computer: the mode 01 values this Mazda offers, made up from the sliders, the mode 22
// values in XREQ (tires, odometer, ...), and trouble codes that can be read and cleared.
// For DOOM it plays the steering wheel (760 22 2B0A, for WHEEL FINDER to find) and a brake (760 22 2B0D) from the
// page's controls, and stands in
// for the doom process: no game, a striped room that turns, moves and flashes the way the game would be told to.
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include "../tools/screen.h"
#define EXPORT(n) __attribute__((export_name(#n)))
static uint8_t Y[SW*SH],U[SW*SH/4],V[SW*SH/4],RGBA[SW*SH*4];
static Car car;
static double scan_t0, mph, rpm, fuel_pct=62, tire_psi=36, odo_km=23456, odo_t=-1, wheel_deg; static int has_codes, cleared, brake;
// what this car answers to 01 00, 01 20, .. 01 80 (logged on the real car)
static const uint8_t SUP[5][4]={{0xfe,0x7f,0xb8,0x13},{0xa0,0x17,0xf0,0x11},{0xfe,0xd0,0x8c,0x81},{0x67,0x18,0x00,0x01},{0x02,0x04,0x00,0x0d}};
EXPORT(sim_init) void sim_init(void){ memset(&car,0,sizeof car); for(int i=0;i<T_COUNT;i++)car.tile[i]=NOVAL; car.sup_n=5; memcpy(car.sup,SUP,sizeof SUP); screen_init(Y,U,V); }
// field: 0 have, 1 boost psi, 2..5 the four temperatures (deg F, or -9999), 6 clock_ok, 7 hour, 8 minute,
// 9 speed (mph), 10 rpm, 11 the car has trouble codes (changing it brings cleared codes back), 12 fuel level (%),
// 13 tire pressure (psi; the four tires differ a little from it), 14 steering wheel (degrees, + left), 16 brake pedal down
EXPORT(sim_set) void sim_set(int field,double v){ if(field==0)car.have=v!=0; else if(field==1)car.boost_psi=v; else if(field>=2&&field<2+T_COUNT)car.tile[field-2]=(int)v;
  else if(field==6)car.clock_ok=v!=0; else if(field==7)car.hour=(int)v; else if(field==8)car.minute=(int)v;
  else if(field==9)mph=v; else if(field==10)rpm=v; else if(field==11){ if((v!=0)!=has_codes)cleared=0; has_codes=v!=0; }
  else if(field==12)fuel_pct=v; else if(field==13)tire_psi=v; else if(field==14)wheel_deg=v; else if(field==16)brake=v!=0; }
static char status[48]; EXPORT(sim_status_buf) char*sim_status_buf(void){ return status; }       // page writes a C string here, then calls sim_frame

static int sim_probe(int tx,int did,uint8_t*b);            // WHEEL FINDER's made-up module, further down
// ---- the engine computer
static int offered(int p){ int k=(p-1)/32,b=(p-1)%32; return p>0&&k<car.sup_n&&(car.sup[k][b/8]>>(7-b%8)&1); }
static int clampi(double v,int lo,int hi){ return v<lo?lo:v>hi?hi:(int)v; }
static void set(int p,int n,const int*b,double t){ Pid*d=&car.pid[p]; d->n=(uint8_t)n; for(int i=0;i<n&&i<11;i++)d->b[i]=(uint8_t)b[i]; d->t=t; }
#define SETB(p,...) do{ static const int n_=sizeof((int[]){__VA_ARGS__})/sizeof(int); int b_[]={__VA_ARGS__}; set(p,n_,b_,t); }while(0)
#define W16(v) clampi(v,0,65535)>>8, clampi(v,0,65535)&255
static int codes_now(void){ return has_codes&&!cleared; }
// plausible answers for every offered value, from the sliders plus slow wobbles
static void fill(double t){
  double ckph=mph*1.609, kpa=fmax(20,101.3+car.boost_psi*6.895), load=rpm>0?fmin(100,kpa/2.2):0, w=sin(t*1.3), w2=sin(t*0.37);
  double cool=car.tile[T_COOLANT]==NOVAL?90:(car.tile[T_COOLANT]-32)*5/9.0, iat=car.tile[T_IAT2]==NOVAL?30:(car.tile[T_IAT2]-32)*5/9.0;
  double maf=rpm/1000*kpa/101.3*14, thr=rpm>0?fmin(100,8+load*0.8):0, rail=rpm>0?(rpm>3000?1800:1100)+60*w:0;   // rail in 10 kPa
  int mil=codes_now();
  for(int p=1;p<=0xA0;p++){ if(p%32==0||!offered(p))continue;
    switch(p){
    case 0x01: SETB(p,(mil?0x80|1:0),0x07,0x65,0x00); break;
    case 0x02: SETB(p,mil?0x03:0,mil?0x01:0); break;
    case 0x03: SETB(p,rpm>0?(car.boost_psi>12?4:2):0,0); break;
    case 0x04: SETB(p,clampi(load*2.55,0,255)); break;
    case 0x05: SETB(p,clampi(cool+40,0,255)); break;
    case 0x06: SETB(p,clampi(128+5*w,0,255)); break;
    case 0x07: SETB(p,131); break;
    case 0x0A: SETB(p,clampi(rpm>0?110+3*w:0,0,255)); break;
    case 0x0B: SETB(p,clampi(kpa,0,255)); break;
    case 0x0C: SETB(p,W16(rpm*4)); break;
    case 0x0D: SETB(p,clampi(ckph,0,255)); break;
    case 0x0E: SETB(p,clampi((12+6*w-car.boost_psi*0.3+64)*2,0,255)); break;
    case 0x0F: SETB(p,clampi(iat+40,0,255)); break;
    case 0x10: SETB(p,W16(maf*100)); break;
    case 0x11: SETB(p,clampi(thr*2.55,0,255)); break;
    case 0x13: SETB(p,0x03); break;
    case 0x14: SETB(p,clampi(90+80*w,0,255),0xFF); break;
    case 0x15: SETB(p,clampi(140+10*w2,0,255),clampi(128+2*w2,0,255)); break;
    case 0x1C: SETB(p,1); break;
    case 0x1F: SETB(p,W16(rpm>0?t:0)); break;
    case 0x21: SETB(p,0,mil?14:0); break;
    case 0x23: SETB(p,W16(rail)); break;
    case 0x2C: SETB(p,clampi(rpm>0?20+10*w2:0,0,255)); break;
    case 0x2E: SETB(p,clampi(rpm>0?50+20*w2:0,0,255)); break;
    case 0x2F: SETB(p,clampi(fuel_pct*2.55+2*w2,0,255)); break;
    case 0x30: SETB(p,cleared?0:12); break;
    case 0x31: SETB(p,W16(cleared?0:555)); break;
    case 0x32: SETB(p,W16(65536-480+40*w)); break;
    case 0x33: SETB(p,101); break;
    case 0x34: { double lam=car.boost_psi>12?0.82:1.0+0.01*w; double ma=car.boost_psi>12?-0.6:0.02*w; SETB(p,W16(lam*32768),W16((ma+128)*256)); break; }
    case 0x3C: SETB(p,W16(((rpm>0?620+40*w2:200)+40)*10)); break;
    case 0x41: SETB(p,0x00,0x07,0x65,0x00); break;
    case 0x42: SETB(p,W16((rpm>0?14.2+0.05*w:12.4)*1000)); break;
    case 0x43: SETB(p,W16(load*2.55*kpa/101.3)); break;
    case 0x44: SETB(p,W16((car.boost_psi>12?0.82:1.0)*32768)); break;
    case 0x45: SETB(p,clampi(thr*2.4,0,255)); break;
    case 0x46: SETB(p,62); break;
    case 0x47: SETB(p,clampi((thr*0.8+18)*2.55,0,255)); break;
    case 0x49: SETB(p,clampi((thr*0.8+15)*2.55,0,255)); break;
    case 0x4A: SETB(p,clampi((thr*0.4+7)*2.55,0,255)); break;
    case 0x4C: SETB(p,clampi(thr*2.5,0,255)); break;
    case 0x51: SETB(p,1); break;
    case 0x55: SETB(p,clampi(128+2*w2,0,255),128); break;
    case 0x56: SETB(p,126,128); break;
    case 0x59: SETB(p,W16(rail)); break;
    case 0x62: SETB(p,clampi(125+load*0.9,0,255)); break;
    case 0x63: SETB(p,W16(420)); break;
    case 0x66: SETB(p,0x01,W16(maf*32),0,0); break;
    case 0x67: SETB(p,0x01,clampi(cool+40,0,255),0); break;
    case 0x68: SETB(p,0x03,clampi(iat+28,0,255),clampi(iat+40,0,255),0,0,0,0); break;   // before and after the intercooler
    case 0x6C: SETB(p,0x03,clampi(thr*2.5,0,255),clampi(thr*2.45,0,255),0,0); break;
    case 0x6D: SETB(p,0x03,W16(rail),W16(rail-8*w),0,0,0,0,0,0); break;
    case 0x87: SETB(p,0x01,W16(kpa*32),0,0); break;
    case 0x8E: SETB(p,clampi(125-12-4*w2,0,255)); break;
    case 0x9D: SETB(p,W16(maf/14.7/0.02*(car.boost_psi>12?1.2:1)),W16(maf/14.7/0.02)); break;
    case 0x9E: SETB(p,W16(maf*1.07*3.6*5)); break;
    default: SETB(p,0); break;
    } }
  // mode 22 values (XREQ in screens.c), the way the car would answer
  if(odo_t>=0)odo_km+=ckph*(t-odo_t)/3600; odo_t=t;
  static const double tire_off[4]={0.2,-0.4,-1.0,-0.6};
  for(int i=0;i<X_COUNT;i++){ if(!XREQ[i].did)continue; Pid*d=&car.x[i]; d->t=t; d->n=1;
    if(i==X_STEER){ uint8_t b[8]={0}; int n=sim_probe(XREQ[i].tx,XREQ[i].did,b); memcpy(d->b,b,8); d->n=(uint8_t)n; continue; }
    if(i==X_BRAKE_P){ int v=brake?1800:40+(int)(3*w); d->b[0]=(uint8_t)(v>>8); d->b[1]=(uint8_t)v; d->n=2; continue; }
    if(i>X_STEER){ d->n=0; car.xdead|=1u<<i; continue; }               // the other candidates: refused, as most will be on the car
    if(i>=X_TIRE_FL&&i<=X_TIRE_RR)d->b[0]=clampi((tire_psi+tire_off[i-X_TIRE_FL]+0.05*w2)*5,0,253);
    else if(i>=X_TTEMP_FL&&i<=X_TTEMP_RR)d->b[0]=clampi(21+mph/10+i-X_TTEMP_FL+50,0,253);
    else if(i==X_OIL_LEVEL)d->b[0]=71;
    else if(i==X_OIL_LIFE)d->b[0]=62;
    else if(i==X_BATT_SOC)d->b[0]=clampi(rpm>0?86:78,0,100);
    else if(i==X_OIL_TEMP){ double o=car.tile[T_OIL]==NOVAL?95:(car.tile[T_OIL]-32)*5/9.0; int v=clampi((o+40)*100,0,65535); d->b[0]=v>>8; d->b[1]=v&255; d->n=2; }
    else if(i==X_ODO){ int k=(int)odo_km; d->b[0]=k>>16; d->b[1]=k>>8; d->b[2]=k; d->n=3; } }
}
// WHEEL FINDER: a module 760 with a few identifiers in the probed ranges; 2B0A is the wheel in tenths of a degree
static int sim_probe(int tx,int did,uint8_t*b){ if(tx!=0x760)return 0;
  if(did==0x2B0A){ int v=(int)(wheel_deg*10); b[0]=(uint8_t)(v>>8); b[1]=(uint8_t)v; b[2]=0; return 3; }
  if(did==0x2B0D){ int v=brake?1800:40; b[0]=(uint8_t)(v>>8); b[1]=(uint8_t)v; return 2; }
  if(did==0x3302){ b[0]=0x1E; b[1]=0x78; return 2; }                                    // the constant the real car gives
  if(did%23)return 0; b[0]=(uint8_t)did; b[1]=(uint8_t)(did*7); b[2]=(uint8_t)(car.t*5); return 3; }  // the last byte counts up
static int probe_job; static double probe_at;
static void probe_step(void){ if(!probe_job||car.t<probe_at)return; int k=probe_job-ACT_PROBE0; uint8_t b[8];
  if(!k){ car.probe_n=0; car.probe_pos=0; for(int r=0;r<PROBE_NR;r++)for(int did=PROBE_RANGES[r].lo;did<=PROBE_RANGES[r].hi;did++){ car.probe_pos++; memset(b,0,8);
      int n=sim_probe(PROBE_RANGES[r].tx,did,b); if(n&&car.probe_n<PROBE_MAX){ ProbeHit*h=&car.probe[car.probe_n++]; memset(h,0,sizeof*h); h->tx=PROBE_RANGES[r].tx; h->did=(uint16_t)did; h->n=(uint8_t)n; memcpy(h->b[0],b,n); } } }
  else for(int i=0;i<car.probe_n;i++){ ProbeHit*h=&car.probe[i]; sim_probe(h->tx,h->did,b); memcpy(h->b[k],b,h->n); }
  car.probe_busy=0; car.probe_done=k+1; probe_job=0; }
// trouble codes: a read or clear takes a moment, like on the car
static int doom_on;                                       // the doom stand-in has started (further down)
static int dtc_job; static double dtc_at;                 // 0 none, ACT_READ_DTC or ACT_CLEAR_DTC; when it finishes
// identifier scan: a made-up engine computer. About one identifier in 37 answers; 22 05C3 is planted as the oil level,
// 62 mm and creeping up 1 mm a minute from the start of the scan (as after a drive). The real scan takes 10-15
// minutes; this one 20 s.
#define SIM_OIL_DID 0x05C3
static int sim_did(int did,double t,uint8_t*b){ unsigned h=(unsigned)did*2654435761u;
  if(did==SIM_OIL_DID){ b[0]=(uint8_t)(62+(t-scan_t0)/60); return 1; }
  if(h%37)return 0; int n=1+(h>>8)%3; for(int i=0;i<n;i++)b[i]=(uint8_t)(h>>(8*i+4)); return n; }
static void scan_step(void){ uint8_t b[4];
  if(car.scan_state==SCAN_RUNNING)for(int k=0;k<330&&car.scan_pos<=0xFFFF;k++,car.scan_pos++){ int did=scan_did(car.scan_pos), n=sim_did(did,car.t,b); if(!n)continue; car.scan_answers++;
      if(car.scan_n<SCAN_MAX&&scan_match(b,n)){ ScanHit*h=&car.scan[car.scan_n++]; h->did=(uint16_t)did; h->n=(uint8_t)n; memcpy(h->b,b,n); memcpy(h->b0,b,n); } }
  if(car.scan_state==SCAN_RUNNING&&car.scan_pos>0xFFFF)car.scan_state=SCAN_WATCHING;
  if(car.scan_state!=SCAN_IDLE)for(int i=0;i<car.scan_n;i++){ ScanHit*h=&car.scan[i]; sim_did(h->did,car.t,b); memcpy(h->b,b,h->n); } }
static void act(int a){
  if(a==ACT_SCAN){ car.scan_state=SCAN_RUNNING; car.scan_pos=car.scan_answers=car.scan_n=0; scan_t0=car.t; return; }
  if(a==ACT_DOOM_START){ doom_on=0; return; }
  if(a>=ACT_PROBE0&&a<=ACT_PROBE2){ probe_job=a; probe_at=car.t+(a==ACT_PROBE0?3:0.8); car.probe_busy=1; if(a==ACT_PROBE0)car.probe_done=0; return; }
  if(a==ACT_SCAN_STOP){ car.scan_state=car.scan_state==SCAN_RUNNING?SCAN_WATCHING:SCAN_IDLE; return; }
  if(a!=ACT_READ_DTC&&a!=ACT_CLEAR_DTC)return; dtc_job=a; dtc_at=car.t+(a==ACT_CLEAR_DTC?1.5:0.8); car.dtc_state=DTC_BUSY; }
static void dtc_step(void){ if(!dtc_job||car.t<dtc_at)return;
  if(dtc_job==ACT_CLEAR_DTC){ if(rpm>0)car.dtc_clear=-0x22; else { cleared=1; car.dtc_clear=1; } }   // refused while the engine runs
  else car.dtc_clear=0;
  car.dtc_n=0;
  if(codes_now()){ static const Dtc D[]={{0x0301,DTC_STORED,0},{0x0420,DTC_PENDING,0},{0x0700,DTC_PENDING,1}}; memcpy(car.dtc,D,sizeof D); car.dtc_n=3; }
  car.dtc_state=DTC_DONE; car.dtc_seq++; dtc_job=0; }
// ---- a stand-in for the doom process: gears, turning, walking and firing, drawn as a striped room
static double d_ang, d_pos, d_flash, d_t; static int d_gear=1, d_fire, d_menu=1; static DoomOut dout;
static void doom_step(void){ DoomIn in; if(!screen_doom_in(&in,1)){ d_t=car.t; return; }
  if(!doom_on){ doom_on=1; d_menu=1; screen_doom_out(0,DOOM_STARTING); d_t=car.t; return; }
  double dt=car.t-d_t; if(dt>0.5)dt=0.5; d_t=car.t; int tics=(int)(dt*35+0.5);
  for(int i=0;i<in.n;i++)switch(in.ev[i]){
    case DK_PAUSE: d_menu=1; break; case DK_BACK: if(d_menu)d_menu=0; break; case DK_PRESS: if(d_menu)d_menu=0; else d_fire=1; break; case DK_RELEASE: d_fire=0; break;
    case DK_KNOB_L: if(!d_menu)d_ang+=15; break; case DK_KNOB_R: if(!d_menu)d_ang-=15; break;
    case DK_TILT_U: if(!d_menu&&d_gear<3)d_gear++; break; case DK_TILT_D: if(!d_menu&&d_gear>0)d_gear--; break; }
  if(!d_menu){ static const double G[4]={-0.5,0,0.5,1}; double sp=G[d_gear];
    d_ang+=in.turn*tics*360.0/65536; d_pos+=sp*tics*0.3; if(d_fire||(in.flags&DF_BRAKE))d_flash=car.t; }
  for(int i=0;i<256;i++){ dout.pal[3*i]=(uint8_t)i; dout.pal[3*i+1]=(uint8_t)(i*3/4); dout.pal[3*i+2]=(uint8_t)(i/2); }
  int flash=car.t-d_flash<0.15;
  for(int y=0;y<DOOM_H;y++)for(int x=0;x<DOOM_W;x++){ int c;
    if(d_menu)c=((x/20+y/20)&1)?40:60;
    else { double h=fabs(y-100.0)+8; c=y<100?(int)(30+h/4):(int)(60+h/2); int sx=(int)(x+d_ang*4)&255; if(h<70&&(((int)(sx/32+d_pos))&1))c+=60; }
    if(flash&&x>130&&x<190&&y>130)c=250; dout.pix[y*DOOM_W+x]=(uint8_t)(c>255?255:c); }
  dout.magic=DOOM_OUT_MAGIC; dout.gear=(uint8_t)d_gear; dout.state=d_menu?DS_MENU:DS_LEVEL; dout.health=100;
  screen_doom_out(&dout,DOOM_RUNNING); }
static int last_action; static void took(int a){ if(a){ act(a); last_action=a; } }
EXPORT(sim_input) void sim_input(int code){ screen_input(code); took(screen_action()); }
EXPORT(sim_action) int sim_action(void){ int a=last_action; last_action=0; return a; }      // what the screen asked the platform to do, if anything
EXPORT(sim_name) const char*sim_name(void){ return screen_name(); }

// what the screen asks the car for, as text for the page: "BOOST SET, 0C 0D 10 ABOUT 5/S, 01 ABOUT 1/S"
static char wants[900]; EXPORT(sim_wants) const char*sim_wants(void){ return wants; }
static void wants_text(void){ uint8_t w[256],xw[X_COUNT]; int r=screen_wants(w,xw,1), n=0; static const char*RATE[]={0,"about 1/s","about 5/s","fast"};
  wants[0]=0; if(r&W_BOOST)n+=snprintf(wants,sizeof wants,"BOOST SET");
  for(int q=R_FAST;q>=R_SLOW;q--){ int any=0;
    for(int p=0;p<256;p++)if(w[p]==q&&n<(int)sizeof wants-40){ n+=snprintf(wants+n,sizeof wants-n,"%s%02X",any?" ":n?", ":"",p); any=1; }
    if(any)n+=snprintf(wants+n,sizeof wants-n," %s",RATE[q]); }
  for(int q=R_FAST;q>=R_SLOW;q--){ int any=0;                                      // mode 22: module:identifier
    for(int i=0;i<X_COUNT;i++)if(xw[i]==q&&n<(int)sizeof wants-40){ n+=snprintf(wants+n,sizeof wants-n,"%s%03X:%04X",any?" ":n?", ":"",XREQ[i].tx,XREQ[i].did); any=1; }
    if(any)n+=snprintf(wants+n,sizeof wants-n," %s",RATE[q]); }
  if(!n)strcpy(wants,"nothing"); }

static uint8_t clamp(int v){ return v<0?0:v>255?255:v; }
EXPORT(sim_frame) uint8_t*sim_frame(double t){ car.t=t; memcpy(car.status,status,sizeof car.status); car.status[sizeof car.status-1]=0;
  if(car.have)fill(t);                                    // no engine data: the values age and show as --
  dtc_step(); scan_step(); probe_step(); screen_update(&car); doom_step(); screen_draw(&car); took(screen_action()); wants_text();
  for(int j=0;j<SH;j++)for(int i=0;i<SW;i++){ int y=Y[j*SW+i]-16,u=U[(j/2)*(SW/2)+i/2]-128,v=V[(j/2)*(SW/2)+i/2]-128; uint8_t*p=RGBA+4*(j*SW+i);
    p[0]=clamp((298*y+409*v+128)>>8); p[1]=clamp((298*y-100*u-208*v+128)>>8); p[2]=clamp((298*y+516*u+128)>>8); p[3]=255; }
  return RGBA; }
// After a live rebuild the page asks to return to the screen it was showing: it writes the name to sim_scratch(), then
// calls sim_select(). Returns 1 if that screen still exists.
static char scratch[64]; EXPORT(sim_scratch) char*sim_scratch(void){ return scratch; }
EXPORT(sim_select) int sim_select(void){ scratch[sizeof scratch-1]=0; return screen_select(scratch); }
// Stored totals (the fuel trip and tank): the page keeps them in localStorage. It writes what it stored to
// sim_text() and calls sim_load() once at start; it calls sim_save() now and then and stores sim_text() when that
// returns more than 0.
static char text_buf[2048]; EXPORT(sim_text) char*sim_text(void){ return text_buf; }
EXPORT(sim_load) void sim_load(void){ text_buf[sizeof text_buf-1]=0; screen_load(text_buf); }
EXPORT(sim_save) int sim_save(void){ return screen_save(text_buf,sizeof text_buf); }
