// The screens shown on the Mazda's display, and the little shell that switches between them.
// Plain C, no I/O: runs unchanged on the dongle and in the simulator.
//
// The shell: the car starts on BOOST. The Home key opens HOME, a grid of app tiles (turn the knob or tilt to
// pick, press to open): BOOST, FUEL (mpg and trip totals), CAR (tires, oil, battery, ...; press opens CODES, read
// and clear trouble codes), DATA (every value the engine computer offers), the TESTS folder and CARPLAY. A tile
// can be an app, a folder of more tiles (TESTS), or an action for the platform (CARPLAY). An app can also sit
// under another app (CODES under CAR). Back leaves an app for where it was opened from; Home or Back on HOME
// returns to the last app.
// Fuel totals are kept whether or not anything shows (screen_update), and stored by the platform (screen_save).
//
// To add an app, write its enter / input / draw functions and an icon, then add a line to APPS[] at the bottom:
//   enter()        draw everything that never changes (called when the app becomes current)
//   input(code)    a commander input, Home, NAV or MEDIA; return 1 if used. Unused Back goes up a level and
//                  unused Home opens HOME.
//   draw(car)      redraw only what changes; x264 spends least on frames where little moved.
//   icon(cx,cy)    draw the tile picture centred on cx,cy, within about 110x90 pixels.
//   wants(want,xw) optional: which mode 01 values to read while the app shows (want[pid] = R_SLOW..R_FAST),
//                  which mode 22 values (xw[X_..], requests in XREQ[]) and which whole sets (return W_BOOST..).
//                  Every request costs bus time, so ask for what is drawn.
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include "screen.h"
#include "font.h"
#define W SW
#define H SH

// ---------------------------------------------------------------- drawing primitives
typedef struct { uint8_t y,u,v; } Col;
static Col rgb(int r,int g,int b){ Col c; c.y=(uint8_t)(16+0.257*r+0.504*g+0.098*b); c.u=(uint8_t)(128-0.148*r-0.291*g+0.439*b); c.v=(uint8_t)(128+0.439*r-0.368*g-0.071*b); return c; }
static uint8_t *Y,*U,*V;
static void rect(int x,int y,int w,int h,Col c){
  if(x<0){w+=x;x=0;} if(y<0){h+=y;y=0;} if(x+w>W)w=W-x; if(y+h>H)h=H-y; if(w<=0||h<=0)return;
  for(int j=y;j<y+h;j++)memset(Y+j*W+x,c.y,w);
  for(int j=y/2;j<(y+h+1)/2;j++){ memset(U+j*(W/2)+x/2,c.u,(w+1)/2); memset(V+j*(W/2)+x/2,c.v,(w+1)/2); }
}
static int text_w(const Font*f,const char*s){ int w=0; for(;*s;s++)w+=f->g[*s&127].adv; return w; }
// draw text with its baseline at y; only the luma plane is touched, so text is white/grey. '~' draws a degree sign.
static int text(const Font*f,int x,int y,const char*s,int luma){
  for(;*s;s++){ const Glyph*g=&f->g[*s&127]; const unsigned char*a=f->a+g->off;
    for(int j=0;j<g->h;j++){ int py=y+g->yo+j; if(py<0||py>=H)continue;
      for(int i=0;i<g->w;i++){ int px=x+g->xo+i; if(px<0||px>=W)continue; int al=a[j*g->w+i]; if(!al)continue; uint8_t*p=Y+py*W+px; *p=(uint8_t)(*p+((luma-*p)*al)/255); } }
    x+=g->adv; }
  return x;
}
static void text_r(const Font*f,int xr,int y,const char*s,int luma){ text(f,xr-text_w(f,s),y,s,luma); }
static void text_c(const Font*f,int xc,int y,const char*s,int luma){ text(f,xc-text_w(f,s)/2,y,s,luma); }
static Col BG,PANEL,OFF,VAC,GRN,AMB,RED,WHT;
static void colors(void){ BG=rgb(8,10,14); PANEL=rgb(22,26,34); OFF=rgb(44,50,60); VAC=rgb(70,140,255); GRN=rgb(50,215,105); AMB=rgb(255,180,40); RED=rgb(255,60,50); WHT=rgb(255,255,255); }

// top row shared by every screen: title left, clock centre, status right
static void header_static(const char*title){ rect(0,0,W,H,BG); text(&FONT_SML,60,42,title,150); }
static void header(const Car*c){ char b[32];
  rect(470,8,340,50,BG);
  if(c->clock_ok){ int h=c->hour%12; if(!h)h=12; snprintf(b,sizeof b,"%d:%02d %s",h,c->minute,c->hour<12?"AM":"PM"); text_c(&FONT_MED,640,50,b,200); }
  rect(820,14,420,36,BG); text_r(&FONT_SML,1220,42,c->status,150);
}


// shapes for icons. Chroma is half resolution, so colour edges are soft by a pixel; fine at icon size.
static void disc(int cx,int cy,int r,Col c){ for(int dy=-r;dy<=r;dy++){ int dx=(int)sqrt((double)(r*r-dy*dy)); rect(cx-dx,cy+dy,2*dx+1,1,c); } }
static void rrect(int x,int y,int w,int h,int r,Col c){ rect(x+r,y,w-2*r,h,c); rect(x,y+r,w,h-2*r,c);
  disc(x+r,y+r,r,c); disc(x+w-1-r,y+r,r,c); disc(x+r,y+h-1-r,r,c); disc(x+w-1-r,y+h-1-r,r,c); }
static void tri(int x0,int y0,int x1,int y1,int x2,int y2,Col c){       // filled triangle, one row at a time
  int px[3]={x0,x1,x2},py[3]={y0,y1,y2}, lo=y0<y1?(y0<y2?y0:y2):(y1<y2?y1:y2), hi=y0>y1?(y0>y2?y0:y2):(y1>y2?y1:y2);
  for(int y=lo;y<=hi;y++){ double a=1e9,b=-1e9;
    for(int e=0;e<3;e++){ int i=e,j=(e+1)%3; if(py[i]==py[j]){ if(y==py[i]){ if(px[i]<a)a=px[i]; if(px[j]<a)a=px[j]; if(px[i]>b)b=px[i]; if(px[j]>b)b=px[j]; } continue; }
      if((y<py[i]&&y<py[j])||(y>py[i]&&y>py[j]))continue; double x=px[i]+(double)(y-py[i])*(px[j]-px[i])/(py[j]-py[i]); if(x<a)a=x; if(x>b)b=x; }
    if(b>=a)rect((int)(a+0.5),y,(int)(b-a+0.5)+1,1,c); } }

// ---------------------------------------------------------------- screen 1: boost
#define BAR_X 60
#define BAR_Y 255
#define BAR_H 70
#define PSI_MIN (-10.0)        /* bar range; half a psi per segment */
#define PSI_MAX 25.0
#define SEGS 70
#define PX_PER_PSI (1160/(PSI_MAX-PSI_MIN))
static const char*TILE[T_COUNT]={"COOLANT","OIL","TRANS","IAT2"};
static double peak_psi;
static void boost_enter(void){
  header_static("BOOST");
  text(&FONT_MED,612,215,"PSI",150);
  for(int p=-10;p<=25;p+=5){ char b[8]; snprintf(b,sizeof b,"%d",p); int x=BAR_X+(int)((p-PSI_MIN)*PX_PER_PSI); rect(x-1,BAR_Y+BAR_H+4,2,8,OFF); text_c(&FONT_SML,x,BAR_Y+BAR_H+36,b,150); }
  for(int i=0;i<T_COUNT;i++){ int x=60+i*295; rect(x,378,275,88,PANEL); text(&FONT_SML,x+14,404,TILE[i],150); }
}
static int boost_input(int code){ if(code==IN_PRESS){ peak_psi=0; return 1; } return 0; }       // press: reset the peak
static int boost_wants(uint8_t*want,uint8_t*xw){ (void)want; (void)xw; return W_BOOST; }
static void boost_draw(const Car*v){ char b[48];
  if(v->have&&v->boost_psi>peak_psi)peak_psi=v->boost_psi;
  rect(40,92,560,132,BG);                                                                  // big number
  if(v->have)snprintf(b,sizeof b,"%.1f",v->boost_psi); else strcpy(b,"--.-");
  text_r(&FONT_BIG,596,215,b,235);
  rect(606,92,460,50,BG);                                                                  // peak
  if(v->have){ snprintf(b,sizeof b,"PEAK %.1f",peak_psi); text(&FONT_MED,612,135,b,180); } else text(&FONT_MED,612,135,"PEAK --",110);
  int vi=v->have?(int)floor((v->boost_psi-PSI_MIN)/0.5):-1000;                             // bar
  for(int i=0;i<SEGS;i++){ double p=PSI_MIN+0.5*i; int lit=v->have&&((p>=0&&i<=vi&&v->boost_psi>0)||(p<0&&i>=vi&&v->boost_psi<0));
    Col c=!lit?OFF:p<0?VAC:p<18?GRN:p<22?AMB:RED; rect(BAR_X+(int)(i*1160/(double)SEGS),BAR_Y,13,BAR_H,c); }
  rect(BAR_X+(int)((0-PSI_MIN)*PX_PER_PSI)-3,BAR_Y-6,3,BAR_H+12,WHT);                       // zero line
  rect(BAR_X-6,BAR_Y-18,1176,10,BG);                                                       // peak marker strip
  if(v->have&&peak_psi>0.2){ int x=BAR_X+(int)((peak_psi-PSI_MIN)*PX_PER_PSI); if(x>BAR_X+1160)x=BAR_X+1160; rect(x-4,BAR_Y-18,8,10,WHT); }
  for(int i=0;i<T_COUNT;i++){ int x=60+i*295; rect(x+10,414,255,48,PANEL);                 // tiles
    if(v->tile[i]==NOVAL)strcpy(b,"--"); else snprintf(b,sizeof b,"%d~F",v->tile[i]);
    text(&FONT_MED,x+14,456,b,v->tile[i]==NOVAL?110:235); }
  header(v);
}

// ---------------------------------------------------------------- screen 2: commander test
// Shows what the commander sends, and is the smallest example of a screen that uses input. Back and Home leave it; every other input is listed.
static int knob, pressed, n_ev; static int ev[6];
static const char*in_name(int c){ switch(c){ case IN_LEFT:return "TURN LEFT"; case IN_RIGHT:return "TURN RIGHT"; case IN_PRESS:return "PRESS"; case IN_RELEASE:return "RELEASE"; case IN_BACK:return "BACK";
  case IN_TILT_LEFT:return "TILT LEFT"; case IN_TILT_RIGHT:return "TILT RIGHT"; case IN_TILT_UP:return "TILT UP"; case IN_TILT_DOWN:return "TILT DOWN";
  case IN_HOME:return "HOME"; case IN_NAV:return "NAV"; case IN_MEDIA:return "MEDIA"; case IN_OTHER_KEY:return "OTHER KEY"; default:return 0; } }
static void test_enter(void){ header_static("COMMANDER"); text(&FONT_SML,60,120,"TURN THE KNOB",150); text(&FONT_SML,660,120,"LAST INPUTS",150);
  text(&FONT_SML,60,440,"BACK: TESTS      HOME: ALL APPS      CALL DECLINE (HOLD): CARPLAY",110); }
static int test_input(int code){ if(code==IN_BACK||code==IN_HOME)return 0;                 // those two leave; everything else is shown
  if(code==IN_LEFT)knob--; else if(code==IN_RIGHT)knob++; else if(code==IN_PRESS)pressed=1; else if(code==IN_RELEASE)pressed=0;
  memmove(ev+1,ev,sizeof ev-sizeof ev[0]); ev[0]=code; if(n_ev<6)n_ev++; return 1; }
static void test_draw(const Car*c){ char b[48];
  rect(40,140,560,150,BG); snprintf(b,sizeof b,"%d",knob); text(&FONT_BIG,60,270,b,235);
  rect(60,310,540,70,pressed?GRN:PANEL); text(&FONT_MED,80,362,pressed?"PRESSED":"NOT PRESSED",pressed?16:150);
  rect(650,140,580,280,BG);
  for(int i=0;i<n_ev;i++){ const char*n=in_name(ev[i]); if(n)snprintf(b,sizeof b,"%s",n); else snprintf(b,sizeof b,"CODE %d",ev[i]); text(&FONT_MED,660,182+i*46,b,i?130:235); }
  header(c);
}

// ---------------------------------------------------------------- screen 3: mirroring experiment
// Starts tools/mirror_test.sh (docs/airplay.md): CarPlay is stopped, two test clips are shown, then the dongle's own
// connect screen. Press arms, a second press starts, Back disarms. Parked only: it can reboot the dongle.
static int pending_action, mt_state;      // 0 idle, 1 armed, 2 started
static void mt_enter(void){ header_static("MIRROR TEST");
  text(&FONT_SML,60,120,"EXPERIMENT FOR SCREEN MIRRORING.  PARKED ONLY.",200);
  text(&FONT_SML,60,160,"CARPLAY STOPS, THEN TWO TEST CLIPS PLAY FOR 10 SECONDS EACH:",150);
  text(&FONT_SML,60,195,"FIRST 1280 WIDE, THEN 1040 WIDE.  NOTE WHAT THE SCREEN SHOWS FOR EACH.",150);
  text(&FONT_SML,60,230,"AFTERWARDS TAP THE DONGLE ON THE PHONE TO BRING CARPLAY BACK.",150);
  text(&FONT_SML,60,265,"IF THE DONGLE REBOOTS INSTEAD, THAT IS A RESULT TOO.  LOG: LOGS/MIRROR*.LOG",150); }
static int mt_input(int code){ if(code==IN_PRESS){ if(mt_state==0)mt_state=1; else if(mt_state==1){ mt_state=2; pending_action=ACT_MIRROR_TEST; } return 1; }
  if(code==IN_RELEASE)return 1;
  if(mt_state==1){ mt_state=0; return code==IN_BACK; }             // anything else disarms; tilt and Home still do their usual job
  return 0; }
static void mt_draw(const Car*c){ rect(60,320,1160,110,mt_state==0?PANEL:mt_state==1?AMB:GRN);
  text_c(&FONT_MED,640,392,mt_state==0?"PRESS THE KNOB TO ARM":mt_state==1?"PRESS AGAIN TO START      BACK TO CANCEL":"STARTING...",mt_state==0?200:16);
  header(c); }
int screen_action(void){ int a=pending_action; pending_action=0; return a; }

// ---------------------------------------------------------------- what the engine computer offers
// Car.sup as of the last frame: wants() gets no Car, and the shell drops requests for values that are not offered.
static int sup_cn; static uint8_t sup_c[7][4];
static int offered(int p){ if(p<1||p>(int)sizeof sup_c*8)return 0; int k=(p-1)/32,b=(p-1)%32; return k<sup_cn&&(sup_c[k][b/8]>>(7-b%8)&1); }
static int fresh(const Car*c,int p){ const Pid*d=&c->pid[p]; return d->n&&c->t-d->t<=5; }          // read, and not older than 5 s
static int dtc_busy, dtc_seen=-1; static double T=-1, dtc_t=-1;   // a trouble code read is running; Car.t now and when the last read finished
static void fmt_dtc(char*s,int n,unsigned code){ snprintf(s,n,"%c%X%03X","PCBU"[code>>14&3],code>>12&3,code&0xFFF); }

// ---------------------------------------------------------------- screen 4: engine data
// Every standard value (mode 01) the engine computer says it offers, 14 to a page in reading order down the
// columns, in US units. Only the page on screen is asked for, so the bus is not spent on hidden values.
typedef struct { uint8_t p, need; const char*name; } PidName;      // need: bytes the decoding below reads
static const PidName PNAMES[]={
  {0x01,1,"CHECK ENGINE LIGHT"},{0x02,2,"FREEZE FRAME CODE"},{0x03,1,"FUEL SYSTEM"},{0x04,1,"ENGINE LOAD"},{0x05,1,"COOLANT"},
  {0x06,1,"SHORT TRIM B1"},{0x07,1,"LONG TRIM B1"},{0x08,1,"SHORT TRIM B2"},{0x09,1,"LONG TRIM B2"},{0x0A,1,"FUEL PRESSURE"},
  {0x0B,1,"MANIFOLD ABS"},{0x0C,2,"ENGINE SPEED"},{0x0D,1,"VEHICLE SPEED"},{0x0E,1,"TIMING ADVANCE"},{0x0F,1,"INTAKE AIR"},
  {0x10,2,"MASS AIRFLOW"},{0x11,1,"THROTTLE"},{0x12,1,"SECONDARY AIR"},{0x13,1,"O2 SENSORS"},
  {0x14,2,"O2 B1 S1"},{0x15,2,"O2 B1 S2"},{0x16,2,"O2 B1 S3"},{0x17,2,"O2 B1 S4"},{0x18,2,"O2 B2 S1"},{0x19,2,"O2 B2 S2"},{0x1A,2,"O2 B2 S3"},{0x1B,2,"O2 B2 S4"},
  {0x1C,1,"OBD STANDARD"},{0x1D,1,"O2 SENSORS"},{0x1E,1,"AUX INPUT"},{0x1F,2,"RUN TIME"},
  {0x21,2,"DIST WITH LIGHT ON"},{0x22,2,"FUEL RAIL (VACUUM)"},{0x23,2,"FUEL RAIL PRESSURE"},
  {0x24,4,"O2 S1 LAMBDA (V)"},{0x25,4,"O2 S2 LAMBDA (V)"},{0x26,4,"O2 S3 LAMBDA (V)"},{0x27,4,"O2 S4 LAMBDA (V)"},
  {0x28,4,"O2 S5 LAMBDA (V)"},{0x29,4,"O2 S6 LAMBDA (V)"},{0x2A,4,"O2 S7 LAMBDA (V)"},{0x2B,4,"O2 S8 LAMBDA (V)"},
  {0x2C,1,"EGR COMMANDED"},{0x2D,1,"EGR ERROR"},{0x2E,1,"EVAP PURGE"},{0x2F,1,"FUEL LEVEL"},{0x30,1,"WARM-UPS SINCE CLR"},
  {0x31,2,"DIST SINCE CLEAR"},{0x32,2,"EVAP VAPOR PRESS"},{0x33,1,"BAROMETRIC"},
  {0x34,4,"O2 S1 LAMBDA"},{0x35,4,"O2 S2 LAMBDA"},{0x36,4,"O2 S3 LAMBDA"},{0x37,4,"O2 S4 LAMBDA"},
  {0x38,4,"O2 S5 LAMBDA"},{0x39,4,"O2 S6 LAMBDA"},{0x3A,4,"O2 S7 LAMBDA"},{0x3B,4,"O2 S8 LAMBDA"},
  {0x3C,2,"CAT TEMP B1 S1"},{0x3D,2,"CAT TEMP B2 S1"},{0x3E,2,"CAT TEMP B1 S2"},{0x3F,2,"CAT TEMP B2 S2"},
  {0x41,4,"MONITORS THIS DRIVE"},{0x42,2,"MODULE VOLTAGE"},{0x43,2,"ABSOLUTE LOAD"},{0x44,2,"COMMANDED LAMBDA"},
  {0x45,1,"RELATIVE THROTTLE"},{0x46,1,"AMBIENT AIR"},{0x47,1,"THROTTLE B"},{0x48,1,"THROTTLE C"},{0x49,1,"PEDAL D"},
  {0x4A,1,"PEDAL E"},{0x4B,1,"PEDAL F"},{0x4C,1,"THROTTLE CMD"},{0x4D,2,"TIME WITH LIGHT ON"},{0x4E,2,"TIME SINCE CLEAR"},
  {0x50,1,"MAX AIRFLOW"},{0x51,1,"FUEL TYPE"},{0x52,1,"ETHANOL"},{0x53,2,"EVAP ABS PRESS"},{0x54,2,"EVAP PRESS"},
  {0x55,1,"REAR O2 SHORT B1"},{0x56,1,"REAR O2 LONG B1"},{0x57,1,"REAR O2 SHORT B2"},{0x58,1,"REAR O2 LONG B2"},
  {0x59,2,"FUEL RAIL ABS"},{0x5A,1,"RELATIVE PEDAL"},{0x5B,1,"HYBRID BATTERY"},{0x5C,1,"OIL TEMP"},
  {0x5D,2,"INJECTION TIMING"},{0x5E,2,"FUEL RATE"},{0x61,1,"DEMANDED TORQUE"},{0x62,1,"ACTUAL TORQUE"},
  {0x63,2,"REFERENCE TORQUE"},{0x66,5,"MASS AIRFLOW"},{0x67,3,"COOLANT"},{0x68,3,"INTAKE AIR 1/2"},
  {0x6C,3,"THROTTLE CMD/POS"},{0x6D,5,"FUEL RAIL CMD/ACT"},{0x87,5,"MANIFOLD ABS"},{0x8E,1,"FRICTION TORQUE"},
  {0x9D,2,"ENGINE FUEL RATE"},{0x9E,2,"EXHAUST FLOW"},{0xA4,3,"GEAR"},{0xA6,4,"ODOMETER"},
};
static const PidName*pid_name(int p){ for(int i=0;i<(int)(sizeof PNAMES/sizeof*PNAMES);i++)if(PNAMES[i].p==p)return &PNAMES[i]; return 0; }
static double degf(double c){ return c*9/5+32; }
static double psi(double kpa){ return kpa*0.145038; }
static double mi(double km){ return km*0.621371; }
// two sensors in one answer (support bits m): "x", "y" or "x/y"
static int pair(char*v,int m,double x,double y,int dec){ if((m&3)==3)snprintf(v,24,"%.*f/%.*f",dec,x,dec,y); else if(m&1)snprintf(v,24,"%.*f",dec,x); else if(m&2)snprintf(v,24,"%.*f",dec,y); else return 0; return 1; }
// Decode one value into v (FONT_MED characters only: 0-9 A-Z space . - + % / : ~) and a unit u (FONT_SML).
// Returns 0 for values not decoded here; those show as raw bytes.
static int pid_decode(int p,const Pid*d,char*v,char*u){
  const PidName*pn=pid_name(p); if(!pn||d->n<pn->need)return 0;
  const uint8_t*b=d->b; int a=b[0], ab=b[0]*256+b[1], cd=b[2]*256+b[3];
  #define V(...) snprintf(v,24,__VA_ARGS__)
  #define S(s) strcpy(v,s)
  #define U(s) strcpy(u,s)
  *u=0;
  if(p>=0x14&&p<=0x1B){ V("%.2f",a*0.005); if(b[1]!=0xFF)snprintf(u,24,"V %+.1f%%",(b[1]-128)*100/128.0); else U("V"); return 1; }
  if(p>=0x24&&p<=0x2B){ V("%.3f",ab*2/65536.0); snprintf(u,24,"%.2f V",cd*8/65536.0); return 1; }
  if(p>=0x34&&p<=0x3B){ V("%.3f",ab*2/65536.0); snprintf(u,24,"%+.2f MA",cd/256.0-128); return 1; }
  if(p>=0x3C&&p<=0x3F){ V("%.0f",degf(ab/10.0-40)); U("~F"); return 1; }
  switch(p){
  case 0x01: S(a&0x80?"ON":"OFF"); snprintf(u,24,"%d CODE%s",a&0x7F,(a&0x7F)==1?"":"S"); return 1;
  case 0x02: if(ab)fmt_dtc(v,24,ab); else S("NONE"); return 1;
  case 0x03: if(a==1){ S("OPEN"); U("COLD"); } else if(a==2)S("CLOSED"); else if(a==4){ S("OPEN"); U("LOAD"); }   // open/closed loop
             else if(a==8){ S("OPEN"); U("FAULT"); } else if(a==16){ S("CLOSED"); U("FAULT"); } else if(!a)S("OFF"); else return 0; return 1;
  case 0x04: case 0x11: case 0x2C: case 0x2E: case 0x2F: case 0x45: case 0x47: case 0x48: case 0x49: case 0x4A: case 0x4B:
  case 0x4C: case 0x52: case 0x5A: case 0x5B: V("%.0f",a*100/255.0); U("%"); return 1;
  case 0x05: case 0x0F: case 0x46: case 0x5C: V("%d",(int)degf(a-40)); U("~F"); return 1;
  case 0x06: case 0x07: case 0x08: case 0x09: case 0x2D: case 0x55: case 0x56: case 0x57: case 0x58: V("%+.1f",(a-128)*100/128.0); U("%"); return 1;
  case 0x0A: V("%.0f",psi(3*a)); U("PSI"); return 1;
  case 0x0B: V("%.1f",psi(a)); U("PSI"); return 1;
  case 0x0C: V("%d",ab/4); U("RPM"); return 1;
  case 0x0D: V("%.0f",mi(a)); U("MPH"); return 1;
  case 0x0E: V("%.1f",a/2.0-64); U("~"); return 1;
  case 0x10: V("%.1f",ab/100.0); U("G/S"); return 1;
  case 0x13: case 0x1D: { int k=0; for(int i=0;i<8;i++)k+=a>>i&1; V("%d",k); U("SENSORS"); return 1; }
  case 0x1C: { static const char*std[]={0,"OBD-II CARB","OBD EPA","OBD + OBD-II","OBD-I","NONE","EOBD","EOBD + OBD-II","EOBD + OBD",
               "EOBD + OBD + OBD-II","JOBD","JOBD + OBD-II","JOBD + EOBD","JOBD + EOBD + OBD-II"};
             if(a>0&&a<(int)(sizeof std/sizeof*std))S(std[a]); else V("TYPE %d",a); return 1; }
  case 0x1E: S(a&1?"ON":"OFF"); return 1;
  case 0x1F: if(ab<3600)V("%d:%02d",ab/60,ab%60); else V("%d:%02d:%02d",ab/3600,ab/60%60,ab%60); return 1;
  case 0x21: case 0x31: V("%.0f",mi(ab)); U("MI"); return 1;
  case 0x22: V("%.1f",psi(ab*0.079)); U("PSI"); return 1;
  case 0x23: case 0x59: V("%.0f",psi(ab*10.0)); U("PSI"); return 1;
  case 0x30: V("%d",a); return 1;
  case 0x32: V("%.2f",(int16_t)ab/4.0/249.09); U("IN H2O"); return 1;              // Pa to inches of water
  case 0x54: V("%.2f",(int16_t)ab/249.09); U("IN H2O"); return 1;
  case 0x33: V("%.2f",psi(a)); U("PSI"); return 1;
  case 0x42: V("%.2f",ab/1000.0); U("V"); return 1;
  case 0x43: V("%.0f",ab*100/255.0); U("%"); return 1;
  case 0x44: V("%.3f",ab*2/65536.0); return 1;
  case 0x4D: case 0x4E: if(ab<60){ V("%d",ab); U("MIN"); } else { V("%d:%02d",ab/60,ab%60); U("H"); } return 1;
  case 0x50: V("%d",a*10); U("G/S"); return 1;
  case 0x51: { static const char*ft[]={0,"GASOLINE","METHANOL","ETHANOL","DIESEL","LPG","CNG","PROPANE","ELECTRIC"};
             if(a>0&&a<(int)(sizeof ft/sizeof*ft))S(ft[a]); else V("TYPE %d",a); return 1; }
  case 0x53: V("%.2f",psi(ab/200.0)); U("PSI"); return 1;
  case 0x5D: V("%.1f",ab/128.0-210); U("~"); return 1;
  case 0x5E: V("%.2f",ab/20.0/3.78541); U("GAL/H"); return 1;
  case 0x61: case 0x62: case 0x8E: V("%d",a-125); U("%"); return 1;
  case 0x63: V("%.0f",ab*0.737562); U("LB-FT"); return 1;
  case 0x66: U("G/S"); return pair(v,a,(b[1]*256+b[2])/32.0,(b[3]*256+b[4])/32.0,1);
  case 0x87: U("PSI"); return pair(v,a,psi((b[1]*256+b[2])/32.0),psi((b[3]*256+b[4])/32.0),1);
  case 0x67: case 0x68: U("~F"); return pair(v,a,degf(b[1]-40),degf(b[2]-40),0);
  case 0x6C: U("%"); return pair(v,a,b[1]*100/255.0,b[2]*100/255.0,0);
  case 0x6D: U("PSI"); return pair(v,a,psi((b[1]*256+b[2])*10.0),psi((b[3]*256+b[4])*10.0),0);
  case 0x9D: V("%.2f",ab*0.02); U("G/S"); return 1;                                // engine; bytes C, D are the whole vehicle
  case 0x9E: V("%.1f",ab/5.0/3.6); U("G/S"); return 1;                             // kg/h to g/s
  case 0xA4: if(!(a&1))return 0; if(b[2]>>4)V("%d",b[2]>>4); else S("N"); return 1;
  case 0xA6: V("%.0f",mi(((uint32_t)b[0]<<24|(uint32_t)b[1]<<16|(uint32_t)b[2]<<8|b[3])/10.0)); U("MI"); return 1;
  }
  #undef V
  #undef S
  #undef U
  return 0;
}
#define DROWS 7
#define DPER (2*DROWS)
#define DCW 570
#define DCH 46
#define DCX(i) (60+(i)/DROWS*590)
#define DCY(i) (72+(i)%DROWS*52)
static uint8_t dl[224]; static int dn=-1, dpage, dpages=1, d_drawn_page, d_full;   // the offered list, and the page
static char dtxt[DPER][48]; static int dvx[DPER];                                      // per cell: value drawn, where values start
static void data_enter(void){ header_static("ENGINE DATA"); d_full=1; }
static int data_input(int code){
  if(code==IN_LEFT||code==IN_TILT_LEFT||code==IN_TILT_UP){ if(dpage>0)dpage--; return 1; }
  if(code==IN_RIGHT||code==IN_TILT_RIGHT||code==IN_TILT_DOWN){ if(dpage<dpages-1)dpage++; return 1; }
  return 0; }
// the value of cell i: big digits with a small unit when that fits beside the name, otherwise all small
static void data_value(int i,const char*v,const char*u,int luma){ int x=DCX(i),y=DCY(i),xr=x+DCW-14,avail=xr-dvx[i];
  rect(dvx[i],y+2,x+DCW-2-dvx[i],DCH-4,PANEL);
  int uw=*u?6+text_w(&FONT_SML,u):0, mw=text_w(&FONT_MED,v)+uw;
  if(mw<=avail){ text(&FONT_MED,xr-mw,y+40,v,luma); if(*u)text(&FONT_SML,xr-uw+6,y+40,u,150); return; }
  char s[64]; snprintf(s,sizeof s,"%s %s",v,u); for(int n=(int)strlen(s);n>0&&text_w(&FONT_SML,s)>avail;)s[--n]=0;
  text_r(&FONT_SML,xr,y+31,s,luma); }
static void data_draw(const Car*c){ uint8_t l[224]; int n=0; char b[48];
  for(int p=1;p<=224;p++)if(p%32&&offered(p))l[n++]=(uint8_t)p;                    // the bitmap PIDs (20, 40, ..) are not values
  if(n!=dn||memcmp(l,dl,n)){ memcpy(dl,l,n); dn=n; d_full=1; }
  dpages=n?(n+DPER-1)/DPER:1; if(dpage>=dpages)dpage=dpages-1;
  if(dpage!=d_drawn_page)d_full=1;
  if(d_full){ d_full=0; d_drawn_page=dpage; rect(0,62,W,H-62,BG);
    if(!n){ text_c(&FONT_MED,640,240,"WAITING FOR THE ENGINE COMPUTER",200);
      text_c(&FONT_SML,640,290,"IT FIRST SAYS WHICH VALUES IT OFFERS.  THAT NEEDS THE IGNITION ON.",130); }
    for(int i=0;i<DPER&&dpage*DPER+i<n;i++){ int p=dl[dpage*DPER+i],x=DCX(i),y=DCY(i); const PidName*pn=pid_name(p);
      rect(x,y,DCW,DCH,PANEL); snprintf(b,sizeof b,"%02X",p); text(&FONT_SML,x+14,y+31,b,100);
      if(pn)text(&FONT_SML,x+60,y+31,pn->name,190);
      dvx[i]=x+60+(pn?text_w(&FONT_SML,pn->name)+16:0); dtxt[i][0]=1; }                 // 1: matches no text, so the value is drawn
    if(n){ snprintf(b,sizeof b,"%d VALUES%s",n,dpages>1?".  TURN THE KNOB FOR MORE":""); text(&FONT_SML,60,466,b,110);
      snprintf(b,sizeof b,"PAGE %d/%d",dpage+1,dpages); text_r(&FONT_SML,1220,466,b,150); } }
  for(int i=0;i<DPER&&dpage*DPER+i<n;i++){ int p=dl[dpage*DPER+i]; char v[24],u[24],k[48]; const Pid*d=&c->pid[p];
    if(!fresh(c,p)){ strcpy(v,"--"); *u=0; }
    else if(!pid_decode(p,d,v,u)){ int m=0; *u=0; for(int j=0;j<d->n&&j<7;j++)m+=snprintf(v+m,sizeof v-m,j?" %02X":"%02X",d->b[j]); }   // raw bytes
    snprintf(k,sizeof k,"%s|%s",v,u);
    if(strcmp(k,dtxt[i])){ strcpy(dtxt[i],k); data_value(i,v,u,strcmp(v,"--")?235:110); } }
  header(c); }
static int data_wants(uint8_t*want,uint8_t*xw){ (void)xw; for(int i=dpage*DPER;i<dn&&i<(dpage+1)*DPER;i++)want[dl[i]]=R_MED; return 0; }

// ---------------------------------------------------------------- screen 5: trouble codes
// Reads stored, pending and permanent codes from the engine and transmission on entry (the platform does the
// talking: ACT_READ_DTC). Clearing is deliberate: pick CLEAR CODES, press to arm, press again. Back or a turn disarms.
static int cd_sel, cd_armed, cd_clearing, cd_from, cd_seen, cd_busy;   // cd_from: dtc_seq when the clear was asked for
static int cd_dl, cd_dk1, cd_dk2, cd_db;                               // what is drawn: light, codes, buttons (-9: nothing yet)
static void codes_enter(void){ header_static("TROUBLE CODES"); if(!dtc_busy&&(dtc_t<0||T-dtc_t>30))pending_action=ACT_READ_DTC; cd_sel=cd_armed=cd_clearing=0; cd_dl=cd_dk1=cd_dk2=cd_db=-9;
  text(&FONT_SML,60,446,"CLEARING TURNS THE LIGHT OFF AND RESETS THE READINESS MONITORS",130);
  text(&FONT_SML,60,472,"AN EMISSIONS TEST CHECKS.  BEST WITH ENGINE OFF, IGNITION ON.",130); }
static int codes_input(int code){
  if(code==IN_LEFT||code==IN_RIGHT||code==IN_TILT_LEFT||code==IN_TILT_RIGHT){ if(cd_armed)cd_armed=0; else cd_sel=code==IN_RIGHT||code==IN_TILT_RIGHT; return 1; }
  if(code==IN_PRESS){ if(cd_busy)return 1;                                // a read or clear is running
    if(!cd_sel)pending_action=ACT_READ_DTC; else if(!cd_armed)cd_armed=1; else { cd_armed=0; cd_clearing=1; cd_from=cd_seen; pending_action=ACT_CLEAR_DTC; }
    return 1; }
  if(code==IN_RELEASE)return 1;
  if(code==IN_BACK&&cd_armed){ cd_armed=0; return 1; }
  return 0; }
static void codes_msg(const char*big,const char*small){ text_c(&FONT_MED,640,226,big,235); text_c(&FONT_SML,640,268,small,140); }
static void codes_draw(const Car*c){ char b[64]; int st=c->dtc_state;
  cd_seen=c->dtc_seq; cd_busy=st==DTC_BUSY;
  if(cd_clearing&&c->dtc_seq!=cd_from&&!cd_busy)cd_clearing=0;
  int l=fresh(c,0x01)?c->pid[0x01].b[0]:-1;                                // check engine light: A bit 7, count A & 7F
  if(l!=cd_dl){ cd_dl=l; rect(60,66,1160,48,PANEL); rect(74,75,30,30,l<0?OFF:l&0x80?AMB:GRN);
    text(&FONT_MED,122,107,l<0?"CHECK ENGINE LIGHT --":l&0x80?"CHECK ENGINE LIGHT ON":"CHECK ENGINE LIGHT OFF",l<0?110:235);
    if(l>=0){ snprintf(b,sizeof b,"ENGINE COUNTS %d CODE%s",l&0x7F,(l&0x7F)==1?"":"S"); text_r(&FONT_SML,1206,99,b,150); } }
  int k1=c->dtc_seq*16+st*2+cd_clearing, k2=c->dtc_clear*64+c->dtc_n;
  if(k1!=cd_dk1||k2!=cd_dk2){ cd_dk1=k1; cd_dk2=k2; rect(40,120,1200,244,BG);
    if(cd_clearing)codes_msg("CLEARING...","ASKING THE ENGINE AND TRANSMISSION TO FORGET THEIR CODES");
    else if(st==DTC_IDLE||st==DTC_BUSY)codes_msg("READING...","STORED, PENDING AND PERMANENT CODES FROM THE ENGINE AND TRANSMISSION");
    else if(st==DTC_FAILED)codes_msg("THE CAR DID NOT ANSWER","IS THE IGNITION ON?  PICK READ AGAIN TO TRY ONCE MORE.");
    else if(!c->dtc_n)codes_msg("NO CODES","NOTHING STORED, PENDING OR PERMANENT IN THE ENGINE OR TRANSMISSION");
    else{ static const char*KIND[]={"STORED","PENDING","PERMANENT"};
      for(int i=0;i<c->dtc_n&&i<8;i++){ const Dtc*d=&c->dtc[i]; int x=60+i%4*295,y=122+i/4*108;
        rect(x,y,275,100,PANEL); rect(x,y,10,100,d->kind==DTC_STORED?RED:d->kind==DTC_PENDING?AMB:VAC);
        fmt_dtc(b,sizeof b,d->code); text(&FONT_MED,x+28,y+40,b,235);
        text(&FONT_SML,x+28,y+68,d->kind<3?KIND[d->kind]:"?",170); text(&FONT_SML,x+28,y+93,d->ecu?"TRANSMISSION":"ENGINE",130); }
      if(c->dtc_n>8){ snprintf(b,sizeof b,"AND %d MORE",c->dtc_n-8); text_r(&FONT_SML,1220,356,b,200); } }
    if(!cd_clearing&&c->dtc_clear){ int r=c->dtc_clear;                    // result of the last clear
      if(r==1)strcpy(b,"CODES CLEARED."); else if(r==-1)strcpy(b,"CLEAR: THE CAR DID NOT ANSWER."); else snprintf(b,sizeof b,"REFUSED (CODE %02X): TRY ENGINE OFF, IGNITION ON",-r);
      rect(60,340,16,16,r==1?GRN:AMB); text(&FONT_SML,88,356,b,220); } }
  int kb=cd_sel+cd_armed*2+cd_busy*4;
  if(kb!=cd_db){ cd_db=kb; rect(40,362,1200,58,BG);
    if(cd_armed){ rect(60,366,1160,48,AMB); text_c(&FONT_MED,640,406,"PRESS AGAIN TO CLEAR",16); text_r(&FONT_SML,1204,398,"BACK CANCELS",16); }
    else for(int i=0;i<2;i++){ int x=60+i*590; rect(x,366,570,48,cd_sel==i?VAC:PANEL);
      text_c(&FONT_MED,x+285,406,i?"CLEAR CODES":"READ AGAIN",cd_sel==i?(cd_busy?150:235):(cd_busy?100:170)); } }
  header(c); }
static int codes_wants(uint8_t*want,uint8_t*xw){ (void)xw; want[0x01]=R_SLOW; return 0; }

// ---------------------------------------------------------------- car-specific values (mode 22)
// Where each X_ value is read: OBDb's Mazda 3 list (github.com/OBDb/Mazda-3, 2019+ entries where it has a filter).
// None of these but oil temperature is verified on this car; the gauge logs the first raw answer to each, so a
// wrong guess shows in logs/carN.gauge.log. did 0: the request is not known yet, so it is never asked.
XReq XREQ[X_COUNT]={
  [X_OIL_LEVEL]={0x7E0,0x0000,"oil level"},          // ENG_OIL_LVL: mm, the same as the dipstick (2.5: min ~55, max ~78; shop manual SM2565849,
                                                     // ignition on, engine off). Mazda's tool reads it; the request bytes are not public. Not found yet
  [X_OIL_LIFE] ={0x7E0,0x054B,"oil life"},           // A = %
  [X_OIL_TEMP] ={0x7E0,0x1310,"oil temp"},           // (A*256+B)/100 - 40 C (verified: the boost screen's oil tile)
  [X_BATT_SOC] ={0x7E0,0x4028,"battery charge"},     // A = %
  [X_ODO]      ={0x7E0,0xDD01,"odometer"},           // A B C = km
  [X_TIRE_FL]  ={0x726,0xD922,"tire pressure FL"},   // body module. A/5 psi; 254 and 255: no reading
  [X_TIRE_FR]  ={0x726,0xD923,"tire pressure FR"},
  [X_TIRE_RL]  ={0x726,0xD924,"tire pressure RL"},
  [X_TIRE_RR]  ={0x726,0xD925,"tire pressure RR"},
  [X_TTEMP_FL] ={0x726,0xD926,"tire temp FL"},       // A - 50 C
  [X_TTEMP_FR] ={0x726,0xD927,"tire temp FR"},
  [X_TTEMP_RL] ={0x726,0xD928,"tire temp RL"},
  [X_TTEMP_RR] ={0x726,0xD929,"tire temp RR"},
  // DOOM. From OBDb's other Mazdas on this platform (MX-30, CX-30, CX-90, CX-5), not verified on this car. 7E0 22 280A
  // (brake fluid pressure, listed for the 2023 Mazda 3) is refused by this car (2026-12-08).
  [X_STEER]    ={0x760,0x0000,"steering angle"},     // set by WHEEL FINDER (kept in trips.txt). Not it: 760 22 3302 (MX-30, CX-90;
                                                     // here a constant 1E 78), 7B3 22 1004 (older Mazda 3s; no answer), 2026-12-08
  [X_BRAKE_P]  ={0x760,0x2B0D,"brake pressure"},     // raw count, 16 bit
  [X_BRAKE_SW] ={0x726,0xDA05,"brake switch"},       // on / off
  [X_BRAKE_LT] ={0x760,0x2B00,"brake light switch"}, // on / off (MX-30)
  [X_BOO]      ={0x7E0,0x1101,"brake on/off switch"},// bit 6 from the top
  [X_BPA]      ={0x7E0,0xA211,"brake pressure switch"},// bit 6 from the top
};
static int xfresh(const Car*c,int i){ const Pid*d=&c->x[i]; return d->n&&c->t-d->t<=10; }
static int st_off, st_w=2, st_sgn=1, st_centre, st_left=1800;   // the steering value WHEEL FINDER picked: field, and its straight / half-left readings
static int f_dirty;                                    // fuel totals changed since the last screen_save
static void go(int a); static int eat_release;          // the shell, further down

// ---------------------------------------------------------------- fuel bookkeeping (runs shown or not)
// Distance from vehicle speed (01 0D). Fuel from the engine fuel rate (01 9D: grams a second, the engine computer's
// own figure), or where that is not offered from airflow and commanded lambda (01 10, 01 44). Both are integrated
// sample to sample, so the totals do not depend on how often this runs. Three sets of totals: TRIP (since the car,
// and so the dongle, started), LAST (the trip before) and TANK (since the last fill-up). A fill-up is the smoothed
// fuel level standing 10 points (about 1.3 gallons) above the lowest it has been since the last one, while the car
// is stopped, for 20 s: at start against the level stored when the car was switched off, or at the pump with the
// ignition on. TANK can also be reset by hand. LAST, TANK and the fuel level are kept on the stick.
#define G_PER_GAL 2820.0       /* gasoline, 0.745 kg per litre */
#define TANK_GAL 12.7          /* 2019+ Mazda 3 with all-wheel drive (every US 2.5 Turbo); front-wheel drive: 13.2 */
#define EPA_MPG 26.0           /* for the range until a trip or tank has 20 miles of its own */
typedef struct { double mi, gal, s, idle_gal, coast_mi; } Trip;   // miles, gallons, seconds with fuel data, gallons burnt standing, miles with no fuel
enum { TR_TRIP, TR_LAST, TR_TANK, TR_N };
static Trip trip[TR_N];
static double fs_t=-1, fs_mph, ff_t=-1, ff_gps;        // the last speed and fuel samples integrated
static double inst_mph, inst_gps, inst_t=-1; static int f_live;   // smoothed over about a second, for the instant figure
static double lvl=-1, lvl_saved=-1, lvl_t=-1, lvl_low=-1; static int lvl_n;   // fuel level %, smoothed; as stored last time; lowest since the last fill-up
#define FILL_PTS 10
static double fill_t=-1;                               // since when the level has stood FILL_PTS above lvl_low, stopped
#define HIST 30
static double hist[HIST], hb_mi, hb_gal, hb_s; static int hist_n, hist_seq;     // mpg for each minute with fuel data, newest first; -1: standing
static int fuel_src(void){ if(!sup_cn||offered(0x9D))return 1; if(offered(0x10))return 2; return 0; }
static void fuel_wants(uint8_t*want){ int s=fuel_src(); if(!s)return;
  if(want[0x0D]<R_MED)want[0x0D]=R_MED; if(want[0x2F]<R_SLOW)want[0x2F]=R_SLOW;
  if(s==1){ if(want[0x9D]<R_MED)want[0x9D]=R_MED; } else { if(want[0x10]<R_MED)want[0x10]=R_MED; if(want[0x44]<R_SLOW)want[0x44]=R_SLOW; } }
static void add_all(double mi_,double gal,double s,int standing,int coast){ for(int i=0;i<TR_N;i++){ Trip*t=&trip[i]; if(i==TR_LAST)continue; t->mi+=mi_; t->gal+=gal; t->s+=s; if(standing)t->idle_gal+=gal; if(coast)t->coast_mi+=mi_; }
  if(mi_>0||gal>0)f_dirty=1; }
static double trip_mpg(const Trip*t){ return t->gal>0.005&&t->mi>0.05?fmin(t->mi/t->gal,99.9):-1; }
static double range_mi(void){ if(lvl<0)return -1; double m=EPA_MPG;
  for(int i=TR_N-1;i>=0;i--)if(trip[i].mi>=20&&trip_mpg(&trip[i])>0){ m=trip_mpg(&trip[i]); break; }    // TANK, else LAST, else TRIP
  return lvl/100*TANK_GAL*m; }
static void fuel_update(const Car*c){ int s=fuel_src();
  const Pid*v=&c->pid[0x0D];
  if(v->n&&v->t!=fs_t){ double mph=mi(v->b[0]), dt=v->t-fs_t;
    if(fs_t>=0&&dt>0&&dt<3){ double d=(fs_mph+mph)/2*dt/3600; add_all(d,0,0,0,ff_t>=0&&v->t-ff_t<2&&ff_gps<0.05&&mph>5); hb_mi+=d; }
    fs_t=v->t; fs_mph=mph; }
  double gps=-1,ft=0;
  if(s==1){ const Pid*f=&c->pid[0x9D]; if(f->n>=2&&f->t!=ff_t){ gps=(f->b[0]*256+f->b[1])*0.02; ft=f->t; } }
  else if(s==2){ const Pid*f=&c->pid[0x10],*l=&c->pid[0x44]; if(f->n>=2&&f->t!=ff_t){ double lam=l->n>=2&&c->t-l->t<5?(l->b[0]*256+l->b[1])*2/65536.0:1; if(lam<0.5)lam=1;
      gps=(f->b[0]*256+f->b[1])/100.0/(14.7*lam); ft=f->t; } }
  if(gps>=0){ double dt=ft-ff_t;
    if(ff_t>=0&&dt>0&&dt<3){ double g=(ff_gps+gps)/2*dt/G_PER_GAL; add_all(0,g,dt,fs_t>=0&&ft-fs_t<2&&fs_mph<1,0); hb_gal+=g; hb_s+=dt;
      if(hb_s>=60){ memmove(hist+1,hist,sizeof hist-sizeof*hist); hist[0]=hb_mi<0.05?-1:hb_gal>0?fmin(hb_mi/hb_gal,99.9):99.9; if(hist_n<HIST)hist_n++; hist_seq++; hb_mi=hb_gal=hb_s=0; } }
    ff_t=ft; ff_gps=gps; }
  int live=fs_t>=0&&ff_t>=0&&c->t-fs_t<3&&c->t-ff_t<3;
  if(live){ if(!f_live){ inst_mph=fs_mph; inst_gps=ff_gps; } else { double a=1-exp(-(c->t-inst_t)); inst_mph+=(fs_mph-inst_mph)*a; inst_gps+=(ff_gps-inst_gps)*a; } }
  f_live=live; inst_t=c->t;
  const Pid*L=&c->pid[0x2F];
  if(L->n&&L->t!=lvl_t){ double p=L->b[0]*100/255.0; lvl=lvl<0?p:lvl+(p-lvl)*(1-exp(-(L->t-lvl_t)/20)); lvl_t=L->t;
    if(++lvl_n==10){ if(lvl_low<0||lvl_saved<lvl_low)lvl_low=lvl_saved; f_dirty=1; }               // 10 readings in: the smoothing has settled
    if(lvl_n>=10){ int stopped=fs_t>=0&&c->t-fs_t<3&&fs_mph<1;
      if(lvl_low<0||lvl<lvl_low)lvl_low=lvl;
      else if(!stopped||lvl-lvl_low<FILL_PTS)fill_t=-1;
      else if(fill_t<0)fill_t=L->t;
      else if(L->t-fill_t>=20){ memset(&trip[TR_TANK],0,sizeof(Trip)); lvl_low=lvl; fill_t=-1; f_dirty=1; } } } }   // up for 20 s, standing: not a hill
static void put_trip(char*b,int n,int*k,const char*name,const Trip*t){ if(*k<n)*k+=snprintf(b+*k,n-*k,"%s %.4f %.5f %.0f %.5f %.4f\n",name,t->mi,t->gal,t->s,t->idle_gal,t->coast_mi); }
// "last" is this trip once it has half a mile (so switching on to sit in the car keeps the real last trip), else
// the one read at start; it shows as LAST after the next start.
int screen_save(char*buf,int max){ if(!f_dirty)return 0; f_dirty=0; if(lvl_n>=10&&lvl>=0)lvl_saved=lvl;
  int k=snprintf(buf,max,"# fuel totals (tools/screens.c): miles gallons seconds standing-gallons coasting-miles\n");
  put_trip(buf,max,&k,"last",trip[TR_TRIP].mi>=0.5?&trip[TR_TRIP]:&trip[TR_LAST]); put_trip(buf,max,&k,"tank",&trip[TR_TANK]);
  if(lvl_saved>=0&&k<max)k+=snprintf(buf+k,max-k,"level %.1f\n",lvl_saved);
  if(XREQ[X_STEER].did&&k<max)k+=snprintf(buf+k,max-k,"steer %x %x %d %d %d %d %d\n",XREQ[X_STEER].tx,XREQ[X_STEER].did,st_off,st_w,st_sgn,st_centre,st_left);
  return k<max?k:0; }
void screen_load(const char*s){
  while(s&&*s){ Trip t; char nm[8]; double l; memset(&t,0,sizeof t);
    if(sscanf(s,"%7s %lf %lf %lf %lf %lf",nm,&t.mi,&t.gal,&t.s,&t.idle_gal,&t.coast_mi)==6){ if(!strcmp(nm,"last"))trip[TR_LAST]=t; else if(!strcmp(nm,"tank"))trip[TR_TANK]=t; }
    else if(sscanf(s,"level %lf",&l)==1)lvl_saved=l;
    else { unsigned tx,did; int o,w,g,ce,le; if(sscanf(s,"steer %x %x %d %d %d %d %d",&tx,&did,&o,&w,&g,&ce,&le)==7&&le!=ce&&(w==1||w==2)&&o>=0&&o+w<=8){
      XREQ[X_STEER].tx=(uint16_t)tx; XREQ[X_STEER].did=(uint16_t)did; st_off=o; st_w=w; st_sgn=g; st_centre=ce; st_left=le; } }
    s=strchr(s,'\n'); if(s)s++; } }

// ---------------------------------------------------------------- screen 6: fuel
// Instant mpg (gallons an hour while standing) with a bar against the trip's average, then TRIP / LAST / TANK
// totals, the range left in the tank and a bar for every minute of the trip. Press twice to reset TANK by hand.
static int fu_armed, fu_dsel, fu_bar, fu_hist; static char fu_k[32][40];   // fu_k: text drawn per slot
static int fu_changed(int i,const char*s){ if(!strcmp(fu_k[i],s))return 0; snprintf(fu_k[i],sizeof fu_k[i],"%s",s); return 1; }
#define FU_EDGE(i) (966+(i)*127)                        /* right edges of the TRIP, LAST and TANK columns */
#define FU_ROWY(r) ((r)?160+(r)*30:152)                /* baselines: MPG in the big font, then the small rows */
static const char*FU_ROW[7]={"MPG","MILES","GALLONS","ENGINE TIME","AVERAGE MPH","IDLE GALLONS","COAST MILES"};
static int fu_x(double mpg){ return 60+(int)(fmin(mpg,60)/60*540); }
static void fuel_enter(void){ header_static("FUEL"); for(int i=0;i<32;i++)strcpy(fu_k[i],"\1"); fu_dsel=fu_bar=fu_hist=-1;
  text(&FONT_SML,60,100,"INSTANT",150);
  for(int m=0;m<=60;m+=20){ char b[8]; snprintf(b,sizeof b,"%d",m); rect(fu_x(m)-1,344,2,8,OFF); text_c(&FONT_SML,fu_x(m),372,b,130); }
  rect(60,388,540,58,PANEL); text(&FONT_SML,76,424,"RANGE",150); text(&FONT_SML,384,424,"FUEL",150);
  rect(630,70,610,288,PANEL); for(int r=0;r<7;r++)text(&FONT_SML,646,r?FU_ROWY(r):FU_ROWY(0)-6,FU_ROW[r],150);
  rect(630,366,610,80,PANEL); }
static int fuel_input(int code){
  if(code==IN_LEFT||code==IN_RIGHT||code==IN_TILT_LEFT||code==IN_TILT_RIGHT){ fu_armed=0; return 1; }
  if(code==IN_PRESS){ if(!fu_armed)fu_armed=1; else { fu_armed=0; memset(&trip[TR_TANK],0,sizeof(Trip)); f_dirty=1; } return 1; }
  if(code==IN_RELEASE)return 1;
  if(code==IN_BACK&&fu_armed){ fu_armed=0; return 1; }
  return 0; }
static void trip_cells(const Trip*t,char v[7][20]){ double m=trip_mpg(t); int min=(int)(t->s/60);
  if(m>=0)snprintf(v[0],20,"%.1f",m); else strcpy(v[0],"--");
  snprintf(v[1],20,"%.1f",t->mi); snprintf(v[2],20,"%.2f",t->gal); snprintf(v[3],20,"%d:%02d",min/60,min%60);
  if(t->s>=30)snprintf(v[4],20,"%.0f",t->mi/(t->s/3600)); else strcpy(v[4],"--");
  snprintf(v[5],20,"%.2f",t->idle_gal); snprintf(v[6],20,"%.1f",t->coast_mi); }
static void fuel_draw(const Car*c){ char b[64],u[8],sub[48];
  double dm=trip_mpg(&trip[TR_TRIP]), gph=inst_gps*3600/G_PER_GAL, mpg=-1;
  if(!f_live){ strcpy(b,"--.-"); strcpy(u,"MPG"); strcpy(sub,c->have?"WAITING FOR SPEED AND FUEL RATE":"NO ENGINE DATA"); }
  else if(inst_mph<2){ snprintf(b,sizeof b,"%.2f",gph); strcpy(u,"GAL/H"); strcpy(sub,"STANDING: GALLONS AN HOUR"); }
  else if(gph<0.02){ strcpy(b,"99.9"); strcpy(u,"MPG"); strcpy(sub,"COASTING: NO FUEL"); mpg=99.9; }
  else { mpg=fmin(inst_mph/gph,99.9); snprintf(b,sizeof b,"%.1f",mpg); strcpy(u,"MPG"); snprintf(sub,sizeof sub,"%.1f GAL/H",gph); }
  if(fu_changed(0,b)){ rect(40,104,420,144,BG); text_r(&FONT_BIG,440,240,b,f_live?235:110); }
  if(fu_changed(1,u)){ rect(450,190,170,60,BG); text(&FONT_MED,456,240,u,150); }
  if(fu_changed(2,sub)){ rect(40,254,580,30,BG); text(&FONT_SML,60,276,sub,150); }
  { int lit=mpg<0?0:(int)ceil(mpg/2); if(lit>30)lit=30; int good=dm<0||mpg>=dm, mk=dm<0?-1:fu_x(dm), k=lit*2+good+(mk+1)*64;  // the bar, 2 mpg a segment
    if(k!=fu_bar){ fu_bar=k; for(int i=0;i<30;i++)rect(60+i*18,300,15,40,i<lit?(good?GRN:AMB):OFF);
      rect(52,288,560,10,BG); if(mk>=0)rect(mk-4,288,8,10,WHT); } }
  double r=range_mi();
  if(r>=0)snprintf(b,sizeof b,"%.0f MI",r); else strcpy(b,"--");
  if(fu_changed(3,b)){ rect(176,394,180,46,PANEL); text(&FONT_MED,186,434,b,r>=0?235:110); }
  if(lvl>=0)snprintf(b,sizeof b,"%.0f%%",lvl); else strcpy(b,"--");
  if(fu_changed(4,b)){ rect(470,394,124,46,PANEL); text_r(&FONT_MED,584,434,b,lvl>=0?235:110); }
  int ds=fu_armed;                                                               // column heads and the line at the bottom
  if(ds!=fu_dsel){ fu_dsel=ds; static const char*HD[3]={"TRIP","LAST","TANK"};
    for(int i=0;i<3;i++){ int sel=i==TR_TANK&&fu_armed, e=FU_EDGE(i); rect(e-122,78,136,36,sel?(fu_armed?AMB:VAC):PANEL); text_r(&FONT_SML,e,104,sel&&fu_armed?"RESET?":HD[i],sel?(fu_armed?16:235):150); }
    rect(0,450,W,30,BG);
    if(fu_armed)strcpy(b,"PRESS AGAIN TO RESET TANK.  BACK CANCELS"); else strcpy(b,"TANK RESETS AT A FILL-UP, OR PRESS TWICE");
    text(&FONT_SML,60,472,b,fu_armed?220:110); text_r(&FONT_SML,1220,472,"BARS: MPG EACH MINUTE",110); }
  for(int i=0;i<3;i++){ char v[7][20]; trip_cells(&trip[i],v); int e=FU_EDGE(i);               // the totals
    for(int rr=0;rr<7;rr++)if(fu_changed(5+i*7+rr,v[rr])){ if(!rr){ rect(e-122,118,136,42,PANEL); text_r(&FONT_MED,e,FU_ROWY(0),v[0],235); }
      else { rect(e-122,FU_ROWY(rr)-22,136,28,PANEL); text_r(&FONT_SML,e,FU_ROWY(rr),v[rr],200); } } }
  if(hist_seq!=fu_hist){ fu_hist=hist_seq; rect(640,372,590,70,PANEL);           // a bar for every minute, newest at the right
    for(int i=0;i<hist_n;i++){ int x=1206-(i+1)*19; double m=hist[i];
      if(m<0)rect(x,434,16,4,OFF); else { int h=(int)(fmin(m,60)/60*60); if(h<4)h=4; rect(x,438-h,16,h,dm<0||m>=dm?GRN:AMB); } } }
  header(c); }

// ---------------------------------------------------------------- screen 7: car
// The car's health on one page: tire pressures and temperatures, oil level and life, temperatures, battery, fuel,
// odometer, and the check engine light with the trouble codes (read once, on the first visit). Press opens CODES.
// A tile whose request is not known yet (OIL LEVEL, did 0 in XREQ[]; TESTS > OIL SCAN looks for it) is left out
// and the tiles after it close up.
static char ca_k[16][48]; static int car_read;
static int ca_changed(int i,const char*s){ if(!strcmp(ca_k[i],s))return 0; snprintf(ca_k[i],sizeof ca_k[i],"%s",s); return 1; }
enum { CV_OIL_LEVEL, CV_OIL_LIFE, CV_OIL_TEMP, CV_COOLANT, CV_BATTERY, CV_FUEL, CV_MILEAGE, CV_OUTSIDE, CV_N };
static const int CV_NEED[CV_N]={X_OIL_LEVEL,X_OIL_LIFE,X_OIL_TEMP,-1,-1,-1,X_ODO,-1};   // the mode 22 value each tile needs
static int ct_pos[CV_N];                                                              // slot of each tile; -1: left out
#define CT_X(i) (520+ct_pos[i]%2*355)
#define CT_Y(i) (72+ct_pos[i]/2*78)
#define CT_W 345
#define CT_H 70
static const char*CT_NAME[CV_N]={"OIL LEVEL","OIL LIFE","OIL TEMP","COOLANT","BATTERY","FUEL","MILEAGE","OUTSIDE"};
static const int TIRE_X[4]={205,335,205,335}, TIRE_Y[4]={140,140,280,280};
#define OIL_MIN 55
#define OIL_MAX 78
static int oil_x(int x,double mm){ double f=(mm-48)/(85-48); if(f<0)f=0; if(f>1)f=1; return x+16+(int)(f*(CT_W-32)); }   // dipstick drawn from 48 to 85 mm
static void open_codes(void);
static void car_layout(void){ int n=0; for(int i=0;i<CV_N;i++)ct_pos[i]=CV_NEED[i]<0||XREQ[CV_NEED[i]].did?n++:-1; }
static void car_enter(void){ header_static("CAR"); for(int i=0;i<16;i++)strcpy(ca_k[i],"\1"); car_layout();
  text(&FONT_SML,60,100,"TIRES",150);
  rrect(225,110,110,254,28,OFF); rect(239,176,82,28,PANEL); rect(239,306,82,22,PANEL);                    // the car from above
  for(int i=0;i<CV_N;i++)if(ct_pos[i]>=0)rect(CT_X(i),CT_Y(i),CT_W,CT_H,PANEL);
  if(ct_pos[CV_OIL_LEVEL]>=0)text(&FONT_SML,CT_X(CV_OIL_LEVEL)+16,CT_Y(CV_OIL_LEVEL)+28,CT_NAME[CV_OIL_LEVEL],150);
  rect(60,390,1160,56,PANEL); text(&FONT_SML,60,472,"PRESS: TROUBLE CODES",110);
  if(!car_read&&!dtc_busy){ car_read=1; pending_action=ACT_READ_DTC; } }
static int car_input(int code){ if(code==IN_PRESS){ open_codes(); return 1; } return code==IN_RELEASE; }
// one tile: the name, an optional second line under it (sub), and the value right-aligned: big digits and a
// small unit; without the unit, or all small, if that does not fit beside the name
static void car_val(int i,const char*v,const char*u,const char*sub,int luma){ char k[64]; if(ct_pos[i]<0)return; snprintf(k,sizeof k,"%s|%s|%s",v,u,sub); if(!ca_changed(i,k))return;
  int x=CT_X(i),y=CT_Y(i),xr=x+CT_W-16,nw=text_w(&FONT_SML,CT_NAME[i]),sw=text_w(&FONT_SML,sub),avail=CT_W-16-(nw>sw?nw:sw)-20;
  rect(x,y,CT_W,CT_H,PANEL); text(&FONT_SML,x+16,*sub?y+30:y+44,CT_NAME[i],150); if(*sub)text(&FONT_SML,x+16,y+58,sub,200);
  int uw=*u?6+text_w(&FONT_SML,u):0, mw=text_w(&FONT_MED,v)+uw;
  if(mw>avail&&text_w(&FONT_MED,v)<=avail){ mw-=uw; uw=0; u=""; }                     // too wide: the name says enough without the unit
  if(mw<=avail){ text(&FONT_MED,xr-mw,y+56,v,luma); if(*u)text(&FONT_SML,xr-uw+6,y+56,u,150); }
  else { char t[64]; snprintf(t,sizeof t,"%s %s",v,u); text_r(&FONT_SML,xr,y+44,t,luma); } }
static void car_draw(const Car*c){ char b[64],u[24];
  for(int k=0;k<4;k++){ const Pid*pp=&c->x[X_TIRE_FL+k],*pt=&c->x[X_TTEMP_FL+k];                         // tires
    double p=xfresh(c,X_TIRE_FL+k)&&pp->b[0]<254?pp->b[0]/5.0:-1; int tf=xfresh(c,X_TTEMP_FL+k)&&pt->b[0]<254?(int)lround(degf(pt->b[0]-50)):NOVAL;
    int left=!(k&1), yb=TIRE_Y[k]+35, xt=left?190:370;
    if(p>=0)snprintf(b,sizeof b,"%.1f",p); else strcpy(b,"--");
    if(tf!=NOVAL)snprintf(u,sizeof u,"PSI  %d~F",tf); else strcpy(u,"PSI");
    char k2[64]; snprintf(k2,sizeof k2,"%s|%s",b,u);
    if(ca_changed(8+k,k2)){ rect(TIRE_X[k],TIRE_Y[k],20,54,p<0?PANEL:p<28?RED:p<32||p>42?AMB:GRN);
      rect(left?60:365,yb-40,left?135:150,74,BG);
      if(left){ text_r(&FONT_MED,xt,yb,b,p>=0?235:110); text_r(&FONT_SML,xt,yb+27,u,150); } else { text(&FONT_MED,xt,yb,b,p>=0?235:110); text(&FONT_SML,xt,yb+27,u,150); } } }
  if(ct_pos[CV_OIL_LEVEL]>=0){ int ok=xfresh(c,X_OIL_LEVEL); double mm=ok?c->x[X_OIL_LEVEL].b[0]:-1;      // oil level. A = mm is a guess until the request is found
    int running=fresh(c,0x0C)&&c->pid[0x0C].n>=2&&(c->pid[0x0C].b[0]<<8|c->pid[0x0C].b[1])>0;              // the manual reads it engine off
    if(ok)snprintf(b,sizeof b,"%.0f MM%s",mm,running?"  ENGINE ON":mm<OIL_MIN?"  LOW":mm>OIL_MAX?"  HIGH":""); else strcpy(b,"--");
    if(ca_changed(CV_OIL_LEVEL,b)){ int x=CT_X(CV_OIL_LEVEL),y=CT_Y(CV_OIL_LEVEL); rect(x+180,y+6,CT_W-186,28,PANEL); text_r(&FONT_SML,x+CT_W-16,y+28,b,ok?220:110);
      rect(x+16,y+42,CT_W-32,16,OFF); if(ok)rect(x+16,y+42,oil_x(x,mm)-x-16,16,mm<OIL_MIN||mm>OIL_MAX?AMB:GRN);
      rect(oil_x(x,OIL_MIN)-1,y+38,3,24,WHT); rect(oil_x(x,OIL_MAX)-1,y+38,3,24,WHT); } }
  if(xfresh(c,X_OIL_LIFE)){ snprintf(b,sizeof b,"%d",c->x[X_OIL_LIFE].b[0]); car_val(1,b,"%","",235); } else car_val(1,"--","","",110);
  if(xfresh(c,X_OIL_TEMP)&&c->x[X_OIL_TEMP].n>=2){ snprintf(b,sizeof b,"%.0f",degf((c->x[X_OIL_TEMP].b[0]*256+c->x[X_OIL_TEMP].b[1])/100.0-40)); car_val(2,b,"~F","",235); } else car_val(2,"--","","",110);
  if(fresh(c,0x05)){ snprintf(b,sizeof b,"%.0f",degf(c->pid[0x05].b[0]-40)); car_val(3,b,"~F","",235); } else car_val(3,"--","","",110);
  { const Pid*d=&c->pid[0x42]; int soc=xfresh(c,X_BATT_SOC)?c->x[X_BATT_SOC].b[0]:-1;                  // battery: module voltage, charge
    if(soc>=0)snprintf(u,sizeof u,"CHARGE %d%%",soc); else *u=0;
    if(fresh(c,0x42)&&d->n>=2){ snprintf(b,sizeof b,"%.1f",(d->b[0]*256+d->b[1])/1000.0); car_val(4,b,"V",u,235); } else car_val(4,"--","",u,110); }
  { double r=range_mi(); if(r>=0)snprintf(u,sizeof u,"RANGE %.0f MI",r); else *u=0;                       // fuel: level, range
    if(lvl>=0){ snprintf(b,sizeof b,"%.0f",lvl); car_val(5,b,"%",u,235); } else car_val(5,"--","",u,110); }
  if(xfresh(c,X_ODO)&&c->x[X_ODO].n>=3){ const uint8_t*o=c->x[X_ODO].b; snprintf(b,sizeof b,"%.0f",mi(o[0]<<16|o[1]<<8|o[2])); car_val(6,b,"","",235); } else car_val(6,"--","","",110);
  if(fresh(c,0x46)){ snprintf(b,sizeof b,"%.0f",degf(c->pid[0x46].b[0]-40)); car_val(7,b,"~F","",235); } else car_val(7,"--","","",110);
  { int l=fresh(c,0x01)?c->pid[0x01].b[0]:-1; char cs[48];                                     // check engine light and codes
    if(dtc_busy)strcpy(cs,"READING CODES...");
    else if(c->dtc_state==DTC_FAILED)strcpy(cs,"COULD NOT READ THE CODES");
    else if(c->dtc_state!=DTC_DONE)strcpy(cs,"");
    else if(!c->dtc_n)strcpy(cs,"NO CODES");
    else { int n=snprintf(cs,sizeof cs,"%d CODE%s:",c->dtc_n,c->dtc_n==1?"":"S"); for(int i=0;i<c->dtc_n&&i<3;i++){ char d[8]; fmt_dtc(d,sizeof d,c->dtc[i].code); n+=snprintf(cs+n,sizeof cs-n," %s",d); }
      if(c->dtc_n>3)snprintf(cs+n,sizeof cs-n," +%d",c->dtc_n-3); }
    snprintf(b,sizeof b,"%d|%s",l,cs);
    if(ca_changed(12,b)){ rect(64,394,1152,48,PANEL); rect(76,404,28,28,l<0?OFF:l&0x80?AMB:GRN);
      text(&FONT_MED,122,436,l<0?"CHECK ENGINE --":l&0x80?"CHECK ENGINE ON":"CHECK ENGINE OFF",l<0?110:235);
      text_r(&FONT_SML,1204,428,cs,c->dtc_n?235:150); } }
  header(c); }
static int car_wants(uint8_t*want,uint8_t*xw){ static const uint8_t P[]={0x01,0x05,0x0C,0x2F,0x42,0x46}; for(unsigned i=0;i<sizeof P;i++)want[P[i]]=R_SLOW;
  for(int i=0;i<X_STEER;i++)xw[i]=R_SLOW; return 0; }                                   // not DOOM's

// ---------------------------------------------------------------- screen 8: oil level scan (in TESTS)
// Finds the oil level's identifier: press, and the dongle reads every identifier of the engine computer (about 10-15
// minutes, read-only). Answers that could be an oil level in mm are kept and read again; rising ones are listed
// first, since after a drive the oil level creeps up as oil drains back into the pan. Everything goes to the log too.
static int sc_state; static char sc_k[24][64];
static int sc_changed(int i,const char*s){ if(!strcmp(sc_k[i],s))return 0; snprintf(sc_k[i],sizeof sc_k[i],"%s",s); return 1; }
// The shop manual's sensor reads about 49-78 mm across both engines. 1 byte: mm. 2 bytes: mm, or mm x 10 or x 100.
int scan_match(const uint8_t*b,int n){ if(n==1)return b[0]>=40&&b[0]<=95;
  if(n==2){ int w=b[0]<<8|b[1]; return (w>=40&&w<=95)||(w>=400&&w<=950)||(w>=4000&&w<=9500); } return 0; }
// where OBDb has this engine computer's values first (0000-1FFF, 4000-40FF, D900-DDFF, F400-F4FF), then the rest
static const uint16_t SCAN_SEG[8][2]={{0x0000,0x1FFF},{0x4000,0x40FF},{0xD900,0xDDFF},{0xF400,0xF4FF},{0x2000,0x3FFF},{0x4100,0xD8FF},{0xDE00,0xF3FF},{0xF500,0xFFFF}};
int scan_did(int pos){ for(int i=0;i<8;i++){ int n=SCAN_SEG[i][1]-SCAN_SEG[i][0]+1; if(pos<n)return SCAN_SEG[i][0]+pos; pos-=n; } return -1; }
static int hit_val(const ScanHit*h,int now){ const uint8_t*b=now?h->b:h->b0; return h->n==1?b[0]:b[0]<<8|b[1]; }
static void scan_enter(void){ header_static("OIL LEVEL SCAN"); for(int i=0;i<24;i++)strcpy(sc_k[i],"\1");
  text(&FONT_SML,60,96,"FINDS WHICH ENGINE COMPUTER VALUE IS THE OIL LEVEL.  READ-ONLY.",200);
  text(&FONT_SML,60,128,"BEST RIGHT AFTER A DRIVE: ENGINE OFF, IGNITION ON, STAY ON THIS SCREEN.",150);
  text(&FONT_SML,60,472,"RISING FIRST: THE OIL LEVEL RISES AS OIL DRAINS BACK.  EVERY ANSWER IS LOGGED",110); }
static int scan_input(int code){
  if(code==IN_PRESS){ pending_action=sc_state==SCAN_RUNNING?ACT_SCAN_STOP:ACT_SCAN; return 1; }
  return code==IN_RELEASE||code==IN_LEFT||code==IN_RIGHT; }
static int scan_wants(uint8_t*want,uint8_t*xw){ (void)want; (void)xw; return W_SCAN; }
static void scan_draw(const Car*c){ char b[96]; sc_state=c->scan_state; int run=c->scan_state==SCAN_RUNNING;
  int fill=(int)(640.0*c->scan_pos/65536); snprintf(b,sizeof b,"%d|%d",fill,c->scan_state);
  if(sc_changed(1,b)){ rect(60,146,1160,56,PANEL); rect(76,160,640,28,OFF); if(fill>0)rect(76,160,fill,28,run?VAC:GRN);
    text_r(&FONT_SML,1204,184,run?"PRESS TO STOP":c->scan_state==SCAN_WATCHING?"DONE.  PRESS TO SCAN AGAIN":"PRESS TO START",run?235:200); }
  if(c->scan_state==SCAN_IDLE&&!c->scan_pos)strcpy(b,"NOT STARTED.  ABOUT 10-15 MINUTES FOR ALL 65536 IDENTIFIERS");
  else { int n=snprintf(b,sizeof b,"%d OF 65536 READ,  %d ANSWERED",c->scan_pos,c->scan_answers);
    if(run)snprintf(b+n,sizeof b-n,c->scan_pos<10240?",  LIKELY RANGES FIRST":",  NOW THE REST");
    else if(c->scan_state==SCAN_WATCHING)snprintf(b+n,sizeof b-n,".  READING THE LIST EVERY 5 S"); else snprintf(b+n,sizeof b-n,".  STOPPED"); }
  if(sc_changed(2,b)){ rect(60,206,1160,30,BG); text(&FONT_SML,60,228,b,c->have?200:110); }
  int n=c->scan_n<SCAN_MAX?c->scan_n:SCAN_MAX, ord[SCAN_MAX];
  snprintf(b,sizeof b,"COULD BE THE OIL LEVEL: %d.  IDENTIFIER,  VALUE NOW,  CHANGE SINCE FOUND",n);
  if(sc_changed(0,b)){ rect(60,240,1160,30,BG); text(&FONT_SML,60,262,b,150); }
  for(int i=0;i<n;i++)ord[i]=i;                                                  // biggest rise first; otherwise in the order found
  for(int i=1;i<n;i++)for(int j=i;j>0;j--){ const ScanHit*p=&c->scan[ord[j-1]],*q=&c->scan[ord[j]];
    if(hit_val(q,1)-hit_val(q,0)>hit_val(p,1)-hit_val(p,0)){ int t=ord[j]; ord[j]=ord[j-1]; ord[j-1]=t; } else break; }
  for(int i=0;i<15;i++){ int x=60+i%3*390,y=274+i/3*34;
    if(i<n){ const ScanHit*h=&c->scan[ord[i]]; snprintf(b,sizeof b,"22 %04X   %d   %+d",h->did,hit_val(h,1),hit_val(h,1)-hit_val(h,0)); }
    else strcpy(b,!i&&c->scan_pos?"NONE YET":"");
    if(sc_changed(3+i,b)){ rect(x,y,380,30,i<n?PANEL:BG); text(&FONT_SML,x+12,y+23,b,i<n?235:110); } }
  header(c); }

// ---------------------------------------------------------------- the steering wheel and the brake (DOOM)
// Steering: the value TESTS > WHEEL FINDER picked (XREQ[X_STEER]); degrees from its straight and half-left readings,
// + = left. Brake: five candidates from OBDb's sibling models. Which one is real is learned from the first presses: a switch
// counts once it has shown two values (the one it shows most is "off"), the pressure once it has risen 100 counts
// above its lowest. Any learned candidate that is on fires.
static const int BRAKES[5]={X_BRAKE_P,X_BRAKE_SW,X_BRAKE_LT,X_BOO,X_BPA};
typedef struct { int a, b, na, nb, lo, hi, n; } Learn;          // switch: its two values and how often each; pressure: lowest, highest
static Learn br_l[5];
static int fieldv(const uint8_t*b,int off,int w,int sgn){ int v=w==2?b[off]<<8|b[off+1]:b[off]; return sgn?(w==2?(int16_t)v:(int8_t)v):v; }
static int cw_have, cb_have, cb_on, cb_src=-1, cv_moving; static double cw_deg;
static int brake_val(int k,const Pid*d){ int x=BRAKES[k]; if(x==X_BRAKE_P)return d->n>=2?d->b[0]<<8|d->b[1]:-1; if(!d->n)return -1;
  return x==X_BOO||x==X_BPA?d->b[0]&0x02:d->b[0]; }                  // 22 1101 and A211: OBDb bit 6, counted from the top
static int brake_learn(int k,int v){ Learn*l=&br_l[k];               // returns 1 if this candidate is learned and on
  if(BRAKES[k]==X_BRAKE_P){ if(!l->n++){ l->lo=l->hi=v; } if(v<l->lo)l->lo=v; if(v>l->hi)l->hi=v;
    int span=l->hi-l->lo; return span>=100&&v-l->lo>=(span/4>60?span/4:60); }
  if(!l->n++){ l->a=v; l->na=0; l->nb=0; l->b=-1; }
  if(v==l->a)l->na++; else { if(l->b<0)l->b=v; if(v==l->b)l->nb++; }
  if(l->b<0)return 0; int off=l->na>=l->nb?l->a:l->b; return v!=off; }
static void controls_update(const Car*c){
  const Pid*s=&c->x[X_STEER]; cw_have=XREQ[X_STEER].did&&s->n>=st_off+st_w&&c->t-s->t<=1;
  if(cw_have)cw_deg=(fieldv(s->b,st_off,st_w,st_sgn)-st_centre)*180.0/(st_left-st_centre);
  cb_have=0; cb_on=0;
  for(int k=0;k<5;k++){ const Pid*d=&c->x[BRAKES[k]]; if(!d->n||c->t-d->t>1)continue; int v=brake_val(k,d); if(v<0)continue;
    cb_have=1; static double seen[5]; if(d->t!=seen[k]){ seen[k]=d->t; if(brake_learn(k,v)){ cb_on=1; cb_src=k; } }
    else { const Learn*l=&br_l[k]; if(BRAKES[k]==X_BRAKE_P){ int span=l->hi-l->lo; if(span>=100&&v-l->lo>=(span/4>60?span/4:60)){ cb_on=1; cb_src=k; } }
      else if(l->b>=0&&v!=(l->na>=l->nb?l->a:l->b)){ cb_on=1; cb_src=k; } } }
  const Pid*sp=&c->pid[0x0D]; cv_moving=sp->n&&c->t-sp->t<=3&&sp->b[0]>=3; }    // 3 km/h or more: not parked
static int brake_learned(void){ for(int k=0;k<5;k++){ const Learn*l=&br_l[k]; if(BRAKES[k]==X_BRAKE_P?l->hi-l->lo>=100:l->b>=0)return 1; } return 0; }

// ---------------------------------------------------------------- screen 9: DOOM
// Doom (tools/doom.c, run by the platform) in the middle at twice its size, 640x400; walking speed, health, wheel and
// brake either side. Controls (tools/doom.h): knob turns, press fires, Back uses (doors), tilt up/down sets the walking
// speed (BACK STOP WALK RUN), tilt left/right strafes, MEDIA next weapon, NAV map, Home leaves (the game pauses in its
// menu). From the car: the steering wheel turns and the brake fires, once their requests answer. Parked only: when
// the car moves the game pauses and the picture is covered.
#define DM_X 320
#define DM_Y 72
static uint8_t dm_ev[DOOM_EV_MAX], dm_pix[DOOM_W*DOOM_H], dm_pal[768], dm_lpal[768]; static uint8_t dm_ly[256],dm_lu[256],dm_lv[256];
static int dm_n, dm_status, dm_seq, dm_shown_seq, dm_was, dm_paused, dm_gear=1, dm_state, dm_health, dm_lut; static char dm_k[12][48];
static int dm_changed(int i,const char*s){ if(!strcmp(dm_k[i],s))return 0; snprintf(dm_k[i],sizeof dm_k[i],"%s",s); return 1; }
static void dm_push(int e){ if(dm_n<DOOM_EV_MAX)dm_ev[dm_n++]=(uint8_t)e; }
void screen_doom_out(const DoomOut*o,int status){ dm_status=status;
  if(!o)return; memcpy(dm_pix,o->pix,sizeof dm_pix); memcpy(dm_pal,o->pal,sizeof dm_pal); dm_gear=o->gear; dm_state=o->state; dm_health=o->health; dm_seq++; }
static void doom_enter(void){ header_static("DOOM"); for(int i=0;i<12;i++)strcpy(dm_k[i],"\1"); dm_shown_seq=-1; dm_lut=0;
  rect(DM_X-4,DM_Y-4,640+8,400+8,PANEL);
  text(&FONT_SML,40,118,"SPEED",150); text(&FONT_SML,190,118,"TILT",110); text(&FONT_SML,40,368,"HEALTH",150);
  text(&FONT_SML,990,118,"WHEEL",150); text(&FONT_SML,990,268,"BRAKE",150); }
static int doom_input(int code){
  if((dm_status==DOOM_EXITED||dm_status==DOOM_NO_WAD||dm_status==DOOM_NO_PROGRAM)&&code==IN_PRESS){ pending_action=ACT_DOOM_START; return 1; }
  switch(code){
  case IN_LEFT: dm_push(DK_KNOB_L); return 1;   case IN_RIGHT: dm_push(DK_KNOB_R); return 1;
  case IN_PRESS: dm_push(DK_PRESS); return 1;   case IN_RELEASE: dm_push(DK_RELEASE); return 1;
  case IN_BACK: dm_push(DK_BACK); return 1;
  case IN_TILT_LEFT: dm_push(DK_TILT_L); return 1; case IN_TILT_RIGHT: dm_push(DK_TILT_R); return 1;
  case IN_TILT_UP: dm_push(DK_TILT_U); return 1;   case IN_TILT_DOWN: dm_push(DK_TILT_D); return 1;
  case IN_NAV: dm_push(DK_NAV); return 1;          case IN_MEDIA: dm_push(DK_MEDIA); return 1; }
  return 0; }                                                                          // Home leaves
// the steering wheel fast; a learned brake fast and the other candidates about 5 a second; speed for the parked check
static int doom_wants(uint8_t*want,uint8_t*xw){ want[0x0D]=R_MED; xw[X_STEER]=R_FAST;
  for(int k=0;k<5;k++)xw[BRAKES[k]]=cb_src==k?R_FAST:R_MED; return 0; }
static void doom_blit(void){
  if(!dm_lut||memcmp(dm_pal,dm_lpal,768)){ for(int i=0;i<256;i++){ Col c=rgb(dm_pal[3*i],dm_pal[3*i+1],dm_pal[3*i+2]); dm_ly[i]=c.y; dm_lu[i]=c.u; dm_lv[i]=c.v; } memcpy(dm_lpal,dm_pal,768); dm_lut=1; }
  for(int y=0;y<DOOM_H;y++){ const uint8_t*s=dm_pix+y*DOOM_W; uint8_t*y0=Y+(DM_Y+2*y)*W+DM_X,*y1=y0+W,*u=U+(DM_Y/2+y)*(W/2)+DM_X/2,*v=V+(DM_Y/2+y)*(W/2)+DM_X/2;
    for(int x=0;x<DOOM_W;x++){ uint8_t l=dm_ly[s[x]]; y0[2*x]=y0[2*x+1]=y1[2*x]=y1[2*x+1]=l; u[x]=dm_lu[s[x]]; v[x]=dm_lv[s[x]]; } } }
static void dm_box(const char*a,const char*b,Col c){ rect(DM_X,DM_Y,640,400,BG); rrect(DM_X+20,DM_Y+130,600,140,12,c);
  text_c(&FONT_MED,DM_X+320,DM_Y+192,a,235); text_c(&FONT_SML,DM_X+320,DM_Y+238,b,200); }
static void doom_draw(const Car*c){ char b[48];
  const char*msg=cv_moving?"PARKED ONLY":dm_status==DOOM_NO_WAD?"NO DOOM1.WAD ON THE STICK":dm_status==DOOM_NO_PROGRAM?"NO DOOM PROGRAM ON THE STICK":
                 dm_status==DOOM_EXITED?"DOOM QUIT":dm_status!=DOOM_RUNNING||!dm_seq?"STARTING DOOM...":0;
  if(msg){ const char*sub=cv_moving?"THE GAME WAITS IN ITS MENU UNTIL THE CAR STOPS":dm_status==DOOM_NO_WAD?"PUT DOOM1.WAD ON THE STICK, THEN PRESS":
                 dm_status==DOOM_NO_PROGRAM?"MAKE THE STICK AGAIN (STICK/MAKE_STICK.SH)":dm_status==DOOM_EXITED?"PRESS TO START AGAIN":"LOADING THE WAD";
    if(dm_changed(0,msg)){ dm_box(msg,sub,cv_moving?RED:PANEL); dm_shown_seq=-1; } }
  else { dm_k[0][0]=1; if(dm_seq!=dm_shown_seq){ doom_blit(); dm_shown_seq=dm_seq; } }
  static const char*G[4]={"BACK","STOP","WALK","RUN"}; snprintf(b,sizeof b,"%d|%d",dm_gear,!!(dm_state&DS_LEVEL));      // top to bottom: RUN .. BACK
  if(dm_changed(1,b)){ rect(40,130,260,200,BG); for(int i=3;i>=0;i--){ int y=130+(3-i)*48, on=i==dm_gear&&(dm_state&DS_LEVEL);
      if(on)rrect(40,y,170,42,8,i==0?AMB:i==3?RED:i==2?GRN:OFF); text(&FONT_MED,54,y+35,G[i],on?(i==1?235:16):90); } }
  if(dm_state&DS_LEVEL)snprintf(b,sizeof b,"%d%%",dm_health); else strcpy(b,"--");
  if(dm_changed(2,b)){ rect(40,378,260,60,BG); text(&FONT_MED,40,426,b,dm_health<25&&(dm_state&DS_LEVEL)?235:200); }
  if(cw_have)snprintf(b,sizeof b,"%+.0f~",fabs(cw_deg)<2?0:5*round(cw_deg/5)); else strcpy(b,!XREQ[X_STEER].did?"NOT SET":(c->xdead>>X_STEER&1)?"NO ANSWER":"--");
  if(dm_changed(3,b)){ rect(990,130,280,60,BG); text(cw_have?&FONT_MED:&FONT_SML,990,cw_have?176:166,b,cw_have?200:110); }
  if(XREQ[X_STEER].did)snprintf(b,sizeof b,"%03X 22 %04X",XREQ[X_STEER].tx,XREQ[X_STEER].did); else strcpy(b,"TESTS > WHEEL FINDER");
  if(dm_changed(4,b)){ rect(990,184,280,34,BG); text(&FONT_SML,990,206,b,110); }
  int learned=brake_learned(), dead_b=1; for(int k=0;k<5;k++)if(!(c->xdead>>BRAKES[k]&1))dead_b=0;
  strcpy(b,cb_on?"FIRE":learned?"OFF":cb_have?"PRESS IT ONCE":dead_b?"NOT FOUND":"--");
  if(dm_changed(5,b)){ rect(990,280,280,60,BG); if(cb_on)rrect(990,284,150,52,8,RED);
    text(cb_on||learned?&FONT_MED:&FONT_SML,cb_on?1002:990,cb_on||learned?326:316,b,cb_on?235:cb_have?200:110); }
  snprintf(b,sizeof b,"%s",learned&&cb_src>=0?(const char*[]){"760 22 2B0D","726 22 DA05","760 22 2B00","7E0 22 1101","7E0 22 A211"}[cb_src]:"");
  if(dm_changed(6,b)){ rect(990,344,280,34,BG); text(&FONT_SML,990,366,b,110); }
  header(c); }

// ---------------------------------------------------------------- screen 10: wheel finder (in TESTS)
// Finds the steering wheel angle in three readings (the platform does the reading, ACT_PROBE0-2): wheel straight
// (every identifier in PROBE_RANGES, about half a minute), half a turn left, half a turn right. A value that moved one
// way for left and the other way for right, by similar amounts, is listed. Pick one and DOOM uses it: straight is
// the centre and the left reading is 180 degrees, so no scale needs to be known.
const ProbeRange PROBE_RANGES[PROBE_NR]={{0x760,0x2B00,0x2BFF},{0x760,0x3300,0x33FF},{0x760,0xEE00,0xEEFF},   // DSC (ABS): wheel speeds, yaw and
                                         {0x730,0x2B00,0x2BFF},{0x730,0x3300,0x33FF},{0x730,0xEE00,0xEEFF}};  // brake pressure live at 2Bxx; 730: power steering
typedef struct { int hit, off, w, sgn, s, l, r, sc; } WCand;          // sc: how far it moved, for the order
static WCand wf_c[8]; static int wf_n, wf_sel; static char wf_k[16][80], wf_msg[80];
static int wf_changed(int i,const char*s){ if(!strcmp(wf_k[i],s))return 0; snprintf(wf_k[i],sizeof wf_k[i],"%s",s); return 1; }
static void wf_match(const Car*c){ wf_n=0;
  for(int i=0;i<c->probe_n&&i<PROBE_MAX;i++){ const ProbeHit*h=&c->probe[i]; WCand best={-1,0,0,0,0,0,0,0};
    for(int w=2;w>=1;w--)for(int o=0;o+w<=h->n;o++)for(int g=1;g>=0;g--){
      int s=fieldv(h->b[0],o,w,g), l=fieldv(h->b[1],o,w,g), r=fieldv(h->b[2],o,w,g), dl=l-s, dr=r-s, al=abs(dl), ar=abs(dr), mn=al<ar?al:ar, mx=al>ar?al:ar;
      if((long)dl*dr>=0||mn<(w==2?20:3)||mx>3*mn)continue;          // opposite ways, by similar amounts
      if(w==2&&h->b[0][o+1]==h->b[1][o+1]&&h->b[0][o+1]==h->b[2][o+1])continue;   // low byte never moved: the top half of a field is the byte before
      int sc=w==2?mn:mn*8; if(sc>best.sc){ best=(WCand){i,o,w,g,s,l,r,sc}; } }
    if(best.hit<0)continue;
    int k; if(wf_n<8)k=wf_n++; else { if(best.sc<=wf_c[7].sc)continue; k=7; }
    wf_c[k]=best; while(k>0&&wf_c[k].sc>wf_c[k-1].sc){ WCand t=wf_c[k]; wf_c[k]=wf_c[k-1]; wf_c[k-1]=t; k--; } } }
static int wf_done, wf_busy, wf_pick;                                 // from the last Car; a pick waiting for the next frame
static void wf_enter(void){ header_static("WHEEL FINDER"); for(int i=0;i<16;i++)strcpy(wf_k[i],"\1"); wf_msg[0]=0; wf_sel=0;
  text(&FONT_SML,60,96,"FINDS THE STEERING WHEEL ANGLE FOR DOOM.  READ-ONLY.  ENGINE RUNNING.",200); }
static int wf_input(int code){
  if(code==IN_PRESS){ if(wf_busy)return 1;
    if(wf_done==3&&wf_sel>0){ wf_pick=wf_sel; return 1; }
    pending_action=wf_done==1?ACT_PROBE1:wf_done==2?ACT_PROBE2:ACT_PROBE0; wf_msg[0]=0; return 1; }
  if(wf_done==3&&(code==IN_LEFT||code==IN_TILT_UP)){ if(wf_sel>0)wf_sel--; return 1; }
  if(wf_done==3&&(code==IN_RIGHT||code==IN_TILT_DOWN)){ if(wf_sel<wf_n)wf_sel++; return 1; }
  return code==IN_RELEASE||code==IN_LEFT||code==IN_RIGHT; }
static void wf_draw(const Car*c){ char b[96];
  wf_busy=c->probe_busy; wf_done=c->probe_done;
  if(wf_done==3)wf_match(c); else wf_n=0;
  if(wf_sel>wf_n)wf_sel=wf_n;
  if(wf_pick){ const WCand*w=&wf_c[wf_pick-1]; const ProbeHit*h=&c->probe[w->hit]; wf_pick=0;
    XREQ[X_STEER].tx=h->tx; XREQ[X_STEER].did=h->did; st_off=w->off; st_w=w->w; st_sgn=w->sgn; st_centre=w->s; st_left=w->l; f_dirty=1;
    snprintf(wf_msg,sizeof wf_msg,"SAVED.  DOOM NOW USES %03X 22 %04X",h->tx,h->did); }
  const char*step=wf_busy?"READING...  HOLD THE WHEEL WHERE IT IS":wf_done==0?"WHEEL STRAIGHT.  PRESS TO READ (ABOUT HALF A MINUTE)":
    wf_done==1?"TURN HALF A TURN LEFT AND HOLD IT.  THEN PRESS":wf_done==2?"NOW HALF A TURN RIGHT AND HOLD IT.  THEN PRESS":
    wf_n?(wf_sel?"PRESS TO USE THE HIGHLIGHTED ONE":"TURN THE KNOB TO THE ONE THAT FOLLOWED THE WHEEL"):"NOTHING FOLLOWED THE WHEEL.  THE LOG HAS EVERY READING";
  snprintf(b,sizeof b,"%s|%d",step,wf_done==3&&!wf_sel);
  if(wf_changed(0,b)){ rect(60,130,1160,56,BG); rrect(60,130,1160,56,8,wf_done==3&&!wf_sel?VAC:wf_busy?OFF:PANEL); text(&FONT_SML,80,166,step,235);
    if(wf_done==3&&!wf_sel)text_r(&FONT_SML,1204,166,"PRESS: START AGAIN",235); }
  if(wf_busy)snprintf(b,sizeof b,"%d IDENTIFIERS READ,  %d ANSWERED",c->probe_pos,c->probe_n);
  else if(wf_msg[0])snprintf(b,sizeof b,"%s",wf_msg);
  else if(XREQ[X_STEER].did)snprintf(b,sizeof b,"IN USE NOW: %03X 22 %04X",XREQ[X_STEER].tx,XREQ[X_STEER].did);
  else snprintf(b,sizeof b,"%s",wf_done?"":"NOT FOUND YET.  3 READINGS: STRAIGHT, HALF LEFT, HALF RIGHT");
  if(wf_changed(1,b)){ rect(60,196,1160,34,BG); text(&FONT_SML,60,222,b,wf_msg[0]?235:170); }
  if(wf_changed(2,wf_n?"MODULE  IDENTIFIER  BYTE      STRAIGHT     LEFT     RIGHT":"")){ rect(60,236,1160,30,BG); if(wf_n)text(&FONT_SML,60,258,wf_k[2],150); }
  for(int i=0;i<8;i++){ int y=270+i*26;
    if(i<wf_n){ const WCand*w=&wf_c[i]; const ProbeHit*h=&c->probe[w->hit];
      snprintf(b,sizeof b,"%03X  %04X  %d%s%s   %d   %d   %d|%d",h->tx,h->did,w->off,w->w==1?" BYTE":"",w->sgn?" S":"",w->s,w->l,w->r,wf_sel==i+1); }
    else b[0]=0;
    if(wf_changed(3+i,b)){ rect(60,y,1160,24,i<wf_n&&wf_sel==i+1?VAC:BG); if(i<wf_n){ *strchr(b,'|')=0; text(&FONT_SML,72,y+20,b,235); } } }
  header(c); }

// ---------------------------------------------------------------- icons
static void icon_boost(int cx,int cy){ static const int h[5]={22,38,54,70,86}; Col c[5]; c[0]=c[1]=c[2]=GRN; c[3]=AMB; c[4]=RED;
  for(int i=0;i<5;i++)rect(cx-52+i*22,cy+43-h[i],16,h[i],c[i]); }
static void icon_data(int cx,int cy){ static const int vw[4]={30,44,22,38};          // a table: dim names left, values right
  for(int i=0;i<4;i++){ int y=cy-40+i*22; rect(cx-54,y,108,18,OFF); rect(cx-48,y+6,40,6,PANEL); rect(cx+48-vw[i],y+4,vw[i],10,i==1?GRN:WHT); } }
static void icon_codes(int cx,int cy){                                                  // the check-engine light: an amber engine
  rect(cx-20,cy-40,36,8,AMB); rect(cx-6,cy-32,8,8,AMB); rect(cx-34,cy-24,62,46,AMB); rect(cx-26,cy+22,46,8,AMB);
  rect(cx-48,cy-10,14,8,AMB); rect(cx-54,cy-20,8,30,AMB); rect(cx+28,cy-8,10,10,AMB); tri(cx+38,cy-22,cx+38,cy+20,cx+54,cy-1,AMB);
  rect(cx-22,cy-12,36,6,PANEL); rect(cx-22,cy+2,36,6,PANEL); }
static void icon_tests(int cx,int cy){ for(int i=0;i<3;i++){ int y=cy-36+i*28; rect(cx-48,y,20,20,i<2?GRN:OFF); rect(cx-18,y+6,66,8,i<2?WHT:OFF); } }
static void icon_carplay(int cx,int cy){ rrect(cx-42,cy-42,84,84,18,VAC); tri(cx-14,cy-22,cx-14,cy+22,cx+22,cy,WHT); }
static void icon_knob(int cx,int cy){ disc(cx,cy,44,OFF); disc(cx,cy,34,PANEL); disc(cx,cy-22,6,WHT);
  tri(cx-62,cy,cx-52,cy-9,cx-52,cy+9,WHT); tri(cx+62,cy,cx+52,cy-9,cx+52,cy+9,WHT); }
static void icon_scan(int cx,int cy){ rect(cx-6,cy-44,12,70,OFF); rect(cx-6,cy-10,12,36,AMB); rect(cx-22,cy-44,44,10,WHT);   // a dipstick with marks
  rect(cx-14,cy+2,28,3,WHT); rect(cx-14,cy+18,28,3,WHT); disc(cx+28,cy+28,14,VAC); disc(cx+28,cy+28,9,PANEL); tri(cx+36,cy+36,cx+42,cy+32,cx+52,cy+44,VAC); }
static void icon_airplay(int cx,int cy){ rrect(cx-50,cy-42,100,66,8,WHT); rect(cx-44,cy-36,88,54,PANEL); rect(cx-20,cy+18,40,8,PANEL);
  tri(cx,cy+2,cx-26,cy+40,cx+26,cy+40,VAC); }

static void icon_doom(int cx,int cy){ Col sk=rgb(200,190,170); disc(cx,cy-8,38,sk); rect(cx-24,cy+16,48,26,sk);   // a skull
  disc(cx-15,cy-6,11,PANEL); disc(cx+15,cy-6,11,PANEL); tri(cx,cy+4,cx-6,cy+16,cx+6,cy+16,PANEL);
  for(int i=0;i<4;i++)rect(cx-19+i*11,cy+30,4,12,PANEL); rect(cx-42,cy+44,84,6,RED); }
static void icon_wheel(int cx,int cy){ disc(cx,cy,44,WHT); disc(cx,cy,34,PANEL); disc(cx,cy,12,WHT);            // a steering wheel
  rect(cx-36,cy-4,72,8,WHT); rect(cx-4,cy,8,38,WHT); }
static void icon_fuel(int cx,int cy){ rrect(cx-46,cy-42,56,80,8,GRN); rect(cx-38,cy-32,40,24,PANEL); rect(cx-54,cy+36,72,8,GRN);   // a fuel pump
  rect(cx+10,cy-20,22,6,GRN); rect(cx+28,cy-20,6,46,GRN); rect(cx+28,cy+20,20,6,GRN); rect(cx+42,cy-36,6,62,GRN); rect(cx+36,cy-40,18,10,GRN); }
static void icon_car(int cx,int cy){ rect(cx-36,cy-30,10,22,WHT); rect(cx+26,cy-30,10,22,WHT); rect(cx-36,cy+14,10,22,WHT); rect(cx+26,cy+14,10,22,WHT);   // the car from above
  rrect(cx-28,cy-44,56,88,14,VAC); rect(cx-20,cy-22,40,14,PANEL); rect(cx-20,cy+18,40,10,PANEL); }

// ---------------------------------------------------------------- the shell
// A tile is an app (enter/input/draw), a folder of tiles (MENU) or a request to the platform (action).
enum { APP, MENU, ACTION };
typedef struct { const char*name; const char*label; const char*desc; int kind, parent, action;
                 void(*icon)(int,int); void(*enter)(void); int(*input)(int); void(*draw)(const Car*); int(*wants)(uint8_t*,uint8_t*); } App;
enum { A_HOME, A_BOOST, A_FUEL, A_CAR, A_DATA, A_DOOM, A_TESTS, A_CARPLAY, A_KNOB, A_MIRROR, A_SCAN, A_WHEEL, A_CODES };     // index into APPS[]
static const App APPS[]={
  //  name           tile label  description shown under the grid                                   kind    in folder  action
  { "home",        "HOME",     "",                                                                MENU,   -1,       0 },
  { "boost",       "BOOST",    "BOOST, COOLANT, OIL, TRANSMISSION AND INTAKE TEMPERATURES",       APP,    A_HOME,   0, icon_boost, boost_enter, boost_input, boost_draw, boost_wants },
  { "fuel",        "FUEL",     "INSTANT AND AVERAGE MPG, TRIP AND TANK TOTALS, RANGE",            APP,    A_HOME,   0, icon_fuel, fuel_enter, fuel_input, fuel_draw, 0 },
  { "car",         "CAR",      "TIRES, OIL, BATTERY, FUEL, ODOMETER AND TROUBLE CODES",           APP,    A_HOME,   0, icon_car, car_enter, car_input, car_draw, car_wants },
  { "engine data", "DATA",     "EVERY VALUE THE ENGINE COMPUTER OFFERS, IN US UNITS",             APP,    A_HOME,   0, icon_data, data_enter, data_input, data_draw, data_wants },
  { "doom",        "DOOM",     "TURN WITH THE KNOB OR THE WHEEL, FIRE WITH A PRESS OR THE BRAKE.  PARKED ONLY",  APP,  A_HOME,  0, icon_doom, doom_enter, doom_input, doom_draw, doom_wants },
  { "tests",       "TESTS",    "COMMANDER AND SCREEN MIRRORING EXPERIMENTS",                      MENU,   A_HOME,   0, icon_tests },
  { "carplay",     "CARPLAY",  "BACK TO THE PHONE.  HOLD CALL DECLINE TO RETURN HERE",            ACTION, A_HOME,   ACT_CARPLAY, icon_carplay },
  { "commander",   "KNOB",     "SHOWS WHAT THE COMMANDER KNOB AND KEYS SEND",                     APP,    A_TESTS,  0, icon_knob, test_enter, test_input, test_draw },
  { "mirror test", "AIRPLAY",  "SCREEN MIRRORING EXPERIMENT.  PARKED ONLY",                       APP,    A_TESTS,  0, icon_airplay, mt_enter, mt_input, mt_draw },
  { "oil scan",    "OIL SCAN", "FIND THE OIL LEVEL: READ EVERY ENGINE COMPUTER VALUE.  PARKED ONLY",  APP,    A_TESTS,  0, icon_scan, scan_enter, scan_input, scan_draw, scan_wants },
  { "wheel finder","WHEEL",    "FIND THE STEERING WHEEL ANGLE FOR DOOM: STRAIGHT, HALF LEFT, HALF RIGHT.  PARKED",  APP,  A_TESTS,  0, icon_wheel, wf_enter, wf_input, wf_draw },
  { "trouble codes","CODES",   "CHECK ENGINE LIGHT: READ AND CLEAR TROUBLE CODES",                APP,    A_CAR,    0, icon_codes, codes_enter, codes_input, codes_draw, codes_wants },   // opened from CAR
};
#define NAPPS ((int)(sizeof APPS/sizeof*APPS))
static int cur=A_BOOST, entered, ret=A_BOOST;  // ret: the app Home returns to from HOME
static int msel[NAPPS];                                        // selected tile in each menu, as an index into APPS[]

// the grid: up to 4 x 2 tiles a page (one row of taller tiles when a menu has 4 or fewer), description of the
// selected tile underneath
#define COLS 4
#define ROWS 2
#define TW 267
static int th, ty0;                                            // tile height and first row, set per menu by layout()
#define TX(i) (60+((i)%COLS)*(TW+30))
#define TY(i) (ty0+((i)/COLS%ROWS)*(th+20))
static void layout(int n){ if(n<=COLS){ th=240; ty0=135; } else { th=160; ty0=88; } }
static int kids(int m,int*out){ int n=0; for(int i=0;i<NAPPS;i++)if(APPS[i].parent==m)out[n++]=i; return n; }
static int slot(int m,int a){ int k[NAPPS],n=kids(m,k); for(int i=0;i<n;i++)if(k[i]==a)return i; return 0; }
static int drawn_sel, drawn_page;                              // what the grid on screen shows; -1: redraw all
static void tile(int a,int i,int sel){ int x=TX(i),y=TY(i); const App*p=&APPS[a];
  rect(x-6,y-6,TW+12,th+12,BG); if(sel)rrect(x-6,y-6,TW+12,th+12,14,VAC); rrect(x,y,TW,th,10,PANEL);
  if(p->icon)p->icon(x+TW/2,y+(th-36)/2);
  const Font*f=text_w(&FONT_MED,p->label)<=TW-20?&FONT_MED:&FONT_SML; text_c(f,x+TW/2,y+th-14-(th-160)/4,p->label,sel?235:170); }
static void menu_enter(void){ header_static(APPS[cur].label); drawn_sel=-1; }
static void menu_draw(const Car*c){ int k[NAPPS],n=kids(cur,k), s=slot(cur,msel[cur]), page=s/(COLS*ROWS); layout(n);
  if(drawn_sel<0||page!=drawn_page){ rect(0,70,W,H-70,BG); for(int i=page*COLS*ROWS;i<n&&i<(page+1)*COLS*ROWS;i++)tile(k[i],i,i==s); }
  else if(s!=drawn_sel){ tile(k[drawn_sel],drawn_sel,0); tile(k[s],s,1); }
  if(s!=drawn_sel||page!=drawn_page){ rect(0,446,W,34,BG); if(n)text(&FONT_SML,60,470,APPS[k[s]].desc,150);
    if(n>COLS*ROWS){ char b[16]; snprintf(b,sizeof b,"PAGE %d/%d",page+1,(n+COLS*ROWS-1)/(COLS*ROWS)); text_r(&FONT_SML,1220,470,b,150); } }
  drawn_sel=s; drawn_page=page; header(c); }

static void go(int a){ cur=a; entered=0; mt_state=0; cd_armed=0; fu_armed=0; if(APPS[a].kind==APP)ret=a; }
static void open_codes(void){ eat_release=1; go(A_CODES); }   // the release of the press that opened it is not for CODES
static void go_up(void){ int p=APPS[cur].parent; if(p<0){ if(ret!=cur)go(ret); return; } msel[p]=cur; go(p); }
static void open_tile(int a){ if(APPS[a].kind==ACTION){ pending_action=APPS[a].action; return; } if(APPS[a].kind==MENU&&!msel[a]){ int k[NAPPS]; if(kids(a,k))msel[a]=k[0]; } go(a); }
static int menu_input(int code){ int k[NAPPS],n=kids(cur,k), s=slot(cur,msel[cur]), t=s;
  if(code==IN_LEFT||code==IN_TILT_LEFT)t=s-1; else if(code==IN_RIGHT||code==IN_TILT_RIGHT)t=s+1;
  else if(code==IN_TILT_UP)t=s-COLS; else if(code==IN_TILT_DOWN)t=s+COLS;
  else if(code==IN_PRESS){ if(n){ eat_release=1; open_tile(k[s]); } return 1; }
  else return 0;
  if(t<0)t=code==IN_TILT_UP?s:0; if(t>=n)t=code==IN_TILT_DOWN?s:n-1; if(n)msel[cur]=k[t]; return 1; }

void screen_init(uint8_t*y,uint8_t*u,uint8_t*v){ Y=y;U=u;V=v; colors(); entered=0; }
// DOOM: what goes to the game this frame. Leaving DOOM (or the car moving, or CarPlay taking the screen) sends one
// DK_PAUSE, which opens doom's menu and so pauses it.
int screen_doom_in(DoomIn*in,int shown){ int on=shown&&cur==A_DOOM;
  memset(in,0,sizeof*in); in->magic=DOOM_IN_MAGIC;
  if(!on||cv_moving){ dm_n=0; if(dm_was&&!dm_paused){ in->n=1; in->ev[0]=DK_PAUSE; dm_paused=1; dm_was=on; return dm_status==DOOM_RUNNING; } dm_was=on; return on; }
  dm_was=1; dm_paused=0;
  in->n=(uint8_t)dm_n; memcpy(in->ev,dm_ev,dm_n); dm_n=0;
  if(cw_have){ double d=fabs(cw_deg)<4?0:cw_deg; in->turn=(int16_t)fmax(-1600,fmin(1600,d/90*1100)); in->flags|=DF_STEER; }   // + = left; 90 deg left is a brisk turn
  if(cb_on)in->flags|=DF_BRAKE;
  return 1; }
const char*screen_name(void){ return APPS[cur].name; }
int screen_select(const char*name){ for(int i=0;i<NAPPS;i++)if(!strcmp(APPS[i].name,name)&&APPS[i].kind!=ACTION){ go(i); return 1; } return 0; }
void screen_input(int code){
  if(code==IN_RELEASE&&eat_release){ eat_release=0; return; }       // the release of the press that opened this screen
  if(code==IN_PRESS)eat_release=0;
  if(APPS[cur].kind==MENU?menu_input(code):APPS[cur].input(code))return;
  if(code==IN_BACK)go_up();
  else if(code==IN_HOME){ if(cur==A_HOME){ if(ret!=cur)go(ret); } else { msel[A_HOME]=cur; for(int a=cur;a>=0&&APPS[a].parent>=0;a=APPS[a].parent)msel[A_HOME]=a; go(A_HOME); } }
}
int screen_wants(uint8_t want[256],uint8_t xwant[X_COUNT],int shown){ const App*a=&APPS[cur]; int r=0; memset(want,0,256); memset(xwant,0,X_COUNT);
  if(shown&&a->kind==APP&&a->wants)r=a->wants(want,xwant);
  fuel_wants(want);                                                                      // the fuel totals, always
  if(sup_cn)for(int p=0;p<256;p++)if(want[p]&&!offered(p))want[p]=R_OFF;                  // an unanswered request costs a timeout
  for(int i=0;i<X_COUNT;i++)if(!XREQ[i].did)xwant[i]=R_OFF;
  return r; }
void screen_update(const Car*c){ T=c->t; controls_update(c);
  sup_cn=c->sup_n<0?0:c->sup_n>7?7:c->sup_n; memcpy(sup_c,c->sup,sizeof sup_c);
  dtc_busy=c->dtc_state==DTC_BUSY; if(c->dtc_state==DTC_DONE&&c->dtc_seq!=dtc_seen){ dtc_seen=c->dtc_seq; dtc_t=c->t; }
  fuel_update(c); }
void screen_draw(const Car*car){ const App*a=&APPS[cur];                 // screen_update has run with this Car
  if(!entered){ if(a->kind==MENU)menu_enter(); else a->enter(); entered=1; }
  if(a->kind==MENU)menu_draw(car); else a->draw(car); }
