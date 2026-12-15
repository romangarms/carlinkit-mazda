// Simulator side of tools/screens.c: compiled to WebAssembly by sim/build.sh and driven by sim/index.html.
// It owns the picture planes, feeds the screen a Car made of whatever the page's sliders say, and
// converts the result to RGBA for a canvas. No encoder and no OBD here: this shows what a screen draws.
// It also plays the engine computer: the mode 01 values this Mazda offers, made up from the sliders, the mode 22
// values in XREQ (tires, odometer, ...), and trouble codes that can be read and cleared.
// For DOOM it plays the steering wheel (730 22 3302, as the car answers) and a brake (760 22 2B0D) from the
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
static double mph, rpm, fuel_pct=62, tire_psi=36, out_f=72, odo_km=23456, odo_t=-1, wheel_deg; static int has_codes, cleared, brake, ac, lever, gear; static double pedal=-1;
// what this car answers to 01 00, 01 20, .. 01 80 (logged on the real car)
static const uint8_t SUP[5][4]={{0xfe,0x7f,0xb8,0x13},{0xa0,0x17,0xf0,0x11},{0xfe,0xd0,0x8c,0x81},{0x67,0x18,0x00,0x01},{0x02,0x04,0x00,0x0d}};
// a made-up area risk map: a spot of this score, 300 m across, into the tile under it (handed to the screens again each time)
static void risk_spot(double la,double lo,int score){ static unsigned char c[2][RISK_N*RISK_N]; static int tl[2][2], n;
  int y0=(int)floor(la), x0=(int)floor(lo), t=0; while(t<n&&(tl[t][0]!=y0||tl[t][1]!=x0))t++;
  if(t==n){ if(n==2)return; tl[n][0]=y0; tl[n][1]=x0; n++; }
  int r=(int)((la-y0)*RISK_N), k=(int)((lo-x0)*RISK_N);
  for(int dy=-1;dy<=1;dy++)for(int dx=-1;dx<=1;dx++)if(r+dy>=0&&r+dy<RISK_N&&k+dx>=0&&k+dx<RISK_N)c[t][(r+dy)*RISK_N+k+dx]=(unsigned char)score;
  screen_risk_tile(y0,x0,c[t]); }
EXPORT(sim_init) void sim_init(void){ memset(&car,0,sizeof car); for(int i=0;i<T_COUNT;i++)car.tile[i]=NOVAL; car.sup_n=5; memcpy(car.sup,SUP,sizeof SUP);
  screen_settings_load("developer = on\nradar = on");   // the sim has no stick: developer mode and the radar demo on, without switching them on each load
  screen_load("spot 40.00899 -99.99562 K 24.1230 5 0 30\nspot 39.99500 -99.99100 KA 34.7120 2 0 90\n");   // the made-up loop's door opener, seen on 5 drives before (SEEN HERE), and a Ka gun (AREA RISK)
  risk_spot(39.99500,-99.99100,80); risk_spot(39.99770,-99.99100,55); risk_spot(40.00950,-100.00200,30);   // made-up area risk around the loop
  screen_init(Y,U,V); }
// field: 0 have, 1 boost psi, 2..5 the four temperatures (deg F, or -9999), 6 clock_ok, 7 hour, 8 minute,
// 9 speed (mph), 10 rpm, 11 the car has trouble codes (changing it brings cleared codes back), 12 fuel level (%),
// 13 tire pressure (psi; the four tires differ a little from it), 14 steering wheel (degrees, + left), 16 brake pedal down,
// 17 A/C on, 18 outside air (deg F), 19 gear lever (0 auto: P with the engine off, else D; 1-4 P R N D),
// 20 gear (1-6 from the drive loop; 0: picked from speed), 21 accelerator pedal (0-1 from the drive loop; -1: made up from load)
EXPORT(sim_set) void sim_set(int field,double v){ if(field==0)car.have=v!=0; else if(field==1)car.boost_psi=v; else if(field>=2&&field<2+T_COUNT)car.tile[field-2]=(int)v;
  else if(field==6)car.clock_ok=v!=0; else if(field==7)car.hour=(int)v; else if(field==8)car.minute=(int)v;
  else if(field==9)mph=v; else if(field==10)rpm=v; else if(field==11){ if((v!=0)!=has_codes)cleared=0; has_codes=v!=0; }
  else if(field==12)fuel_pct=v; else if(field==13)tire_psi=v; else if(field==14)wheel_deg=v; else if(field==16)brake=v!=0; else if(field==17)ac=v!=0; else if(field==18)out_f=v; else if(field==19)lever=(int)v; else if(field==20)gear=(int)v; else if(field==21)pedal=v; }
static char status[48]; EXPORT(sim_status_buf) char*sim_status_buf(void){ return status; }       // page writes a C string here, then calls sim_frame

// ---- the engine computer
static int offered(int p){ int k=(p-1)/32,b=(p-1)%32; return p>0&&k<car.sup_n&&(car.sup[k][b/8]>>(7-b%8)&1); }
static int clampi(double v,int lo,int hi){ return v<lo?lo:v>hi?hi:(int)v; }
static void set(int p,int n,const int*b,double t){ Pid*d=&car.pid[p]; d->n=(uint8_t)n; for(int i=0;i<n&&i<11;i++)d->b[i]=(uint8_t)b[i]; d->t=t; }
#define SETB(p,...) do{ static const int n_=sizeof((int[]){__VA_ARGS__})/sizeof(int); int b_[]={__VA_ARGS__}; set(p,n_,b_,t); }while(0)
#define W16(v) clampi(v,0,65535)>>8, clampi(v,0,65535)&255
static int codes_now(void){ return has_codes&&!cleared; }
// POWER's values (X_GEAR..X_FAN), made up from the sliders: a six-speed shifting on road speed, the converter locked
// from 3rd gear above 25 mph, the rear coupling at 60% pulling away hard (a front wheel spinning then), the fan above 212 F
static void w16(uint8_t*b,int v){ b[0]=(uint8_t)(v>>8); b[1]=(uint8_t)v; }
// Crank torque, Nm, roughly this tuned 2.5T: in step with manifold pressure, 515 Nm (380 lb-ft) at 22 psi, falling
// off above 4000 rpm as the turbo runs out (about 290 hp at 5500); a little engine braking with the throttle shut
#define SIM_REF_NM 434                                 /* 01 63, the stock 320 lb-ft */
static double sim_nm(double kpa){ if(rpm<=0)return 0; double nm=(kpa-32)*515/(253-32);
  if(rpm>4000)nm*=1-0.35*fmin(1,(rpm-4000)/2000); return fmax(-25,nm); }
static void power_x(int i,Pid*d,double kpa,double load,double iat,double cool){
  int g=gear>=1&&gear<=6?gear:mph<12?1:mph<22?2:mph<35?3:mph<45?4:mph<55?5:6, lock=g>=3&&mph>25, hard=rpm>0&&mph<20&&load>50;
  double slip=rpm<=0?0:mph<1?rpm:lock?4:80+load*3, nm=sim_nm(kpa), boost=car.boost_psi, kmh=mph*1.609;
  double cpl=rpm<=0?0:hard?95:load>60?15:0,                          // on demand: nothing while cruising
         comp=(out_f-32)*5/9+10+fmax(0,boost)*4;
  d->n=2;
  switch(i){
  case X_GEAR: d->b[0]=(uint8_t)(rpm>0?g:0); d->n=1; break;
  case X_LEVER: { static const uint8_t LV[5]={0,70,60,50,40}; d->b[0]=lever>0&&lever<5?LV[lever]:rpm>0?40:70; d->n=1; break; }
  case X_LINE_P: w16(d->b,(int)((350+load*10)/2)); break;
  case X_TURBINE: w16(d->b,(int)(fmax(0,rpm-slip)*4)); break;
  case X_TCC: d->b[0]=(uint8_t)lock; d->n=1; break;
  case X_TQ_ACT: w16(d->b,(int)(nm*50)); break;
  case X_COUPLING: w16(d->b,clampi(cpl*15,0,65535)); break;                                   // 070C, % x 15
  case X_TCC_SLIP: w16(d->b,(int)(slip*1.6385)); break;
  case X_WH_FL: d->b[0]=(uint8_t)clampi(kmh+(hard?8:0),0,255); d->n=1; break;                  // the left front spins pulling away hard
  case X_WH_FR: case X_WH_RR: case X_WH_RL: d->b[0]=(uint8_t)clampi(kmh,0,255); d->n=1; break;
  case X_BOOST_AIR_T: d->b[0]=(uint8_t)clampi(comp+40,0,255); d->n=1; break;              // 0520
  case X_CAC_T: w16(d->b,(int)((iat+40)*64)); break;
  case X_MCT: d->b[0]=(uint8_t)clampi(iat+5,0,255); d->n=1; break;
  case X_OUT_T: d->b[0]=(uint8_t)clampi((out_f-32)*5/9+40,0,255); d->n=1; break;
  case X_FAN: w16(d->b,(int)((cool>100?60:0)*13107/40)); break;
  default: d->n=0; } }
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
    case 0x46: SETB(p,clampi((out_f-32)*5/9+40.5,0,255)); break;
    case 0x47: SETB(p,clampi((thr*0.8+18)*2.55,0,255)); break;
    case 0x49: SETB(p,clampi((pedal>=0?15+pedal*78:thr*0.8+15)*2.55,0,255)); break;     // the foot: 15% up, 93% floored
    case 0x4A: SETB(p,clampi((thr*0.4+7)*2.55,0,255)); break;
    case 0x4C: SETB(p,clampi(thr*2.5,0,255)); break;
    case 0x51: SETB(p,1); break;
    case 0x55: SETB(p,clampi(128+2*w2,0,255),128); break;
    case 0x56: SETB(p,126,128); break;
    case 0x59: SETB(p,W16(rail)); break;
    case 0x62: SETB(p,clampi(125+sim_nm(kpa)*100/SIM_REF_NM+0.5,0,255)); break;
    case 0x63: SETB(p,W16(SIM_REF_NM)); break;
    case 0x66: SETB(p,0x01,W16(maf*32),0,0); break;
    case 0x67: SETB(p,0x01,clampi(cool+40,0,255),0); break;
    case 0x68: SETB(p,0x03,clampi(iat+28,0,255),clampi(iat+40,0,255),0,0,0,0); break;   // before and after the intercooler
    case 0x6C: SETB(p,0x03,clampi(thr*2.5,0,255),clampi(thr*2.45,0,255),0,0); break;
    case 0x6D: SETB(p,0x03,W16(rail),W16(rail-8*w),0,0,0,0,0,0); break;
    case 0x87: SETB(p,0x01,W16(kpa*32),0,0); break;
    case 0x8E: SETB(p,clampi(125+12+4*w2,0,255)); break;
    case 0x9D: { double fr=SIM_REF_NM*(12+4*w2)/100, x=rpm/1000-2.2, eta=0.40-0.012*x*x-(car.boost_psi>12?0.03:0);   // fuel from a made-up efficiency:
      double gps=rpm>0?(fmax(0,sim_nm(kpa))+fr)*rpm*2*M_PI/60/1000/(fmax(0.2,eta)*43.4)/1.10*(car.boost_psi>12?1.2:1):0;   // friction on top of the crank's
      SETB(p,W16(gps/0.02),W16(maf/14.7/0.02)); break; }                                    // torque, best near 2200 rpm; /1.10 undoes FUEL_CAL
    case 0x9E: SETB(p,W16(maf*1.07*3.6*5)); break;
    default: SETB(p,0); break;
    } }
  { static double st=-1; if(t<st)st=-1; if(st<0||t-st>=0.065){ int i=car.spd_n%SPD_N; car.spd_t[i]=t; car.spd_kmh[i]=car.pid[0x0D].b[0]; car.spd_n++; st=t; } }   // 15 a second; the car gives up to 20
  // mode 22 values (XREQ in screens.c), the way the car would answer
  if(odo_t>=0)odo_km+=ckph*(t-odo_t)/3600; odo_t=t;
  static const double tire_off[4]={0.2,-0.4,-1.0,-0.6};
  for(int i=0;i<X_COUNT;i++){ if(!XREQ[i].did)continue; Pid*d=&car.x[i]; d->t=t; d->n=1; car.xkey[i]=(uint32_t)XREQ[i].tx<<16|XREQ[i].did; car.xno[i]=0;
    if(i==X_STEER){ int v=0x1ED7+(int)(wheel_deg*(0x2221-0x1ED7)/180); d->b[0]=(uint8_t)(v>>8); d->b[1]=(uint8_t)v; d->n=2; continue; }   // as the car: 180 degrees left = 2221
    if(i==X_BRAKE_P){ int v=brake?1800:40+(int)(3*w); d->b[0]=(uint8_t)(v>>8); d->b[1]=(uint8_t)v; d->n=2; continue; }
    if(i==X_AC){ d->b[0]=(uint8_t)ac; continue; }
    if(i==X_YAW||i==X_LATG||i==X_LATG2){ double v=mph*0.447, yaw=v*tan(wheel_deg/15.5*M_PI/180)/2.7*180/M_PI, g=yaw*M_PI/180*v/9.81;   // a bicycle model: steering ratio 15.5, wheelbase 2.7 m
      int r=i==X_YAW?(int)lround(yaw*5):i==X_LATG?(int)lround(g*4096):(int)lround(fabs(g)*50); d->b[0]=(uint8_t)(r>>8); d->b[1]=(uint8_t)r; d->n=2; continue; }
    if(i>=X_GEAR){ if(rpm>0||i==X_LEVER||(i>=X_WH_FR&&i<=X_WH_RL))power_x(i,d,kpa,load,iat,cool); else d->n=0; continue; }
    if(i>X_STEER){ d->n=0; car.xdead|=1ull<<i; continue; }               // the other candidates: refused, as most will be on the car
    if(i>=X_TIRE_FL&&i<=X_TIRE_RR)d->b[0]=clampi((tire_psi+tire_off[i-X_TIRE_FL]+0.05*w2)*5,0,253);
    else if(i>=X_TTEMP_FL&&i<=X_TTEMP_RR)d->b[0]=clampi(21+mph/10+i-X_TTEMP_FL+50,0,253);
    else if(i==X_OIL_LEVEL)d->b[0]=71;
    else if(i==X_BATT_SOC)d->b[0]=clampi(rpm>0?86:78,0,100);
    else if(i==X_BATT_V){ int v=rpm>0?14300:12400; d->b[0]=v>>8; d->b[1]=v&255; d->n=2; }
    else if(i==X_BATT_I){ int a=2000000+(rpm>0?4200:-1800); d->b[0]=a>>16; d->b[1]=a>>8; d->b[2]=a; d->n=3; }
    else if(i==X_OIL_P){ int v=rpm>0?clampi((1.4+rpm/1500.0)*100,0,65535):0; d->b[0]=v>>8; d->b[1]=v&255; d->n=2; }
    else if(i==X_RDIFF_T){ double o=car.tile[T_OIL]==NOVAL?60:(car.tile[T_OIL]-32)*5/9.0-30; int v=32768+(int)o; d->b[0]=v>>8; d->b[1]=v&255; d->n=2; }
    else if(i==X_OIL_TEMP){ double o=car.tile[T_OIL]==NOVAL?95:(car.tile[T_OIL]-32)*5/9.0; int v=clampi((o+40)*100,0,65535); d->b[0]=v>>8; d->b[1]=v&255; d->n=2; }
    else if(i==X_ODO){ int k=(int)odo_km; d->b[0]=k>>16; d->b[1]=k>>8; d->b[2]=k; d->n=3; } }
}
// trouble codes: a read or clear takes a moment, like on the car
static int doom_on;                                       // the doom stand-in has started (further down)
static int dtc_job; static double dtc_at;                 // 0 none, ACT_READ_DTC or ACT_CLEAR_DTC; when it finishes
static double eject_at=-1;                                // EJECT: the stick goes read-only a moment after it is asked, like on the car
static double scan_t0=-1;                                // SCAN: a made-up scan started then, 20 s like on the car, then 0.4 s a module naming them, then 3 s a module reading three
static double ds1_at=-1, ds1_set_at=-1; static int ds1_muted, ds1_set_n, ds1_set_v;   // ...; a setting written then (it "takes" 0.3 s later)
// the settings bytes of our DS1 as read on 2026-12-11 (logs/car77)
static const uint8_t DS1_SET[81]={1,0,1,40,0,1,1,0,0,0,0,0,5,0,1,2,1,0,1,0,1,1,1,1,1,0,0,1,1,0,0,1,0,5,7,6,1,3,0,2,4,3,1,1,1,1,0,0,1,1,1,0,0,0,0,0,4,0,0,0,1,1,2,1,0,3,0,3,0,0,0,0,40,0,0,1,40,0,1,0,0};            // RADAR: radar switched on then (finds the "DS1" after 3 s); a press muted the alert now
static void act(int a){
  if(a==ACT_RADAR_MUTE){ if(car.ds1_n)ds1_muted=1; return; }
  if(a==ACT_RADAR_LOCK){ if(car.ds1_n)ds1_muted=1; return; }                 // the DS1's mute memory: in the sim it only mutes
  if(a==ACT_RADAR_SET){ int n,v; screen_radar_setting(&n,&v); if(n>=0&&n<car.ds1_set_n&&n!=54)ds1_set_at=car.t, ds1_set_n=n, ds1_set_v=v; return; }
  if(a==ACT_SCAN){ scan_t0=car.t; car.scan_state=SCAN_BUSY; car.scan_n=0; car.scan_at=0x700; return; }
  if(a==ACT_EJECT){ if(eject_at<0){ eject_at=car.t; car.stick=STICK_WAIT; } return; }
  if(a==ACT_EJECT_CANCEL){ eject_at=-1; car.stick=STICK_IN_USE; return; }
  if(a==ACT_DOOM_START){ doom_on=0; return; }
  if(a==ACT_MIRROR){ screen_mirror_refused(); return; }     // the simulator has no AirPlay receiver
  if(a!=ACT_READ_DTC&&a!=ACT_CLEAR_DTC)return; dtc_job=a; dtc_at=car.t+(a==ACT_CLEAR_DTC?1.5:0.8); car.dtc_state=DTC_BUSY; }
// RADAR: a made-up drive past a door opener (K, auto-muted after 3 s, a second one joins), a Ka gun, a red light
// camera and a laser hit, every 45 s while radar = on in SETTINGS
static void ds1_add(const char*band,const char*f,int rssi,int loud){ if(car.ds1_n>=DS1_AN)return; Ds1Alert*a=&car.ds1_a[car.ds1_n++];
  snprintf(a->band,sizeof a->band,"%s",band); snprintf(a->freq,sizeof a->freq,"%s",f); a->rssi=rssi; a->loud=loud&&!ds1_muted; }
static void radar_step(void){ static int had;
  if(screen_setting("radar")!=1){ ds1_at=-1; car.ds1=DS1_OFF; car.ds1_n=0; return; }
  if(ds1_at<0){ ds1_at=car.t; car.ds1_alerts=0; car.ds1_last[0]=0; }
  car.ds1_n=0; car.ds1_cam[0]=0; car.ds1_flag[0]=0; car.ds1_cam_dist=car.ds1_cam_limit=NOVAL;
  if(car.t-ds1_at<3){ car.ds1=DS1_LOOKING; car.ds1_set_n=0; return; }
  if(!car.ds1_set_n){ memcpy(car.ds1_set,DS1_SET,81); car.ds1_set_n=81; }
  if(ds1_set_at>=0&&car.t-ds1_set_at>0.3){ car.ds1_set[ds1_set_n]=(uint8_t)ds1_set_v; ds1_set_at=-1; }
  car.ds1_volume=car.ds1_set[65];
  car.ds1=DS1_CONNECTED; double p=fmod(car.t-ds1_at-3,45);
  { double a=p/45*2*M_PI; car.gps_t=car.t; car.gps_lat=40.0+0.01*sin(a); car.gps_lon=-100.0+0.01*cos(a); car.gps_kn=25; car.gps_course=a*180/M_PI; }   // a made-up loop, once round per 45 s
  if(p>=8&&p<20){ ds1_add("K","24.1230",p<10?1:p<14?2:3,p<11); if(p>=12&&p<18)ds1_add("K","24.1370",2,p<15); }
  if(p>=24&&p<30)ds1_add("KA","34.7120",p<25?2:p<26?3:p<27?4:5,1);
  if(p>=33&&p<43){ strcpy(car.ds1_cam,"REDLIGHT"); car.ds1_cam_dist=(int)((43-p)*150); car.ds1_cam_limit=45; if(p>=40)strcpy(car.ds1_flag,"OVERSPEED"); }
  if(p>=36&&p<37.5)ds1_add("LASER","0",3,1);
  if(car.ds1_n&&!had){ car.ds1_alerts++; snprintf(car.ds1_last,sizeof car.ds1_last,"%s %s STRENGTH %d",car.ds1_a[0].band,car.ds1_a[0].freq,car.ds1_a[0].rssi); }
  had=car.ds1_n; if(!car.ds1_n)ds1_muted=0;
  car.ds1_mute=ds1_muted?DS1M_MUTE:DS1M_NONE; }
// the phone's song: a made-up one every 15 s (the screens show each for 3 s)
static void song_step(void){ static const char*S[][2]={{"Don't Stop (Night Drive) - Extended Mix","The Placeholders & Friends"},{"Long Title That Does Not Fit On The Banner At All, Part Two","Somebody, Somebody Else, And A Third Person"},{"Untitled",""}};
  int k=(int)(car.t/15); if(k==car.np_seq)return; car.np_seq=k; car.np_t=car.t;
  snprintf(car.np_title,sizeof car.np_title,"%s",S[k%3][0]); snprintf(car.np_artist,sizeof car.np_artist,"%s",S[k%3][1]); }
static void dtc_step(void){ song_step(); if(eject_at>=0&&car.t-eject_at>2.5)car.stick=STICK_SAFE; car.hu_sweep=(int)fmod(car.t*2,1100);   // the driving sweep, made up
  if(scan_t0>=0){ static const uint16_t A[]={0x706,0x707,0x720,0x721,0x726,0x730,0x733,0x734,0x735,0x736,0x737,0x740,0x741,0x750,   // the 28 of car73
      0x754,0x760,0x764,0x784,0x7B2,0x7B7,0x7C1,0x7C2,0x7C4,0x7C5,0x7C7,0x7E0,0x7E1,0x7F1};
    static const char*ID[]={"DFR5-67XCX-","DN4J-67560-D","BFWM-55430-","BGDP-67890-","DN4J-67560-D","BCKA-6788Z-","BDGF-61590-",   // car78's F113
      "BGDP-5102X-","BGDP-67890-","B0J9-67UU0-","BHAA-57K30-","BCKA-675L0-G","BCKA-675M0-G","DN4J-67560-D","BGMC-67CM0-","BCKA-437A0-B",
      "B0N2-67XA0-E","BGMC-669C0-F","BGKP-55HU0-","D42A-675Z0-","DHB4-66UU0-C","DFR5-675U0-","B0J9-67Y30-D","B0J9-67Y30-D","BGED-61190-",
      "PX4L-18881-","FZ21-21EM1-G",""};
    int na=(int)(sizeof A/sizeof*A); double e=car.t-scan_t0; int at=0x700+(int)(e/20*256); car.scan_n=0;
    for(int i=0;i<na;i++)if(A[i]<at){ ScanHit*h=&car.scan[car.scan_n++]; *h=(ScanHit){A[i],(uint16_t)(A[i]+8),A[i]==0x7E1?0x11:0,""};
      if(e>=20&&(e-20)/0.4>i+1)snprintf(h->id,sizeof h->id,"%s",ID[i]); }
    static const int P[]={17};                                                          // then 3 s probing the head unit (784)
    double ep=e-20-0.4*na; int np=(int)(sizeof P/sizeof*P);
    if(at<0x800)car.scan_at=at; else if(ep<0){ car.scan_state=SCAN_NAMING; car.scan_at=(int)((e-20)/0.4); }
    else if(ep<3*np){ car.scan_state=SCAN_PROBING; car.scan_at=P[(int)(ep/3)]<<12|(int)(fmod(ep,3)/3*512); }
    else { car.scan_at=0x800; car.scan_state=SCAN_DONE; scan_t0=-1; } }
  radar_step();
  if(!dtc_job||car.t<dtc_at)return;
  if(dtc_job==ACT_CLEAR_DTC){ if(rpm>0)car.dtc_clear=-0x22; else { cleared=1; car.dtc_clear=1; } }   // refused while the engine runs
  else car.dtc_clear=0;
  car.dtc_n=0; car.dtc_mods=26;
  if(has_codes){ static const Dtc D[]={{0x0301,DTC_STORED,0,0,0},{0x0420,DTC_PENDING,0,0,0},{0x0700,DTC_PENDING,1,0,0},   // made up; the module ones
      {0x9D02,DTC_STORED,2,0x726,0x15},{0xC121,DTC_STORED,2,0x760,0x87},{0xD100,DTC_PENDING,2,0x784,0x00},                    // stay after a clear, as on the car
      {0x9A10,DTC_STORED,2,0x737,0x13},{0xC155,DTC_PENDING,2,0x720,0x00},{0x8A35,DTC_STORED,2,0x734,0x11}};
    memcpy(car.dtc,D,sizeof D); car.dtc_n=(int)(sizeof D/sizeof*D); if(cleared){ memmove(car.dtc,car.dtc+3,sizeof D-3*sizeof*D); car.dtc_n-=3; } }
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
EXPORT(sim_fps) int sim_fps(void){ int f=screen_setting("fps"); return f>=10&&f<=30?f:20; }   // the page runs at the dongle's frame rate (gauge.c fps_apply)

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
  dtc_step(); screen_update(&car); doom_step(); screen_draw(&car); took(screen_action()); wants_text();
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
static char text_buf[32768]; EXPORT(sim_text) char*sim_text(void){ return text_buf; }
EXPORT(sim_load) void sim_load(void){ text_buf[sizeof text_buf-1]=0; screen_load(text_buf); }
EXPORT(sim_save) int sim_save(void){ return screen_save(text_buf,sizeof text_buf); }
