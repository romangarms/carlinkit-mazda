// The screens shown on the Mazda's display, and the little shell that switches between them.
// Plain C, no I/O: runs unchanged on the dongle and in the simulator.
//
// The shell: the car starts on BOOST. The Home key opens HOME, a grid of app tiles (turn the knob or tilt to
// pick, press to open). A tile can be an app, a folder of more tiles (TESTS), or an action for the platform
// (CARPLAY). Back leaves an app for the grid it was opened from; Home or Back on HOME returns to the last app.
//
// To add an app, write its enter / input / draw functions and an icon, then add a line to APPS[] at the bottom:
//   enter()        draw everything that never changes (called when the app becomes current)
//   input(code)    a commander input, Home, NAV or MEDIA; return 1 if used. Unused Back goes up a level and
//                  unused Home opens HOME.
//   draw(car)      redraw only what changes; x264 spends least on frames where little moved.
//   icon(cx,cy)    draw the tile picture centred on cx,cy, within about 110x90 pixels.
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

// ---------------------------------------------------------------- icons
static void icon_boost(int cx,int cy){ static const int h[5]={22,38,54,70,86}; Col c[5]; c[0]=c[1]=c[2]=GRN; c[3]=AMB; c[4]=RED;
  for(int i=0;i<5;i++)rect(cx-52+i*22,cy+43-h[i],16,h[i],c[i]); }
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
                 void(*icon)(int,int); void(*enter)(void); int(*input)(int); void(*draw)(const Car*); } App;
enum { A_HOME, A_BOOST, A_TESTS, A_CARPLAY, A_KNOB, A_MIRROR };                      // index into APPS[]
static const App APPS[]={
  //  name           tile label  description shown under the grid                                   kind    in folder  action
  { "home",        "HOME",     "",                                                                MENU,   -1,       0 },
  { "boost",       "BOOST",    "BOOST, COOLANT, OIL, TRANSMISSION AND INTAKE TEMPERATURES",       APP,    A_HOME,   0, icon_boost, boost_enter, boost_input, boost_draw },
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

static void go(int a){ cur=a; entered=0; mt_state=0; if(APPS[a].kind==APP)ret=a; }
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
void screen_draw(const Car*car){ const App*a=&APPS[cur];
  if(!entered){ if(a->kind==MENU)menu_enter(); else a->enter(); entered=1; }
  if(a->kind==MENU)menu_draw(car); else a->draw(car); }
