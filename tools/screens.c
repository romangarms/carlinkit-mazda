// The screens shown on the Mazda's display, and the little shell that switches between them.
// Plain C, no I/O: runs unchanged on the dongle and in the simulator.
//
// The shell: the car starts on BOOST. The Home key opens HOME, a grid of app tiles (turn the knob or tilt to
// pick, press to open): BOOST, DATA (every value the engine computer offers), CODES (read and clear trouble
// codes), the TESTS folder and CARPLAY. A tile can be an app, a folder of more tiles (TESTS), or an action for
// the platform (CARPLAY). Back leaves an app for the grid it was opened from; Home or Back on HOME returns to
// the last app.
//
// To add an app, write its enter / input / draw functions and an icon, then add a line to APPS[] at the bottom:
//   enter()        draw everything that never changes (called when the app becomes current)
//   input(code)    a commander input, Home, NAV or MEDIA; return 1 if used. Unused Back goes up a level and
//                  unused Home opens HOME.
//   draw(car)      redraw only what changes; x264 spends least on frames where little moved.
//   icon(cx,cy)    draw the tile picture centred on cx,cy, within about 110x90 pixels.
//   wants(want)    optional: which mode 01 values to read while the app shows (want[pid] = R_SLOW..R_FAST)
//                  and which whole sets (return W_BOOST..). Every request costs bus time, so ask for what is drawn.
#include <stdio.h>
#include <string.h>
#include <math.h>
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
static int boost_wants(uint8_t*want){ (void)want; return W_BOOST; }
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
static int data_wants(uint8_t*want){ for(int i=dpage*DPER;i<dn&&i<(dpage+1)*DPER;i++)want[dl[i]]=R_MED; return 0; }

// ---------------------------------------------------------------- screen 5: trouble codes
// Reads stored, pending and permanent codes from the engine and transmission on entry (the platform does the
// talking: ACT_READ_DTC). Clearing is deliberate: pick CLEAR CODES, press to arm, press again. Back or a turn disarms.
static int cd_sel, cd_armed, cd_clearing, cd_from, cd_seen, cd_busy;   // cd_from: dtc_seq when the clear was asked for
static int cd_dl, cd_dk1, cd_dk2, cd_db;                               // what is drawn: light, codes, buttons (-9: nothing yet)
static void codes_enter(void){ header_static("TROUBLE CODES"); pending_action=ACT_READ_DTC; cd_sel=cd_armed=cd_clearing=0; cd_dl=cd_dk1=cd_dk2=cd_db=-9;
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
static int codes_wants(uint8_t*want){ want[0x01]=R_SLOW; return 0; }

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
static void icon_airplay(int cx,int cy){ rrect(cx-50,cy-42,100,66,8,WHT); rect(cx-44,cy-36,88,54,PANEL); rect(cx-20,cy+18,40,8,PANEL);
  tri(cx,cy+2,cx-26,cy+40,cx+26,cy+40,VAC); }

// ---------------------------------------------------------------- the shell
// A tile is an app (enter/input/draw), a folder of tiles (MENU) or a request to the platform (action).
enum { APP, MENU, ACTION };
typedef struct { const char*name; const char*label; const char*desc; int kind, parent, action;
                 void(*icon)(int,int); void(*enter)(void); int(*input)(int); void(*draw)(const Car*); int(*wants)(uint8_t*); } App;
enum { A_HOME, A_BOOST, A_DATA, A_CODES, A_TESTS, A_CARPLAY, A_KNOB, A_MIRROR };     // index into APPS[]
static const App APPS[]={
  //  name           tile label  description shown under the grid                                   kind    in folder  action
  { "home",        "HOME",     "",                                                                MENU,   -1,       0 },
  { "boost",       "BOOST",    "BOOST, COOLANT, OIL, TRANSMISSION AND INTAKE TEMPERATURES",       APP,    A_HOME,   0, icon_boost, boost_enter, boost_input, boost_draw, boost_wants },
  { "engine data", "DATA",     "EVERY VALUE THE ENGINE COMPUTER OFFERS, IN US UNITS",             APP,    A_HOME,   0, icon_data, data_enter, data_input, data_draw, data_wants },
  { "trouble codes","CODES",   "CHECK ENGINE LIGHT: READ AND CLEAR TROUBLE CODES",                APP,    A_HOME,   0, icon_codes, codes_enter, codes_input, codes_draw, codes_wants },
  { "tests",       "TESTS",    "COMMANDER AND SCREEN MIRRORING EXPERIMENTS",                      MENU,   A_HOME,   0, icon_tests },
  { "carplay",     "CARPLAY",  "BACK TO THE PHONE.  HOLD CALL DECLINE TO RETURN HERE",            ACTION, A_HOME,   ACT_CARPLAY, icon_carplay },
  { "commander",   "KNOB",     "SHOWS WHAT THE COMMANDER KNOB AND KEYS SEND",                     APP,    A_TESTS,  0, icon_knob, test_enter, test_input, test_draw },
  { "mirror test", "AIRPLAY",  "SCREEN MIRRORING EXPERIMENT.  PARKED ONLY",                       APP,    A_TESTS,  0, icon_airplay, mt_enter, mt_input, mt_draw },
};
#define NAPPS ((int)(sizeof APPS/sizeof*APPS))
static int cur=A_BOOST, entered, ret=A_BOOST, eat_release;  // ret: the app Home returns to from HOME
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

static void go(int a){ cur=a; entered=0; mt_state=0; cd_armed=0; if(APPS[a].kind==APP)ret=a; }
static void go_up(void){ int p=APPS[cur].parent; if(p<0){ if(ret!=cur)go(ret); return; } msel[p]=cur; go(p); }
static void open_tile(int a){ if(APPS[a].kind==ACTION){ pending_action=APPS[a].action; return; } if(APPS[a].kind==MENU&&!msel[a]){ int k[NAPPS]; if(kids(a,k))msel[a]=k[0]; } go(a); }
static int menu_input(int code){ int k[NAPPS],n=kids(cur,k), s=slot(cur,msel[cur]), t=s;
  if(code==IN_LEFT||code==IN_TILT_LEFT)t=s-1; else if(code==IN_RIGHT||code==IN_TILT_RIGHT)t=s+1;
  else if(code==IN_TILT_UP)t=s-COLS; else if(code==IN_TILT_DOWN)t=s+COLS;
  else if(code==IN_PRESS){ if(n){ eat_release=1; open_tile(k[s]); } return 1; }
  else return 0;
  if(t<0)t=code==IN_TILT_UP?s:0; if(t>=n)t=code==IN_TILT_DOWN?s:n-1; if(n)msel[cur]=k[t]; return 1; }

void screen_init(uint8_t*y,uint8_t*u,uint8_t*v){ Y=y;U=u;V=v; colors(); entered=0; }
const char*screen_name(void){ return APPS[cur].name; }
int screen_select(const char*name){ for(int i=0;i<NAPPS;i++)if(!strcmp(APPS[i].name,name)&&APPS[i].kind!=ACTION){ go(i); return 1; } return 0; }
void screen_input(int code){
  if(code==IN_RELEASE&&eat_release){ eat_release=0; return; }       // the release of the press that opened this screen
  if(code==IN_PRESS)eat_release=0;
  if(APPS[cur].kind==MENU?menu_input(code):APPS[cur].input(code))return;
  if(code==IN_BACK)go_up();
  else if(code==IN_HOME){ if(cur==A_HOME){ if(ret!=cur)go(ret); } else { msel[A_HOME]=cur; for(int a=cur;a>=0&&APPS[a].parent>=0;a=APPS[a].parent)msel[A_HOME]=a; go(A_HOME); } }
}
int screen_wants(uint8_t want[256],int shown){ const App*a=&APPS[cur]; memset(want,0,256);
  if(!shown||a->kind!=APP||!a->wants)return 0;
  int r=a->wants(want); for(int p=0;p<256;p++)if(want[p]&&!offered(p))want[p]=R_OFF;     // an unanswered request costs a timeout
  return r; }
void screen_draw(const Car*car){ const App*a=&APPS[cur];
  sup_cn=car->sup_n<0?0:car->sup_n>7?7:car->sup_n; memcpy(sup_c,car->sup,sizeof sup_c);
  if(!entered){ if(a->kind==MENU)menu_enter(); else a->enter(); entered=1; }
  if(a->kind==MENU)menu_draw(car); else a->draw(car); }
