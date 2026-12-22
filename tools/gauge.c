// Live screens for the Mazda, made on the dongle: read the engine computer through a Tactrix OpenPort 2.0,
// let tools/screens.c draw a 1280x480 picture from it, encode it with x264 and hand each frame to the
// injector (mitm -L). This file is the platform side; what is drawn lives in screens.c (also used by sim/).
//
//   gauge [-s socket, default /tmp/gauge.sock] [-f frames per second, default 10]
//         [-demo  made-up values instead of OBD]  [-o file.h264 -n frames  write a stream to a file and exit]
//         [-t file  where the fuel totals are kept, default /mnt/UPAN/trips.txt]  [-tw file  write them there instead (car mode: RAM, desk.sh logsync copies them)]  [-nobg  ask the car nothing while hidden]
//         [-c file  settings, default /mnt/UPAN/settings.txt]
//         [-screen name  start on that screen]  [-parked  demo: the car stands still]  [-nomb  no unchanged-block hints to x264]
//         [-pace  with -o: keep to -f frames a second, as when shown (to load the CPU like the car at the desk)]
//         [-nofast  x264's own path for unchanged blocks]  [-fastcheck  with -o: encode each frame both ways and compare]
//         [-turn n  with -o: turn the knob every n frames, 4 right then 4 left (what a menu costs while it moves)]
//         [-hop n  with -o: every n frames open the selected app from HOME, or go back to HOME (what a screen change costs)]
//         [-doom program, default `doom` next to gauge]  [-wad file, default doom1.wad on the stick]
//
// Two threads. The OBD thread owns the adapter: it connects, surveys what the car offers, asks for values and
// reads or clears trouble codes, and scans for modules (TESTS > SCAN). It works on its own Car and copies it to a shared one after each answer, so a
// slow or silent car never holds up a frame. The main thread talks to mitm, draws and encodes: each frame it
// copies the shared Car and draws the copy. Only the main thread calls screen_*.
// What is asked for comes from the screens: the main thread calls screen_wants() each frame (every 200 ms while
// CarPlay is showing) and hands the answer to the thread, which asks for each wanted value at its rate. While
// CarPlay shows, the screens still want what the fuel totals need (speed, fuel rate, fuel level; -nobg turns
// that off); with nothing wanted the thread asks the car nothing and only keeps the adapter open.
// The fuel totals (trip, tank) are written to the stick every 30 s while they change (-t).
// Settings (-c, docs/stick.md) are read at start; when the SETTINGS screen changes one, the file is rewritten and
// `desk.sh apply` (next to gauge) starts or stops the SSH server and the AirPlay receiver to match; radar = on/off
// starts or stops ds1test (the Radenso DS1 radar detector, docs/radar.md) here.
// fuel_background = off there does what -nobg does.
// DOOM: while the DOOM screen wants it, the main thread runs `doom` (tools/doom.c) as a child process and swaps one
// DoomIn for one DoomOut with it each frame over two pipes (tools/doom.h). Doom's own text goes to our log.
//
// Talks to mitm over a Unix socket. mitm -> gauge, one byte each:
//   'R' <frame_num bits> <poc bits>   run, starting with a key frame, with slice headers laid out for the phone's SPS
//   'P'                               pause (nothing is encoded while CarPlay is on screen)
//   'K'                               next frame must be a key frame
//   'N'                               mirroring refused: no AirPlay receiver is connected, CarPlay was left running
//   'I' <uint32 code>                 a commander input that was kept from the phone while we are shown (100/101 turn
//                                     left/right, 104/105 press/release, 106 back, 111-114 tilt; 0x10004 Back held 5 s). Passed to the current screen (tools/screens.c).
//   'H'                               the steering wheel's hang-up button was pressed (sent always; it also reaches the phone): mutes a radar alert
//   'L'                               hang-up pressed twice during a radar alert: lock the alert out
//   'G' <double lat, lon> <float knots, course>   the car's GPS fix ($GPRMC), about once a second
//   'T' <uint8 n> title <uint8 n> artist          the phone's song changed (ASCII); the screens show it for 3 s
// gauge -> mitm: <uint32 length> <uint8 1 if key frame> <Annex-B access unit>
//                <uint32 0> 'C'      no frame: the screen asked to put CarPlay back (the CARPLAY tile on Home)
//                <uint32 0> 'M'      no frame: the MIRROR screen asked to stop CarPlay for screen mirroring
//                <uint32 0> 'S'      no frame: show our screen (RADAR, for a Ka or laser alert while CarPlay shows)
//                <uint32 0> 'A'/'a'  no frame: a radar alert shows / no longer (so two hang-up presses lock it out)
//
// The car decodes what we send with the PHONE's SPS/PPS (docs/video-injection.md). The x264 settings below
// reproduce the phone's PPS exactly, and the patched x264 (tools/x264-phone-headers.patch.py) takes the two
// SPS field widths from the environment, so the slices need no rewriting.
#include "openport.h"
#include <ctype.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <x264.h>
#include "screen.h"
#define W SW
#define H SH

static uint8_t *Y,*U,*V;             // the picture: I420 planes owned by the encoder, drawn into by tools/screens.c
static int demo;                     // set before the OBD thread starts, read-only after

// ---------------------------------------------------------------- shared between the two threads, under mu
static pthread_mutex_t mu=PTHREAD_MUTEX_INITIALIZER;
static Car pub;                                       // the OBD thread's latest Car
static uint8_t sh_want[256], sh_xwant[X_COUNT]; static int sh_flags, sh_shown;   // what the screens want (screen_wants), from the main thread; our screen is showing
static int dtc_req;                                   // 1 read trouble codes, 2 clear then read; the thread takes it
static int demo_parked;                               // -parked: the demo car stands still (for DOOM)

// ---------------------------------------------------------------- engine data (OBD thread only)
// Standard OBD-II (mode 01) where the engine computer offers it, Mazda-specific (mode 22) where it does not.
// The Mazda ones come from community lists and are NOT verified for this car; each is only shown while its
// value is plausible, and the first raw answers are logged so the choice can be checked and fixed.
// These are the boost screen's set (W_BOOST); other screens ask for plain mode 01 values through want[].
//
//   boost     01 0B manifold pressure (1 byte, clips at 255 kPa = ~22 psi), or wide: 01 87 / 01 70 (1/32 kPa)
//   coolant   01 05
//   oil       01 5C, else 22 1310 = (16 bit)/100 - 40 C
//   IAT2      charge air after the intercooler: 01 77 (charge air cooler temp) sensor 2 or 1, else 01 68 sensor 2
//   trans     22 1E1C from the transmission module (7E1 -> 7E9), else from the engine computer. Two scalings are
//             in circulation, (16 bit)/16 and (16 bit)/80 C; the one nearer to coolant temperature is used.
static Car E;                                         // the thread's own Car; copied to pub by publish()
static uint8_t want[256], xwant[X_COUNT]; static int wflags; static double due[256], xdue[X_COUNT];   // this pass's wants; when each value is next due
static int ext_pid, ext_bad, surveyed, survey_n; static double map_ext=-1, survey_at;
static int op_ok, ecu_ok, misses, baro=101, map_kpa=101; static double next_try, rate_t0; static long samples, rate_n; static double obd_rate;
// Parked (park_step): the car keeps the dongle powered after it is switched off, and every request on the OBD port
// can wake the car's modules, so asking all night flattened the battery (2026-12-21: too dead to unlock). The car
// counts as on while the engine turns (01 0C rpm > 0 or 01 0D speed > 0) or the head unit sends anything through mitm
// (its GPS about once a second, commander input, the hang-up button, now playing). After 2 min of neither, the thread
// asks the car nothing: one rpm probe every 30 s for the first 10 min (a quick restart), then silence until the head
// unit speaks again or a screen asks for codes or a scan.
static volatile double hu_act; static double eng_t, rpm_t, alive_t, parked_t, probe_t; static int parked;
static int has(int pid){ if(!pid)return 1; int r=(pid-1)/0x20, k=(pid-1)%0x20; return r<E.sup_n&&((E.sup[r][k/8]>>(7-k%8))&1); }
// R_FAST is "as often as possible", capped at 20 a second: one request takes 10-30 ms, and the thread must leave
// time for the other wanted values and for CarPlay's share of the one CPU.
static double interval(int r){ return r>=R_FAST?0.05:r==R_MED?0.2:1.0; }
static int oil_src, iat2_src, trans_src, trans_div; static double coolant_c=-100; static double tile_t[4];
static void hexs(char*o,const uint8_t*b,int n){ o[0]=0; for(int i=0;i<n&&i<16;i++)sprintf(o+3*i,"%02x ",b[i]); }
static int scan_req;                                  // under mu: the screen asked for a module scan (TESTS > SCAN)
static void publish(void){ pthread_mutex_lock(&mu); memcpy(&pub,&E,sizeof E); if(dtc_req)pub.dtc_state=DTC_BUSY; if(scan_req)pub.scan_state=SCAN_BUSY; pthread_mutex_unlock(&mu); }
static int fmods_n;                                   // extra modules with a filter on the open channel (xmodule)
static void obd_connect(void){ char ver[200];
  if(op_ok||now()<next_try)return; next_try=now()+3;
  int r=op_connect(ver); if(r==0){ op_ok=1; misses=0; fmods_n=0; LOG("adapter ready: %s",ver); } else if(r!=-1)LOG("adapter found but not usable (step %d)",r);
}
static void lost(void){ LOG("lost the adapter (USB); will look for it again"); close(fd); fd=-1; op_ok=ecu_ok=0; fmods_n=0; E.have=0; publish(); }
// Every request to the car goes through here. Any answer, even a refusal, means the car is awake; only timeouts
// count as misses. Every mode 01 answer from the engine computer is kept in E.pid, whoever asked for it.
static void spd_note(int kmh,double t){ int i=E.spd_n%SPD_N; E.spd_t[i]=t; E.spd_kmh[i]=(uint8_t)kmh; E.spd_n++; }
static void pid_got(int p,const uint8_t*b,int n){ Pid*d=&E.pid[p]; d->n=n>(int)sizeof d->b?(int)sizeof d->b:n; memcpy(d->b,b,d->n); d->t=now()-t0;
  if(p==0x0D)spd_note(d->b[0],d->t); if(want[p])due[p]=now()+interval(want[p]);
  if(p==0x0C){ rpm_t=now(); if(n>=2&&(b[0]|b[1]))eng_t=rpm_t; } else if(p==0x0D&&n>=1&&b[0])eng_t=now(); }
static int req(uint32_t tx,uint32_t rx,const uint8_t*q,int qn,uint8_t*a,int ms){
  if(!op_ok)return -9;
  int n=obd_to(tx,rx,q,qn,a,ms);
  if(n==-9){ lost(); return -9; }
  if(n>0||n==-3){ if(!ecu_ok)LOG("engine computer is answering"); ecu_ok=E.have=1; misses=0; samples++; rate_n++;
    if(n>=2&&qn==2&&q[0]==0x01&&rx==0x7E8)pid_got(q[1],a+2,n-2);
    publish(); }
  else if(++misses>12&&ecu_ok){ LOG("engine computer stopped answering"); ecu_ok=E.have=0; }
  return n; }
static int f_from_c(double c){ return (int)lround(c*9.0/5.0+32); }
static void set_tile(int k,double c){ if(c<-40||c>215)return; E.tile[k]=f_from_c(c); tile_t[k]=now(); }
// ask once, log the raw answer; used by the survey below
static int ask(const char*what,uint32_t tx,uint32_t rx,const uint8_t*q,int qn,uint8_t*a){ char hx[60]; int n=req(tx,rx,q,qn,a,200);
  if(n>0){ hexs(hx,a,n); LOG("  %-34s %03x: %s",what,tx,hx); } else if(n==-3)LOG("  %-34s %03x: refused (code %02x)",what,tx,a[0]); else if(n==-1)LOG("  %-34s %03x: no answer",what,tx);
  return n; }
// One-time look at what this car offers: the supported-value bitmaps (E.sup, for all screens) and where oil, IAT2,
// trans and wide pressure come from (for the boost set).
static void survey(void){ uint8_t a[64],s[7][4]; int n,sn=0; surveyed=1; survey_n++; int o_ext=ext_pid,o_oil=oil_src,o_iat=iat2_src,o_tr=trans_src; oil_src=iat2_src=trans_src=0;
  LOG("survey of what the car offers (pass %d):",survey_n);
  for(int base=0;base<=0xC0&&sn<7;base+=0x20){ const uint8_t q[]={0x01,(uint8_t)base}; n=req(0x7E0,0x7E8,q,2,a,300); if(n<6)break; memcpy(s[sn++],a+2,4); LOG("  supported values %02x-%02x: %02x %02x %02x %02x",base+1,base+0x20,a[2],a[3],a[4],a[5]); if(!(a[5]&1))break; }
  if(sn){ memcpy(E.sup,s,sizeof s); E.sup_n=sn; publish(); }        // keep an earlier walk if this one got nothing
  if(!op_ok){ surveyed=0; return; }
  { const uint8_t q1[]={0x01,0x5C},q2[]={0x22,0x13,0x10};
    if((!E.sup_n||has(0x5C))&&ask("oil temp, standard (01 5C)",0x7E0,0x7E8,q1,2,a)>=3)oil_src=1;
    n=ask("oil temp, Mazda (22 1310)",0x7E0,0x7E8,q2,3,a); if(!oil_src&&n>=5)oil_src=2; }
  { const uint8_t q1[]={0x01,0x77},q2[]={0x01,0x68},q3[]={0x22,0xF4,0x77},q4[]={0x22,0xF4,0x46},q5[]={0x01,0x0F};
    ask("intake air temp (01 0F)",0x7E0,0x7E8,q5,2,a);
    if((!E.sup_n||has(0x77))&&(n=ask("charge air cooler temp (01 77)",0x7E0,0x7E8,q1,2,a))>=4)iat2_src=(n>=5&&(a[2]&2))?2:1;
    if((!E.sup_n||has(0x68))&&(n=ask("intake air temp sensors (01 68)",0x7E0,0x7E8,q2,2,a))>=5&&!iat2_src&&(a[2]&2))iat2_src=3;
    ask("charge air cooler temp, Mazda (22 F477)",0x7E0,0x7E8,q3,3,a); ask("outside air, mode 01 46 via 22 (F446)",0x7E0,0x7E8,q4,3,a); }
  { const uint8_t q[]={0x22,0x1E,0x1C};
    if(ask("trans fluid temp (22 1E1C), trans module",0x7E1,0x7E9,q,3,a)>=5)trans_src=1;
    n=ask("trans fluid temp (22 1E1C), engine computer",0x7E0,0x7E8,q,3,a); if(!trans_src&&n>=5)trans_src=2; }
  { const uint8_t q1[]={0x01,0x70},q2[]={0x01,0x87},q3[]={0x22,0xF4,0x70},q4[]={0x01,0x33};
    ext_pid=0; if((!E.sup_n||has(0x87))&&ask("manifold pressure, wide (01 87)",0x7E0,0x7E8,q2,2,a)>=5)ext_pid=0x87;
    if(!ext_pid&&(!E.sup_n||has(0x70))&&ask("boost pressure control (01 70)",0x7E0,0x7E8,q1,2,a)>=7)ext_pid=0x70;
    ask("manifold pressure, Mazda (22 F470)",0x7E0,0x7E8,q3,3,a); ask("barometer (01 33)",0x7E0,0x7E8,q4,2,a); }
  if(!ext_pid)ext_pid=o_ext; if(!oil_src)oil_src=o_oil; if(!iat2_src)iat2_src=o_iat; if(!trans_src)trans_src=o_tr;
  if(!op_ok){ surveyed=0; return; }                                   // adapter unplugged halfway: start over when it is back
  LOG("using: wide pressure %s; oil %s; IAT2 %s; trans %s",ext_pid==0x87?"PID 87":ext_pid==0x70?"PID 70":"none (clips at 255 kPa)",
      oil_src==1?"01 5C":oil_src==2?"22 1310":"none", iat2_src==1?"01 77 sensor 1":iat2_src==2?"01 77 sensor 2":iat2_src==3?"01 68 sensor 2":"none", trans_src==1?"22 1E1C at 7E1":trans_src==2?"22 1E1C at 7E0":"none");
  // An engine computer that has only just woken can miss some of these. Look again a few times if anything is missing.
  if((!E.sup_n||!ext_pid||!oil_src||!iat2_src||!trans_src)&&survey_n<8){ surveyed=0; survey_at=now()+6; LOG("something is missing; the survey will run again in a few seconds"); }
}
// The boost screen's set as often as R_FAST values (every pass, up to 20 a second; it was 10, the frame rate, until
// 2026-12-09, but the other screens' faster reads showed music does not stutter): manifold pressure, the wide one
// beside it, and one of the five slow values.
static void temp_read(void){ uint8_t a[64]; int n; static int turn; int k=turn++%5;   // rotating: coolant, oil, trans, IAT2, barometer
    if(k==0){ const uint8_t q[]={0x01,0x05}; n=req(0x7E0,0x7E8,q,2,a,60); if(n>=3){ coolant_c=a[2]-40; set_tile(T_COOLANT,coolant_c); } }
    else if(k==1&&oil_src){ if(oil_src==1){ const uint8_t q[]={0x01,0x5C}; n=req(0x7E0,0x7E8,q,2,a,60); if(n>=3)set_tile(T_OIL,a[2]-40); }
                            else { const uint8_t q[]={0x22,0x13,0x10}; n=req(0x7E0,0x7E8,q,3,a,60); if(n>=5)set_tile(T_OIL,(a[3]*256+a[4])/100.0-40); } }
    else if(k==2&&trans_src){ const uint8_t q[]={0x22,0x1E,0x1C}; n=trans_src==1?req(0x7E1,0x7E9,q,3,a,60):req(0x7E0,0x7E8,q,3,a,60);
      if(n>=5){ int raw=(int16_t)(a[3]<<8|a[4]); double c16=raw/16.0,c80=raw/80.0;
        if(!trans_div&&coolant_c>-50){ trans_div=fabs(c16-coolant_c)<=fabs(c80-coolant_c)?16:80; LOG("trans temp raw %d: /16 = %.0f C, /80 = %.0f C, coolant %.0f C -> using /%d",raw,c16,c80,coolant_c,trans_div); }
        if(trans_div)set_tile(T_TRANS,trans_div==16?c16:c80); } }
    else if(k==3&&iat2_src){ const uint8_t q[]={0x01,(uint8_t)(iat2_src==3?0x68:0x77)}; n=req(0x7E0,0x7E8,q,2,a,60); if(n>=5&&iat2_src!=1)set_tile(T_IAT2,a[4]-40); else if(n>=4&&iat2_src==1)set_tile(T_IAT2,a[3]-40); }
    else if(k==4&&(turn/5)%20==1){ const uint8_t q[]={0x01,0x33}; n=req(0x7E0,0x7E8,q,2,a,60); if(n>=3&&a[2]>60&&a[2]<110)baro=a[2]; } }
// the four temperatures alone, for the header of every screen but BOOST: each about every 2 s
static void temps_step(void){ static double last; if(now()-last<0.4)return; last=now(); temp_read(); }
// Several values per request (2026-12-10, logs/car69): the engine (7E0) and transmission (7E1) computers answer
// several mode 01 or mode 22 values in one request, in the order asked. A request whose answer fits one or two CAN
// frames (up to 13 bytes) costs little more than a single one (oil temperature and manifold pressure: 13 ms against
// 21 ms asked apart); longer answers gain little (4 values, 16 bytes: 34 ms against 33). The ABS module (760) refuses (code 31).
// So values are bundled per module up to a 13-byte answer, and only values that answered before (their length is
// known, so the answer can be split). Values read together are also read at the same moment.
#define BUNDLE_MAX 13
// Mode 01 values in one request: up to 6 (SAE J1979). Returns req()'s answer length, -5 if the answer does not split
// as expected. After 3 such failures in a row every value is asked alone for the rest of the run.
static int b01_bad, b01_off, b01_ok;
static int ask01(const int*ps,int np,int ms){ uint8_t q[8],a[64]; q[0]=0x01; for(int i=0;i<np;i++)q[1+i]=(uint8_t)ps[i];
  int n=req(0x7E0,0x7E8,q,1+np,a,ms); if(np==1||n==-9)return n;                        // req() keeps a single answer itself
  if(n<=0){ if((n==-3||++b01_bad>=3)&&!b01_off){ b01_off=1; LOG("mode 01: several values per request %s; one at a time from now",n==-3?"refused":"unanswered 3 times"); } return n; }
  int pos=1,ok=a[0]==0x41; for(int i=0;i<np&&ok;i++){ int L=E.pid[ps[i]].n; if(pos+1+L>n||a[pos]!=ps[i])ok=0; else pos+=1+L; }
  if(!ok){ char hx[60]; hexs(hx,a,n); if(++b01_bad>=3&&!b01_off){ b01_off=1; LOG("mode 01: several values per request did not split 3 times (last: %s); one at a time from now",hx); } return -5; }
  b01_bad=0; if(!b01_ok++)LOG("mode 01: several values per request: works (%d in one)",np);
  pos=1; for(int i=0;i<np;i++){ int L=E.pid[ps[i]].n; pid_got(ps[i],a+pos+1,L); pos+=1+L; }
  samples+=np-1; rate_n+=np-1; publish(); return n; }
static void boost_step(void){ uint8_t a[64]; int n; static double last;
  if(now()-last<interval(R_FAST)-0.005)return; last=now();          // a pass takes at least 50 ms: this runs every pass
  // 0B and the wide pressure in one request once both have answered alone (see BUNDLE_MAX), else one after the other
  int ext=ext_pid&&!ext_bad, both=0, m=0;
  if(ext&&!b01_off&&E.pid[0x0B].n==1&&E.pid[ext_pid].n&&3+1+E.pid[ext_pid].n<=BUNDLE_MAX){ const int ps[2]={0x0B,ext_pid};
    n=ask01(ps,2,80); if(n==-9)return; both=n>0; if(both){ map_kpa=E.pid[0x0B].b[0]; m=2+E.pid[ext_pid].n; memcpy(a+2,E.pid[ext_pid].b,E.pid[ext_pid].n); } }
  if(!both){ { const uint8_t q[]={0x01,0x0B}; n=req(0x7E0,0x7E8,q,2,a,80); }
    if(n>=3)map_kpa=a[2]; }
  if(!ecu_ok)return;
  if(ext){ double v=-1;
    if(!both){ const uint8_t q[]={0x01,(uint8_t)ext_pid}; m=req(0x7E0,0x7E8,q,2,a,60); if(m==-9)return; }   // a[2..]: the wide value's data either way
    if(ext_pid==0x87&&m>=5)v=(a[3]*256+a[4])/32.0; else if(ext_pid==0x70&&m>=7)v=(a[5]*256+a[6])/32.0;
    if(v>=0){ static int disagree; if(map_kpa<245&&fabs(v-map_kpa)>12){ if(++disagree>5){ ext_bad=1; map_ext=-1; LOG("PID %02x disagrees with PID 0B (%.1f vs %d kPa); ignoring it",ext_pid,v,map_kpa); } } else { disagree=0; map_ext=v; } } }
  temp_read();
  E.boost_psi=((map_ext>=0?map_ext:map_kpa)-baro)*0.145038;
}
// The mode 01 values the screens want, most overdue first (relative to their interval), at most 6 requests per pass
// so the boost set and new wants are not starved. Each request takes along the other wanted values that are due or
// nearly due (from 30% of their interval early) while the answer stays within BUNDLE_MAX. Torque and rpm always go
// together: hp is their product, and read apart they are 25-50 ms out of step during a pull. A value that times out
// is left alone for 2 s: each miss costs 80 ms.
static int w01(int p){ return want[p]&&(!E.sup_n||has(p)); }
static void poll_wanted(void){
  for(int k=0;k<6&&ecu_ok;k++){ int best=-1; double bl=0,t=now();
    for(int p=0;p<256;p++){ if(!w01(p))continue; double l=(t-due[p])/interval(want[p]); if(l>=0&&(best<0||l>bl)){ best=p; bl=l; } }
    if(best<0)return;
    int ps[6]={best},np=1,bytes=1+1+E.pid[best].n;
    if(!b01_off&&E.pid[best].n){
      int pr=best==0x62?0x0C:best==0x0C?0x62:-1;
      if(pr>=0&&w01(pr)&&E.pid[pr].n&&bytes+1+E.pid[pr].n<=BUNDLE_MAX){ ps[np++]=pr; bytes+=1+E.pid[pr].n; }
      while(np<6){ int c=-1; double cl=0;
        for(int p=0;p<256;p++){ if(!w01(p)||!E.pid[p].n||bytes+1+E.pid[p].n>BUNDLE_MAX)continue; int in=0; for(int i=0;i<np;i++)in|=ps[i]==p; if(in)continue;
          double l=(t-due[p])/interval(want[p]); if(l>=-0.3&&(c<0||l>cl)){ c=p; cl=l; } }
        if(c<0)break; ps[np++]=c; bytes+=1+E.pid[c].n; } }
    int n=ask01(ps,np,80); if(n==-9)return;
    if(np>1&&n<0){ np=1; n=ask01(ps,1,80); if(n==-9)return; }                          // the bundle failed: the most overdue alone
    if(np==1&&n<2)due[best]=now()+(n==-1?2.0:interval(want[best])); } }                  // an answer already set due[] in pid_got()
// Mode 22 values (XREQ in screens.c), the same way, at most 4 per pass. The engine (7E0) and transmission (7E1) have
// filters from op_connect; any other module (the body module 726 for the tires) gets one the first time it is
// asked. A value refused 3 times in a row, or unanswered 6 times in a row, is not asked again this run (Car.xdead);
// a timeout leaves it alone for 5 s.
static uint16_t fmods[8]; static int8_t fmods_ok[8]; static int xrefused[X_COUNT], xlogged[X_COUNT], xsilent[X_COUNT];
static int xmodule(uint16_t tx){ if(tx==0x7E0||tx==0x7E1)return 1;
  for(int i=0;i<fmods_n;i++)if(fmods[i]==tx)return fmods_ok[i];
  if(fmods_n>=8)return 0; int id=op_filter_add(tx,tx+8u); fmods[fmods_n]=tx; fmods_ok[fmods_n]=id>=0||id==-4;
  LOG("filter for module %03x -> %03x: %s",tx,tx+8,id>=0||id==-4?"set":id==-2?"refused by the adapter":"no reply"); return fmods_ok[fmods_n++]; }
// Mode 22 bundles, per module: unknown until the first one, then on; a refusal (the ABS module) turns them off for
// that module for the run, and so do 3 answers in a row that do not split as expected.
static uint16_t xbm[8]; static int8_t xbad[8], xboff[8]; static int xbm_n;
static int xbslot(uint16_t tx){ for(int i=0;i<xbm_n;i++)if(xbm[i]==tx)return i; if(xbm_n>=8)return -1; xbm[xbm_n]=tx; xbad[xbm_n]=xboff[xbm_n]=0; return xbm_n++; }
// a value arrived (alone or in a bundle): keep it, and log the first raw answer
static void xgot(int i,const uint8_t*b,int len,const uint8_t*raw,int rn,const char*rq){ char hx[60]; Pid*d=&E.x[i];
  d->n=len>(int)sizeof d->b?(int)sizeof d->b:len; memcpy(d->b,b,d->n); d->t=now()-t0; E.xno[i]=0; xrefused[i]=0; xsilent[i]=0;
  xdue[i]=now()+interval(xwant[i]); if(!xlogged[i]++){ hexs(hx,raw,rn); LOG("first answer, %s (%03x %s): %s",XREQ[i].what,XREQ[i].tx,rq,hx); } }
static int xok(int i,const uint32_t*key){ return xwant[i]&&XREQ[i].did&&!(E.xdead>>i&1)&&((uint32_t)XREQ[i].tx<<16|XREQ[i].did)==key[i]; }
static void poll_xwanted(void){ uint8_t a[64]; static uint32_t key[X_COUNT];
  for(int i=0;i<X_COUNT;i++){ uint32_t k=(uint32_t)XREQ[i].tx<<16|XREQ[i].did; if(k!=key[i]){ key[i]=k; xrefused[i]=xsilent[i]=xlogged[i]=0; E.xdead&=~(1ull<<i); E.x[i].n=0; E.xno[i]=0; E.xkey[i]=k; xdue[i]=0; publish(); } }   // a request changed
  for(int k=0;k<4&&ecu_ok;k++){ int best=-1; double bl=0,t=now();
    for(int i=0;i<X_COUNT;i++){ if(!xok(i,key))continue; double l=(t-xdue[i])/interval(xwant[i]); if(l>=0&&(best<0||l>bl)){ best=i; bl=l; } }
    if(best<0)return;
    XReq rc=XREQ[best]; const XReq*r=&rc;                                                  // a copy: a screen may change XREQ meanwhile
    if(!xmodule(r->tx)){ xdue[best]=now()+30; continue; }
    // a bundle: other due or nearly due values of the same module that answered before, up to BUNDLE_MAX bytes
    int bs=r->mode!=0x21?xbslot(r->tx):-1, ids[4]={best}, ni=1, bytes=1+2+E.x[best].n;
    if(bs>=0&&!xboff[bs]&&xlogged[best]&&E.x[best].n&&E.x[best].n<(int)sizeof E.x[best].b){
      while(ni<4){ int c=-1; double cl=0;
        for(int i=0;i<X_COUNT;i++){ if(!xok(i,key)||XREQ[i].tx!=r->tx||XREQ[i].mode==0x21||!xlogged[i]||!E.x[i].n||E.x[i].n>=(int)sizeof E.x[i].b||E.xno[i])continue;
          if(bytes+2+E.x[i].n>BUNDLE_MAX)continue; int in=0; for(int m=0;m<ni;m++)in|=ids[m]==i||XREQ[ids[m]].did==XREQ[i].did; if(in)continue;
          double l=(t-xdue[i])/interval(xwant[i]); if(l>=-0.3&&(c<0||l>cl)){ c=i; cl=l; } }
        if(c<0)break; ids[ni++]=c; bytes+=2+E.x[c].n; } }
    if(ni>1){ uint8_t q[12]; char rq[40]; int o=snprintf(rq,sizeof rq,"22"); q[0]=0x22;
      for(int m=0;m<ni;m++){ q[1+2*m]=(uint8_t)(XREQ[ids[m]].did>>8); q[2+2*m]=(uint8_t)XREQ[ids[m]].did; o+=snprintf(rq+o,sizeof rq-o," %04x",XREQ[ids[m]].did); }
      int n=req(r->tx,r->tx+8u,q,1+2*ni,a,100); if(n==-9)return;
      int pos=1,ok=n>0&&a[0]==0x62; for(int m=0;m<ni&&ok;m++){ int L=E.x[ids[m]].n; if(pos+2+L>n||a[pos]!=q[1+2*m]||a[pos+1]!=q[2+2*m])ok=0; else pos+=2+L; }
      if(ok){ pos=1; for(int m=0;m<ni;m++){ int L=E.x[ids[m]].n; xgot(ids[m],a+pos+2,L,a,n,rq); pos+=2+L; }
        xbad[bs]=0; samples+=ni-1; rate_n+=ni-1; publish(); continue; }
      char hx[60]; hexs(hx,a,n>0?n:0);
      if(n==-3){ xboff[bs]=1; LOG("module %03x refuses several values in one request (code %02x); one at a time from now",r->tx,a[0]); }
      else if(++xbad[bs]>=3){ xboff[bs]=1; LOG("module %03x: several values per request failed 3 times (%d: %s); one at a time from now",r->tx,n,hx); } }
    // one value alone (or the bundle failed)
    int m21=r->mode==0x21, qn=m21?2:3; char rq[12]; uint8_t q[3]; q[0]=m21?0x21:0x22;    // mode 21: one-byte identifier
    if(m21){ q[1]=(uint8_t)r->did; snprintf(rq,sizeof rq,"21 %02x",r->did&0xFF); } else { q[1]=(uint8_t)(r->did>>8); q[2]=(uint8_t)r->did; snprintf(rq,sizeof rq,"22 %04x",r->did); }
    int n=req(r->tx,r->tx+8u,q,qn,a,100);
    if(n==-9)return;
    if(n>qn&&a[qn-1]==q[qn-1]){ xgot(best,a+qn,n-qn,a,n,rq); publish(); }
    else if(n==-3){ E.xno[best]=1; publish();
      if(++xrefused[best]>=3){ E.xdead|=1ull<<best; publish(); LOG("%s (%03x %s) refused 3 times (code %02x); not asking again",r->what,r->tx,rq,a[0]); } xdue[best]=now()+10; }
    else { xdue[best]=now()+(n==-1?5.0:interval(xwant[best])); if(n==-1){ E.xno[best]=2; publish(); }
      if(n==-1&&++xsilent[best]>=6){ E.xdead|=1ull<<best; publish(); LOG("%s (%03x %s): no answer 6 times; not asking again",r->what,r->tx,rq); } } } }
static void set_status(void){
  for(int k=0;k<4;k++)if(E.tile[k]!=NOVAL&&now()-tile_t[k]>6)E.tile[k]=NOVAL;          // stale -> "--"
  if(!op_ok){ E.have=0; strcpy(E.status,"NO OBD ADAPTER"); return; }
  if(parked){ strcpy(E.status,"CAR OFF: OBD QUIET"); return; }
  if(!ecu_ok){ strcpy(E.status,"ENGINE COMPUTER SILENT"); return; }
  if(now()-rate_t0>=2){ obd_rate=rate_n/(now()-rate_t0); rate_t0=now(); rate_n=0; }
  snprintf(E.status,sizeof E.status,"OBD %.0f/s%s",obd_rate,(wflags&W_BOOST)&&map_ext<0&&map_kpa>=254?"  SENSOR AT LIMIT":"");
}

// ---------------------------------------------------------------- trouble codes (OBD thread)
static void scan_end_iso(void){ if(op_ok){ op_can_close(); fmods_n=0; if(op_iso_open()){ LOG("the ISO 15765 channel would not open again"); lost(); } } }
static void dtc_txt(uint16_t c,char*o){ sprintf(o,"%c%d%03X","PCBU"[c>>14],(c>>12)&3,c&0xFFF); }
static void dtc_done(int ok){ E.dtc_state=ok?DTC_DONE:DTC_FAILED; E.dtc_seq++; publish(); }
// r = 1: read; 2: clear (mode 04) on the engine computer and the transmission module, then read.
// A clear answer can take seconds (the module says 7F 78 "wait" meanwhile; obd_to waits through it).
static int can_ask(uint32_t tx,uint32_t rx,const uint8_t*q,int qn,uint8_t*a,int an);
// Every other module's codes (UDS 19 02 0D: report the codes whose status has test failed, pending or confirmed),
// which a generic OBD reader never asks. The modules are the last SCAN's, else the 26 that answered it in car90.
// Over raw CAN like the scan (the ISO 15765 channel has a filter for only a few modules), about 2-5 s; then ISO
// 15765 again. An answer is 59 02 <mask it can report> and 4 bytes a code: 3 of code (the first two as in OBD-II, the
// third the failure type) and its status (1 failing now, 4 pending, 8 confirmed). Returns the modules that answered.
static int dtc_modules(void){ static const uint16_t CAR90[]={0x706,0x707,0x720,0x721,0x726,0x730,0x733,0x734,0x735,0x736,0x737,0x740,0x741,
    0x750,0x754,0x760,0x764,0x784,0x7B2,0x7B7,0x7C1,0x7C2,0x7C4,0x7C5,0x7C7,0x7F1};
  uint16_t tx[SCAN_MAX],rx[SCAN_MAX]; int nm=0,ok=0; uint8_t a[256]; char s[8];
  if(E.scan_state==SCAN_DONE&&E.scan_n>0){ for(int i=0;i<E.scan_n;i++)if(E.scan[i].tx!=0x7E0&&E.scan[i].tx!=0x7E1){ tx[nm]=E.scan[i].tx; rx[nm++]=E.scan[i].rx; } }
  else for(int i=0;i<(int)(sizeof CAR90/sizeof*CAR90);i++){ tx[nm]=CAR90[i]; rx[nm++]=CAR90[i]+8; }
  int r=op_can_open(); if(r){ LOG("trouble codes, modules: the raw CAN channel would not open (%d)",r); E.dtc_mods=0; scan_end_iso(); return op_ok?0:-9; }
  for(int i=0;i<nm;i++){ const uint8_t q[3]={0x19,0x02,0x0D}; int n=can_ask(tx[i],rx[i],q,3,a,sizeof a);
    if(n==-9){ lost(); return -9; }
    if(n==-3){ LOG("trouble codes, %03x: refused (code %02x)",tx[i],a[0]); continue; }
    if(n<3){ LOG("trouble codes, %03x: no answer",tx[i]); continue; }
    ok++; int c=(n-3)/4; LOG("trouble codes, %03x: %d",tx[i],c);
    for(int j=0;j<c;j++){ const uint8_t*d=a+3+4*j; uint16_t code=d[0]<<8|d[1]; if(!code&&!d[2])continue; dtc_txt(code,s);
      LOG("  %s-%02X status %02x",s,d[2],d[3]);
      if(E.dtc_n<DTC_MAX)E.dtc[E.dtc_n++]=(Dtc){code,(uint8_t)(d[3]&8?DTC_STORED:DTC_PENDING),2,tx[i],d[2]}; } }
  E.dtc_mods=ok; LOG("trouble codes, modules: %d of %d answered",ok,nm);
  scan_end_iso(); return op_ok?ok:-9; }
static void dtc_run(int r){ uint8_t a[64]; char s[8]; int n,eng=0; static const uint32_t tx[2]={0x7E0,0x7E1}; static const char*nm[2]={"engine","transmission"};
  static const uint8_t modes[3]={0x03,0x07,0x0A}; static const char*kn[3]={"stored","pending","permanent"};
  E.dtc_state=DTC_BUSY; publish();
  if(!op_ok){ LOG("trouble codes: no adapter"); dtc_done(0); return; }
  if(r==2){ const uint8_t q[]={0x04};
    for(int e=0;e<2;e++){ n=req(tx[e],tx[e]+8,q,1,a,3000); if(n==-9){ dtc_done(0); return; }
      if(n>=1)LOG("clear trouble codes, %s: done",nm[e]); else if(n==-3)LOG("clear trouble codes, %s: refused (code %02x)",nm[e],a[0]); else LOG("clear trouble codes, %s: no answer",nm[e]);
      if(!e)E.dtc_clear=n>=1?1:n==-3?-(int)a[0]:-1; } }
  else E.dtc_clear=0;
  E.dtc_n=0;
  for(int e=0;e<2;e++)for(int k=0;k<3;k++){ const uint8_t q[]={modes[k]}; n=req(tx[e],tx[e]+8,q,1,a,500);
    if(n==-9){ dtc_done(0); return; }
    if(n==-3){ LOG("trouble codes, %s, %s (%02x): refused (code %02x)",nm[e],kn[k],modes[k],a[0]); continue; }
    if(n<1){ LOG("trouble codes, %s, %s (%02x): no answer",nm[e],kn[k],modes[k]); continue; }
    if(!e)eng=1;
    int c=n>=2?a[1]:0; LOG("trouble codes, %s, %s (%02x): %d",nm[e],kn[k],modes[k],c);    // CAN: <mode|40> <count> <hi> <lo> ...
    for(int i=0;i<c&&3+2*i<n;i++){ uint16_t code=a[2+2*i]<<8|a[3+2*i]; if(!code)continue; dtc_txt(code,s); LOG("  %s",s);
      if(E.dtc_n<DTC_MAX)E.dtc[E.dtc_n++]=(Dtc){code,(uint8_t)k,(uint8_t)e,0,0}; } }
  int m=dtc_modules(); if(m==-9){ dtc_done(0); return; }
  dtc_done(eng||m>0);
}

// ---------------------------------------------------------------- module scan (OBD thread): which modules this car has
// For the length of the scan the adapter runs raw CAN instead of ISO 15765. Tester Present (02 3E 00) goes as a
// single frame to every 11-bit address 700-7FF; any frame that comes back within SCAN_WAIT is an answer, a refusal
// (7F 3E ..) as much as 7E 00. The OBD port is silent unless asked (the gateway), so a frame is taken as the answer
// to the address just asked; the log has the raw bytes to check that. An address already seen answering is some
// module's answer address and is not asked itself. 7DF, the address every engine-related module listens on, is
// skipped: all of them answer it at once (car73). About 256 x 80 ms = 20 s. Then each module found is asked who it
// is (scan_ident), still over raw CAN, and then ISO 15765 again.
#define SCAN_WAIT 0.08
#define ID_WAIT 0.15
// One mode 22 request over the raw CAN channel, with the ISO 15765 framing done here (the adapter's own ISO 15765
// channel would need a filter per module): a single frame out; a single frame back, or a first frame, our flow
// control (30 00 00: the rest at once, no gap) and the consecutive frames. Each frame is waited for ID_WAIT, a
// "wait" (7F .. 78) up to 1 s. Returns the answer length (at most an bytes kept), -1 no answer, -3 refused (a[0] = its
// code), -9 USB failed.
static int can_ask(uint32_t tx,uint32_t rx,const uint8_t*q,int qn,uint8_t*a,int an){
  uint8_t d[8]={0}; d[0]=(uint8_t)qn; memcpy(d+1,q,qn); if(op_can_send(tx,d)<0)return -9;
  double end=now()+ID_WAIT; int len=-1,got=0,sn=1; Rx x;
  for(;;){ while(next(&x)){ if(x.kind!=2||x.ch!='5'||(x.type&0x20)||x.id!=rx||x.dn<2)continue;
      int pci=x.d[0]>>4;
      if(len<0&&pci==0){ int l=x.d[0]&15; if(l<1||l>x.dn-1)continue;                                    // single frame
        if(x.d[1]==0x7F&&l>=3&&x.d[2]==q[0]){ if(x.d[3]==0x78){ end=now()+1.0; continue; } a[0]=x.d[3]; return -3; }
        if(x.d[1]!=(q[0]|0x40)||(qn>=2&&l>=2&&x.d[2]!=q[1]))continue; if(l>an)l=an; memcpy(a,x.d+1,l); return l; }
      if(len<0&&pci==1&&x.dn==8){ if(x.d[2]!=(q[0]|0x40)||(qn>=2&&x.d[3]!=q[1]))continue;              // first frame
        len=(x.d[0]&15)<<8|x.d[1]; for(got=0;got<6&&got<len;got++)if(got<an)a[got]=x.d[2+got];
        const uint8_t fc[8]={0x30,0,0,0,0,0,0,0}; if(op_can_send(tx,fc)<0)return -9; end=now()+ID_WAIT; continue; }
      if(len>=0&&pci==2&&(x.d[0]&15)==(sn&15)){ for(int i=1;i<x.dn&&got<len;i++,got++)if(got<an)a[got]=x.d[i];   // consecutive frame
        sn++; end=now()+ID_WAIT; if(got>=len)return len<an?len:an; } }
    double left=end-now(); if(left<=0)return -1; fill((int)(left*1000)+1); } }
// Who each module is: the identification values most modules of a CX-5 answered (ref/), asked in this order, about
// 28 x 4 x 10-150 ms = 2-17 s. F113 and F111 are part numbers in Ford's scheme (Mazda uses its diagnostics), F188 the
// software number, F197 the system name. The first answer that looks like a Mazda part number (4 letters or digits,
// a dash or not, then the 2-digit group that names the part: 18 engine computer, 67 body electrics, ...) is kept in
// ScanHit.id for the screen, else the first text. Every answer is logged raw and as text.
static int part_like(const char*s){ for(int i=0;i<4;i++)if(!isalnum((unsigned char)s[i]))return 0; if(s[4]=='-')s++; return isdigit((unsigned char)s[4])&&isdigit((unsigned char)s[5]); }
static int scan_ident(void){ static const uint16_t dids[]={0xF113,0xF111,0xF188,0xF197}; uint8_t a[64];
  E.scan_state=SCAN_NAMING; E.scan_at=0; publish();
  LOG("module id: asking %d module%s who %s",E.scan_n,E.scan_n==1?"":"s",E.scan_n==1?"it is":"they are");
  for(int i=0;i<E.scan_n;i++){ ScanHit*h=&E.scan[i]; char best[16]=""; int bp=0; E.scan_at=i; publish();
    for(int k=0;k<(int)(sizeof dids/sizeof*dids);k++){ const uint8_t q[3]={0x22,(uint8_t)(dids[k]>>8),(uint8_t)dids[k]};
      int n=can_ask(h->tx,h->rx,q,3,a,sizeof a); if(n==-9)return -9;
      if(n==-3){ LOG("module id: %03x %04X -> refused (code %02x)",h->tx,dids[k],a[0]); continue; }
      if(n<3){ LOG("module id: %03x %04X -> no answer",h->tx,dids[k]); continue; }
      char t[64],hx[200]; int tn=0,e=n; while(e>3&&(a[e-1]==0||a[e-1]==0xFF||a[e-1]==' '))e--;      // padding off the end
      for(int j=3;j<e&&tn<(int)sizeof t-1;j++)t[tn++]=a[j]>=0x20&&a[j]<0x7F?(char)a[j]:'.'; t[tn]=0;
      hx[0]=0; for(int j=0;j<n&&j<64;j++)sprintf(hx+3*j,"%02x ",a[j]);
      LOG("module id: %03x %04X -> \"%s\" (raw %s)",h->tx,dids[k],t,hx);
      char*p=t; while(*p==' '||*p=='.')p++; int pl=(int)strlen(p)>=6&&part_like(p);
      if(*p&&(bp==0||(pl&&bp<2))){ snprintf(best,sizeof best,"%s",p); for(char*c=best;*c;c++)*c=(char)toupper((unsigned char)*c); bp=pl?2:1; } }
    memcpy(h->id,best,sizeof h->id); publish(); }
  return 0; }
// The head unit's diagnostics (784, car78): what MDARS can reach in it, as a map for finding what its backup/restore
// needs. Every step only asks; nothing is written, started, reset, erased or downloaded. Parked, after SCAN has
// named the modules (scan_probe, ~10 s):
//   1. sessions: 10 03 and every sub-function 04-7E (02, programming, is never asked: on a head unit it can mean the
//      boot loader). One accepted goes back with 10 01 at once; a session also lapses by itself after 5 s.
//   2. services: each ID with no parameters (a module that has the service answers "wrong length", 13, one that has
//      not "not supported", 11), in the default session and in 10 03. That includes the flashing ones (34 36 37):
//      with no parameters they cannot do anything. Reset, clear codes, communication control, DTC setting and
//      write-memory are not asked.
//   3. security levels: 27 <odd level> asks for a seed, 01-7D, in 10 03. A seed is logged; no key is ever sent (a
//      wrong key counts toward a lock-out).
// While driving (hu_bg, below): every routine and every value. Logged as `head unit: ...`.
static const ScanHit*hu; static int hu_ext; static double hu_tp;
static void hu_hex(char*hx,const uint8_t*a,int n){ hx[0]=0; for(int j=0;j<n&&j<64;j++)sprintf(hx+3*j,"%02x ",a[j]); }
static void hu_log(int svc,int id,const uint8_t*a,int n){ char t[100],hx[200]; int tn=0,pr=n>3;
  for(int j=3;j<n&&tn<(int)sizeof t-1;j++){ if(a[j]>=0x20&&a[j]<0x7F)t[tn++]=(char)a[j]; else if(a[j]&&a[j]!=0xFF)pr=0; } t[tn]=0; hu_hex(hx,a,n);
  if(pr&&tn>=3)LOG("head unit: %02X %04X -> \"%s\" (raw %s)",svc,id,t,hx); else LOG("head unit: %02X %04X -> %s",svc,id,hx); }
static int hu_ask(const uint8_t*q,int qn,uint8_t*a,int an){
  if(hu_ext&&now()-hu_tp>2.0){ const uint8_t d[8]={2,0x3E,0x80}; if(op_can_send(hu->tx,d)<0)return -9; hu_tp=now(); }
  return can_ask(hu->tx,hu->rx,q,qn,a,an); }
static int hu_session(int sub,uint8_t*a){ const uint8_t q[2]={0x10,(uint8_t)sub}; int n=can_ask(hu->tx,hu->rx,q,2,a,32);
  if(n>=2){ hu_ext=sub!=1; hu_tp=now(); } else if(sub==1)hu_ext=0; return n; }
static void hu_at(int k){ E.scan_at=(int)(hu-E.scan)<<12|k; publish(); }
static int hu_services(const char*where){ static const uint8_t S[]={0x10,0x19,0x22,0x23,0x24,0x27,0x29,0x2A,0x2C,0x2E,0x2F,0x31,0x34,0x35,0x36,0x37,0x38,0x3E,
    0x83,0x84,0x86,0x87,0x12,0x17,0x18,0x1A,0x21,0x30,0x3B,0x81,0x82,0xA0,0xA1,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,0xA8,0xA9,0xAA,0xAB,0xAC,0xAD,0xAE,0xAF,
    0xB0,0xB1,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8,0xB9,0xBA,0xBB,0xBC,0xBD,0xBE};
  char ok[600]="",no[400]=""; int oo=0,no_=0; uint8_t a[64];
  for(int i=0;i<(int)sizeof S;i++){ int n=hu_ask(S+i,1,a,sizeof a); if(n==-9)return -9;
    if(n==-3&&a[0]==0x11)no_+=snprintf(no+no_,sizeof no-no_,"%02X ",S[i]);
    else if(n==-3)oo+=snprintf(ok+oo,sizeof ok-oo,"%02X(%02x) ",S[i],a[0]);
    else if(n<0)oo+=snprintf(ok+oo,sizeof ok-oo,"%02X(silent) ",S[i]);
    else { char hx[200]; hu_hex(hx,a,n); oo+=snprintf(ok+oo,sizeof ok-oo,"%02X(answer %s) ",S[i],hx); } }
  LOG("head unit: services, %s: there (code): %s",where,ok); LOG("head unit: services, %s: not supported: %s",where,no); return 0; }
static int scan_probe(void){ uint8_t a[64]; char hx[200]; int i=0; while(i<E.scan_n&&E.scan[i].tx!=0x784)i++;
  if(i>=E.scan_n){ LOG("head unit: 784 did not answer the scan, not probed"); return 0; }
  hu=&E.scan[i]; hu_ext=0; double t1=now(); E.scan_state=SCAN_PROBING; hu_at(0);
  LOG("head unit: probing 784 (answers from %03x); asks only, writes nothing",hu->rx);
  int n=hu_session(3,a); if(n==-9)return -9;                                                  // 1. sessions
  if(n>=2){ hu_hex(hx,a,n); LOG("head unit: session 03 accepted: %s",hx); }
  else if(n==-3)LOG("head unit: session 03 refused (code %02x)",a[0]); else LOG("head unit: session 03: no answer");
  char no[300]=""; int o=0;
  for(int sub=4;sub<=0x7E;sub++){ if(!(sub&7))hu_at(sub*200/0x7E); n=hu_session(sub,a); if(n==-9)return -9;
    if(n>=2){ hu_hex(hx,a,n); LOG("head unit: session %02X accepted: %s",sub,hx); if(hu_session(1,a)==-9)return -9; }
    else if(n==-3&&a[0]==0x12)continue; else o+=snprintf(no+o,sizeof no-o,"%02X(%s%02x) ",sub,n==-3?"":"silent ",n==-3?a[0]:0); }
  LOG("head unit: sessions 04-7E other than accepted or not-supported (12): %s",no);
  hu_at(220); if(hu_session(1,a)==-9||hu_services("default session"))return -9;               // 2. services
  hu_at(300); if(hu_session(3,a)==-9||hu_services("session 03"))return -9;
  hu_at(380); char sd[1200]=""; o=0;                                                          // 3. security levels
  for(int lv=1;lv<=0x7D;lv+=2){ const uint8_t q[2]={0x27,(uint8_t)lv}; n=hu_ask(q,2,a,sizeof a); if(n==-9)return -9;
    if(n>=2){ hu_hex(hx,a,n); LOG("head unit: security level %02X gives a seed: %s",lv,hx); }
    else if(n==-3&&a[0]==0x12)continue; else o+=snprintf(sd+o,sizeof sd-o,"%02X(%s%02x) ",lv,n==-3?"":"silent ",n==-3?a[0]:0); }
  LOG("head unit: security levels other than a seed or not-supported (12): %s",sd);
  if(hu_session(1,a)==-9)return -9; hu_at(512);
  LOG("head unit: probe done in %.0f s",now()-t1); return 0; }
// The head unit sweep while driving (hu_bg, OBD thread): 31 03 <id> (request a routine's results: runs nothing; a
// routine that exists but was not started answers 24, one that does not 31) for 0000-FFFF, then 22 <id> for
// 0000-FFFF, both in session 03, through an adapter filter for 784 -> 78C next to the gauge's own requests: one per
// pass while our screen shows, up to 3 while it is hidden. An answer is logged; a refusal other than 31 too (33:
// there but locked behind security access, 22: there but not now). Answers are cut at 64 bytes (the adapter's
// packet). Where it is (stage, next id, session) is a `husweep` line in trips.txt, saved every 30 s with the fuel
// totals, so it goes on where the last drive stopped; Car.hu_sweep (per mille) shows on SCAN. Session 03 stays open
// because every request restarts its 5 s timer; after a gap it is asked again. If the head unit will not open 03
// (it may refuse while moving) the sweep uses the default session after 20 tries. An id that gets no answer twice is
// skipped only if Tester Present still answers (else the head unit is asleep and the same id is asked later).
static int hb_stage, hb_next, hb_sess=3, hb_hits[2], hb_dirty, hb_try, hb_refuse03, hb_first=-1, hb_same=1, hb_logged, hb_mute; static double hb_wait, hb_last;
static void hb_pub(void){ E.hu_sweep=hb_stage>=2?1000:(int)(((long)hb_stage*65536+hb_next)*1000/131072); }
static void hb_load(const char*s){ const char*p=strstr(s,"\nhusweep "); if(!p&&!strncmp(s,"husweep ",8))p=s-1;
  if(p&&sscanf(p+9,"%d %x %d %d %d",&hb_stage,&hb_next,&hb_sess,&hb_hits[0],&hb_hits[1])==5){ if(hb_stage<0||hb_stage>2||hb_next<0||hb_next>0xFFFF)hb_stage=hb_next=0;
    LOG("head unit sweep: %s at %04X (session %02X), %d routines and %d values so far",hb_stage==0?"routines":hb_stage==1?"values":"done",hb_next,hb_sess,hb_hits[0],hb_hits[1]); }
  hb_pub(); }
static int hb_save(char*b,int max){ return snprintf(b,max,"# head unit sweep (gauge.c hu_bg): stage next-id session routines-found values-found\nhusweep %d %04X %d %d %d\n",hb_stage,hb_next,hb_sess,hb_hits[0],hb_hits[1]); }
static int hb_req(const uint8_t*q,int qn,uint8_t*a,int ms){ int n=obd_to(0x784,0x78C,q,qn,a,ms); if(n==-9)lost(); else hb_last=now(); return n; }
static void hb_advance(void){ hb_next++; hb_try=0; hb_mute=0; hb_dirty=1;
  if(hb_next<=0xFFFF){ hb_pub(); return; }
  LOG("head unit sweep: %s done, %d answered",hb_stage==0?"routines":"values",hb_hits[hb_stage]);
  hb_stage++; hb_next=0; hb_first=-1; hb_same=1; hb_pub();
  if(hb_stage>=2){ uint8_t a[64]; const uint8_t q[2]={0x10,0x01}; hb_req(q,2,a,150); LOG("head unit sweep: all done"); } }
static void hu_bg(int k){ uint8_t a[64];
  if(hb_stage>=2||!op_ok||now()<hb_wait)return;
  if(!xmodule(0x784)){ hb_wait=now()+60; return; }
  if(hb_sess==3&&now()-hb_last>3.0){ const uint8_t q[2]={0x10,0x03}; int n=hb_req(q,2,a,150); if(n==-9)return;
    if(n==-1){ hb_wait=now()+10; return; }
    if(n==-3){ if(hb_refuse03<3)LOG("head unit sweep: session 03 refused (code %02x)",a[0]);
      if(++hb_refuse03>=20||a[0]==0x12||a[0]==0x11){ hb_sess=1; hb_dirty=1; LOG("head unit sweep: going on in the default session"); } else { hb_wait=now()+15; return; } } }
  for(int j=0;j<k&&hb_stage<2;j++){ uint8_t q[4]; int qn=0, svc=hb_stage==0?0x31:0x22;
    q[qn++]=(uint8_t)svc; if(svc==0x31)q[qn++]=3; q[qn++]=(uint8_t)(hb_next>>8); q[qn++]=(uint8_t)hb_next;
    int n=hb_req(q,qn,a,hb_try?2000:100); if(n==-9)return;                                       // the retry waits for a long multi-frame answer
    if(n==-1){ if(++hb_try<2){ hb_last=0; hb_wait=now()+1; return; }
      const uint8_t tp[2]={0x3E,0x00}; int t=hb_req(tp,2,a,150); if(t==-9)return;
      if(t==-1&&++hb_mute<3){ LOG("head unit: %02X %04X -> no answer, and none to Tester Present after it; again in 20 s",svc,hb_next);
        hb_try=0; hb_last=0; hb_wait=now()+20; return; }                                          // asleep: the same id later
      if(t==-1){ LOG("head unit: %02X %04X -> silent 3 times, Tester Present too; skipped",svc,hb_next); hb_advance(); continue; }  // car84-92 stuck at 22 D901 this way
      LOG("head unit: %02X %04X -> no answer",svc,hb_next); hb_advance(); continue; }
    if(n==-3){ int c=a[0];
      if(c==0x7F||c==0x7E){ hb_last=0; if(hb_sess==1){ hb_advance(); continue; } return; }    // not in this session: 03 lapsed, asked again next pass
      if(hb_next<64){ if(hb_first<0)hb_first=c; else if(c!=hb_first)hb_same=0;
        if(hb_next==63&&hb_same&&hb_first!=0x31){ LOG("head unit sweep: %02X: the first 64 all refused with %02x, so it tells nothing; next stage",svc,c); hb_next=0xFFFF; hb_advance(); continue; } }
      if(c!=0x31&&hb_logged++<5000)LOG("head unit: %02X %04X -> refused (code %02x)",svc,hb_next,c);
      hb_advance(); continue; }
    hb_hits[hb_stage]++; hu_log(svc,hb_next,a,n); hb_advance(); } }
static void scan_end(int st){ E.scan_state=st; publish(); scan_end_iso(); }
static void scan_run(void){ uint8_t seen[256]={0};
  E.scan_state=SCAN_BUSY; E.scan_n=0; E.scan_at=0x700; publish();
  if(!op_ok){ LOG("module scan: no adapter"); E.scan_state=SCAN_FAILED; publish(); return; }
  int r=op_can_open(); if(r){ LOG("module scan: the raw CAN channel would not open (%d)",r); scan_end(SCAN_FAILED); return; }
  LOG("module scan: Tester Present to 700-7FF");
  for(uint32_t tx=0x700;tx<=0x7FF;tx++){
    E.scan_at=(int)tx; if(!(tx&7))publish();
    if(seen[tx&0xFF]||tx==0x7DF)continue;
    const uint8_t d[8]={0x02,0x3E,0x00,0,0,0,0,0};
    if(op_can_send(tx,d)<0){ lost(); E.scan_state=SCAN_FAILED; publish(); return; }
    double end=now()+SCAN_WAIT; Rx x;
    for(;;){ while(next(&x)){ if(x.kind!=2||x.ch!='5'||(x.type&0x20)||x.id<0x700||x.id>0x7FF||x.id==tx||x.dn<2)continue;   // 0x20: our own frame looped back
        char hx[60]; hexs(hx,x.d,x.dn); LOG("module scan: %03x -> answer from %03x: %s",tx,x.id,hx);
        if(seen[x.id&0xFF])continue; seen[x.id&0xFF]=1;
        uint8_t code=x.d[1]==0x7E?0:x.d[1]==0x7F&&x.dn>=4?x.d[3]:0xFF;
        if(E.scan_n<SCAN_MAX)E.scan[E.scan_n++]=(ScanHit){(uint16_t)tx,(uint16_t)x.id,code,""}; publish(); }
      double left=end-now(); if(left<=0)break; fill((int)(left*1000)+1); } }
  E.scan_at=0x800; LOG("module scan: done, %d module%s",E.scan_n,E.scan_n==1?"":"s");
  if(scan_ident()||scan_probe()){ lost(); E.scan_state=SCAN_FAILED; publish(); return; }
  scan_end(SCAN_DONE); }

// ---------------------------------------------------------------- demo (-demo): made-up values, on the OBD thread
static uint8_t u8(double v){ return v<0?0:v>255?255:(uint8_t)lround(v); }
static int w16(uint8_t*b,double v){ int x=v<0?0:v>65535?65535:(int)lround(v); b[0]=x>>8; b[1]=x; return 2; }
// raw data bytes for one PID, as this car would send them
static int demo_pid(int p,double t,uint8_t*b){ double rpm=1800+1400*sin(t*0.4)+300*sin(t*1.7), spd=60+40*sin(t*0.05), thr=18+14*sin(t*0.4);
  memset(b,0,11);
  if(p%0x20==0){ if(p/0x20<E.sup_n)memcpy(b,E.sup[p/0x20],4); return 4; }
  switch(p){
  case 0x01: case 0x41: b[1]=0x07; b[2]=0xE5; return 4;                 // MIL off, no codes, monitors complete
  case 0x03: b[0]=2; return 2;                                            // closed loop
  case 0x04: b[0]=u8((25+15*sin(t*0.4))*2.55); return 1;
  case 0x05: b[0]=129; return 1;                                          // 89 C
  case 0x06: b[0]=u8(128+6*sin(t*1.3)); return 1;
  case 0x07: b[0]=130; return 1;
  case 0x0A: b[0]=100; return 1;
  case 0x0B: b[0]=u8(map_kpa); return 1;
  case 0x0C: w16(b,rpm*4); return 2;
  case 0x0D: b[0]=demo_parked?0:u8(spd); return 1;
  case 0x0E: b[0]=u8((15+5*sin(t*0.9)+64)*2); return 1;
  case 0x0F: b[0]=70; return 1;                                           // 30 C
  case 0x10: w16(b,(3+rpm/250)*100); return 2;
  case 0x11: case 0x45: case 0x47: case 0x49: case 0x4A: case 0x4C: b[0]=u8(thr*2.55); return 1;
  case 0x13: b[0]=0x03; return 1;
  case 0x14: case 0x15: b[0]=0x5A; b[1]=0x80; return 2;
  case 0x1C: b[0]=0x01; return 1;
  case 0x1F: w16(b,t); return 2;
  case 0x21: return 2;
  case 0x23: w16(b,500+200*sin(t*0.4)); return 2;                         // 10 kPa units
  case 0x2C: return 1;
  case 0x2E: b[0]=51; return 1;
  case 0x2F: b[0]=153; return 1;                                          // 60 %
  case 0x30: b[0]=12; return 1;
  case 0x31: w16(b,1234); return 2;
  case 0x32: return 2;
  case 0x33: b[0]=101; return 1;
  case 0x34: b[0]=0x80; b[2]=0x80; return 4;
  case 0x3C: w16(b,(600+40)*10); return 2;                                 // 600 C
  case 0x42: w16(b,14100+150*sin(t*0.2)); return 2;                       // 14.1 V
  case 0x43: w16(b,(30+20*sin(t*0.4))*2.55); return 2;
  case 0x44: w16(b,32768); return 2;
  case 0x46: b[0]=60; return 1;                                           // 20 C outside
  case 0x51: b[0]=1; return 1;
  case 0x55: case 0x56: b[0]=b[1]=0x80; return 2;
  case 0x59: w16(b,500+200*sin(t*0.4)); return 2;
  case 0x62: b[0]=u8(125+thr); return 1;
  case 0x63: w16(b,420); return 2;
  case 0x66: b[0]=1; w16(b+1,(3+rpm/250)*32); return 5;
  case 0x67: b[0]=1; b[1]=129; return 3;
  case 0x68: b[0]=3; b[1]=70; b[2]=u8(36+8*sin(t*0.3)+40); return 7;     // sensor 2 = IAT2
  case 0x6C: b[0]=1; b[1]=u8(thr*2.55); return 5;
  case 0x6D: return 11;
  case 0x87: b[0]=1; w16(b+1,map_kpa*32); return 5;
  case 0x8E: b[0]=135; return 1;
  case 0x9D: w16(b,75+30*sin(t*0.4)); return 4;                           // 1.5 g/s
  case 0x9E: w16(b,250); return 2;
  default: b[0]=0x40; return 2; } }
static void demo_x(double t){ double mph=(60+40*sin(t*0.05))*0.621371;
  for(int i=0;i<X_COUNT;i++){ if(!XREQ[i].did)continue; Pid*d=&E.x[i]; d->t=t; d->n=1;
    if(i>=X_TIRE_FL&&i<=X_TIRE_RR)d->b[0]=(uint8_t)(178+i-X_TIRE_FL); else if(i>=X_TTEMP_FL&&i<=X_TTEMP_RR)d->b[0]=(uint8_t)(72+mph/10);
    else if(i==X_BATT_SOC)d->b[0]=84; else if(i==X_OIL_LEVEL)d->b[0]=71;
    else if(i==X_OIL_P){ w16(d->b,290+(int)(60*sin(t*0.3))); d->n=2; }                          // about 45 psi
    else if(i==X_BATT_V){ w16(d->b,14200); d->n=2; }
    else if(i==X_BATT_I){ int a=2000000+(int)(6000*sin(t*0.1)); d->b[0]=a>>16; d->b[1]=a>>8; d->b[2]=a; d->n=3; }
    else if(i==X_RDIFF_T){ w16(d->b,32768+60); d->n=2; }
    else if(i>=X_WH_FR&&i<=X_WH_RL)d->b[0]=(uint8_t)(mph*1.609);
    else if(i==X_OIL_TEMP){ w16(d->b,(96+40)*100); d->n=2; }
    else if(i==X_STEER){ w16(d->b,0x1ED7+(int)(400*sin(t*0.5))); d->n=2; }                      // swinging about 85 degrees either way
    else if(i==X_BRAKE_P){ w16(d->b,fmod(t,6)<1.5?1800:40); d->n=2; }                                       // pressed 1.5 s in every 6
    else if(i==X_BRAKE_SW||i==X_BRAKE_LT||i==X_BOO||i==X_BPA)d->n=0;                            // not on this made-up car
    else if(i==X_ODO){ int k=23456+(int)(t/60); d->b[0]=k>>16; d->b[1]=k>>8; d->b[2]=k; d->n=3; } } }
static int demo_cleared;
static void demo_scan(void){ static const ScanHit D[]={{0x706,0x70E,0,""},{0x720,0x728,0,""},{0x726,0x72E,0,""},{0x730,0x738,0,""},{0x760,0x768,0,""},{0x7E0,0x7E8,0,""},{0x7E1,0x7E9,0x11,""}};
  static const char*ID[]={"BDTS-67-XC0","BCKA-55-430","BCKA-67-560","BCKA-32-881","BCKA-43-7A0","PX3J-18-881","PY8W-21-1C0"};
  E.scan_state=SCAN_BUSY; E.scan_n=0; for(int tx=0x700;tx<=0x7FF;tx++){ E.scan_at=tx; for(int i=0;i<(int)(sizeof D/sizeof*D);i++)if(D[i].tx==tx)E.scan[E.scan_n++]=D[i];
    if(!(tx&7)){ publish(); usleep(80000); } }
  E.scan_state=SCAN_NAMING; for(int i=0;i<E.scan_n;i++){ E.scan_at=i; publish(); usleep(300000); snprintf(E.scan[i].id,sizeof E.scan[i].id,"%s",ID[i]); }
  E.scan_at=0x800; E.scan_state=SCAN_DONE; LOG("demo module scan: %d modules",E.scan_n); publish(); }
static void demo_step(void){ double t=now()-t0;
  map_kpa=(int)(101+(95*sin(t*0.7)+30*sin(t*2.1))*(sin(t*0.13)>-0.3)); if(map_kpa<25)map_kpa=25; if(map_kpa>250)map_kpa=250;
  E.have=1; E.tile[T_COOLANT]=192; E.tile[T_OIL]=205; E.tile[T_TRANS]=188; E.tile[T_IAT2]=(int)(96+14*sin(t*0.3)); strcpy(E.status,"DEMO VALUES");
  E.boost_psi=(map_kpa-baro)*0.145038;
  if(!E.sup_n){ static const uint8_t s[5][4]={{0xfe,0x7f,0xb8,0x13},{0xa0,0x17,0xf0,0x11},{0xfe,0xd0,0x8c,0x81},{0x67,0x18,0x00,0x01},{0x02,0x04,0x00,0x0d}};
    memcpy(E.sup,s,sizeof s); E.sup_n=5; }
  for(int p=0;p<=0xA0;p++)if(has(p)){ Pid*d=&E.pid[p]; d->n=demo_pid(p,t,d->b); d->t=t; }
  if(has(0x0D))spd_note(E.pid[0x0D].b[0],t);
  demo_x(t); }
static void demo_dtc(int r){ E.dtc_state=DTC_BUSY; publish(); usleep(r==2?1500000:800000);   // the real thing takes a second or more
  E.dtc_clear=r==2?1:0; if(r==2)demo_cleared=1; E.dtc_n=0;
  if(!demo_cleared){ E.dtc[0]=(Dtc){0x0301,DTC_STORED,0,0,0}; E.dtc[1]=(Dtc){0x0420,DTC_PENDING,0,0,0}; E.dtc_n=2; }
  E.dtc[E.dtc_n++]=(Dtc){0x9D02,DTC_STORED,2,0x726,0x15}; E.dtc_mods=26;                     // a body code, which a clear of the engine leaves
  LOG("demo trouble codes: %s, %d codes",r==2?"cleared":"read",E.dtc_n); dtc_done(1); }

// ---------------------------------------------------------------- the OBD thread
// 1 while parked: ask the car nothing this pass. user: a screen asked for codes or a scan (someone is in the car).
static int park_step(int user){ double t=now(); uint8_t a[16];
  if(alive_t==0)alive_t=t;                                                                   // 2 min of grace at start
  if(hu_act>alive_t)alive_t=hu_act; if(eng_t>alive_t)alive_t=eng_t; if(user)alive_t=t;
  if(parked){
    if(alive_t<=parked_t&&op_ok&&t-parked_t<600&&t-probe_t>=30){ const uint8_t q[]={0x01,0x0C}; probe_t=t; req(0x7E0,0x7E8,q,2,a,200); if(eng_t>alive_t)alive_t=eng_t; }
    if(alive_t<=parked_t)return 1;
    parked=0; misses=0; LOG("car is on again (%s): asking the car again",user?"a screen asked":eng_t>=alive_t?"engine running":"head unit messages"); return 0; }
  if(op_ok&&ecu_ok&&t-rpm_t>5){ const uint8_t q[]={0x01,0x0C}; rpm_t=t; req(0x7E0,0x7E8,q,2,a,200); if(eng_t>alive_t)alive_t=eng_t; }   // is the engine turning?
  if(t-alive_t<120)return 0;
  parked=1; parked_t=probe_t=t; ecu_ok=E.have=0;
  LOG("car looks off (no engine and no head unit messages for 2 min): asking the car nothing until it is back");
  publish(); return 1; }

static void *obd_thread(void*arg){ (void)arg; uint8_t a[64];
  for(;;){ double ps=now(), pass=0.05; int dr, sr, any, shown;                 // a pass takes at least 50 ms, so the thread cannot hog the CPU
    pthread_mutex_lock(&mu); memcpy(want,sh_want,sizeof want); memcpy(xwant,sh_xwant,sizeof xwant); wflags=sh_flags; any=sh_shown&&!surveyed; dr=dtc_req; dtc_req=0; sr=scan_req; scan_req=0; shown=sh_shown; pthread_mutex_unlock(&mu);
    // screens ask only for values the survey says are offered, so until it has run they may want nothing (DATA does):
    // while our screen shows, finding the engine computer and surveying it counts as wanted
    if(!any)any=wflags!=0; for(int p=0;p<256&&!any;p++)any=want[p]!=0; for(int i=0;i<X_COUNT&&!any;i++)any=xwant[i]!=0;
    if(demo){ if(dr)demo_dtc(dr); if(sr)demo_scan(); demo_step(); publish(); }
    else { obd_connect();
      if(park_step(dr||sr)){ pass=0.5; rate_t0=now(); rate_n=0; }                       // parked: nothing goes to the car
      else if(dr)dtc_run(dr);
      else if(sr)scan_run();
      else if(!op_ok||!any){ rate_t0=now(); rate_n=0; pass=0.1; if(op_ok&&ecu_ok)hu_bg(3); }   // no adapter, or nothing wanted: only the head unit sweep
      else if(!ecu_ok){ const uint8_t q[]={0x01,0x00}; req(0x7E0,0x7E8,q,2,a,200); pass=0.2; }   // engine off or asleep: one probe per pass
      else { if(!surveyed&&now()>=survey_at)survey();
        if(ecu_ok&&(wflags&W_BOOST))boost_step(); else if(ecu_ok&&(wflags&W_TEMPS))temps_step();
        poll_wanted(); poll_xwanted(); if(op_ok&&ecu_ok)hu_bg(shown?1:3); }
      set_status(); publish(); }
    double left=ps+pass-now(); if(left>0)usleep((useconds_t)(left*1e6)); }
  return 0; }

// ---------------------------------------------------------------- encoder
static x264_t*enc; static x264_picture_t pic; static int have_pic, fn_bits=12, poc_bits=13;
// Flagged blocks then go past most of x264 too (tools/x264-fastskip.patch.py): stock x264 still spends ~31 ms a
// frame walking 2400 blocks it will skip; with the fast path a still screen encodes in 13 ms, BOOST in 16 instead of
// 36 (dongle, 2026-12-15). The stream is byte for byte the same. -nofast turns it off; -fastcheck (with -o) opens a
// second encoder without it, compares every frame and writes that encoder's stream next to the first (.nofast).
static x264_t*enc2; static int fast_on=1, fastcheck, turn, hop; static long fc_n, fc_bad; static FILE*fc_f;
// Unchanged blocks. Most frames change a few numbers and a bar, yet x264 would analyse all 2400 macroblocks. The
// screen code marks every 16x16 block it draws into (screen_dirty); the others are flagged X264_MBINFO_CONSTANT
// (x264's analyse.b_mb_info) and x264 codes them as skipped without looking at them, provided the predicted motion
// is zero, which it is for still screens. The picture stays x264's own, so nothing drifts. Measured on the dongle
// (2026-12-10, gauge -demo -o, 150 frames), with the constant quantizer (enc_open), encode + marking per frame:
// BOOST 61 -> 40 ms, POWER 65 -> 41, FUEL 57 -> 33, HOME 58 -> 31 (docs/gauge.md). -nomb turns the flags off.
// -mbcheck also compares each frame with the last one block by block and logs any block that changed without
// being marked: that would stay stale on the car's screen. (The comparison itself costs ~9 ms, so only for tests.)
#define MBW (W/16)
#define MBH (H/16)
static int mb_check, pace; static double run_t0; static uint8_t mbinfo[MBW*MBH], *prev_y, *prev_u, *prev_v; static int mb_on=1, have_prev; static double st_cmp, st_draw; static long st_static, st_marked, mb_missed;
// musl's memcmp goes a byte at a time; 8 bytes at a time instead (lengths and offsets are multiples of 8)
static int same8(const uint8_t*a,const uint8_t*b,int n){ const uint64_t*x=(const uint64_t*)(const void*)a,*y=(const uint64_t*)(const void*)b;
  for(int i=0;i<n/8;i++)if(x[i]!=y[i])return 0; return 1; }
static void check_marks(const uint8_t*d){                           // -mbcheck
  if(!prev_y){ prev_y=malloc(W*H); prev_u=malloc(W*H/4); prev_v=malloc(W*H/4); if(!prev_y||!prev_u||!prev_v){ mb_check=0; return; } }
  for(int my=0;my<MBH&&have_prev;my++)for(int mx=0;mx<MBW;mx++){ if(d[my*MBW+mx])continue; int same=1;
    for(int r=0;r<16&&same;r++)same=same8(Y+(my*16+r)*W+mx*16,prev_y+(my*16+r)*W+mx*16,16);
    for(int r=0;r<8&&same;r++){ int o=(my*8+r)*(W/2)+mx*8; same=same8(U+o,prev_u+o,8)&&same8(V+o,prev_v+o,8); }
    if(!same&&mb_missed++<20)LOG("mbcheck: block %d,%d changed but was not marked (screen %s)",mx,my,screen_name()); }
  memcpy(prev_y,Y,W*H); memcpy(prev_u,U,W*H/4); memcpy(prev_v,V,W*H/4); }
// The screen code marks generously (it redraws much that ends up the same, e.g. BOOST: 43% unmarked against 97%
// truly unchanged), so the marked blocks are compared with a copy of the last frame encoded; unmarked ones need no
// look. The copy is kept up to date block by block.
static uint8_t *last_y, *last_u, *last_v;
static void mark_static(void){ double t=now(); const uint8_t*d=screen_dirty(); int n=0;
  if(mb_check)check_marks(d);
  if(!last_y){ last_y=malloc(W*H); last_u=malloc(W*H/4); last_v=malloc(W*H/4); if(!last_y||!last_u||!last_v){ mb_on=0; } }
  if(mb_on){
    for(int my=0;my<MBH;my++)for(int mx=0;mx<MBW;mx++){ int i=my*MBW+mx, same=have_prev; st_marked+=d[i]!=0;
      if(same&&d[i]){ for(int r=0;r<16&&same;r++)same=same8(Y+(my*16+r)*W+mx*16,last_y+(my*16+r)*W+mx*16,16);
        for(int r=0;r<8&&same;r++){ int o=(my*8+r)*(W/2)+mx*8; same=same8(U+o,last_u+o,8)&&same8(V+o,last_v+o,8); } }
      if(!same){ for(int r=0;r<16;r++)memcpy(last_y+(my*16+r)*W+mx*16,Y+(my*16+r)*W+mx*16,16);
        for(int r=0;r<8;r++){ int o=(my*8+r)*(W/2)+mx*8; memcpy(last_u+o,U+o,8); memcpy(last_v+o,V+o,8); } }
      mbinfo[i]=same?X264_MBINFO_CONSTANT:0; n+=same; }
    pic.prop.mb_info=mbinfo; pic.prop.mb_info_free=0; st_static+=n; }
  screen_dirty_clear(); have_prev=1; st_cmp+=now()-t; }
static int enc_open(int fnb,int pocb){ char b[8];
  if(enc){ x264_encoder_close(enc); enc=0; }
  snprintf(b,sizeof b,"%d",fnb); setenv("X264_FRAME_NUM_BITS",b,1); snprintf(b,sizeof b,"%d",pocb); setenv("X264_POC_LSB_BITS",b,1);
  x264_param_t P; x264_param_default_preset(&P,"ultrafast","zerolatency");
  P.i_width=W;P.i_height=H;P.i_csp=X264_CSP_I420;P.i_fps_num=30;P.i_fps_den=1;P.i_threads=1;P.b_sliced_threads=0;
  P.i_bframe=0;P.i_frame_reference=1;P.analyse.i_weighted_pred=0;P.b_cabac=1;P.analyse.b_transform_8x8=1;      // these five decide the PPS
  P.analyse.b_psy=0;P.analyse.i_chroma_qp_offset=0;P.i_slice_count=1;P.b_aud=0;P.b_repeat_headers=1;P.b_annexb=1;
  P.i_keyint_max=X264_KEYINT_MAX_INFINITE;P.i_scenecut_threshold=0;P.b_deblocking_filter=0;
  P.b_stitchable=1;                                   // fixes pic_init_qp at 26 (the phone's value) whatever the quality setting
  // constant quantizer, not CRF: CRF estimates every frame's cost on a half-size copy of the whole picture (about
  // 10-15 ms here), and its changing quantizer stops x264 trusting the unchanged-block flags. QP 22 looks the same
  // as CRF 24 did and makes smaller frames; SPS and PPS are unchanged (checked 2026-12-10)
  P.rc.i_rc_method=X264_RC_CQP;P.rc.i_qp_constant=22;P.i_level_idc=31;P.i_log_level=X264_LOG_ERROR;
  P.analyse.b_mb_info=mb_on;                          // unchanged blocks are skipped unanalysed (mark_static)
  x264_param_apply_profile(&P,"high");
  have_prev=0; setenv("X264_FASTSKIP",fast_on?"1":"0",1); enc=x264_encoder_open(&P); if(!enc){ LOG("x264 would not open"); return -1; }
  if(fastcheck){ if(enc2)x264_encoder_close(enc2); setenv("X264_FASTSKIP","0",1); enc2=x264_encoder_open(&P); if(!enc2)fastcheck=0; }
  if(!have_pic){ x264_picture_alloc(&pic,X264_CSP_I420,W,H); have_pic=1; Y=pic.img.plane[0];U=pic.img.plane[1];V=pic.img.plane[2]; screen_init(Y,U,V); }
  fn_bits=fnb; poc_bits=pocb; LOG("encoder open: frame_num %d bits, picture order count %d bits",fnb,pocb); return 0;
}
static int wr(int s,const void*b,size_t n){ const char*p=b; while(n){ ssize_t r=write(s,p,n); if(r<0){ if(errno==EINTR)continue; return -1; } p+=r; n-=r; } return 0; }

// ---------------------------------------------------------------- main thread: screens, encoder, injector
static Car view;                                      // the main thread's copy of pub (static: 8 KB is a lot for the stack of a small machine)
static int nobg, nobg_arg, keep_totals; static const char*trips="/mnt/UPAN/trips.txt",*trips_w; static double save_at;
// The fuel totals on the stick: written to a new file, synced, then renamed over the old one, so pulling the power
// mid-write leaves the previous copy.
static char sc[32768]; static int scn=-1;            // the screens' part of trips.txt as last written (or read)
static void totals_load(void){ static char b[32768]; FILE*f=fopen(trips,"r"); if(!f){ LOG("no fuel totals at %s yet",trips); scn=0; return; }
  size_t n=fread(b,1,sizeof b-1,f); fclose(f); b[n]=0; screen_load(b); hb_load(b); LOG("fuel totals read from %s",trips);
  scn=0; for(char*l=b;*l;){ char*e=strchr(l,'\n'); int ln=e?(int)(e-l)+1:(int)strlen(l);                   // the screens' lines, for a save of the sweep alone
    if(strncmp(l,"husweep ",8)&&strncmp(l,"# head unit sweep",17)&&scn+ln<(int)sizeof sc-1024){ memcpy(sc+scn,l,ln); scn+=ln; } l+=ln; } }
static int quiet;                                     // the engine is off: write as little as possible to the stick (quiet_step)
static void totals_save(void){ static char b[32768]; char tmp[300]; static int logged;
  if(!keep_totals||quiet||now()<save_at)return; save_at=now()+30;
  // the screens' part only when it changed, so the last copy is kept for a save of the head unit sweep alone
  int n=screen_save(sc,sizeof sc-1024); if(n>0)scn=n; else if(!hb_dirty||scn<0)return;
  hb_dirty=0; memcpy(b,sc,scn); n=scn+hb_save(b+scn,(int)sizeof b-scn);
  const char*to=trips_w?trips_w:trips; snprintf(tmp,sizeof tmp,"%s.new",to); FILE*f=fopen(tmp,"w");
  if(!f){ if(!logged++)LOG("cannot write %s (%s); fuel totals are not kept",tmp,strerror(errno)); return; }
  int ok=fwrite(b,1,n,f)==(size_t)n; ok&=fflush(f)==0; fsync(fileno(f)); ok&=fclose(f)==0;
  if(ok&&!rename(tmp,to)){ if(!logged++)LOG("fuel totals saved to %s (every 30 s while they change)",to); } else if(!logged++)LOG("writing %s failed",to); }
// In car mode the stick is read-only except for a moment once a minute (desk.sh logsync, docs/stick.md). Writing
// anything else takes logsync's lock (/tmp/stick.lock, a directory) and makes the stick writable just for that.
static int stick_ro(void){ char b[4096]; int n=-1; FILE*f=fopen("/proc/mounts","r"); if(f){ n=(int)fread(b,1,sizeof b-1,f); fclose(f); } if(n<0)n=0; b[n]=0;
  char*m=strstr(b," /mnt/UPAN "); if(!m)return -1; m=strchr(m+11,' '); return m&&!strncmp(m+1,"ro",2)&&(m[3]==','||m[3]==' '); }
static int stick_open(void){ int i; for(i=0;i<20&&mkdir("/tmp/stick.lock",0755);i++)usleep(500000);   // -2: no lock; else was it read-only
  if(i==20){ LOG("the stick is busy (no lock in 10 s)"); return -2; }
  int was=stick_ro(); if(was==1&&system("mount -o remount,rw /mnt/UPAN 2>/dev/null"))LOG("stick read-only and could not be made writable"); return was; }
static void stick_close(int was){ if(was==-2)return; sync(); if(was==1&&system("mount -o remount,ro /mnt/UPAN 2>/dev/null"))LOG("stick could not be made read-only again"); rmdir("/tmp/stick.lock"); }
// settings.txt on the stick: read once at start, rewritten (the same safe way) when the SETTINGS screen changes one
static const char*settings="/mnt/UPAN/settings.txt", *desk_sh; static int keep_settings;
// frames a second: the fps setting (10-60, SETTINGS > FRAME RATE, applied at once), unless -f gave one
static double fps=20; static int fps_arg;
static void fps_apply(void){ int f=screen_setting("fps"); if(fps_arg||f<10||f>60||f==fps)return; fps=f; LOG("frame rate: %d frames a second (settings.txt fps)",f); }
static void settings_load(void){ char b[4096]; size_t n=0; FILE*f=fopen(settings,"r");
  if(f){ n=fread(b,1,sizeof b-1,f); fclose(f); LOG("settings read from %s",settings); } else LOG("no settings at %s; everything on",settings);
  b[n]=0; screen_settings_load(b); fps_apply(); nobg=nobg_arg||!screen_setting("fuel_background"); if(nobg&&!nobg_arg)LOG("fuel_background = off: nothing read while hidden"); }
static void settings_save(void){ char b[4096],tmp[300]; int n=screen_settings_save(b,sizeof b);
  nobg=nobg_arg||!screen_setting("fuel_background"); fps_apply();
  if(!keep_settings)return; if(n<=0){ LOG("settings do not fit; not saved"); return; }
  int was=stick_open(); if(was==-2)return;
  snprintf(tmp,sizeof tmp,"%s.new",settings); FILE*f=fopen(tmp,"w"); int ok=0;
  if(!f)LOG("cannot write %s (%s); settings not saved",tmp,strerror(errno));
  else { ok=fwrite(b,1,n,f)==(size_t)n; ok&=fflush(f)==0; fsync(fileno(f)); ok&=fclose(f)==0;
    if(!ok||rename(tmp,settings)){ LOG("writing %s failed",settings); ok=0; } }
  stick_close(was);
  if(!ok)return;
  LOG("settings saved to %s: ssh %d airplay %d fuel_background %d nav_fix %d fps %d",settings,screen_setting("ssh"),screen_setting("airplay"),screen_setting("fuel_background"),screen_setting("nav_fix"),screen_setting("fps"));
  // desk.sh apply runs detached (forked twice), so it never becomes a zombie and waitpid for doom stays exact
  pid_t p=fork(); if(p==0){ if(fork()==0){ execl("/bin/sh","sh",desk_sh,"apply",(char*)0); _exit(127); } _exit(0); } if(p>0)waitpid(p,0,0); }
// The stop-light question (docs/gauge.md, POWER): does the automatic let go of the drive at a standstill in D, and
// how would that show? While the car stands with the engine running, screens.c asks for the transmission values in
// the background (pw_stop_wants), and this logs them raw every 2 s for the first 3 minutes of each stop.
static void stop_log(const Car*c){ static double since=-1, next; char b[512]; int n;
  const Pid*s=&c->pid[0x0D],*r=&c->pid[0x0C];
  if(!s->n||c->t-s->t>3)return;                                            // speed not being read
  if(s->b[0]>0){ if(since>=0)LOG("stop: moving again after %.0f s",c->t-since); since=-1; return; }
  if(r->n<2||c->t-r->t>3||!(r->b[0]<<8|r->b[1]))return;                    // rpm not read yet, or the engine is off
  if(since<0){ since=next=c->t; LOG("stop: standing with the engine running; the transmission every 2 s for 3 minutes"); }
  if(c->t<next||c->t-since>180)return; next=c->t+2;
  const Pid*l=&c->pid[0x04],*f=&c->pid[0x9D];
  n=snprintf(b,sizeof b,"stop %3.0fs: rpm %d",c->t-since,(r->b[0]<<8|r->b[1])/4);
  if(l->n&&c->t-l->t<3)n+=snprintf(b+n,sizeof b-n," load %d%%",l->b[0]*100/255);
  if(f->n>=2&&c->t-f->t<3)n+=snprintf(b+n,sizeof b-n," fuel %.2fg/s",(f->b[0]*256+f->b[1])*0.02);
  static const int X[]={X_GEAR,X_LEVER,X_LINE_P,X_TURBINE,X_TCC,X_TQ_ACT};
  for(unsigned k=0;k<sizeof X/sizeof*X;k++){ const Pid*d=&c->x[X[k]]; n+=snprintf(b+n,sizeof b-n," %04x=",XREQ[X[k]].did);
    if(!d->n||c->t-d->t>3)n+=snprintf(b+n,sizeof b-n,"--"); else for(int j=0;j<d->n&&j<4;j++)n+=snprintf(b+n,sizeof b-n,"%02x",d->b[j]); }
  LOG("%s",b); }
// BOOST's G meter (screens.c) takes yaw rate x speed for lateral g on scales from OBDb. While it reads them and the
// car moves, the raw yaw rate and the ABS module's two lateral g candidates every 0.5 s, to check the scales against.
static void g_log(const Car*c,const uint8_t*xw){ static double next; char b[160]; int n;
  if(!xw[X_YAW]||!c->spd_n||c->t<next)return;
  int kmh=c->spd_kmh[(c->spd_n-1)%SPD_N]; if(!kmh)return; next=c->t+0.5;
  n=snprintf(b,sizeof b,"g: %d km/h",kmh);
  static const int X[]={X_YAW,X_LATG,X_LATG2};
  for(unsigned k=0;k<sizeof X/sizeof*X;k++){ const Pid*d=&c->x[X[k]]; n+=snprintf(b+n,sizeof b-n," %04x=",XREQ[X[k]].did);
    if(!d->n||c->t-d->t>2)n+=snprintf(b+n,sizeof b-n,"--"); else for(int j=0;j<d->n&&j<4;j++)n+=snprintf(b+n,sizeof b-n,"%02x",d->b[j]); }
  LOG("%s",b); }
// Is the hp figure right? While a screen reads the engine computer's torque (01 62 x 01 63) and rpm, and the engine
// is under load (over 200 Nm above 2000 rpm), also ask for airflow (01 10) and timing advance (01 0E) and log one line
// per torque reading, with IAT2 (timing is pulled above about 105 F). Airflow gives an hp estimate that does not depend on the engine computer's torque model: a
// turbo direct-injection petrol engine makes about 1.25-1.35 crank hp per g/s at full load.
static double pull_until=-1;                          // asking for airflow and timing until then
static void pull_log(const Car*c,uint8_t*w,int f){ static double last; char b[300]; int n;
  const Pid*q=&c->pid[0x62],*r=&c->pid[0x63],*s=&c->pid[0x0C];
  if(q->n<1||r->n<2||s->n<2||c->t-q->t>1||c->t-s->t>1)return;
  double nm=(q->b[0]-125)/100.0*(r->b[0]*256+r->b[1]), rpm=(s->b[0]*256+s->b[1])/4.0;
  if(nm>200&&rpm>2000){ if(pull_until<c->t)LOG("pull: under load, logging torque, airflow and timing"); pull_until=c->t+1.5; }
  if(pull_until<c->t)return;
  w[0x10]=w[0x0E]=R_MED; w[0x11]=R_SLOW; if(iat2_src)w[iat2_src==3?0x68:0x77]=R_SLOW;
  if(q->t==last)return; last=q->t;
  n=snprintf(b,sizeof b,"pull: rpm %4.0f tq %3.0f Nm %3.0f lb-ft %3.0f hp",rpm,nm,nm*0.737562,nm*rpm/7121);
  const Pid*m=&c->pid[0x10],*a=&c->pid[0x0E],*t=&c->pid[0x11];
  if(m->n>=2&&c->t-m->t<1){ double g=(m->b[0]*256+m->b[1])/100.0; n+=snprintf(b+n,sizeof b-n," | air %5.1f g/s (%3.0f-%3.0f hp)",g,g*1.25,g*1.35); }
  if(a->n>=1&&c->t-a->t<1)n+=snprintf(b+n,sizeof b-n," | timing %+.1f",a->b[0]/2.0-64);
  if(t->n>=1&&c->t-t->t<2)n+=snprintf(b+n,sizeof b-n," | throttle %d%%",t->b[0]*100/255);
  const Pid*ia=&c->pid[iat2_src==3?0x68:0x77]; int ib=iat2_src==1?1:2;                       // charge air after the intercooler
  if(iat2_src&&ia->n>ib&&c->t-ia->t<3)n+=snprintf(b+n,sizeof b-n," | iat2 %d F",f_from_c(ia->b[ib]-40));
  if(f&W_BOOST&&!isnan(c->boost_psi))n+=snprintf(b+n,sizeof b-n," | boost %+.1f psi",c->boost_psi);
  LOG("%s",b); }
// The stick may be pulled whenever the engine is off, and a write cut short can damage its FAT (car59-62: the dongle's
// log ended up inside other files). After the engine has run this boot and then been off for 5 s (rpm 0, or the
// engine computer silent), save the fuel totals, flush, and create /tmp/quiet: gauge drops its routine lines and
// totals, mitm its message lines, desk.sh its copies of the dongle's log. All resume when the engine runs again.
static int eject; static double eject_at;              // EJECT asked (ACT_EJECT): quiet whatever the engine does, until ACT_EJECT_CANCEL
static void quiet_enter(const char*why){ if(quiet)return; save_at=0; totals_save(); LOG("%s",why);
  FILE*q=fopen("/tmp/quiet","w"); if(q)fclose(q); quiet=1; sync(); }
// EJECT: how far the stick is from safe to pull, once a second: safe once desk.sh logsync has made its last copy
// (/tmp/stick_safe) and /proc/mounts shows the stick read-only
static int stick_state(void){ static double next, for_at; static int st, logged=-1; if(!eject)return STICK_IN_USE;
  if(for_at!=eject_at){ for_at=eject_at; next=0; logged=-1; }                     // a new EJECT: nothing cached from the last one
  if(now()<next)return st; next=now()+1;
  int ro=stick_ro(); st=ro<0?STICK_NONE:ro==1&&!access("/tmp/stick_safe",F_OK)?STICK_SAFE:now()-eject_at>10?STICK_BUSY:STICK_WAIT;
  if(st!=logged){ logged=st; if(st==STICK_SAFE)LOG("eject: last copy made, the stick is read-only, safe to pull"); else if(st==STICK_BUSY)LOG("eject: not safe after 10 s (car.log says why)"); else if(st==STICK_NONE)LOG("eject: no stick mounted"); }
  return st; }
static void quiet_step(const Car*c){ static double seen=-1, off_at=-1; const Pid*r=&c->pid[0x0C];
  if(eject)return;                                                                // EJECT holds quiet, engine or not
  int fresh=r->n>=2&&c->t-r->t<3, rpm=fresh?(r->b[0]<<8|r->b[1]):-1;
  if(c->have&&rpm>0){ seen=c->t; off_at=-1; if(quiet){ quiet=0; unlink("/tmp/quiet"); LOG("engine running: logging as usual"); } return; }
  if(seen<0||quiet||(c->have&&rpm<0)){ off_at=-1; return; }                      // never ran this boot, already quiet, or not known
  if(off_at<0)off_at=c->t; if(c->t-off_at<5)return;
  quiet_enter("engine off for 5 s: quiet until it runs again (the stick can be pulled)"); }
// once a frame while shown, every 200 ms while hidden: the latest values to the screens (they keep the fuel
// totals either way), what they want read to the OBD thread, and the totals to the stick now and then
static double g_t, g_lat, g_lon, g_kn, g_co;                 // the car's GPS from mitm ('G'), g_t on now()'s clock
static char np_title[64], np_artist[64]; static int np_seq; static double np_t;   // the phone's song from mitm ('T'), np_t on now()'s clock
static pid_t rpid; static int r_state, r_alerts; static char r_last[48]; static Car rc;   // the radar detector (ds1_start, below); rc: its fields of Car
static void ds1_poll(void);
// RADAR's area risk map (tools/risk_map.py): whole-degree tiles in /mnt/UPAN/risk/<lat>_<lon>.rsk, "RSK1" then
// run-length pairs (run 1-255, score). Once a second while the GPS is fresh, the 3 x 3 tiles around the car that
// the screens do not hold yet are read and handed over; a missing file is handed over as no map, so it is not tried again.
static int risk_on; static double risk_t;
static int risk_read(const char*fn,unsigned char*c){ FILE*f=fopen(fn,"rb"); if(!f)return 0;
  unsigned char b[4]; int n=0, ok=fread(b,1,4,f)==4&&!memcmp(b,"RSK1",4);
  while(ok&&fread(b,1,2,f)==2){ if(!b[0]||n+b[0]>RISK_N*RISK_N){ ok=0; break; } memset(c+n,b[1],b[0]); n+=b[0]; }
  fclose(f); return ok&&n==RISK_N*RISK_N; }
static void risk_step(void){ static unsigned char c[RISK_N*RISK_N]; static int none_logged;
  if(!risk_on||g_t<=0||now()-g_t>10||now()-risk_t<1)return; risk_t=now();
  int la=(int)floor(g_lat), lo=(int)floor(g_lon);
  for(int dy=-1;dy<=1;dy++)for(int dx=-1;dx<=1;dx++){ int y=la+dy, x=lo+dx; if(screen_risk_has(y,x))continue;
    char fn[64]; snprintf(fn,sizeof fn,"/mnt/UPAN/risk/%d_%d.rsk",y,x); double t=now();
    if(risk_read(fn,c)){ screen_risk_tile(y,x,c); LOG("risk map: tile %d_%d read in %.0f ms",y,x,(now()-t)*1000); }
    else { screen_risk_tile(y,x,0); if(!dy&&!dx&&!none_logged){ none_logged=1; LOG("risk map: no %s, AREA RISK has no map here",fn); } } } }
static void tick(int shown){ uint8_t w[256],x[X_COUNT];
  pthread_mutex_lock(&mu); memcpy(&view,&pub,sizeof view); pthread_mutex_unlock(&mu);
  { time_t tt=time(0); struct tm*m=gmtime(&tt); view.clock_ok=m&&m->tm_year+1900>=2024; if(m){ view.hour=m->tm_hour; view.minute=m->tm_min; } view.t=now()-t0; }   // the phone sets the dongle's clock when CarPlay connects; before that it reads 2020
  view.stick=stick_state();
  ds1_poll(); view.ds1=r_state; view.ds1_alerts=r_alerts; snprintf(view.ds1_last,sizeof view.ds1_last,"%s",r_last);
  view.ds1_n=r_state==DS1_CONNECTED?rc.ds1_n:0; memcpy(view.ds1_a,rc.ds1_a,sizeof view.ds1_a); memcpy(view.ds1_cam,rc.ds1_cam,sizeof view.ds1_cam);
  view.ds1_cam_dist=rc.ds1_cam_dist; view.ds1_cam_limit=rc.ds1_cam_limit;
  memcpy(view.ds1_flag,rc.ds1_flag,sizeof view.ds1_flag); view.ds1_mute=rc.ds1_mute; view.ds1_volume=rc.ds1_volume;
  view.ds1_set_n=r_state==DS1_CONNECTED?rc.ds1_set_n:0; memcpy(view.ds1_set,rc.ds1_set,sizeof view.ds1_set);
  view.gps_t=g_t>0?g_t-t0:-1; view.gps_lat=g_lat; view.gps_lon=g_lon; view.gps_kn=g_kn; view.gps_course=g_co;
  memcpy(view.np_title,np_title,sizeof np_title); memcpy(view.np_artist,np_artist,sizeof np_artist); view.np_seq=np_seq; view.np_t=np_t>0?np_t-t0:-1;
  risk_step();
  fps_apply();                                                                     // SETTINGS > FRAME RATE while it is being turned
  screen_update(&view); { const char*e=screen_event(); if(e)LOG("%s",e); } quiet_step(&view); if(!quiet)stop_log(&view);
  int f=screen_wants(w,x,shown); if(!shown&&nobg){ memset(w,0,sizeof w); memset(x,0,sizeof x); f=0; }
  if(!w[0x0C])w[0x0C]=R_SLOW;                                                   // rpm at least once a second: is the engine running (quiet_step)
  if(!quiet){ g_log(&view,x); pull_log(&view,w,f); }
  pthread_mutex_lock(&mu); memcpy(sh_want,w,sizeof w); memcpy(sh_xwant,x,sizeof x); sh_flags=f; sh_shown=shown; pthread_mutex_unlock(&mu);
  totals_save(); }
// ---------------------------------------------------------------- doom (main thread)
// `doom` runs as a child with its stdin and stdout on two pipes. Each frame: take its answer if it has come (waiting
// up to 60 ms for it, which is when doom renders), then send the next DoomIn if the DOOM screen wants one. It is
// started the first time it is wanted, and again after it quit only when the screen asks (ACT_DOOM_START).
static const char*doom_prog, *doom_wad; static pid_t dpid; static int din=-1, dout=-1, dstat=DOOM_OFF, dwait; static DoomOut dbuf; static size_t dgot;
static void doom_status(int s){ dstat=s; screen_doom_out(0,s); }
static const char*find_wad(void){ static const char*WADS[]={"/mnt/UPAN/doom1.wad","/mnt/UPAN/DOOM1.WAD","/mnt/UPAN/Doom1.wad","/mnt/UPAN/doom/doom1.wad"};
  if(doom_wad)return access(doom_wad,R_OK)?0:doom_wad; for(unsigned i=0;i<sizeof WADS/sizeof*WADS;i++)if(!access(WADS[i],R_OK))return WADS[i]; return 0; }
static void doom_gone(const char*why){ int st=0; if(din>=0)close(din); if(dout>=0)close(dout); din=dout=-1;
  if(dpid>0){ kill(dpid,SIGTERM); waitpid(dpid,&st,0); LOG("doom %s (exit %d)",why,WIFEXITED(st)?WEXITSTATUS(st):-WTERMSIG(st)); } dpid=0; dwait=0; dgot=0; doom_status(DOOM_EXITED); }
static void doom_start(void){ const char*wad=find_wad(); int a[2],b[2];
  if(access(doom_prog,X_OK)){ LOG("no doom program at %s",doom_prog); doom_status(DOOM_NO_PROGRAM); return; }
  if(!wad){ LOG("no doom1.wad on the stick (%s)",doom_wad?doom_wad:"/mnt/UPAN/doom1.wad"); doom_status(DOOM_NO_WAD); return; }
  if(pipe(a)||pipe(b)){ LOG("doom: no pipes"); doom_status(DOOM_EXITED); return; }
  dpid=fork();
  if(dpid==0){ dup2(a[0],0); dup2(b[1],1); close(a[0]); close(a[1]); close(b[0]); close(b[1]); execl(doom_prog,doom_prog,"-iwad",wad,(char*)0); _exit(127); }
  close(a[0]); close(b[1]); din=a[1]; dout=b[0];
  if(dpid<0){ dpid=0; doom_gone("could not start"); return; }
  fcntl(dout,F_SETFL,fcntl(dout,F_GETFL)|O_NONBLOCK); dwait=0; dgot=0; doom_status(DOOM_STARTING); LOG("doom started: %s -iwad %s",doom_prog,wad); }
static void doom_read(int ms){ double end=now()+ms/1000.0;
  while(dpid>0&&dwait){ ssize_t r=read(dout,(char*)&dbuf+dgot,sizeof dbuf-dgot);
    if(r>0){ dgot+=r; if(dgot<sizeof dbuf)continue;
      dgot=0; dwait=0; if(dbuf.magic!=DOOM_OUT_MAGIC){ doom_gone("sent something odd"); return; }
      if(dstat!=DOOM_RUNNING)LOG("doom is running"); dstat=DOOM_RUNNING; screen_doom_out(&dbuf,DOOM_RUNNING); return; }
    if(r==0||(errno!=EAGAIN&&errno!=EINTR)){ doom_gone("quit"); return; }
    int left=(int)((end-now())*1000); if(left<=0)return; struct pollfd p={dout,POLLIN,0}; poll(&p,1,left); } }
static void doom_frame(int shown){ DoomIn in;
  if(dwait)doom_read(0);
  if(dwait)return;                                                    // still busy with the last one
  if(!screen_doom_in(&in,shown))return;
  if(dpid<=0){ if(dstat!=DOOM_OFF)return; doom_start(); if(dpid<=0)return; }
  if(wr(din,&in,sizeof in)){ doom_gone("went away"); return; }
  dwait=1; doom_read(dstat==DOOM_RUNNING?60:0); }

// ---------------------------------------------------------------- the radar detector (RADAR, docs/radar.md)
// While radar = on in settings.txt, ds1test runs as a child: it keeps connecting to the Radenso DS1 with the key on
// the stick (about every 45 s while the detector is not in the car), logs to the RAM log directory (desk.sh logsync
// copies that to logs/carN.ds1.log) and keeps its state in /tmp/ds1.state for the RADAR screen. SIGUSR1 asks it to
// mute the alerts showing: the steering wheel's hang-up button (mitm sends 'H' for every press) or a press on RADAR.
static void ds1_stop(void){ r_state=DS1_OFF; if(rpid<=0)return;
  int st, k=0; kill(rpid,SIGTERM); while(waitpid(rpid,&st,WNOHANG)==0&&k++<10)usleep(50000);   // never hold the picture up long
  if(k>10){ kill(rpid,SIGKILL); waitpid(rpid,&st,0); } rpid=0; LOG("radar: ds1test stopped"); }
static void ds1_start(void){
  const char*prog="/tmp/ds1test", *lp=!access("/tmp/log",F_OK)&&access("/tmp/log/direct",F_OK)?"/tmp/log/ds1.log":"/tmp/ds1.log";
  if(access(prog,X_OK)){ LOG("radar: no %s (is ds1test on the stick?)",prog); r_state=DS1_FAILED; return; }
  unlink("/tmp/ds1.state"); r_alerts=0; r_last[0]=0; rc.ds1_n=0;
  rpid=fork();
  if(rpid==0){ int fd=open(lp,O_WRONLY|O_CREAT|O_APPEND,0644); if(fd>=0){ dup2(fd,1); dup2(fd,2); close(fd); }
    execl(prog,prog,"-k","/mnt/UPAN/ds1key.txt","-R","-S","/tmp/ds1.state",(char*)0); _exit(127); }
  if(rpid<0){ rpid=0; r_state=DS1_FAILED; LOG("radar: could not start ds1test"); return; }
  r_state=DS1_LOOKING; LOG("radar: ds1test started, log %s",lp); }
static void ds1_set(int on){ if(on&&rpid<=0)ds1_start(); else if(!on)ds1_stop(); }   // radar = on / off
static void ds1_mute(const char*why){
  if(rpid>0&&r_state==DS1_CONNECTED&&rc.ds1_n){ kill(rpid,SIGUSR1); LOG("radar: mute asked (%s)",why); } }
// one line for ds1test's command file (/tmp/ds1.state.cmd), then SIGUSR2: "set <n> <v>" or "lock"
static void ds1_cmd(const char*line){ if(rpid<=0||r_state!=DS1_CONNECTED){ LOG("radar: \"%s\" not sent: the DS1 is not connected",line); return; }
  FILE*f=fopen("/tmp/ds1.state.cmd","a"); if(!f)return; fprintf(f,"%s\n",line); fclose(f); kill(rpid,SIGUSR2); LOG("radar: %s",line); }
static int r_flag=-1;                                         // what mitm was last told: 1 an alert shows, 0 none, -1 nothing yet
static int radar_flag(void){ int a=r_state==DS1_CONNECTED&&rc.ds1_n>0; if(a==r_flag)return 0; r_flag=a; return a?'A':'a'; }
static int dash_int(const char*s){ return strcmp(s,"-")?atoi(s):NOVAL; }
static void dash_str(char*d,int n,const char*s){ snprintf(d,n,"%s",strcmp(s,"-")?s:""); }
static void ds1_poll(void){ static double next; if(rpid<=0||now()<next)return; next=now()+0.25;
  int st; if(waitpid(rpid,&st,WNOHANG)==rpid){ rpid=0; r_state=DS1_FAILED; LOG("radar: ds1test ended (exit %d)",WIFEXITED(st)?WEXITSTATUS(st):-WTERMSIG(st)); return; }
  FILE*f=fopen("/tmp/ds1.state","r"); if(!f)return; char ln[256]; int first=1, na=0;
  while(fgets(ln,sizeof ln,f)){ ln[strcspn(ln,"\n")]=0;
    if(first){ char s[16]; int n, o=0; first=0; if(sscanf(ln,"%15s %d %n",s,&n,&o)<2)break;
      r_alerts=n; snprintf(r_last,sizeof r_last,"%s",o?ln+o:""); r_state=!strcmp(s,"connected")?DS1_CONNECTED:DS1_LOOKING; continue; }
    if(!strncmp(ln,"a ",2)&&na<DS1_AN){ Ds1Alert*a=&rc.ds1_a[na]; if(sscanf(ln+2,"%7s %11s %d %d",a->band,a->freq,&a->rssi,&a->loud)==4)na++; }
    else if(!strncmp(ln,"e ",2)){ char v[16],cam[12],d[12],l[12],h[4],sp[12],al[12],g[4],fl[12];
      if(sscanf(ln+2,"%15s %11s %11s %11s %3s %11s %11s %3s %11s",v,cam,d,l,h,sp,al,g,fl)==9){ (void)v; (void)h; (void)sp; (void)al; (void)g; dash_str(rc.ds1_cam,sizeof rc.ds1_cam,cam);
        rc.ds1_cam_dist=dash_int(d); rc.ds1_cam_limit=dash_int(l);
        dash_str(rc.ds1_flag,sizeof rc.ds1_flag,fl); } }
    else if(!strncmp(ln,"m ",2))sscanf(ln+2,"%d %d",&rc.ds1_mute,&rc.ds1_volume);
    else if(!strncmp(ln,"s ",2)){ int n=0; unsigned x; for(const char*q=ln+2;n<(int)sizeof rc.ds1_set&&sscanf(q,"%2x",&x)==1;q+=2)rc.ds1_set[n++]=x; rc.ds1_set_n=n; } }
  rc.ds1_n=na; fclose(f); }
// RADAR SHOWS FOR KA AND LASER (radar_show = on): a loud Ka or laser alert while CarPlay shows switches to RADAR, and
// 4 s after the last alert it goes back to CarPlay, unless the knob was touched meanwhile. Returns what to tell the
// injector: 'S' show our screen, 'C' CarPlay back, 0 nothing.
static int r_auto; static double r_quiet_at;
static int radar_auto(int shown){ static int was; int u=0;
  for(int i=0;i<rc.ds1_n&&r_state==DS1_CONNECTED;i++){ const Ds1Alert*a=&rc.ds1_a[i]; if(a->loud&&(!strcmp(a->band,"KA")||a->band[0]=='L'))u=1; }
  int edge=u&&!was; was=u;
  if(edge&&!shown&&screen_setting("radar_show")==1){ screen_select("radar"); r_auto=1; r_quiet_at=0; LOG("radar: Ka or laser alert, showing RADAR"); return 'S'; }
  if(!r_auto)return 0;
  if(r_state==DS1_CONNECTED&&rc.ds1_n){ r_quiet_at=0; return 0; }
  if(!r_quiet_at)r_quiet_at=now();
  if(now()-r_quiet_at<4)return 0;
  r_auto=0; if(shown&&!strcmp(screen_name(),"radar")){ LOG("radar: alerts over, back to CarPlay"); return 'C'; }
  return 0; }

// act on what a screen asked for; returns what to tell the injector: 'C' CarPlay back, 'M' stop CarPlay for mirroring, 0 nothing
static int act(int a){
  if(a==ACT_READ_DTC||a==ACT_CLEAR_DTC){ LOG("screen asked to %s trouble codes",a==ACT_CLEAR_DTC?"clear":"read");
    pthread_mutex_lock(&mu); if(a==ACT_CLEAR_DTC||!dtc_req)dtc_req=a==ACT_CLEAR_DTC?2:1; pub.dtc_state=DTC_BUSY; pthread_mutex_unlock(&mu); }   // busy at once, so the screen never sees the old state
  if(a==ACT_DOOM_START){ LOG("screen asked to start doom again"); doom_status(DOOM_OFF); }
  if(a==ACT_CARPLAY)LOG("screen asked for CarPlay");
  if(a==ACT_MIRROR)LOG("screen asked to stop CarPlay for screen mirroring");
  if(a==ACT_SETTINGS){ settings_save(); if(keep_settings)ds1_set(screen_setting("radar")==1); }
  if(a==ACT_RADAR_MUTE)ds1_mute("RADAR pressed");
  if(a==ACT_RADAR_SET){ int n,v; char b[32]; screen_radar_setting(&n,&v); snprintf(b,sizeof b,"set %d %d",n,v); ds1_cmd(b); }
  if(a==ACT_RADAR_LOCK)ds1_cmd("lock");
  if(a==ACT_SCAN){ LOG("screen asked for a module scan"); pthread_mutex_lock(&mu); scan_req=1; pub.scan_state=SCAN_BUSY; pthread_mutex_unlock(&mu); }
  if(a==ACT_EJECT&&!eject){ eject=1; eject_at=now(); quiet_enter("eject asked: quiet and the stick read-only until EJECT is pressed again or the next start"); }
  if(a==ACT_EJECT_CANCEL&&eject){ eject=0; if(quiet){ quiet=0; unlink("/tmp/quiet"); } LOG("eject undone: the stick is written to again (quiet again 5 s after the engine stops, as usual)"); }
  return a==ACT_CARPLAY?'C':a==ACT_MIRROR?'M':0; }

int main(int argc,char**argv){ const char*sp="/tmp/gauge.sock",*out=0,*start_screen=0; int nframes=100;
  t0=now(); setvbuf(stdout,0,_IOLBF,0); signal(SIGPIPE,SIG_IGN);
  for(int i=1;i<argc;i++){ if(!strcmp(argv[i],"-s")&&i+1<argc)sp=argv[++i]; else if(!strcmp(argv[i],"-f")&&i+1<argc){ fps=atof(argv[++i]); fps_arg=1; } else if(!strcmp(argv[i],"-demo"))demo=1;
    else if(!strcmp(argv[i],"-o")&&i+1<argc)out=argv[++i]; else if(!strcmp(argv[i],"-n")&&i+1<argc)nframes=atoi(argv[++i]);
    else if(!strcmp(argv[i],"-t")&&i+1<argc)trips=argv[++i]; else if(!strcmp(argv[i],"-tw")&&i+1<argc)trips_w=argv[++i]; else if(!strcmp(argv[i],"-nobg"))nobg=nobg_arg=1; else if(!strcmp(argv[i],"-c")&&i+1<argc)settings=argv[++i];
    else if(!strcmp(argv[i],"-screen")&&i+1<argc)start_screen=argv[++i]; else if(!strcmp(argv[i],"-parked"))demo_parked=1; else if(!strcmp(argv[i],"-nomb"))mb_on=0; else if(!strcmp(argv[i],"-mbcheck"))mb_check=1; else if(!strcmp(argv[i],"-pace"))pace=1; else if(!strcmp(argv[i],"-nofast"))fast_on=0; else if(!strcmp(argv[i],"-fastcheck"))fastcheck=1; else if(!strcmp(argv[i],"-turn")&&i+1<argc)turn=atoi(argv[++i]); else if(!strcmp(argv[i],"-hop")&&i+1<argc)hop=atoi(argv[++i]);
    else if(!strcmp(argv[i],"-doom")&&i+1<argc)doom_prog=argv[++i]; else if(!strcmp(argv[i],"-wad")&&i+1<argc)doom_wad=argv[++i]; }
  { const char*sl=strrchr(argv[0],'/'); static char dp[512], ds[512];   // doom and desk.sh: next to gauge
    if(sl){ snprintf(dp,sizeof dp,"%.*s/doom",(int)(sl-argv[0]),argv[0]); snprintf(ds,sizeof ds,"%.*s/desk.sh",(int)(sl-argv[0]),argv[0]); } else { strcpy(dp,"/tmp/doom"); strcpy(ds,"/tmp/desk.sh"); }
    if(!doom_prog)doom_prog=dp; desk_sh=ds; }
  if(fps<1)fps=1; if(fps>60)fps=60;
  for(int k=0;k<T_COUNT;k++)E.tile[k]=NOVAL; strcpy(E.status,demo?"DEMO VALUES":"NO OBD ADAPTER"); pub=E;
  LOG("gauge starting: %g frames/s%s%s",fps,demo?", demo values":"",nobg?", nothing read while hidden":"");
  if(!demo&&!out){ totals_load(); keep_totals=1; settings_load(); keep_settings=1; ds1_set(screen_setting("radar")==1); }   // demo and -o runs neither read nor write them
  { pthread_t th; if(pthread_create(&th,0,obd_thread,0)){ LOG("could not start the OBD thread"); return 1; } pthread_detach(th); }
  risk_on=!demo&&!out;                                                                 // the risk map: tiles read as the car moves (risk_step)
  int sock=-1, running=0, need_key=1, frame=0; FILE*fo=0; double wants_at=0;
  if(out){ fo=fopen(out,"wb"); if(!fo||enc_open(fn_bits,poc_bits))return 1; running=1;
    if(fastcheck){ char fn[512]; snprintf(fn,sizeof fn,"%s.nofast",out); fc_f=fopen(fn,"wb"); } }
  if(start_screen&&!screen_select(start_screen))LOG("no screen called %s",start_screen);
  double st_t=now(), st_enc=0; int st_n=0; run_t0=now();
  for(;;){
    if(!fo){
      if(sock<0){ sock=socket(AF_UNIX,SOCK_STREAM,0); struct sockaddr_un a; memset(&a,0,sizeof a); a.sun_family=AF_UNIX; strncpy(a.sun_path,sp,sizeof a.sun_path-1);
        if(connect(sock,(struct sockaddr*)&a,sizeof a)){ close(sock); sock=-1; tick(0); sleep(1); continue; }
        LOG("connected to the injector at %s; waiting to be shown",sp); running=0; r_flag=-1; }
      struct pollfd p={sock,POLLIN,0}; int pr=poll(&p,1,running?0:200);
      if(pr>0){ uint8_t c; if(read(sock,&c,1)!=1){ LOG("injector went away"); close(sock); sock=-1; running=0; continue; }
        if(c&&strchr("RIGHLT",c))hu_act=now();                                        // from the head unit (or the phone through it): the car is on
        if(c=='R'){ uint8_t b[2]; if(read(sock,b,2)!=2){ close(sock); sock=-1; running=0; continue; }
          if(!enc||b[0]!=fn_bits||b[1]!=poc_bits){ if(enc_open(b[0],b[1])){ sleep(1); continue; } }
          // shown again means mirroring is over (or never started): MIRROR must not still say "stopping CarPlay"
          if(!strcmp(screen_name(),"mirroring"))screen_select("mirroring");
          running=1; need_key=1; st_t=now(); st_enc=0; st_n=0; st_static=0; st_cmp=0; st_draw=0; st_marked=0; LOG("shown"); }
        else if(c=='P'){ if(running)LOG("hidden"); running=0; }
        else if(c=='K')need_key=1;
        else if(c=='N'){ LOG("injector: no AirPlay receiver is running, so CarPlay was not stopped"); screen_mirror_refused(); }
        else if(c=='H')ds1_mute("hang-up button");
        else if(c=='L'){ screen_radar_lock(); ds1_cmd("lock"); }
        else if(c=='G'){ uint8_t b[24]; int g=0; while(g<24){ int k=read(sock,b+g,24-g); if(k<=0)break; g+=k; }
          if(g==24){ float kn,co; memcpy(&g_lat,b,8); memcpy(&g_lon,b+8,8); memcpy(&kn,b+16,4); memcpy(&co,b+20,4); g_kn=kn; g_co=co; g_t=now(); } }
        else if(c=='T'){ char*dst[2]={np_title,np_artist}; int ok=1;
          for(int i=0;i<2&&ok;i++){ uint8_t l; ok=read(sock,&l,1)==1; int g=0; while(ok&&g<l){ int k=read(sock,dst[i]+g,l-g); if(k<=0)ok=0; else g+=k; } dst[i][ok?l:0]=0; }
          if(ok){ np_seq++; np_t=now(); } }
        else if(c=='I'){ uint8_t b[4]; int g=0; while(g<4){ int k=read(sock,b+g,4-g); if(k<=0)break; g+=k; } if(g==4){ uint32_t code; memcpy(&code,b,4); static int shown_n; if(shown_n++<40)LOG("commander input %u (screen: %s)",code,screen_name()); screen_input((int)code); r_auto=0;
          int t=act(screen_action()); if(t){ uint8_t h[5]={0,0,0,0,(uint8_t)t}; if(wr(sock,h,5)){ LOG("injector went away"); close(sock); sock=-1; running=0; continue; } } } } }
      if(!running){ if(now()>=wants_at){ tick(0); doom_frame(0); wants_at=now()+0.2;               // CarPlay showing: only what the fuel totals need is read
          int t=radar_auto(0), fl=radar_flag(); if(t||fl){ uint8_t h[10]={0,0,0,0,(uint8_t)t,0,0,0,0,(uint8_t)fl}; if(wr(sock,t?h:h+5,t&&fl?10:5)){ LOG("injector went away"); close(sock); sock=-1; } } }
        continue; }
    }
    double fs=now();
    if(fo&&turn>0&&frame&&frame%turn==0){ int k=frame/turn; screen_input(k%8<4?IN_RIGHT:IN_LEFT); act(screen_action()); }
    if(fo&&hop>0&&frame&&frame%hop==0){ if(!strcmp(screen_name(),"home")){ screen_input(IN_PRESS); screen_input(IN_RELEASE); } else screen_input(IN_HOME); act(screen_action()); }
    tick(1);
    doom_frame(1);
    { double d0=now(); screen_draw(&view); st_draw+=now()-d0; }
    { int fl=radar_flag(); if(fl&&!fo){ uint8_t h[5]={0,0,0,0,(uint8_t)fl}; if(wr(sock,h,5)){ LOG("injector went away"); close(sock); sock=-1; running=0; continue; } } }
    int t=act(screen_action()); if(!t)t=radar_auto(1); if(t&&!fo){ uint8_t h[5]={0,0,0,0,(uint8_t)t}; if(wr(sock,h,5)){ LOG("injector went away"); close(sock); sock=-1; running=0; continue; } }   // no injector with -o: nothing to go back to
    pic.i_pts=frame; pic.i_type=need_key?X264_TYPE_IDR:X264_TYPE_AUTO; mark_static();
    x264_nal_t*nal; int nn; x264_picture_t po; double e0=now(); int sz=x264_encoder_encode(enc,&nal,&nn,&pic,&po); st_enc+=now()-e0; st_n++;
    if(fastcheck&&enc2&&fo){ x264_nal_t*n2; int nn2; x264_picture_t po2; int sz2=x264_encoder_encode(enc2,&n2,&nn2,&pic,&po2); fc_n++;
      if(fc_f&&sz2>0)fwrite(n2[0].p_payload,1,sz2,fc_f);
      if(sz2!=sz||(sz>0&&memcmp(nal[0].p_payload,n2[0].p_payload,sz))){ if(fc_bad++<10)LOG("fastcheck: frame %d differs (%d bytes, %d without the fast path)",frame,sz,sz2); } }
    if(sz<0){ LOG("encode error"); sleep(1); continue; }
    if(sz>0){ int key=po.b_keyframe; if(key)need_key=0;
      if(fo)fwrite(nal[0].p_payload,1,sz,fo);
      else { uint8_t h[5]; uint32_t l=sz; memcpy(h,&l,4); h[4]=key; if(wr(sock,h,5)||wr(sock,nal[0].p_payload,sz)){ LOG("injector went away"); close(sock); sock=-1; running=0; continue; } } }
    frame++;
    if(fo&&frame>=nframes){ fclose(fo); LOG("wrote %d frames to %s in %.1f s (%.1f frames/s), %.1f ms per frame to draw, %.1f to mark, %.1f to encode; %.0f%% of blocks marked, %.0f%% unchanged%s; %ld blocks changed unmarked%s%s",frame,out,now()-run_t0,frame/(now()-run_t0),st_draw/st_n*1000,st_cmp/st_n*1000,st_enc/st_n*1000,100.0*st_marked/st_n/(MBW*MBH),100.0*st_static/st_n/(MBW*MBH),mb_on?"":" (-nomb: not used)",mb_missed,mb_check?"":" (no -mbcheck)",fastcheck?(fc_bad?"; FASTCHECK: frames differ":"; fastcheck: all frames identical"):fast_on?"":" (-nofast)"); if(fastcheck){ LOG("fastcheck: %ld of %ld frames differ",fc_bad,fc_n); if(fc_f)fclose(fc_f); } return 0; }
    // the OBD thread's counters are read without the lock: only for this log line
    if(!fo&&now()-st_t>=10){ if(!quiet)LOG("%.1f frames/s, encode %.0f ms each (%.0f%% of blocks unchanged); boost %+.1f psi (manifold %d kPa, wide %.1f, barometer %d); F: coolant %d oil %d trans %d iat2 %d; %ld OBD readings, %s",st_n/(now()-st_t),st_enc/st_n*1000,100.0*st_static/st_n/(MBW*MBH),view.boost_psi,map_kpa,map_ext,baro,view.tile[0],view.tile[1],view.tile[2],view.tile[3],samples,view.status); st_t=now(); st_enc=0; st_n=0; st_static=0; st_cmp=0; st_draw=0; st_marked=0; }
    double left=fs+1.0/fps-now(); if(left>0&&(!fo||pace))usleep((useconds_t)(left*1e6));
  }
}
