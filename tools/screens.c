// The screens shown on the Mazda's display, and the little shell that switches between them.
// Plain C, no I/O: runs unchanged on the dongle and in the simulator.
//
// The shell: the car starts on BOOST. The Home key opens HOME, a grid of app tiles (turn the knob or tilt up/down to
// pick, press to open): BOOST, FUEL (mpg and trip totals), CAR (tires, oil, battery, ...; press opens CODES, read
// and clear trouble codes), DOOM, MIRROR, RADAR (the DS1 radar detector), the TESTS folder (KNOB, a button test; DATA,
// every value the engine computer offers; SCAN, which modules answer; only in developer mode), CARPLAY and SETTINGS (the switches in settings.txt on the stick). A tile can be an app, a folder of more tiles (TESTS), or an action for the platform
// (CARPLAY). EJECT makes the stick safe to pull. An app can also sit
// under another app (CODES under CAR). Back leaves an app for where it was opened from; Home opens HOME. HOME is the
// top: there Home and Back only go back to its first page, never into an app.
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
#include "font_ui.h"
#define W SW
#define H SH

// ---------------------------------------------------------------- drawing primitives
typedef struct { uint8_t y,u,v; } Col;
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
static Col rgb(int r,int g,int b){ Col c; c.y=(uint8_t)(16+0.257*r+0.504*g+0.098*b); c.u=(uint8_t)(128-0.148*r-0.291*g+0.439*b); c.v=(uint8_t)(128+0.439*r-0.368*g-0.071*b); return c; }
static uint8_t *Y,*U,*V;
// Every 16x16 block drawn into since the platform last looked (screen_dirty): the encoder skips the others unseen.
// Everything that writes pixels marks what it touched: rect, text, text_kc, doom_blit, px_mix (the menus' lines). Nothing else may write.
static uint8_t dirty[(W/16)*(H/16)];
static void dirt(int x,int y,int w,int h){ if(x<0){w+=x;x=0;} if(y<0){h+=y;y=0;} if(x+w>W)w=W-x; if(y+h>H)h=H-y; if(w<=0||h<=0)return;
  for(int my=y/16;my<=(y+h-1)/16;my++)memset(dirty+my*(W/16)+x/16,1,(x+w-1)/16-x/16+1); }
const uint8_t*screen_dirty(void){ return dirty; }
void screen_dirty_clear(void){ memset(dirty,0,sizeof dirty); }
// Text touches only luma, so a string that gets shorter would leave the end of the old one behind wherever the screen
// clears just the new width. So every text call remembers the box it inked, keyed by font, anchor and baseline (a
// "slot"); when the same slot is drawn again, what the old box had outside the new one is put back from BGY, the luma
// as rect() and doom_blit() last left it (text never goes into BGY). A rect that covers a slot's box ends the slot.
static uint8_t BGY[W*H];
typedef struct { const void*f; short ax,y,kind,used; short x0,y0,x1,y1; unsigned age; } TSlot;   // box: x0..x1, y0..y1, exclusive ends
#define TS_N 192
static TSlot ts[TS_N]; static unsigned ts_age;
static void ts_cover(int x,int y,int w,int h){
  for(int i=0;i<TS_N;i++){ TSlot*t=&ts[i]; if(t->used&&t->x0>=x&&t->y0>=y&&t->x1<=x+w&&t->y1<=y+h)t->used=0; } }
static void ts_restore(int x0,int y0,int x1,int y1){   // one strip back to the background
  if(x0<0)x0=0; if(y0<0)y0=0; if(x1>W)x1=W; if(y1>H)y1=H; if(x1<=x0||y1<=y0)return;
  dirt(x0,y0,x1-x0,y1-y0); for(int j=y0;j<y1;j++)memcpy(Y+j*W+x0,BGY+j*W+x0,x1-x0); }
// kind: 0 left (x), 1 right (xr), 2 centred (xc), 3 shrunk and centred; box: what the new string will ink (empty: x1<=x0)
static void ts_text(const void*f,int kind,int ax,int y,int x0,int y0,int x1,int y1){
  TSlot*t=0,*old=&ts[0];
  for(int i=0;i<TS_N;i++){ TSlot*s=&ts[i]; if(s->used&&s->f==f&&s->kind==kind&&s->ax==ax&&s->y==y){ t=s; break; }
    if(!s->used)old=s; else if(old->used&&s->age<old->age)old=s; }
  if(t&&t->x1>t->x0){ int a=t->x0,b=t->y0,c=t->x1,d=t->y1;          // the old box minus the new: up to four strips
    if(x1<=x0||y1<=y0)ts_restore(a,b,c,d);
    else { ts_restore(a,b,c,y0<d?y0:d); ts_restore(a,y1>b?y1:b,c,d);
      int mb=b>y0?b:y0, md=d<y1?d:y1; if(md>mb){ ts_restore(a,mb,x0<c?x0:c,md); ts_restore(x1>a?x1:a,mb,c,md); } } }
  if(!t){ t=old; t->f=f; t->kind=(short)kind; t->ax=(short)ax; t->y=(short)y; t->used=1; }
  t->x0=(short)x0; t->y0=(short)y0; t->x1=(short)x1; t->y1=(short)y1; t->age=++ts_age; }
// Mazda writes sentence case; the data screens' labels are written in capitals. mz() turns a string drawn in FONT_MED
// or FONT_SML into sentence case as it is measured and drawn, so every layout keeps its place: a sentence's first word
// capitalised (at the start, after ". " and after two spaces), the rest lower case. Kept as written: words with
// digits (P0301, IAT2), the acronyms in MZ_KEEP, single letters (bands K and X, gears, V, F after a degree sign;
// A after a number, amps; else A is the article) and words already in mixed case. Units are lower case even first (psi, mph); MZ_MAP spells a few names.
static const char*const MZ_KEEP[]={"OBD","TCM","AWD","GPS","SSH","TSR","MRCD","ABS","DTC","ECU","PCM","BCM","USB","ID","OK","VIN","EGR",
  "MAF","TPMS","UDS","LED","SRS","EPS","TCC","DSC","ECM","SOC","CMU","HUD","IAT","DPF","EGT","ATF","AFR","TPS","CEL","LTFT","STFT","MIL"};
static const char*const MZ_UNIT[]={"PSI","MPH","MPG","RPM","HP","LB","FT","GAL","MI","KM","NM","MIN","SEC","MS","DB","G","S","H"};
static const char*const MZ_MAP[][2]={{"CARPLAY","CarPlay"},{"AIRPLAY","AirPlay"},{"KA","Ka"},{"MAZDA","Mazda"},{"WI","Wi"},{"FI","Fi"},
  {"GHZ","GHz"},{"KPA","kPa"},{"RADENSO","Radenso"},{"TACTRIX","Tactrix"},{"DOOM","Doom"},{"IPHONE","iPhone"},{"KMH","km/h"}};
static int mz_al(char c){ return (c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9'); }
static int mz_in(const char*w,int n,const char*const*l,int ln){ for(int i=0;i<ln;i++)if((int)strlen(l[i])==n&&!strncmp(l[i],w,n))return 1; return 0; }
static const char*mz(const Font*f,const char*s){
  if(f!=&FONT_MED&&f!=&FONT_SML)return s;
  static char buf[4][256]; static int bi; char*o=buf[bi=(bi+1)&3]; int n=0, start=1;
  while(*s&&n<250){
    if(!mz_al(*s)){ char c=*s++; o[n++]=c; if(((c=='.'||c=='!'||c=='?')&&*s==' ')||(c==' '&&*s==' '))start=1; continue; }
    const char*e=s; while(mz_al(*e)||(*e=='\''&&mz_al(e[1])))e++;
    int len=(int)(e-s), ap=len, low=0, dig=0; for(int i=0;i<len;i++)if(s[i]=='\''){ ap=i; break; }
    for(int i=0;i<ap;i++){ if(s[i]>='a'&&s[i]<='z')low=1; if(s[i]>='0'&&s[i]<='9')dig=1; }
    if(n+len+8>255)break;
    const char*m=0; for(unsigned i=0;i<sizeof MZ_MAP/sizeof*MZ_MAP;i++)if((int)strlen(MZ_MAP[i][0])==ap&&!strncmp(MZ_MAP[i][0],s,ap))m=MZ_MAP[i][1];
    int art=ap==1&&*s=='A'&&!start&&n>1&&!(o[n-1]==' '&&o[n-2]>='0'&&o[n-2]<='9');   // "A FILL-UP", not "4.2 A"
    if(art){ o[n++]='a'; }
    else if(low||dig||ap==1&&!mz_in(s,ap,MZ_UNIT,sizeof MZ_UNIT/sizeof*MZ_UNIT)||mz_in(s,ap,MZ_KEEP,sizeof MZ_KEEP/sizeof*MZ_KEEP)){ memcpy(o+n,s,ap); n+=ap; }
    else if(m){ int k=(int)strlen(m); memcpy(o+n,m,k); n+=k; }
    else { int unit=mz_in(s,ap,MZ_UNIT,sizeof MZ_UNIT/sizeof*MZ_UNIT);
      for(int i=0;i<ap;i++){ char c=s[i]; if(c>='A'&&c<='Z'&&(i||!start||unit))c=(char)(c+32); o[n++]=c; } }
    for(int i=ap;i<len;i++){ char c=s[i]; if(!low&&c>='A'&&c<='Z')c=(char)(c+32); o[n++]=c; }      // 'S after an apostrophe
    s=e; start=0; }
  o[n]=0; return o; }
static void text_box(const Font*f,int x,int y,const char*s,int*b){   // the box text() will ink: x0,y0,x1,y1
  s=mz(f,s); b[0]=b[1]=1<<20; b[2]=b[3]=-(1<<20);
  for(;*s;s++){ const Glyph*g=&f->g[*s&127]; if(g->w&&g->h){ int gx=x+g->xo, gy=y+g->yo;
      if(gx<b[0])b[0]=gx; if(gy<b[1])b[1]=gy; if(gx+g->w>b[2])b[2]=gx+g->w; if(gy+g->h>b[3])b[3]=gy+g->h; }
    x+=g->adv; }
  if(b[2]<=b[0]){ b[0]=b[2]=x; b[1]=b[3]=y; } }
static void rect(int x,int y,int w,int h,Col c){
  if(x<0){w+=x;x=0;} if(y<0){h+=y;y=0;} if(x+w>W)w=W-x; if(y+h>H)h=H-y; if(w<=0||h<=0)return;
  dirt(x,y,w,h); ts_cover(x,y,w,h);
  for(int j=y;j<y+h;j++){ memset(Y+j*W+x,c.y,w); memset(BGY+j*W+x,c.y,w); }
  for(int j=y/2;j<(y+h+1)/2;j++){ memset(U+j*(W/2)+x/2,c.u,(w+1)/2); memset(V+j*(W/2)+x/2,c.v,(w+1)/2); }
}
static int text_w(const Font*f,const char*s){ int w=0; s=mz(f,s); for(;*s;s++)w+=f->g[*s&127].adv; return w; }
// draw text with its baseline at y; only the luma plane is touched, so text is white/grey. '~' draws a degree sign.
static int text_at(const Font*f,int x,int y,const char*s,int luma){   // no slot: the callers below keep it
  s=mz(f,s); for(;*s;s++){ const Glyph*g=&f->g[*s&127]; const unsigned char*a=f->a+g->off; dirt(x+g->xo,y+g->yo,g->w,g->h);
    for(int j=0;j<g->h;j++){ int py=y+g->yo+j; if(py<0||py>=H)continue;
      for(int i=0;i<g->w;i++){ int px=x+g->xo+i; if(px<0||px>=W)continue; int al=a[j*g->w+i]; if(!al)continue; uint8_t*p=Y+py*W+px; *p=(uint8_t)(*p+((luma-*p)*al)/255); } }
    x+=g->adv; }
  return x;
}
static int text_k(const Font*f,int kind,int ax,int x,int y,const char*s,int luma){ int b[4]; text_box(f,x,y,s,b);
  ts_text(f,kind,ax,y,b[0],b[1],b[2],b[3]); return text_at(f,x,y,s,luma); }
static int text(const Font*f,int x,int y,const char*s,int luma){ return text_k(f,0,x,x,y,s,luma); }
static void text_r(const Font*f,int xr,int y,const char*s,int luma){ text_k(f,1,xr,xr-text_w(f,s),y,s,luma); }
static void text_c(const Font*f,int xc,int y,const char*s,int luma){ text_k(f,2,xc,xc-text_w(f,s)/2,y,s,luma); }
// text shrunk by k (< 1), each output pixel the area average of the glyph pixels under it: FONT_BIG at 2/3 where the
// full size does not fit, without another font in font.h. Centred on xc.
static void text_kc(const Font*f,int xc,int y,const char*s,int luma,double k){ s=mz(f,s); double fx=xc-text_w(f,s)*k/2;
  { int b[4]; text_box(f,0,0,s,b); if(b[2]>b[0])ts_text(f,3,xc,y,(int)floor(fx+b[0]*k)-1,(int)floor(y+b[1]*k)-1,(int)ceil(fx+b[2]*k)+2,(int)ceil(y+b[3]*k)+2);
    else ts_text(f,3,xc,y,0,0,0,0); }
  for(;*s;s++){ const Glyph*g=&f->g[*s&127]; const unsigned char*a=f->a+g->off;
    double gx=fx+g->xo*k, gy=y+g->yo*k; int x0=(int)floor(gx), y0=(int)floor(gy), ow=(int)ceil(g->w*k)+2, oh=(int)ceil(g->h*k)+2; dirt(x0,y0,ow,oh);
    for(int j=0;j<oh;j++){ int py=y0+j; if(py<0||py>=H)continue; double sy0=(py-gy)/k, sy1=(py+1-gy)/k;
      for(int i=0;i<ow;i++){ int px=x0+i; if(px<0||px>=W)continue; double sx0=(px-gx)/k, sx1=(px+1-gx)/k, sum=0;
        for(int sy=(int)floor(sy0);sy<sy1;sy++){ if(sy<0||sy>=g->h)continue; double wy=fmin(sy+1,sy1)-fmax(sy,sy0);
          for(int sx=(int)floor(sx0);sx<sx1;sx++){ if(sx<0||sx>=g->w)continue; sum+=a[sy*g->w+sx]*wy*(fmin(sx+1,sx1)-fmax(sx,sx0)); } }
        int al=(int)(sum*k*k+0.5); if(al<=0)continue; if(al>255)al=255; uint8_t*p=Y+py*W+px; *p=(uint8_t)(*p+((luma-*p)*al)/255); } }
    fx+=g->adv*k; } }
static Col BG,PANEL,OFF,VAC,GRN,AMB,RED,WHT,GRY,LIVE, BLK,MRED,MREDH,MGRY;   // the last four: the menus' black, red, bright red, line grey
// Mazda's look, with the cues kept: black, neutral grey panels; green for a good state (a tire, a temperature, a link),
// Mazda red (LIVE) for what is working now (the drivetrain's flow, boost), amber for caution, red for warning, white
// beyond (boost past 22 psi), blue for cold and vacuum
static void colors(void){ BG=rgb(0,0,0); PANEL=rgb(26,26,28); OFF=rgb(52,52,55); VAC=rgb(80,140,230); GRN=rgb(70,190,110); AMB=rgb(240,160,32); RED=rgb(214,52,44); WHT=rgb(255,255,255); GRY=rgb(128,128,131);
  BLK=rgb(0,0,0); MRED=rgb(196,50,43); MREDH=rgb(224,69,60); MGRY=rgb(74,74,76); LIVE=MREDH; }

// top row shared by every screen: title left, clock centre, status right
static int hdr_temps=1;           // the header shows the four temperatures (all but BOOST's first page)
static char hu_k[96];                                                  // what hdr_ui last drew
static void ls_forget(void), xf_begin(void);                     // the lists' fades: a new screen has none; the cross-fade into it
static void header_static(const char*title){ xf_begin(); rect(0,0,W,H,BG); ls_forget(); text(&FONT_TXT,60,44,title,200); hu_k[0]=0; }
static void hdr_icons(int k,int cx,int cy,Col c,Col bg);       // further down, with the other shapes
// Four temperatures, F: below the first figure too cold for a full-boost pull (blue; all grey = go), from the second getting warm (amber), from
// the third stop (red); grey between. Coolant: the cluster's needle moves from about 220. Oil: grey from 170 means
// warm enough for a full-boost pull to redline; a turbo engine runs 200-230 driven hard. Trans: Mazda's runs hot, so late. IAT2: as POWERTRAIN's charge air (none is too cold).
static const int TLIM[T_COUNT][3]={{160,220,235},{170,250,270},{140,220,235},{-999,105,131}};
static int temp_state(int k,int f){ return f==NOVAL?-1:f<TLIM[k][0]?0:f>=TLIM[k][2]?3:f>=TLIM[k][1]?2:1; }
// with 3 F of give, so a value sitting on a limit does not flicker between two colours
static int temp_level(int k,int f){ static int st[T_COUNT]={1,1,1,1}; int n=temp_state(k,f); if(n<0)return -1;
  if(n<st[k]&&temp_state(k,f+3)>=st[k])n=st[k]; else if(n>st[k]&&temp_state(k,f-3)<=st[k])n=st[k]; return st[k]=n; }
static void hdr_ui(const Car*c);                                       // the temperatures and the clock, top right (with the menus)
static void header(const Car*c){ hdr_ui(c); }


// shapes for icons. Chroma is half resolution, so colour edges are soft by a pixel; fine at icon size.
static void disc(int cx,int cy,int r,Col c){ for(int dy=-r;dy<=r;dy++){ int dx=(int)sqrt((double)(r*r-dy*dy)); rect(cx-dx,cy+dy,2*dx+1,1,c); } }
static void rrect(int x,int y,int w,int h,int r,Col c){ if(r>4&&r<=20)r=4;   // panels nearly square, as Mazda's; drawn shapes (r > 20) keep theirs
  rect(x+r,y,w-2*r,h,c); rect(x,y+r,w,h-2*r,c);
  disc(x+r,y+r,r,c); disc(x+w-1-r,y+r,r,c); disc(x+r,y+h-1-r,r,c); disc(x+w-1-r,y+h-1-r,r,c); }
static void tri(int x0,int y0,int x1,int y1,int x2,int y2,Col c){       // filled triangle, one row at a time
  int px[3]={x0,x1,x2},py[3]={y0,y1,y2}, lo=y0<y1?(y0<y2?y0:y2):(y1<y2?y1:y2), hi=y0>y1?(y0>y2?y0:y2):(y1>y2?y1:y2);
  for(int y=lo;y<=hi;y++){ double a=1e9,b=-1e9;
    for(int e=0;e<3;e++){ int i=e,j=(e+1)%3; if(py[i]==py[j]){ if(y==py[i]){ if(px[i]<a)a=px[i]; if(px[j]<a)a=px[j]; if(px[i]>b)b=px[i]; if(px[j]>b)b=px[j]; } continue; }
      if((y<py[i]&&y<py[j])||(y>py[i]&&y>py[j]))continue; double x=px[i]+(double)(y-py[i])*(px[j]-px[i])/(py[j]-py[i]); if(x<a)a=x; if(x>b)b=x; }
    if(b>=a)rect((int)(a+0.5),y,(int)(b-a+0.5)+1,1,c); } }
// the header's temperature icons, about 30 px: thermometer (coolant), oil can, gear (trans), intercooler fins (IAT2)
static void hdr_icons(int k,int cx,int cy,Col c,Col bg){   // bg: what the holes show
  if(k==T_COOLANT){ rect(cx-3,cy-14,7,18,c); disc(cx,cy+7,7,c); for(int i=0;i<3;i++){ rect(cx-13,cy-11+i*6,6,3,c); rect(cx+8,cy-11+i*6,6,3,c); } }
  else if(k==T_OIL){ rect(cx-11,cy-3,17,11,c); rect(cx-5,cy-7,6,4,c); rect(cx-15,cy-1,4,7,c); tri(cx+5,cy-3,cx+14,cy-9,cx+5,cy+3,c); disc(cx+13,cy+6,3,c); }
  else if(k==T_TRANS){ for(int i=0;i<8;i++){ double a=i*M_PI/4; rect(cx+(int)(11*cos(a))-3,cy+(int)(11*sin(a))-3,7,7,c); } disc(cx,cy,10,c); disc(cx,cy,4,bg); }
  else { rect(cx-13,cy-9,26,19,c); for(int i=0;i<4;i++)rect(cx-9+i*6,cy-6,2,13,bg); } }

#define PANE_X 630                     /* the menus' pane (see the list below) */
#define PANE_Y 70

// ---------------------------------------------------------------- the menus' look: Home, folders, SETTINGS, RADAR's detector page
// Mazda Connect's look: black, white and grey text in Source Sans 3 (font_ui.h), red for accents, a list on the left in
// front of a thin arc, a pane on the right that shows what the selected row is or does. Lines and circles are
// anti-aliased: each pixel moves toward the colour by how much of it the shape covers (luma per pixel; chroma per 2x2,
// by its top-left pixel, so coloured lines are 2 px or more). They write BGY too, so text slots restore over them.
static void px_mix(int x,int y,int a,Col c){ if(x<0||y<0||x>=W||y>=H||a<=0)return; if(a>255)a=255;
  uint8_t*p=Y+y*W+x; *p=(uint8_t)(*p+((c.y-*p)*a)/255); BGY[y*W+x]=*p;
  if(!(x&1)&&!(y&1)){ int o=(y/2)*(W/2)+x/2; U[o]=(uint8_t)(U[o]+((c.u-U[o])*a)/255); V[o]=(uint8_t)(V[o]+((c.v-V[o])*a)/255); } }
static int cov(double d){ return d>=1?255:d<=0?0:(int)(d*255); }   // a pixel whose centre is d inside an edge (soft over one pixel)
// a stroke w wide from (x0,y0) to (x1,y1), round at both ends
static void aa_line(double x0,double y0,double x1,double y1,double w,Col c){ double r=w/2, dx=x1-x0, dy=y1-y0, l2=dx*dx+dy*dy;
  int bx0=(int)floor(fmin(x0,x1)-r-1), by0=(int)floor(fmin(y0,y1)-r-1), bx1=(int)ceil(fmax(x0,x1)+r+1), by1=(int)ceil(fmax(y0,y1)+r+1);
  dirt(bx0,by0,bx1-bx0+1,by1-by0+1);
  for(int y=by0;y<=by1;y++)for(int x=bx0;x<=bx1;x++){ double px=x+.5-x0, py=y+.5-y0, t=l2>0?(px*dx+py*dy)/l2:0; if(t<0)t=0; if(t>1)t=1;
    double ex=px-t*dx, ey=py-t*dy; px_mix(x,y,cov(r+.5-sqrt(ex*ex+ey*ey)),c); } }
// part of a circle's outline, w wide, from angle a0 to a1 (radians, clockwise on screen: 0 is right, pi/2 down)
static void aa_arc(double cx,double cy,double r,double w,double a0,double a1,Col c){
  double ro=r+w/2+1, ri=r-w/2-1; int y0=(int)floor(cy-ro), y1=(int)ceil(cy+ro); while(a1<a0)a1+=2*M_PI;
  for(int y=y0;y<=y1;y++){ if(y<0||y>=H)continue; double dy=y+.5-cy; if(fabs(dy)>ro)continue;
    double xo=sqrt(ro*ro-dy*dy), xi=fabs(dy)<ri?sqrt(ri*ri-dy*dy):0;
    for(int side=0;side<2;side++){ int xa=(int)floor(side?cx+xi:cx-xo), xb=(int)ceil(side?cx+xo:cx-xi), any=0; if(xa<0)xa=0; if(xb>=W)xb=W-1;
      for(int x=xa;x<=xb;x++){ double dx=x+.5-cx, a=atan2(dy,dx); while(a<a0)a+=2*M_PI; if(a>a1)continue;
        int k=cov(w/2+.5-fabs(sqrt(dx*dx+dy*dy)-r)); if(k){ px_mix(x,y,k,c); any=1; } }
      if(any)dirt(xa,y,xb-xa+1,1); } } }
static void aa_poly(const double*p,int n,double w,Col c){ for(int i=0;i+1<n;i++)aa_line(p[2*i],p[2*i+1],p[2*i+2],p[2*i+3],w,c); }   // n points joined
static void aa_dot(double cx,double cy,double r,Col c){ int x0=(int)floor(cx-r-1), y0=(int)floor(cy-r-1), x1=(int)ceil(cx+r+1), y1=(int)ceil(cy+r+1);
  dirt(x0,y0,x1-x0+1,y1-y0+1);
  for(int y=y0;y<=y1;y++)for(int x=x0;x<=x1;x++){ double dx=x+.5-cx, dy=y+.5-cy; px_mix(x,y,cov(r+.5-sqrt(dx*dx+dy*dy)),c); } }
static void aa_ring(double cx,double cy,double r,double w,Col c){ aa_arc(cx,cy,r,w,0,2*M_PI-1e-9,c); }
static void aa_rbox(double x,double y,double w,double h,double r,double sw,Col c){   // a rounded rectangle's outline
  aa_line(x+r,y,x+w-r,y,sw,c); aa_line(x+r,y+h,x+w-r,y+h,sw,c); aa_line(x,y+r,x,y+h-r,sw,c); aa_line(x+w,y+r,x+w,y+h-r,sw,c);
  if(r>0){ aa_arc(x+r,y+r,r,sw,M_PI,1.5*M_PI,c); aa_arc(x+w-r,y+r,r,sw,1.5*M_PI,2*M_PI,c); aa_arc(x+w-r,y+h-r,r,sw,0,.5*M_PI,c); aa_arc(x+r,y+h-r,r,sw,.5*M_PI,M_PI,c); } }
static Col grey(int v){ return rgb(v,v,v); }

// ---- line icons, drawn in a 48 x 48 box scaled to s pixels around (cx,cy), lines sw pixels wide
enum { LI_NONE, LI_BOOST, LI_FUEL, LI_CAR, LI_POWER, LI_TIMER, LI_RADAR, LI_MIRROR, LI_TESTS, LI_DOOM, LI_SETTINGS, LI_EJECT, LI_CARPLAY,
       LI_KNOB, LI_DATA, LI_SCAN, LI_DISPLAY, LI_SYSTEM, LI_SOUND, LI_BANDS, LI_FILTERS, LI_GPS, LI_LOCK };
static double ic_x,ic_y,ic_k,ic_w; static Col ic_c;
#define IX(v) (ic_x+(v)*ic_k)
#define IY(v) (ic_y+(v)*ic_k)
static void iL(double a,double b,double c,double d){ aa_line(IX(a),IY(b),IX(c),IY(d),ic_w,ic_c); }
static void iP(const double*p,int n){ for(int i=0;i+1<n;i++)iL(p[2*i],p[2*i+1],p[2*i+2],p[2*i+3]); }
static void iC(double cx,double cy,double r){ aa_ring(IX(cx),IY(cy),r*ic_k,ic_w,ic_c); }
static void iA(double cx,double cy,double r,double a0,double a1){ aa_arc(IX(cx),IY(cy),r*ic_k,ic_w,a0,a1,ic_c); }
static void iR(double x,double y,double w,double h,double r){ aa_rbox(IX(x),IY(y),w*ic_k,h*ic_k,r*ic_k,ic_w,ic_c); }
static void gear_pts(double cx,double cy,double ri,double ro,double*p){ int n=0;   // 8 square teeth, as 33 points round
  for(int i=0;i<8;i++){ double a=i*M_PI/4, h=M_PI/8, da[4]={-h*.62,-h*.36,h*.36,h*.62}, rr[4]={ri,ro,ro,ri};
    for(int k=0;k<4;k++){ p[n++]=cx+rr[k]*cos(a+da[k]); p[n++]=cy+rr[k]*sin(a+da[k]); } }
  p[n++]=p[0]; p[n++]=p[1]; }
static void line_icon(int ic,double cx,double cy,double s,double sw,Col c){
  ic_k=s/48; ic_x=cx-24*ic_k; ic_y=cy-24*ic_k; ic_w=sw; ic_c=c;
  switch(ic){
  case LI_BOOST: ic_w=fmax(sw,4.4*ic_k); for(int i=0;i<5;i++)iL(8+8*i,40,8+8*i,34-6*i); break;
  case LI_FUEL: { iR(9,7,19,33,2); iR(13,12,11,8,0); iL(5,42,32,42); double p[]={28,16,33,16,37,20,37,35}; iP(p,4); iA(34,35,3,0,M_PI); double q[]={31,35,31,28,28,28}; iP(q,3); break; }
  case LI_CAR: iR(14,5,20,38,8); iL(17,16,31,16); iL(17,32,31,32); iL(9,11,9,20); iL(39,11,39,20); iL(9,28,9,37); iL(39,28,39,37); break;
  case LI_POWER: iL(8,8,8,18); iL(8,30,8,40); iL(40,8,40,18); iL(40,30,40,40); iL(8,13,40,13); iL(8,35,40,35); iL(24,13,24,35); iR(19,19,10,10,0); break;
  case LI_TIMER: iC(24,27,15); iL(24,27,31,19); iL(19,6,29,6); iL(24,6,24,12); break;
  case LI_RADAR: iR(5,18,23,14,3); iL(34,32,34,27); iL(39,32,39,22); iL(44,32,44,17); break;
  case LI_MIRROR: { iR(7,7,34,23,2); double p[]={16,41,24,31,32,41,16,41}; iP(p,4); break; }
  case LI_TESTS: for(int i=0;i<3;i++){ iR(7,8+12.5*i,7,7,0); iL(19,11.5+12.5*i,41,11.5+12.5*i); } break;
  case LI_DOOM: { iC(24,20,13); double p[]={16,31,16,40,32,40,32,31}; iP(p,4); iL(21,40,21,36); iL(27,40,27,36); iC(19,21,3); iC(29,21,3); break; }
  case LI_SETTINGS: { double p[66]; gear_pts(24,24,15,21,p); iP(p,33); iC(24,24,6); break; }
  case LI_EJECT: { double p[]={24,9,39,26,9,26,24,9}; iP(p,4); iL(9,37,39,37); break; }
  case LI_CARPLAY: { iR(6,6,36,36,9); double p[]={20,16,20,32,33,24,20,16}; iP(p,4); break; }
  case LI_KNOB: iC(24,24,17); aa_dot(IX(24),IY(14),3*ic_k,c); break;
  case LI_DATA: for(int i=0;i<4;i++){ iL(6,10+9.5*i,20,10+9.5*i); iL(28,10+9.5*i,42-(i&1)*8,10+9.5*i); } break;
  case LI_SCAN: iL(5,30,43,30); for(int i=0;i<3;i++){ iR(8+13*i,12,8,10,1); iL(12+13*i,22,12+13*i,30); } break;
  case LI_DISPLAY: iR(4,10,40,24,3); iL(18,40,30,40); iL(24,34,24,40); break;
  case LI_SYSTEM: iR(12,12,24,24,2); iR(19,19,10,10,0); for(int i=0;i<3;i++){ double v=18+6*i; iL(v,6,v,12); iL(v,36,v,42); iL(6,v,12,v); iL(36,v,42,v); } break;
  case LI_SOUND: { double p[]={6,18,14,18,24,9,24,39,14,30,6,30,6,18}; iP(p,7); iA(25.34,24,9,-.891,.891); iA(25.42,24,16,-.848,.848); break; }
  case LI_BANDS: { double p[74]; for(int i=0;i<=36;i++){ p[2*i]=4+i; p[2*i+1]=24-9*sin(M_PI*i/12); } iP(p,37); break; }
  case LI_FILTERS: { double p[]={6,8,42,8,28,26,28,40,20,36,20,26,6,8}; iP(p,7); break; }
  case LI_GPS: { double a0=150*M_PI/180, a1=390*M_PI/180; iA(24,20,13,a0,a1); iL(24+13*cos(a0),20+13*sin(a0),24,43); iL(24+13*cos(a1),20+13*sin(a1),24,43); iC(24,20,5); break; }
  case LI_LOCK: iR(10,21,28,21,3); iA(24,15,8,M_PI,2*M_PI); iL(16,21,16,15); iL(32,21,32,15); break;
  } }

// ---- the header: the four temperatures and the clock, top right (a list has its own title, an app header_static's),
// the icons coloured as TLIM says: blue too cold for a full-boost pull, grey ready, amber warm, red stop. Every screen has it;
// BOOST's first page shows its own temperatures, so there it gives the reading rate or why there is no data.
static void hdr_ui(const Car*c){ char k[96],b[32],ck[16]=""; int n, lv[T_COUNT]={0};
  int clk=c->clock_ok&&screen_setting("clock")!=0, tmp=c->have&&hdr_temps&&screen_setting("temps")!=0;
  if(clk){ int h=c->hour%12; if(!h)h=12; snprintf(ck,sizeof ck,"%d:%02d",h,c->minute); }
  n=snprintf(k,sizeof k,"%s|%d|%d|",ck,clk&&c->hour<12,tmp);
  if(tmp)for(int i=0;i<T_COUNT;i++){ lv[i]=temp_level(i,c->tile[i]); n+=snprintf(k+n,sizeof k-n,"%d:%d|",c->tile[i],lv[i]); }
  else snprintf(k+n,sizeof k-n,"%s",c->status);
  if(!strcmp(k,hu_k))return; strcpy(hu_k,k);
  rect(690,0,W-690,60,BLK); int x=1222;                               // from x 690: the menus' arc passes 667-680 up here
  if(clk){ const char*ap=c->hour<12?"am":"pm"; text_r(&FONT_TXT,x,46,ap,154); x-=text_w(&FONT_TXT,ap)+3; text_r(&FONT_ROW,x,46,ck,190);
    x-=text_w(&FONT_ROW,ck)+16; rect(x,24,2,28,grey(58)); x-=16; }
  if(!tmp){ const char*st=c->status; if(c->have&&!strncmp(st,"OBD ",4)&&screen_setting("developer")!=1){ const char*p=strstr(st,"  "); st=p?p+2:""; }
    if(*st)text_r(&FONT_TXT,x,46,st,154); return; }
  for(int i=T_COUNT-1;i>=0;i--){ if(c->tile[i]==NOVAL)strcpy(b,"--"); else snprintf(b,sizeof b,"%d~",c->tile[i]);
    text_r(&FONT_TXT,x,46,b,c->tile[i]==NOVAL?106:lv[i]>=2?255:216); x-=text_w(&FONT_TXT,b)+22;
    hdr_icons(i,x,37,lv[i]<0?grey(106):lv[i]==0?VAC:lv[i]==1?grey(190):lv[i]==2?AMB:RED,BLK); x-=30; } }

// ---- the list: title and rule top left, up to LS_VIS rows, the arc right of them (a red piece on it shows which part
// of a longer list is in view), and the pane right of the arc, centred on PX
#define LS_X 64
#define LS_CY 255
#define LS_R 560
#define LS_TOP 98
#define LS_RH 74
#define LS_VIS 5
#define LS_A 0.4037                    /* asin(220/560): the arc runs from y 35 to 475 */
#define PX 955
enum { LR_PLAIN, LR_CHECK, LR_VALUE, LR_MORE };
typedef struct { const char*label; int ic, kind, on; char val[24]; int vlum, big; } LsRow;   // vlum: the value's luma (0: grey, white when selected); big: selected larger (Home only, as Mazda's)
static double ls_arcx(double y){ double d=y-LS_CY; return LS_X+sqrt((double)LS_R*LS_R-d*d); }
static void ls_frame(const char*title){ xf_begin(); rect(0,0,W,H,BLK); ls_forget(); hu_k[0]=0; text(&FONT_ROW,LS_X,72,title,230);
  int x1=(int)ls_arcx(86)-4; for(int x=LS_X-10;x<x1;x+=4)rect(x,86,4,2,grey(106-(106*(x-LS_X+10))/(x1-LS_X+10))); }
static void ls_arc(int top,int n){ aa_arc(LS_X,LS_CY,LS_R,7,-LS_A,LS_A,BLK); aa_arc(LS_X,LS_CY,LS_R,2,-LS_A,LS_A,MGRY);
  if(n>LS_VIS){ double f0=(double)top/n, f1=(double)(top+LS_VIS)/n; aa_arc(LS_X,LS_CY,LS_R,4,-LS_A+2*LS_A*f0,-LS_A+2*LS_A*f1,MRED); } }
static void pane_clear(void){ rect(PANE_X,PANE_Y,W-PANE_X,H-PANE_Y,BLK); }
static void checkbox(int x,int y,int s,int on){
  if(on){ rect(x,y,s,s,grey(240)); aa_line(x+s*.22,y+s*.52,x+s*.42,y+s*.72,s/8.0,BLK); aa_line(x+s*.42,y+s*.72,x+s*.80,y+s*.30,s/8.0,BLK); }
  else { int t=s>40?4:2; Col g=grey(138); rect(x,y,s,s,BLK); rect(x,y,s,t,g); rect(x,y+s-t,s,t,g); rect(x,y,t,s,g); rect(x+s-t,y,t,s,g); } }
// the selected row: a grey band fading out to the right (red-brown while a value is being changed), a red rule under it
// e: how selected, 0 to 1 (the band fades in from black)
static void ls_band(int y,int x1,int edit,double e){ int x0=LS_X-14, w=x1-x0;
  static const int G[2][3][3]={{{59,59,62},{34,34,36},{10,10,10}},{{76,36,34},{42,21,20},{10,10,10}}};
  for(int x=x0;x<x1;x+=6){ double t=(double)(x-x0)/w; int s=t<.55?0:1; double u=s?(t-.55)/.45:t/.55; const int*a=G[edit][s],*b=G[edit][s+1];
    rect(x,y,x+6>x1?x1-x:6,LS_RH-6,rgb((int)(e*(a[0]+(b[0]-a[0])*u)),(int)(e*(a[1]+(b[1]-a[1])*u)),(int)(e*(a[2]+(b[2]-a[2])*u)))); }
  for(int x=x0;x<x1;x+=6){ double t=(double)(x-x0)/w, u=t<.65?t/.65:(t-.65)/.35;
    Col c=t<.65?rgb((int)(e*(224-28*u)),(int)(e*(69-19*u)),(int)(e*(60-17*u))):rgb((int)(e*196*(1-u)),(int)(e*50*(1-u)),(int)(e*43*(1-u)));
    rect(x,y+LS_RH-8,x+6>x1?x1-x:6,2,c); } }
static int ls_right(int v){ int y=LS_TOP+v*LS_RH; return (int)fmin(ls_arcx(y),ls_arcx(y+LS_RH))-8; }   // row v's right end, clear of the arc
// The selection fades: when it moves to the next row, the old row's band, text and icon fade out and the new row's in
// over LS_FADE s, rather than jumping in one frame. Only those two rows are redrawn while they fade (~8% of the
// blocks a frame), so it costs the encoder little. ls_row keeps what each visible row shows and how selected it is
// (lk); ls_fade, after every screen's draw, steps rows that are still fading. A row whose label changes (a scroll, a
// new list) takes its new state at once.
#ifndef LS_FADE
#define LS_FADE 0.16
#endif
typedef struct { int set, sel, edit; double lv; LsRow r; char lab[48]; } LsKeep;
static LsKeep lk[LS_VIS]; static double lk_t=-1, T_prev=-1;   // T_prev: the last frame's time (screen_draw), where a fade begun now starts
static void ls_forget(void){ memset(lk,0,sizeof lk); }
static int lerp(int a,int b,double e){ return (int)lround(a+(b-a)*e); }
static void ls_paint(int v){ const LsKeep*k=&lk[v]; const LsRow*r=&k->r; int y=LS_TOP+v*LS_RH, xr=ls_right(v), cy=y+LS_RH/2-3;
  double e=k->lv*k->lv*(3-2*k->lv);                                                     // eased
  rect(LS_X-14,y,xr+3-(LS_X-14),LS_RH,BLK);
  if(!k->set)return;
  if(e>0)ls_band(y,xr,k->edit,e);
  double g=r->big?e:0;                                                                  // Home's selected row is larger, as Mazda's
  int tx=LS_X; if(r->ic){ line_icon(r->ic,LS_X+19,cy,40+6*g,2.5+.3*g,grey(lerp(168,242,e))); tx=LS_X+lerp(60,66,g); }
  int xe=xr-20, room=xe-tx-16-(r->kind==LR_CHECK?34:r->kind==LR_VALUE?text_w(&FONT_LST,r->val):r->kind==LR_MORE?12:0);
  if(g>=.5&&text_w(&FONT_SEL,r->label)<=room)text(&FONT_SEL,tx,cy+18,r->label,lerp(207,255,e));   // when it fits
  else text(&FONT_LST,tx,cy+14,r->label,lerp(207,255,e));
  if(r->kind==LR_CHECK)checkbox(xe-34,cy-17,34,r->on);
  else if(r->kind==LR_VALUE)text_r(&FONT_LST,xe,cy+14,r->val,r->vlum?r->vlum:lerp(168,242,e));
  else if(r->kind==LR_MORE){ Col c=grey(lerp(106,224,e)); aa_line(xe-12,cy-12,xe,cy,3,c); aa_line(xe,cy,xe-12,cy+12,3,c); } }
static void ls_row(int v,const LsRow*r,int sel,int edit){ LsKeep*k=&lk[v];
  int same=r&&k->set&&k->r.ic==r->ic&&!strcmp(k->lab,r->label);
  if(!r){ k->set=0; ls_paint(v); return; }
  k->r=*r; snprintf(k->lab,sizeof k->lab,"%s",r->label); k->r.label=k->lab; k->set=1; k->sel=sel; k->edit=edit;
  if(!same||screen_setting("fades")==0)k->lv=sel;
  if(k->lv==sel)ls_paint(v); }                                                          // else ls_fade draws it this frame
static void ls_fade(double t){ double dt=t-lk_t; lk_t=t; if(dt<0||dt>.1)dt=.1;          // a stall: no slower than 10 frames a second
  for(int v=0;v<LS_VIS;v++){ LsKeep*k=&lk[v]; if(!k->set||k->lv==k->sel)continue;
    double s=dt/LS_FADE; k->lv=k->sel?fmin(1,k->lv+s):fmax(0,k->lv-s); ls_paint(v); } }
// one or two lines centred on the pane from baseline y. A third line is a mistake: it is not drawn, and a red bar
// under the second says so (look for it in the simulator).
static void pane_say(const char*s,int y,int luma){ char ln[2][128]; int n=0, over=0; const char*p=s;
  while(*p){ while(*p==' ')p++; if(!*p)break; if(n==2){ over=1; break; }
    char b[128]=""; int any=0; const char*q=p;
    while(*q){ const char*e=q; while(*e&&*e!=' ')e++; char t[128]; snprintf(t,sizeof t,"%s%s%.*s",b,any?" ":"",(int)(e-q),q);
      if(any&&text_w(&FONT_TXT,t)>470)break; strcpy(b,t); any=1; q=e; while(*q==' ')q++; }
    strcpy(ln[n++],b); p=q; }
  for(int i=0;i<n;i++)text_c(&FONT_TXT,PX,y+i*32,ln[i],luma);
  if(over)rect(PX-60,y+44,120,6,MRED); }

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
static int bs_lv[T_COUNT];                              // the colour level each tile's icon was last drawn in
// what page 0 last drew, so a frame redraws only what changed: with everything redrawn, half the screen was marked
// every frame for the 2% that changes (9 ms of drawing and comparing on the dongle, 2026-12-15)
static char bs_big[16], bs_peak[24], bs_tile[T_COUNT][16]; static int8_t bs_seg[SEGS]; static int bs_px;
static int bs_page, bs_flip;                           // BOOST's pages: 0 the pressure, 1 hp and torque, 2 the virtual dyno (turn or tilt left/right)
enum { G3_G, G3_BOOST, G3_RPM, G3_N }; static int g3, g3_flip;   // page 1's third gauge (tilt up/down); tilted to another since the last frame
static void hp_enter(void); static void hp_draw(const Car*c); static int hp_wants(uint8_t*want,uint8_t*xw); static void hp_reset(void);
static void sh_enter(void); static void sh_draw(const Car*c); static int offered(int p);
static void boost_enter(void){
  if(bs_page==2){ header_static("Virtual dyno"); sh_enter(); return; }
  if(bs_page){ hp_enter(); return; }
  header_static("Boost");
  text(&FONT_MED,612,215,"PSI",150);
  for(int p=-10;p<=25;p+=5){ char b[8]; snprintf(b,sizeof b,"%d",p); int x=BAR_X+(int)((p-PSI_MIN)*PX_PER_PSI); rect(x-1,BAR_Y+BAR_H+4,2,8,OFF); text_c(&FONT_SML,x,BAR_Y+BAR_H+36,b,150); }
  for(int i=0;i<T_COUNT;i++){ int x=60+i*295; rect(x,378,275,88,PANEL); text(&FONT_SML,x+14,404,TILE[i],150); bs_lv[i]=-2; bs_tile[i][0]=0; }
  bs_big[0]=bs_peak[0]=0; memset(bs_seg,-1,sizeof bs_seg); bs_px=-1;
}
static int boost_input(int code){
  if(code==IN_LEFT||code==IN_RIGHT||code==IN_TILT_LEFT||code==IN_TILT_RIGHT){ int p=bs_page+(code==IN_RIGHT||code==IN_TILT_RIGHT?1:-1);   // stops at the ends
    if(p>=0&&p<=2){ bs_page=p; bs_flip=1; } return 1; }
  if(bs_page==2)return code==IN_PRESS||code==IN_RELEASE;
  if(bs_page&&(code==IN_TILT_UP||code==IN_TILT_DOWN)){ int g=g3+(code==IN_TILT_DOWN?1:-1);           // the third gauge: G, BOOST, RPM, no wrap
    if(g>=0&&g<G3_N&&g!=g3){ g3=g; g3_flip=1; } return 1; }
  if(code==IN_PRESS){ if(bs_page)hp_reset(); else peak_psi=0; return 1; } return 0; }       // press: reset the peak
static int boost_wants(uint8_t*want,uint8_t*xw){
  if(bs_page==2){ want[0x0D]=R_MED; want[0x0C]=want[0x62]=R_FAST; want[0x63]=R_SLOW; xw[X_GEAR]=R_MED; xw[X_TCC]=R_SLOW;   // sh_wants adds the rest
    if(!offered(0x62)||!offered(0x63))xw[X_TQ_ACT]=R_FAST; return 0; }
  if(bs_page)return hp_wants(want,xw); return W_BOOST; }
static void boost_draw(const Car*v){ char b[48];
  if(bs_flip){ bs_flip=0; boost_enter(); }
  if(bs_page==2){ sh_draw(v); return; }
  if(bs_page){ hp_draw(v); return; }
  if(v->have&&v->boost_psi>peak_psi)peak_psi=v->boost_psi;
  if(v->have)snprintf(b,sizeof b,"%.1f",v->boost_psi); else strcpy(b,"--.-");               // big number
  if(strcmp(b,bs_big)){ strcpy(bs_big,b); rect(40,92,560,132,BG); text_r(&FONT_BIG,596,215,b,235); }
  if(v->have)snprintf(b,sizeof b,"PEAK %.1f",peak_psi); else strcpy(b,"PEAK --");           // peak
  if(strcmp(b,bs_peak)){ strcpy(bs_peak,b); rect(606,92,460,50,BG); text(&FONT_MED,612,135,b,v->have?180:110); }
  int vi=v->have?(int)floor((v->boost_psi-PSI_MIN)/0.5):-1000, zl=bs_seg[19]<0;            // bar: only segments that change colour
  for(int i=0;i<SEGS;i++){ double p=PSI_MIN+0.5*i; int lit=v->have&&((p>=0&&i<=vi&&v->boost_psi>0)||(p<0&&i>=vi&&v->boost_psi<0));
    int k=!lit?0:p<0?1:p<18?2:p<22?3:4; if(k==bs_seg[i])continue; bs_seg[i]=k; zl|=i==19||i==20;
    Col c=k==0?OFF:k==1?grey(228):k==2?LIVE:k==3?AMB:WHT; rect(BAR_X+(int)(i*1160/(double)SEGS),BAR_Y,13,BAR_H,c); }
  if(zl)rect(BAR_X+(int)((0-PSI_MIN)*PX_PER_PSI)-3,BAR_Y-6,3,BAR_H+12,WHT);              // zero line: segment 20 shares a chroma column with it
  int px=-1; if(v->have&&peak_psi>0.2){ px=BAR_X+(int)((peak_psi-PSI_MIN)*PX_PER_PSI); if(px>BAR_X+1160)px=BAR_X+1160; }
  if(px!=bs_px){ if(bs_px>=0)rect(bs_px-4,BAR_Y-18,8,10,BG); if(px>=0)rect(px-4,BAR_Y-18,8,10,WHT); bs_px=px; }   // peak marker
  for(int i=0;i<T_COUNT;i++){ int x=60+i*295;                                              // tiles
    if(v->tile[i]==NOVAL)strcpy(b,"--"); else snprintf(b,sizeof b,"%d~F",v->tile[i]);
    if(strcmp(b,bs_tile[i])){ strcpy(bs_tile[i],b); rect(x+10,414,205,48,PANEL); text(&FONT_MED,x+14,456,b,v->tile[i]==NOVAL?110:235); }
    int lv=temp_level(i,v->tile[i]); if(lv!=bs_lv[i]){ bs_lv[i]=lv; rect(x+222,400,48,48,PANEL);   // the header's icon and colours, redrawn on a change
      hdr_icons(i,x+245,424,lv<0?OFF:lv==0?VAC:lv==1?GRY:lv==2?AMB:RED,PANEL); } }
  header(v);
}

// ---------------------------------------------------------------- screen 2: commander test
// Shows what the commander sends, and is the smallest example of a screen that uses input. Back and Home leave it; every other input is listed.
static int knob, pressed, n_ev, tst_new; static int ev[6];   // tst_new: an input since the last draw
static const char*in_name(int c){ switch(c){ case IN_LEFT:return "TURN LEFT"; case IN_RIGHT:return "TURN RIGHT"; case IN_PRESS:return "PRESS"; case IN_RELEASE:return "RELEASE"; case IN_BACK:return "BACK";
  case IN_TILT_LEFT:return "TILT LEFT"; case IN_TILT_RIGHT:return "TILT RIGHT"; case IN_TILT_UP:return "TILT UP"; case IN_TILT_DOWN:return "TILT DOWN";
  case IN_HOME:return "HOME"; case IN_NAV:return "NAV"; case IN_MEDIA:return "MEDIA"; case IN_OTHER_KEY:return "OTHER KEY"; case IN_EJECT:return "BACK HELD"; default:return 0; } }
static void test_enter(void){ header_static("Commander"); text(&FONT_SML,60,120,"TURN THE KNOB",150); text(&FONT_SML,660,120,"LAST INPUTS",150);
  text(&FONT_SML,60,440,"BACK: TESTS      HOME: ALL APPS      CALL DECLINE (HOLD): CARPLAY",110); tst_new=1; }
static int test_input(int code){ if(code==IN_BACK||code==IN_HOME)return 0;                 // those two leave; everything else is shown
  if(code==IN_LEFT)knob--; else if(code==IN_RIGHT)knob++; else if(code==IN_PRESS)pressed=1; else if(code==IN_RELEASE)pressed=0;
  memmove(ev+1,ev,sizeof ev-sizeof ev[0]); ev[0]=code; if(n_ev<6)n_ev++; tst_new=1; return 1; }
static void test_draw(const Car*c){ char b[48];
  if(!tst_new){ header(c); return; } tst_new=0;
  rect(40,140,560,150,BG); snprintf(b,sizeof b,"%d",knob); text(&FONT_BIG,60,270,b,235);
  rect(60,310,540,70,pressed?LIVE:PANEL); text(&FONT_MED,80,362,pressed?"PRESSED":"NOT PRESSED",pressed?255:150);
  rect(650,140,580,280,BG);
  for(int i=0;i<n_ev;i++){ const char*n=in_name(ev[i]); if(n)snprintf(b,sizeof b,"%s",n); else snprintf(b,sizeof b,"CODE %d",ev[i]); text(&FONT_MED,660,182+i*46,b,i?130:235); }
  header(c);
}

static int pending_action;                // a platform action asked for by a screen (screen_action)
// ---------------------------------------------------------------- screen 3b: AirPlay screen mirroring
// iOS will not mirror its screen while it runs CarPlay in a car: it opens only the audio part (logs/car46, 2026-12-08).
// So a press asks the platform to stop CarPlay on the phone (ACT_MIRROR); the phone stays on the dongle's Wi-Fi and
// can then pick "Mazda Mirror" under Screen Mirroring. Stopping mirroring on the phone, holding call decline, or no
// mirroring within four minutes brings CarPlay back. Our screen goes away as soon as CarPlay stops.
static int mm_state, mm_drawn;            // 0 idle, 1 started, 2 refused (no receiver); 3 (drawn only) receiver off in SETTINGS
static void mm_enter(void){ header_static("Screen mirroring"); mm_state=0; mm_drawn=-1;
  text(&FONT_SML,60,120,"PUTS THE PHONE'S OWN SCREEN ON THE DISPLAY.  PARKED ONLY.",200);
  text(&FONT_SML,60,165,"1.  PRESS THE KNOB: CARPLAY STOPS AND THIS SCREEN GOES AWAY.",150);
  text(&FONT_SML,60,200,"2.  ON THE PHONE: Control Center, Screen Mirroring, Mazda Mirror.",150);
  text(&FONT_SML,60,235,"3.  TO END: STOP MIRRORING ON THE PHONE, OR HOLD CALL DECLINE.",150);
  text(&FONT_SML,60,270,"CARPLAY COMES BACK BY ITSELF; IF NOT, TAP THE DONGLE ON THE PHONE.",150); }
static int mm_input(int code){ if(code==IN_PRESS){ if(mm_state!=1){ mm_state=1; pending_action=ACT_MIRROR; } return 1; }
  return code==IN_RELEASE; }
void screen_mirror_refused(void){ mm_state=2; }
static void mm_draw(const Car*c){ int st=mm_state==0&&!screen_setting("airplay")?3:mm_state;
  if(st!=mm_drawn){ mm_drawn=st; rect(60,320,1160,110,st==1?GRN:st>=2?RED:PANEL);
    text_c(&FONT_MED,640,st>=2?372:392,st==1?"STOPPING CARPLAY...":st==3?"AIRPLAY RECEIVER IS OFF":st==2?"NO AIRPLAY RECEIVER RUNNING":"PRESS THE KNOB TO START",st==1?16:235);
    if(st>=2)text_c(&FONT_SML,640,410,st==3?"TURN IT ON IN SETTINGS FIRST.":"CARPLAY LEFT ON.  THE MIRROR LOG IN LOGS ON THE STICK SAYS WHY.",235); }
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
static void data_enter(void){ header_static("Engine data"); d_full=1; }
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
// Reads stored, pending and permanent codes from the engine and transmission, and every other module's own codes
// (UDS, which a generic reader does not ask), on entry (the platform does the talking: ACT_READ_DTC). 8 codes a page,
// tilt up and down for more. Clearing is deliberate and only for engine and transmission: pick CLEAR ENGINE, press to
// arm, press again. Back or a turn disarms.
static int cd_sel, cd_armed, cd_clearing, cd_from, cd_seen, cd_busy, cd_page;   // cd_from: dtc_seq when the clear was asked for
// a module's name for its codes, by the address it is asked on: car90's SCAN and the group of each part number
static const char*dtc_mod(int tx){ switch(tx){ case 0x720: return "METER"; case 0x726: case 0x707: case 0x750: return "BODY"; case 0x730: return "STEER";
  case 0x733: case 0x7C7: return "HVAC"; case 0x734: return "LAMPS"; case 0x737: return "AIRBAG"; case 0x760: return "ABS"; case 0x784: return "HEAD UNIT";
  case 0x7B2: return "HUD"; case 0x7C1: return "AUDIO"; default: return "MODULE"; } }
static int cd_dl, cd_dk1, cd_dk2, cd_db;                               // what is drawn: light, codes, buttons (-9: nothing yet)
static void codes_enter(void){ header_static("Trouble codes"); if(!dtc_busy&&(dtc_t<0||T-dtc_t>30))pending_action=ACT_READ_DTC; cd_sel=cd_armed=cd_clearing=cd_page=0; cd_dl=cd_dk1=cd_dk2=cd_db=-9;
  text(&FONT_SML,60,446,"CLEARING TURNS THE LIGHT OFF AND RESETS THE READINESS MONITORS",130);
  text(&FONT_SML,60,472,"AN EMISSIONS TEST CHECKS.  BEST WITH ENGINE OFF, IGNITION ON.",130); }
static int codes_input(int code){
  if(code==IN_LEFT||code==IN_RIGHT||code==IN_TILT_LEFT||code==IN_TILT_RIGHT){ if(cd_armed)cd_armed=0; else cd_sel=code==IN_RIGHT||code==IN_TILT_RIGHT; return 1; }
  if(code==IN_PRESS){ if(cd_busy)return 1;                                // a read or clear is running
    if(!cd_sel)pending_action=ACT_READ_DTC; else if(!cd_armed)cd_armed=1; else { cd_armed=0; cd_clearing=1; cd_from=cd_seen; pending_action=ACT_CLEAR_DTC; }
    return 1; }
  if(code==IN_TILT_UP){ if(cd_page>0)cd_page--; return 1; }                // pages of 8 codes; stops at the ends
  if(code==IN_TILT_DOWN){ cd_page++; return 1; }                          // clamped in codes_draw, which knows the count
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
  int np=(c->dtc_n+7)/8; if(cd_page>np-1)cd_page=np>0?np-1:0;
  int k1=c->dtc_seq*16+st*2+cd_clearing, k2=(c->dtc_clear*128+c->dtc_n)*16+cd_page;
  if(k1!=cd_dk1||k2!=cd_dk2){ cd_dk1=k1; cd_dk2=k2; rect(40,120,1200,244,BG);
    if(cd_clearing)codes_msg("CLEARING...","ASKING THE ENGINE AND TRANSMISSION TO FORGET THEIR CODES");
    else if(st==DTC_IDLE||st==DTC_BUSY)codes_msg("READING...","EVERY MODULE");
    else if(st==DTC_FAILED)codes_msg("THE CAR DID NOT ANSWER","IS THE IGNITION ON?  PICK READ AGAIN TO TRY ONCE MORE.");
    else if(!c->dtc_n){ snprintf(b,sizeof b,"%d MODULES",c->dtc_mods+2); codes_msg("NO CODES",b); }
    else{ static const char*KIND[]={"STORED","PENDING","PERMANENT"};
      for(int i=cd_page*8;i<c->dtc_n&&i<cd_page*8+8;i++){ const Dtc*d=&c->dtc[i]; int x=60+i%4*295,y=122+(i%8)/4*108;
        rect(x,y,275,100,PANEL); rect(x,y,10,100,d->kind==DTC_STORED?RED:d->kind==DTC_PENDING?AMB:VAC);
        fmt_dtc(b,sizeof b,d->code); if(d->mod){ int l=(int)strlen(b); snprintf(b+l,sizeof b-l,"-%02X",d->ft); } text(&FONT_MED,x+28,y+40,b,235);
        text(&FONT_SML,x+28,y+68,d->kind<3?KIND[d->kind]:"?",170);
        if(d->mod)snprintf(b,sizeof b,"%s %03X",dtc_mod(d->mod),d->mod); else strcpy(b,d->ecu?"TRANSMISSION":"ENGINE"); text(&FONT_SML,x+28,y+93,b,130); }
      if(np>1){ snprintf(b,sizeof b,"%d/%d  TILT FOR MORE",cd_page+1,np); text_r(&FONT_SML,1220,356,b,200); } }
    if(!cd_clearing&&c->dtc_clear){ int r=c->dtc_clear;                    // result of the last clear
      if(r==1)strcpy(b,"CODES CLEARED."); else if(r==-1)strcpy(b,"CLEAR: THE CAR DID NOT ANSWER."); else snprintf(b,sizeof b,"REFUSED (CODE %02X): TRY ENGINE OFF, IGNITION ON",-r);
      rect(60,340,16,16,r==1?GRN:AMB); text(&FONT_SML,88,356,b,220); } }
  int kb=cd_sel+cd_armed*2+cd_busy*4;
  if(kb!=cd_db){ cd_db=kb; rect(40,362,1200,58,BG);
    if(cd_armed){ rect(60,366,1160,48,AMB); text_c(&FONT_MED,640,406,"PRESS AGAIN TO CLEAR",16); text_r(&FONT_SML,1204,398,"BACK CANCELS",16); }
    else for(int i=0;i<2;i++){ int x=60+i*590; rect(x,366,570,48,cd_sel==i?grey(64):PANEL); if(cd_sel==i)rect(x,410,570,4,MREDH);   // the menus' selection: grey, a red rule
      text_c(&FONT_MED,x+285,406,i?"CLEAR ENGINE":"READ AGAIN",cd_sel==i?(cd_busy?150:235):(cd_busy?100:170)); } }
  header(c); }
static int codes_wants(uint8_t*want,uint8_t*xw){ (void)xw; want[0x01]=R_SLOW; return 0; }

// ---------------------------------------------------------------- car-specific values (mode 22)
// Where each X_ value is read: OBDb's Mazda 3 list (github.com/OBDb/Mazda-3, 2019+ entries where it has a filter).
// None of these but oil temperature is verified on this car; the gauge logs the first raw answer to each, so a
// wrong guess shows in logs/carN.gauge.log. did 0: the request is not known yet, so it is never asked.
XReq XREQ[X_COUNT]={
  [X_OIL_LEVEL]={0x7E0,0x0000,"oil level"},          // ENG_OIL_LVL: mm, the same as the dipstick (2.5: min ~55, max ~78; shop manual SM2565849,
                                                     // ignition on, engine off). Mazda's tool reads it; the request bytes are not public. Not found yet
  [X_OIL_TEMP] ={0x7E0,0x1310,"oil temp"},           // (A*256+B)/100 - 40 C (verified: the boost screen's oil tile)
  [X_OIL_P]    ={0x7E0,0x0415,"oil pressure"},       // (A*256+B)/100 bar (CX-5 sweep)
  // the 12 V battery, at the body module (CX-5 sweep: 4027-402B answer there, not at the engine computer)
  [X_BATT_SOC] ={0x726,0x4028,"battery charge"},     // A = %
  [X_BATT_V]   ={0x726,0x402A,"battery voltage"},    // (A*256+B)/1000 V
  [X_BATT_I]   ={0x726,0x402B,"battery current"},    // (A<<16|B<<8|C)/1000 - 2000 A; which sign is charging is not known yet
  [X_ODO]      ={0x7E0,0xDD01,"odometer"},           // A B C = km
  [X_RDIFF_T]  ={0,0,"rear diff oil temp"},         // not found on this car: 761 1943 (CX-5) silent, 7E0 070D refused (logs/car54-55). Not asked
  [X_TIRE_FL]  ={0x726,0xD922,"tire pressure FL"},   // body module. A/5 psi; 254 and 255: no reading. The CX-5's body module does not
                                                     // answer D922-D929 (sweep), so these may stay at --
  [X_TIRE_FR]  ={0x726,0xD923,"tire pressure FR"},
  [X_TIRE_RL]  ={0x726,0xD924,"tire pressure RL"},
  [X_TIRE_RR]  ={0x726,0xD925,"tire pressure RR"},
  [X_TTEMP_FL] ={0x726,0xD926,"tire temp FL"},       // A - 50 C
  [X_TTEMP_FR] ={0x726,0xD927,"tire temp FR"},
  [X_TTEMP_RL] ={0x726,0xD928,"tire temp RL"},
  [X_TTEMP_RR] ={0x726,0xD929,"tire temp RR"},
  // DOOM. From OBDb's other Mazdas on this platform (MX-30, CX-30, CX-90, CX-5), not verified on this car. 7E0 22 280A
  // (brake fluid pressure, listed for the 2023 Mazda 3) is refused by this car (2026-12-08).
  [X_STEER]    ={0x730,0x3302,"steering angle"},     // power steering module. 16 bit: straight 1ED7, half a turn left 2221, right 1AF4
                                                     // (logs/car46, 2026-12-08). Not it: 760 22 3302 (MX-30, CX-90; here a constant 1E 78),
                                                     // 7B3 22 1004 (older Mazda 3s; no answer)
  [X_BRAKE_P]  ={0x760,0x2B0D,"brake pressure"},     // raw count, 16 bit
  [X_BRAKE_SW] ={0x726,0xDA05,"brake switch"},       // on / off
  [X_BRAKE_LT] ={0x760,0x2B00,"brake light switch"}, // on / off (MX-30)
  [X_BOO]      ={0x7E0,0x1101,"brake on/off switch"},// bit 6 from the top
  [X_BPA]      ={0x7E0,0xA211,"brake pressure switch"},// bit 6 from the top
  // mpg tips. OBDb lists it for the 2023 Mazda 3; not seen on this car yet.
  [X_AC]       ={0x7E0,0x099B,"A/C compressor"},     // A = 0 off, 1 on
  // POWER. Requests from OBDb's Mazda 3 list, checked against a sweep of a CX-5 2.5T (same generation; ref/, not in
  // the repo): there the transmission values answer at the transmission module 7E1, not the engine computer, and
  // 7E0 22 1E14 (converter slip) does not answer at all. None verified on this car yet.
  [X_GEAR]     ={0x7E1,0x1E12,"gear"},               // A = 1..6, else the lever's codes: 0x3C R, 0x46 P (logs/car55; 7E0 1E23 is refused)
  [X_LEVER]    ={0x7E0,0x1E23,"shift lever"},        // A, decimal: 10 M, 20 L, 40/46/103 D, 50/102 N, 60/101 R, 70/100 P. Not in the CX-5 sweep
  [X_LINE_P]   ={0x7E1,0x1E1A,"line pressure"},      // signed 16 bit * 2 kPa, commanded (the stop-light log only)
  [X_TURBINE]  ={0x7E1,0x1E13,"turbine speed"},      // (A*256+B)/4 rpm; converter slip is engine rpm minus this
  [X_TCC]      ={0x7E1,0x1E24,"converter lock-up"},  // A: 1 locked, 0 open. 1 whenever rpm and turbine speed agree on the move (logs/car57)
  [X_TCC_SLIP] ={0x7E1,0x11B8,"converter slip"},     // (A*256+B)/1.6385 rpm (OBDb CX-5 and CX-30 give 7E0; the CX-5 sweep has it at 7E1)
  [X_TQ_ACT]   ={0x7E1,0x1EE4,"torque, actual"},     // signed 16 bit / 50 Nm
  [X_COUPLING] ={0x7E0,0x070C,"rear coupling"},      // A*256+B, unit unknown: about 4 at idle, 46-52 cruising, 150-550 pulling away,
                                                     // 1000-1480 on hard pulls (logs/car57). Shown as % of 1500. Found by a scan of
                                                     // 7E0/7E1 after 761 (the CX-5's AWD module), 703 and 795 stayed silent
  // ABS module, A km/h each (OBDb CX-30 and CX-5; on this car all four answer 00 parked, logs/car46).
  // Not it: 7B0 21 03 (older Mazdas; silent on this car, logs/car52)
  [X_WH_FR]    ={0x760,0x2B06,"wheel speed FR"},
  [X_WH_FL]    ={0x760,0x2B07,"wheel speed FL"},
  [X_WH_RR]    ={0x760,0x2B08,"wheel speed RR"},
  [X_WH_RL]    ={0x760,0x2B09,"wheel speed RL"},
  [X_BOOST_AIR_T]={0x7E0,0x0520,"compressor outlet temp"}, // A - 40 C. Climbs after each boost and cools over 10-20 s; 58-64 C
                                                     // cruising in a warm bay, 87 C after 13 psi (logs/car57). OBDb's 0341 and 1723 are refused
  [X_CAC_T]    ={0x7E0,0x0461,"charge air temp"},    // signed 16 bit / 64 - 40 C; IAT2 (01 68) is used first. The CX-5's intercooler is
                                                     // air to air, this car's air to water, so the sweep says nothing about these
  [X_MCT]      ={0x7E0,0x03CA,"manifold charge temp"},    // A C. Refused by this car (logs/car55); no longer asked
  [X_OUT_T]    ={0x726,0xDD05,"outside air temp"},  // A - 40 C (Ford's DD05; DD01 odometer answers at 7E0). Searched for (WALKS): the
                                                     // bumper sensor is wired to the body module 726. 01 46 reads near the intake temperature,
                                                     // far warmer than the cluster's outside figure (2026-12-09); the cluster 720 refuses DD05
  [X_FAN]      ={0x7E0,0x03B9,"cooling fan"},        // (A*256+B)*40/13107 % duty
  // G meter. OBDb lists these at the ABS module 760 for the CX-30, CX-90 and MX-30 (scales from there); not checked
  // on this car. 760 answers here (wheel speeds). gauge.c logs all three raw while they are read (g_log)
  [X_YAW]      ={0x760,0x2B0B,"yaw rate"},           // signed 16 bit / 5 deg/s, left positive (unchecked)
  [X_LATG]     ={0x760,0x2B11,"lateral g"},          // signed 16 bit, raw count, scale unknown
  [X_LATG2]    ={0x760,0x3A51,"lateral g, ABS"},     // 16 bit / 50 g (OBDb MX-30; unsigned there, which cannot be all of it)
};
static int xfresh(const Car*c,int i){ const Pid*d=&c->x[i]; return d->n&&c->t-d->t<=10; }
#define ST_CENTRE 0x1ED7                               /* 730 22 3302 with the wheel straight, and half a turn (180 degrees) left */
#define ST_LEFT   0x2221
// DOOM's turn rate from the wheel: nothing within ST_DEAD degrees (the reading at rest wanders about 5), then a curve up
// to ST_MAXT at ST_FULL degrees, so small turns aim and only big ones spin. Per tic, 65536 = 360 deg, 35 tics a second:
// 20 deg ~ 5 deg/s, 45 ~ 25, 90 ~ 80, 180 = 250 (doom's own run-turn). The first try, linear 1100 at 90 deg, spun
// far too fast for a few degrees of wheel (2026-12-08).
#define ST_DEAD 6
#define ST_FULL 180
#define ST_MAXT 1280
// ---------------------------------------------------------------- RADAR's places (used by RADAR, further down, and kept by screen_save)
// Places: where each alert was seen, from the car's GPS. Kept with the fuel totals (screen_save) as
// "spot <lat> <lon> <band> <GHz> <times> <locked> <highest risk>". An alert within 200 m of a place with the same band and a
// frequency within 12 MHz is the same source; it counts once per 10 minutes. A door opener or a shop's sensor shows up
// at the same place drive after drive; police rarely do.
#define SP_N 400
typedef struct { double lat, lon, seen; float ghz; char band[8]; int n, locked, maxr; } Spot;   // seen: Car.t of the last count this run; maxr: highest RISK seen there
static Spot sp[SP_N]; static int sp_n, sp_dirty;
static double sp_dist(double la1,double lo1,double la2,double lo2){ double k=M_PI/180, x=(lo2-lo1)*k*cos((la1+la2)/2*k), y=(la2-la1)*k; return 6371000*sqrt(x*x+y*y); }
static int gps_fresh(const Car*c){ return c->gps_t>=0&&c->t-c->gps_t<3; }
static int sp_find(const Car*c,const char*band,const char*freq){ double f=atof(freq), bd=200; int best=-1;
  for(int i=0;i<sp_n;i++){ if(strcmp(sp[i].band,band)||(f>0&&fabs(sp[i].ghz-f)>0.012))continue;
    double d=sp_dist(c->gps_lat,c->gps_lon,sp[i].lat,sp[i].lon); if(d<bd){ bd=d; best=i; } }
  return best; }
static int sp_add(const Car*c,const char*band,const char*freq){ int k=sp_n;
  if(sp_n==SP_N){ k=-1; for(int i=0;i<sp_n;i++)if(!sp[i].locked&&(k<0||sp[i].n<sp[k].n))k=i; if(k<0)return -1; } else sp_n++;   // full: drop the least seen
  Spot*s=&sp[k]; memset(s,0,sizeof*s); s->lat=c->gps_lat; s->lon=c->gps_lon; s->ghz=(float)atof(freq); snprintf(s->band,sizeof s->band,"%s",band); s->seen=-1e9; sp_dirty=1; return k; }
static double car_mph(const Car*c){ const Pid*v=&c->pid[0x0D]; if(v->n&&c->t-v->t<3)return v->b[0]*0.6214; return gps_fresh(c)?c->gps_kn*1.1508:-1; }

static int f_dirty;                                    // fuel totals changed since the last screen_save
// Values whose module differs between Mazdas: each request moves down its list whenever the one it is on is given up
// (Car.xdead: silent 6 times or refused 3 times), and is asked in the background until one answers. The one that
// answered is kept with the fuel totals ("found" lines), so the next start asks it first.
static const uint16_t W_OUT[][2]={{0x726,0xDD05},{0x7E0,0xDD05},{0x733,0xDD05}};               // body module, engine computer, climate control (Ford's address)
typedef struct { int x; const char*key; const uint16_t(*c)[2]; int n, i, tried, found, gone; } Walk;
static Walk WALKS[]={{X_OUT_T,"outside",W_OUT,3}};
#define NWALKS (int)(sizeof WALKS/sizeof*WALKS)
static void walk_set(Walk*w,int i){ w->i=i; XREQ[w->x].tx=w->c[i][0]; XREQ[w->x].did=w->c[i][1]; }
static int walk_now(const Car*c,const Walk*w){ return c->xkey[w->x]==((uint32_t)XREQ[w->x].tx<<16|XREQ[w->x].did); }
static void walk_update(const Car*c){ for(int k=0;k<NWALKS;k++){ Walk*w=&WALKS[k]; if(!walk_now(c,w))continue;
  if(c->x[w->x].n&&!w->found){ w->found=1; f_dirty=1; }
  else if(c->xdead>>w->x&1){ w->found=0; if(w->tried<w->n-1){ w->tried++; walk_set(w,(w->i+1)%w->n); } else w->gone=1; } } }
static void walk_wants(uint8_t*xw){ for(int k=0;k<NWALKS;k++){ const Walk*w=&WALKS[k]; if(!w->found&&!w->gone&&!xw[w->x])xw[w->x]=R_SLOW; } }
// outside air, C, no older than age s: the bumper sensor once found, else 01 46 (which follows the intake on this car)
static double outside_c(const Car*c,double age){ const Pid*x=&c->x[X_OUT_T],*p=&c->pid[0x46];
  if(!(c->xdead>>X_OUT_T&1)&&x->n&&c->t-x->t<=age)return x->b[0]-40.0; return p->n&&c->t-p->t<=age?p->b[0]-40.0:NAN; }
static void go(int a); static int eat_release;          // the shell, further down

// ---------------------------------------------------------------- fuel bookkeeping (runs shown or not)
// Distance from vehicle speed (01 0D). Fuel from the engine fuel rate (01 9D: grams a second, the engine computer's
// own figure), or where that is not offered from airflow and commanded lambda (01 10, 01 44). Both are integrated
// sample to sample, so the totals do not depend on how often this runs. Three sets of totals: TRIP (since the car,
// and so the dongle, started), LAST (the trip before) and TANK (since the last fill-up). A fill-up is the smoothed
// fuel level 25 points (a quarter tank, about 3.2 gallons) above the level when the engine stopped: at start against the level
// stored at switch-off, or with the engine off and the car standing, for 20 s (at the pump with the ignition on).
// Never with the engine running: standing at a light on a slope tips the fuel to the sender, and on 2026-12-10 that
// read as a fill-up 1.1 miles into a drive. TANK can also be reset by hand. LAST, TANK, RECENT and the fuel level
// are kept on the stick.
#define G_PER_GAL 2820.0       /* gasoline, 0.745 kg per litre */
#define FUEL_CAL 1.06          /* gallons times this: 9D reads low. 1.10 gave a tank of 20.8 mpg here, 21.6 on the car (2026-12-15) */
#define TANK_GAL 12.7          /* 2019+ Mazda 3 with all-wheel drive (every US 2.5 Turbo); front-wheel drive: 13.2 */
#define USUAL_MPG 24.0         /* for the range until RECENT has 20 miles: this car's usual average (owner, 2026-12-10) */
#define RECENT_MI 200.0        /* RECENT: the last this many miles, about two thirds of a tank */
typedef struct { double mi, gal, s, idle_gal; } Trip;   // miles, gallons, seconds with fuel data, gallons burnt standing
enum { TR_TRIP, TR_LAST, TR_TANK, TR_RECENT, TR_N };   // RECENT: the range's mpg, scaled down to RECENT_MI as it grows
static Trip trip[TR_N];
static double fs_t=-1, fs_mph, ff_t=-1, ff_gps;        // the last speed and fuel samples integrated
static double inst_mph, inst_gps, inst_t=-1; static int f_live;   // smoothed over about a second, for the instant figure
static double lvl=-1, lvl_saved=-1, lvl_t=-1, lvl_base=-1; static int lvl_n;   // fuel level %, smoothed; as stored last time; when the engine stopped
#define FILL_PTS 25             /* a quarter tank: smaller top-ups are reset by hand (owner, 2026-12-10) */
static double fill_t=-1;                               // since when the level has stood FILL_PTS above lvl_base, engine off and standing
static char f_event[200];                              // a line for the platform's log (screen_event)
#define HIST 30
static double hist[HIST], hb_mi, hb_gal, hb_s; static int hist_n, hist_seq;     // mpg for each minute with fuel data, newest first; -1: standing
static int fuel_src(void){ if(!sup_cn||offered(0x9D))return 1; if(offered(0x10))return 2; return 0; }
static void fuel_wants(uint8_t*want){ int s=fuel_src(); if(!s)return;
  if(want[0x0D]<R_MED)want[0x0D]=R_MED; if(want[0x2F]<R_SLOW)want[0x2F]=R_SLOW; if(want[0x0C]<R_SLOW)want[0x0C]=R_SLOW;   // rpm: the engine off, for a fill-up
  if(s==1){ if(want[0x9D]<R_MED)want[0x9D]=R_MED; } else { if(want[0x10]<R_MED)want[0x10]=R_MED; if(want[0x44]<R_SLOW)want[0x44]=R_SLOW; } }
static void add_all(double mi_,double gal,double s,int standing){ for(int i=0;i<TR_N;i++){ Trip*t=&trip[i]; if(i==TR_LAST)continue; t->mi+=mi_; t->gal+=gal; t->s+=s; if(standing)t->idle_gal+=gal; }
  Trip*r=&trip[TR_RECENT]; if(r->mi>RECENT_MI){ double k=RECENT_MI/r->mi; r->mi*=k; r->gal*=k; r->s*=k; r->idle_gal*=k; }
  if(mi_>0||gal>0)f_dirty=1; }
static double trip_mpg(const Trip*t){ return t->gal>0.005&&t->mi>0.05?fmin(t->mi/t->gal,99.9):-1; }
// Range: the fuel left times the mpg of the last 200 miles, which spans fill-ups (TANK right after one is a few miles,
// and a few miles downhill read 40 mpg). Before RECENT has 20 miles: TANK, LAST or TRIP with 20, else USUAL_MPG.
static double range_mpg(void){ static const int ORD[]={TR_RECENT,TR_TANK,TR_LAST,TR_TRIP};
  for(int i=0;i<4;i++){ const Trip*t=&trip[ORD[i]]; if(t->mi>=20&&trip_mpg(t)>0)return trip_mpg(t); } return USUAL_MPG; }
static double range_mi(void){ return lvl<0?-1:lvl/100*TANK_GAL*range_mpg(); }
static void tank_reset(const char*why,double from,double to){ const Trip*t=&trip[TR_TANK];
  snprintf(f_event,sizeof f_event,"fuel: TANK reset (%s), level %.0f%% -> %.0f%%; it had %.1f mi, %.2f gal",why,from,to,t->mi,t->gal);
  memset(&trip[TR_TANK],0,sizeof(Trip)); fill_t=-1; f_dirty=1; }
const char*screen_event(void){ static char b[sizeof f_event]; if(!*f_event)return 0; strcpy(b,f_event); *f_event=0; return b; }
// ---------------------------------------------------------------- where the fuel goes (runs shown or not)
// FUEL's second page. Left: where this drive's fuel went, by what the car was doing (cruising, under boost, standing,
// and on the move what the drivetrain lost: the converter's slip and the rear drive), and mpg by speed; kept per drive,
// not stored. What the car is doing now is lit up there. Right: how efficiently the engine turns fuel into work now,
// on a map of rpm and torque coloured by what was measured in each cell (engine_update, further down beside the
// drivetrain's values; the map is kept on the stick). Extra reads, also while CarPlay shows: manifold pressure (01 0B,
// 5/s; not while the boost screen shows, it has its own), the barometer, torque, friction and rpm, turbine speed,
// lock-up, coupling and gear about once a second, 5/s while the page shows.
enum { TB_40, TB_50, TB_60, TB_70, TB_UP, TB_N };       // speed bands: 40-50 mph, 50-60, 60-70, 70-80, 80 and up; under 40 is not counted
static int tp_boost_scr;                                // the boost screen shows
static double tp_psi=NOVAL;                             // boost psi now, or unknown
static double tp_gal, tp_boost_gal, tp_cruise_gal, tp_idle_gal, tp_dt_gal, tp_bmi[TB_N], tp_bgal[TB_N];   // this drive's fuel by what it went to; per speed band
// The engine now. en_ok: 1 known, 0 no data, -1 no fuel (coasting in gear). en_eff: work at the crank over the fuel's
// energy, smoothed; en_dt: the share of the fuel the converter and the rear drive lose.
static double en_eff, en_rpm, en_nm, en_dt; static int en_ok, en_gear;   // en_gear: 1-6 while driving in it, else 0
// The efficiency map: kJ of work at the crank and kJ of fuel in each cell, EM_RPM rpm by EM_NM Nm (40 lb-ft) from 0.
#define EM_C 13
#define EM_R 8
#define EM_RPM 500.0
#define EM_NM 54.23
#define EM_WARM_C 70            /* only a warm engine is mapped: warming up it runs rich, with more friction */
#define EM_CAP 30000.0         /* kJ of fuel a cell keeps (~7 min cruising): past it old data is scaled down, so the map follows the season or a new tune */
static double em_w[EM_R][EM_C], em_f[EM_R][EM_C];
static const double GR[6]={3.552,2.022,1.452,1.000,0.708,0.599};   // the 6-speed's ratios, 1st to 6th
// SHIFT POINTS (BOOST's third page): crank hp and boost at full throttle per gear, in SH_RPM bins from SH_R0, learned on
// every drive (sh_update, beside the drivetrain's values) and kept on the stick. sh_pmax: the pedal (01 49) floored,
// learned too.
#define SH_N 26
#define SH_R0 1000.0
#define SH_RPM 250.0
#define SH_CAP 8.0             /* readings a bin keeps: past it old ones count less, so it follows the season or a tune */
static double sh_hp[6][SH_N], sh_psi[6][SH_N], sh_n[6][SH_N], sh_pmax;
static int sh_seq;             // goes up with each reading taken
static void engine_update(const Car*c);
static int tb_of(double mph){ return mph<40?-1:mph<50?TB_40:mph<60?TB_50:mph<70?TB_60:mph<80?TB_70:TB_UP; }
static void went_dist(double mi_,double mph){ int b=tb_of(mph); if(b>=0)tp_bmi[b]+=mi_; }
static void went_fuel(double g,int standing){ tp_gal+=g;                   // one of the four, so they add up
  if(standing){ tp_idle_gal+=g; return; }
  int b=tb_of(fs_mph); if(b>=0)tp_bgal[b]+=g;
  double d=en_ok>0?g*en_dt:0; tp_dt_gal+=d; g-=d;
  if(tp_psi!=NOVAL&&tp_psi>0.5)tp_boost_gal+=g; else tp_cruise_gal+=g; }
static double tb_mpg_min(int b,double mi_){ return tp_bmi[b]>=mi_&&tp_bgal[b]>0.005?fmin(tp_bmi[b]/tp_bgal[b],99):-1; }
static void went_update(const Car*c){ const Pid*p;
  if(tp_boost_scr)tp_psi=c->have?c->boost_psi:NOVAL;
  else { p=&c->pid[0x0B]; const Pid*b=&c->pid[0x33]; tp_psi=p->n&&c->t-p->t<2?(p->b[0]-(b->n?b->b[0]:101))*0.145038:NOVAL; }
  engine_update(c); }
// boost_scr: the boost screen shows (it reads the manifold itself); now: the engine map shows
static void went_wants(uint8_t*want,uint8_t*xw,int boost_scr,int now){ tp_boost_scr=boost_scr; int r=now?R_MED:R_SLOW;
  if(!boost_scr&&want[0x0B]<R_MED)want[0x0B]=R_MED;
  static const uint8_t S[]={0x05,0x33,0x63}; for(unsigned i=0;i<sizeof S;i++)if(!want[S[i]])want[S[i]]=R_SLOW;
  static const uint8_t F[]={0x0C,0x0D,0x62,0x8E}; for(unsigned i=0;i<sizeof F;i++)if(want[F[i]]<r)want[F[i]]=r;
  static const int X[]={X_TURBINE,X_TCC,X_COUPLING,X_GEAR}; for(unsigned i=0;i<sizeof X/sizeof*X;i++)if(xw[X[i]]<r)xw[X[i]]=r; }
static void fuel_update(const Car*c){ int s=fuel_src();
  const Pid*v=&c->pid[0x0D];
  if(v->n&&v->t!=fs_t){ double mph=mi(v->b[0]), dt=v->t-fs_t;
    if(fs_t>=0&&dt>0&&dt<3){ double d=(fs_mph+mph)/2*dt/3600; add_all(d,0,0,0); went_dist(d,(fs_mph+mph)/2); hb_mi+=d; }
    fs_t=v->t; fs_mph=mph; }
  double gps=-1,ft=0;
  if(s==1){ const Pid*f=&c->pid[0x9D]; if(f->n>=2&&f->t!=ff_t){ gps=(f->b[0]*256+f->b[1])*0.02*FUEL_CAL; ft=f->t; } }
  else if(s==2){ const Pid*f=&c->pid[0x10],*l=&c->pid[0x44]; if(f->n>=2&&f->t!=ff_t){ double lam=l->n>=2&&c->t-l->t<5?(l->b[0]*256+l->b[1])*2/65536.0:1; if(lam<0.5)lam=1;
      gps=(f->b[0]*256+f->b[1])/100.0/(14.7*lam)*FUEL_CAL; ft=f->t; } }
  if(gps>=0){ double dt=ft-ff_t;
    if(ff_t>=0&&dt>0&&dt<3){ double g=(ff_gps+gps)/2*dt/G_PER_GAL; add_all(0,g,dt,fs_t>=0&&ft-fs_t<2&&fs_mph<1); went_fuel(g,fs_t>=0&&ft-fs_t<2&&fs_mph<1); hb_gal+=g; hb_s+=dt;
      if(hb_s>=60){ memmove(hist+1,hist,sizeof hist-sizeof*hist); hist[0]=hb_mi<0.05?-1:hb_gal>0?fmin(hb_mi/hb_gal,99.9):99.9; if(hist_n<HIST)hist_n++; hist_seq++; hb_mi=hb_gal=hb_s=0; } }
    ff_t=ft; ff_gps=gps; }
  int live=fs_t>=0&&ff_t>=0&&c->t-fs_t<3&&c->t-ff_t<3;
  if(live){ if(!f_live){ inst_mph=fs_mph; inst_gps=ff_gps; } else { double a=1-exp(-(c->t-inst_t)); inst_mph+=(fs_mph-inst_mph)*a; inst_gps+=(ff_gps-inst_gps)*a; } }
  f_live=live; inst_t=c->t;
  const Pid*L=&c->pid[0x2F],*R=&c->pid[0x0C];
  int eng=R->n>=2&&c->t-R->t<3?(R->b[0]<<8|R->b[1])>0:-1;                                   // engine running: 1, off: 0, not known: -1
  if(L->n&&L->t!=lvl_t){ double p=L->b[0]*100/255.0; lvl=lvl<0?p:lvl+(p-lvl)*(1-exp(-(L->t-lvl_t)/20)); lvl_t=L->t;
    if(++lvl_n==10){ f_dirty=1;                                                                   // 10 readings in: the smoothing has settled
      if(lvl_saved>=0&&lvl-lvl_saved>=FILL_PTS)tank_reset("filled while off",lvl_saved,lvl);       // against the level at switch-off
      lvl_base=lvl_saved>=0&&lvl_saved<lvl?lvl_saved:lvl; }
    if(lvl_n>=10){ int stopped=fs_t>=0&&c->t-fs_t<3&&fs_mph<1;
      if(eng!=0||!stopped){ fill_t=-1; if(eng==1)lvl_base=-1; }                                   // running, or rolling: no fill-up
      else if(lvl_base<0||lvl<lvl_base){ lvl_base=lvl; fill_t=-1; }                              // the engine just stopped: the level to beat
      else if(lvl-lvl_base<FILL_PTS)fill_t=-1;
      else if(fill_t<0)fill_t=L->t;
      else if(L->t-fill_t>=20){ tank_reset("filled with the ignition on",lvl_base,lvl); lvl_base=lvl; } } } }   // up for 20 s
static void put_trip(char*b,int n,int*k,const char*name,const Trip*t){ if(*k<n)*k+=snprintf(b+*k,n-*k,"%s %.4f %.5f %.0f %.5f\n",name,t->mi,t->gal,t->s,t->idle_gal); }
// "last" is this trip once it has half a mile (so switching on to sit in the car keeps the real last trip), else
// the one read at start; it shows as LAST after the next start.
int screen_save(char*buf,int max){ if(!f_dirty&&!sp_dirty)return 0; f_dirty=sp_dirty=0; if(lvl_n>=10&&lvl>=0)lvl_saved=lvl;
  int k=snprintf(buf,max,"# fuel totals (tools/screens.c): miles gallons seconds standing-gallons\n");
  put_trip(buf,max,&k,"last",trip[TR_TRIP].mi>=0.5?&trip[TR_TRIP]:&trip[TR_LAST]); put_trip(buf,max,&k,"tank",&trip[TR_TANK]); put_trip(buf,max,&k,"recent",&trip[TR_RECENT]);
  if(lvl_saved>=0&&k<max)k+=snprintf(buf+k,max-k,"level %.1f\n",lvl_saved);
  if(k<max)k+=snprintf(buf+k,max-k,"# engine map (FUEL): row (40 lb-ft) column (500 rpm) kJ-at-the-crank kJ-of-fuel\n");
  for(int i=0;i<EM_R;i++)for(int j=0;j<EM_C;j++)if(em_f[i][j]>0&&k<max)k+=snprintf(buf+k,max-k,"em %d %d %.0f %.0f\n",i,j,em_w[i][j],em_f[i][j]);
  if(k<max)k+=snprintf(buf+k,max-k,"# shift points (BOOST): pedal-floored-%%, then gear bin (250 rpm from 1000) hp psi readings\nshp %.1f\n",sh_pmax);
  for(int g=0;g<6;g++)for(int j=0;j<SH_N;j++)if(sh_n[g][j]>0&&k<max)k+=snprintf(buf+k,max-k,"sh %d %d %.1f %.1f %.1f\n",g+1,j,sh_hp[g][j],sh_psi[g][j],sh_n[g][j]);
  for(int i=0;i<NWALKS;i++)if(WALKS[i].found&&k<max)k+=snprintf(buf+k,max-k,"found %s %03x %04x\n",WALKS[i].key,XREQ[WALKS[i].x].tx,XREQ[WALKS[i].x].did);
  if(sp_n&&k<max)k+=snprintf(buf+k,max-k,"# RADAR places: latitude longitude band GHz times-seen locked-out highest-risk\n");
  for(int i=0;i<sp_n&&k<max;i++)k+=snprintf(buf+k,max-k,"spot %.5f %.5f %s %.4f %d %d %d\n",sp[i].lat,sp[i].lon,sp[i].band,sp[i].ghz,sp[i].n,sp[i].locked,sp[i].maxr);
  return k<max?k:0; }
void screen_load(const char*s){
  while(s&&*s){ Trip t; char nm[8]; double l; memset(&t,0,sizeof t);
    // only the three trip names: "em" and "sh" lines also read as a word and four numbers, and were lost here
    if(sscanf(s,"%7s %lf %lf %lf %lf",nm,&t.mi,&t.gal,&t.s,&t.idle_gal)==5&&(!strcmp(nm,"last")||!strcmp(nm,"tank")||!strcmp(nm,"recent"))){   // older files have a 6th figure (coasting miles, dropped)
      if(!strcmp(nm,"last"))trip[TR_LAST]=t; else if(!strcmp(nm,"tank"))trip[TR_TANK]=t; else trip[TR_RECENT]=t; }
    else if(sscanf(s,"level %lf",&l)==1)lvl_saved=l;
    else if(!strncmp(s,"em ",3)){ int i,j; double w,f; if(sscanf(s+3,"%d %d %lf %lf",&i,&j,&w,&f)==4&&i>=0&&i<EM_R&&j>=0&&j<EM_C){ em_w[i][j]=w; em_f[i][j]=f; } }
    else if(!strncmp(s,"shp ",4)){ double b; if(sscanf(s+4,"%lf",&b)==1)sh_pmax=b; }
    else if(!strncmp(s,"shk ",4)){ double a,b; if(sscanf(s+4,"%lf %lf",&a,&b)==2)sh_pmax=b; }        // older: mph per rpm before it
    else if(!strncmp(s,"sh ",3)){ int g,j; double h,p,n; if(sscanf(s+3,"%d %d %lf %lf %lf",&g,&j,&h,&p,&n)==5&&g>=1&&g<=6&&j>=0&&j<SH_N){ sh_hp[g-1][j]=h; sh_psi[g-1][j]=p; sh_n[g-1][j]=n; } }
    else if(!strncmp(s,"spot ",5)&&sp_n<SP_N){ Spot*q=&sp[sp_n]; memset(q,0,sizeof*q); q->seen=-1e9;
      if(sscanf(s+5,"%lf %lf %7s %f %d %d %d",&q->lat,&q->lon,q->band,&q->ghz,&q->n,&q->locked,&q->maxr)>=6)sp_n++; }                 // an old "steer" line (WHEEL FINDER, removed) is ignored
    else { char key[16]; unsigned tx,did; if(sscanf(s,"found %15s %x %x",key,&tx,&did)==3)for(int i=0;i<NWALKS;i++){ Walk*w=&WALKS[i];
      if(!strcmp(key,w->key))for(int j=0;j<w->n;j++)if(w->c[j][0]==tx&&w->c[j][1]==did){ walk_set(w,j); w->found=1; } } }
    s=strchr(s,'\n'); if(s)s++; } }

// ---------------------------------------------------------------- screen 6: fuel
// Two pages; turning right shows the second, left the first. TOTALS: instant mpg (gallons an hour while standing) with a bar
// against the trip's average, TRIP and TANK totals (LAST and RECENT are kept for the range, not shown), the range
// left in the tank and the mpg of every minute of the trip; press twice to reset TANK by hand. WHERE IT GOES: this
// drive's fuel by what it went to and mpg by speed on the left, a pie of where the fuel goes now on the right.
static int fu_armed, fu_dsel, fu_bar, fu_hist, fu_page, fu_flip; static char fu_k[32][96];   // fu_k: text drawn per slot
static int fu_changed(int i,const char*s){ if(!strcmp(fu_k[i],s))return 0; snprintf(fu_k[i],sizeof fu_k[i],"%s",s); return 1; }
#define FU_ROWS 3
static const int FU_COL[2]={TR_TRIP,TR_TANK}, FU_EDGE[2]={1040,1220};   /* the columns: totals shown, right edges */
#define FU_ROWY(r) (160+(r)*52)                        /* baselines, all rows in the medium font */
static const char*FU_ROW[FU_ROWS]={"MPG","MILES","GALLONS"};
static int fu_x(double mpg){ return 60+(int)(fmin(mpg,60)/60*540); }
#define HB_Y0 428                                      /* the minutes: the 0 mpg line, */
#define HB_H 88                                        /* 60 mpg this much higher, */
#define HB_R 1222                                      /* the newest bar's right edge */
static int hb_y(double m){ return HB_Y0-(int)(fmin(m,60)/60*HB_H); }
#define TP_BX 60                                       /* WHERE IT GOES: the speed bars, one column per band */
#define TP_BW 98
#define TP_BY 396                                      /* their bottom; 70 px is 50 mpg */
static const char*TB_SHORT[TB_N]={"40-50","50-60","60-70","70-80","80+"};
static const char*GO_NAME[4]={"CRUISING","BOOST","IDLING","DRIVETRAIN"};
#define GO_X(i) (60+(i)%2*262)                         /* the drive's legend, two by two; the percents' right edges */
#define GO_R(i) ((i)%2?600:290)
#define GO_Y(i) (192+(i)/2*34)
#define EM_X 704                                       /* the map: left edge, bottom, cell size */
#define EM_Y 404
#define EM_W 40
#define EM_H 32
static int em_x(double rpm){ return EM_X+(int)(fmin(rpm,EM_C*EM_RPM)/EM_RPM*EM_W); }
static int em_y(double nm){ return EM_Y-(int)(fmin(fmax(nm,0),EM_R*EM_NM)/EM_NM*EM_H); }
// efficiency, coloured in whole points from 8% (red) through amber (16%), olive (22%) and light green (28%) to green
// from 34% (the best this engine does is ~38%), so cells a couple of points apart look different
static int eff_lv(double e){ int l=(int)(e*100+0.5); return l<8?8:l>34?34:l; }
static Col lv_col(int l){ static const int S[5]={8,16,22,28,34}, C[5][3]={{196,50,43},{240,160,32},{205,180,60},{130,190,90},{70,190,110}};
  int k=0; while(k<3&&l>S[k+1])k++; double f=(double)(l-S[k])/(S[k+1]-S[k]); f=f<0?0:f>1?1:f;
  return rgb((int)(C[k][0]+(C[k+1][0]-C[k][0])*f),(int)(C[k][1]+(C[k+1][1]-C[k][1])*f),(int)(C[k][2]+(C[k+1][2]-C[k][2])*f)); }
static Col eff_col(double e){ return lv_col(eff_lv(e)); }
static double em_eff_at(double rpm,double nm){ int i=(int)(nm/EM_NM), j=(int)(rpm/EM_RPM); if(i<0||j<0)return -1; if(i>=EM_R)i=EM_R-1; if(j>=EM_C)j=EM_C-1;
  return em_f[i][j]>=60?em_w[i][j]/em_f[i][j]:-1; }
static int em_k[EM_R][EM_C], em_n, em_mx[7], em_my[7]; static char em_key[64];   // each cell's colour as drawn (-1 none, -2 not drawn); the markers as drawn
static Col go_col(int i){ static const int R[4][3]={{70,190,110},{224,69,60},{240,160,32},{150,150,154}}; return rgb(R[i][0],R[i][1],R[i][2]); }   // cruising green, boost red, idling amber, drivetrain grey
static void fuel_enter(void){ for(int i=0;i<32;i++)strcpy(fu_k[i],"\1"); fu_dsel=fu_bar=fu_hist=-1;
  if(fu_page){ header_static("Fuel  >  Where it goes");
    text(&FONT_SML,60,100,"THIS DRIVE",150); text(&FONT_SML,60,300,"MPG BY SPEED",150);
    for(int i=0;i<4;i++){ rect(GO_X(i),GO_Y(i)-15,16,16,go_col(i)); text(&FONT_SML,GO_X(i)+28,GO_Y(i),GO_NAME[i],170); }
    for(int b=0;b<TB_N;b++)text_c(&FONT_SML,TP_BX+b*110+TP_BW/2,432,TB_SHORT[b],130);
    rect(630,70,610,376,PANEL); text(&FONT_SML,650,104,"ENGINE EFFICIENCY",150);
    for(int i=0;i<EM_R;i++)for(int j=0;j<EM_C;j++)em_k[i][j]=-2; em_n=0; em_key[0]=1;
    text(&FONT_SML,646,EM_Y-EM_R*EM_H-8,"LB-FT",130);
    for(int t=100;t<=300;t+=100){ char v[8]; snprintf(v,sizeof v,"%d",t); text_r(&FONT_SML,EM_X-10,em_y(t/0.737562)+8,v,130); }
    text(&FONT_SML,646,432,"RPM",130); for(int k=2;k<=6;k+=2){ char t[8]; snprintf(t,sizeof t,"%d000",k); text_c(&FONT_SML,em_x(k*1000),432,t,130); }
    text(&FONT_SML,60,472,"TURN LEFT: TOTALS",110); return; }
  header_static("Fuel");
  text(&FONT_SML,60,100,"INSTANT",150);
  for(int m=0;m<=60;m+=20){ char b[8]; snprintf(b,sizeof b,"%d",m); rect(fu_x(m)-1,344,2,8,OFF); text_c(&FONT_SML,fu_x(m),372,b,130); }
  rect(60,388,540,58,PANEL); text(&FONT_SML,76,424,"RANGE",150); text(&FONT_SML,384,424,"FUEL",150);
  rect(630,70,610,212,PANEL); for(int r=0;r<FU_ROWS;r++)text(&FONT_SML,646,FU_ROWY(r)-8,FU_ROW[r],150);
  rect(630,290,610,156,PANEL); }
static int fuel_input(int code){
  if(code==IN_LEFT||code==IN_RIGHT||code==IN_TILT_LEFT||code==IN_TILT_RIGHT){ int p=code==IN_RIGHT||code==IN_TILT_RIGHT;
    fu_armed=0; if(p!=fu_page){ fu_page=p; fu_flip=1; } return 1; }
  if(code==IN_PRESS&&fu_page)return 1;
  if(code==IN_PRESS){ if(!fu_armed)fu_armed=1; else { fu_armed=0; tank_reset("by hand",lvl,lvl); } return 1; }
  if(code==IN_RELEASE)return 1;
  if(code==IN_BACK&&fu_armed){ fu_armed=0; return 1; }
  return 0; }
static void trip_cells(const Trip*t,char v[FU_ROWS][20]){ double m=trip_mpg(t);
  if(m>=0)snprintf(v[0],20,"%.1f",m); else strcpy(v[0],"--");
  snprintf(v[1],20,"%.1f",t->mi); snprintf(v[2],20,"%.2f",t->gal); }
// a pie of n shares, clockwise from the top, one row of runs at a time
// one cell of the map: coloured by its measured efficiency, dark until it has a few seconds of data
static int em_cell(int i,int j,int force){ int lv=em_f[i][j]>=60?eff_lv(em_w[i][j]/em_f[i][j]):-1; if(!force&&lv==em_k[i][j])return 0; em_k[i][j]=lv;
  int x=EM_X+j*EM_W, y=EM_Y-(i+1)*EM_H; rect(x,y,EM_W,EM_H,PANEL); rect(x+1,y+1,EM_W-3,EM_H-3,lv<0?OFF:eff_col(em_w[i][j]/em_f[i][j])); return 1; }
static void em_cells_at(int x0,int y0,int x1,int y1){ for(int i=0;i<EM_R;i++)for(int j=0;j<EM_C;j++){ int x=EM_X+j*EM_W, y=EM_Y-(i+1)*EM_H;
  if(x<x1&&x+EM_W>x0&&y<y1&&y+EM_H>y0)em_cell(i,j,1); } }
static int badge(const Font*f,int x,int yb,const char*s,Col c,int right);
#define DARK0 rgb(8,10,14)
static void split_draw(const Car*c){ char b[96];
  double g=tp_gal, part[4]={tp_cruise_gal,tp_boost_gal,tp_idle_gal,tp_dt_gal};          // where this drive's fuel went
  int w[4]={0,0,0,0}; if(g>0.002){ int s=0; for(int i=0;i<3;i++){ w[i]=(int)(part[i]/g*540+0.5); s+=w[i]; } w[3]=540-s; if(w[3]<0)w[3]=0; }
  snprintf(b,sizeof b,"%d %d %d %d",w[0],w[1],w[2],w[3]);
  if(fu_changed(0,b)){ if(g<=0.002)rect(60,116,540,40,OFF); else { int x=60; for(int i=0;i<4;i++){ rect(x,116,w[i],40,go_col(i)); x+=w[i]; } } }
  for(int i=0;i<4;i++){ if(g>0.002)snprintf(b,sizeof b,"%.0f%%",part[i]/g*100); else strcpy(b,"--");
    if(fu_changed(1+i,b)){ rect(GO_R(i)-64,GO_Y(i)-22,66,28,BG); text_r(&FONT_SML,GO_R(i),GO_Y(i),b,220); } }
  double best=-1; for(int k=0;k<TB_N;k++){ double m=tb_mpg_min(k,0.2); if(m>best)best=m; }             // mpg by speed
  for(int k=0;k<TB_N;k++){ double m=tb_mpg_min(k,0.2); int h=m<0?0:(int)(fmin(m,50)/50*70); if(m>=0&&h<4)h=4;
    snprintf(b,sizeof b,"%d %d %d",h,m<0?-1:(int)(m+0.5),m>=0&&m>=best-2);
    if(fu_changed(5+k,b)){ int x=TP_BX+k*110; rect(x,305,TP_BW,TP_BY-305+2,BG);
      if(m<0){ rect(x,TP_BY-4,TP_BW,4,OFF); text_c(&FONT_SML,x+TP_BW/2,TP_BY-14,"--",110); }
      else { char v[8]; snprintf(v,sizeof v,"%.0f",m); rect(x,TP_BY-h,TP_BW,h,m>=best-2?GRN:AMB); text_c(&FONT_SML,x+TP_BW/2,TP_BY-h-8,v,220); } } }
  // what the car is doing now, lit up: a white frame round its legend square, and a bar under the speed band
  int now=-1, dtn=0, band=-1;
  if(f_live){ now=inst_mph<1?2:tp_psi!=NOVAL&&tp_psi>0.5?1:0; dtn=now!=2&&en_ok>0&&en_dt>=0.03; band=now==2?-1:tb_of(inst_mph); }
  snprintf(b,sizeof b,"%d %d",now,dtn);
  if(fu_changed(11,b))for(int i=0;i<4;i++){ int on=i==3?dtn:i==now; rect(GO_X(i)-4,GO_Y(i)-19,24,24,on?WHT:BG); rect(GO_X(i),GO_Y(i)-15,16,16,go_col(i)); }
  snprintf(b,sizeof b,"%d",band);
  if(fu_changed(12,b))for(int k=0;k<TB_N;k++){ int x=TP_BX+k*110; rect(x,TP_BY+6,TP_BW,5,k==band?WHT:BG); }
  // the engine now: its efficiency, and a dot on the map
  if(en_ok>0)snprintf(b,sizeof b,"%.0f%%",en_eff*100); else strcpy(b,en_ok<0?"NO FUEL":"--");
  if(fu_changed(10,b)){ rect(940,70,300,52,PANEL); if(en_ok>0)badge(&FONT_MED,1224,114,b,eff_col(en_eff),1); else text_r(&FONT_SML,1222,104,b,en_ok<0?220:110); }
  int redrawn=0; for(int i=0;i<EM_R;i++)for(int j=0;j<EM_C;j++)redrawn|=em_cell(i,j,0);
  // Where each gear would put the engine at this speed and power: rpm by the gear ratios, torque by the same power over
  // that rpm. A numbered disc per gear, coloured by the map there (grey: not measured yet); the gear the car is in white,
  // the best measured one ringed in white when it beats it by 2 points. Gears under 1000 or over 6300 rpm, or past the
  // map's torque, are left out. Without the gear, a plain dot where the engine is.
  int mx[7],my[7],mg[7],ml[7],n=0,bg=-1,cu=-1; double be=-1,ce=-1;      // ml: colour level, -1 grey, 5 white
  if(en_ok&&en_rpm>=300){
    if(en_ok>0&&en_gear&&en_nm>0){ double p=en_nm*en_rpm;
      for(int g=1;g<=6;g++){ double rp=en_rpm*GR[g-1]/GR[en_gear-1], t=p/rp; if(g!=en_gear&&(rp<1000||rp>6300||t>EM_R*EM_NM))continue;
        double e=em_eff_at(rp,t); mx[n]=em_x(rp); my[n]=em_y(t); mg[n]=g; ml[n]=g==en_gear?5:e<0?-1:eff_lv(e);
        if(g==en_gear){ cu=n; ce=e; } else if(e>be){ be=e; bg=n; } n++; }
      if(bg>=0&&ce>=0&&be<ce+0.02)bg=-1; }
    else { mx[0]=em_x(en_rpm); my[0]=em_y(fmax(0,en_nm)); mg[0]=0; ml[0]=en_ok>0?5:-1; n=1; } }
  int k=0; for(int m=0;m<n;m++){ mx[m]=mx[m]<EM_X+15?EM_X+15:mx[m]>EM_X+EM_C*EM_W-16?EM_X+EM_C*EM_W-16:mx[m];
    my[m]=my[m]>EM_Y-15?EM_Y-15:my[m]<EM_Y-EM_R*EM_H+15?EM_Y-EM_R*EM_H+15:my[m];
    k+=snprintf(b+k,sizeof b-k,"%d,%d,%d,%d%s;",mx[m]/3,my[m]/3,mg[m],ml[m],m==bg?"*":""); }
  if(!n)strcpy(b,"-"); (void)cu;
  if(redrawn||strcmp(b,em_key)){ snprintf(em_key,sizeof em_key,"%s",b);
    for(int m=0;m<em_n;m++)em_cells_at(em_mx[m]-15,em_my[m]-15,em_mx[m]+16,em_my[m]+16);
    for(int m=0;m<n;m++){ int x=mx[m],y=my[m];
      if(!mg[m]){ disc(x,y,11,DARK0); disc(x,y,8,ml[m]==5?WHT:GRY); continue; }
      disc(x,y,15,m==bg?WHT:DARK0); disc(x,y,12,ml[m]==5?WHT:ml[m]<0?GRY:lv_col(ml[m]));
      char t[4]; snprintf(t,sizeof t,"%d",mg[m]); text_c(&FONT_SML,x,y+8,t,16); }
    em_n=n; memcpy(em_mx,mx,sizeof mx); memcpy(em_my,my,sizeof my); }
  header(c); }
static void fuel_draw(const Car*c){ char b[96],u[8],sub[48];
  if(fu_flip){ fu_flip=0; fuel_enter(); }
  if(fu_page){ split_draw(c); return; }
  double dm=trip_mpg(&trip[TR_TRIP]), gph=inst_gps*3600/G_PER_GAL, mpg=-1;
  if(!f_live){ strcpy(b,"--.-"); strcpy(u,"MPG"); strcpy(sub,c->have?"WAITING FOR SPEED AND FUEL RATE":"NO ENGINE DATA"); }
  else if(inst_mph<2){ snprintf(b,sizeof b,"%.2f",gph); strcpy(u,"GAL/H"); strcpy(sub,"STANDING"); }
  else if(gph<0.02){ strcpy(b,"99.9"); strcpy(u,"MPG"); strcpy(sub,"NO FUEL"); mpg=99.9; }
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
  if(ds!=fu_dsel){ fu_dsel=ds; static const char*HD[2]={"TRIP","TANK"};
    for(int i=0;i<2;i++){ int sel=FU_COL[i]==TR_TANK&&fu_armed, e=FU_EDGE[i]; rect(e-122,78,136,36,sel?AMB:PANEL); text_r(&FONT_SML,e,104,sel?"RESET?":HD[i],sel?16:150); }
  }
  strcpy(b,fu_armed?"\2PRESS AGAIN TO RESET TANK.  BACK CANCELS":"TANK RESETS AT A FILL-UP, OR PRESS TWICE");   // the line at the bottom: \2 reset
  if(fu_changed(30,b)){ rect(0,450,W,30,BG); text(&FONT_SML,60,472,*b==2?b+1:b,*b==2?220:110); }
  for(int i=0;i<2;i++){ char v[FU_ROWS][20]; trip_cells(&trip[FU_COL[i]],v); int e=FU_EDGE[i];  // the totals
    for(int rr=0;rr<FU_ROWS;rr++)if(fu_changed(5+i*FU_ROWS+rr,v[rr])){ rect(e-150,FU_ROWY(rr)-42,164,50,PANEL); text_r(&FONT_MED,e,FU_ROWY(rr),v[rr],rr?200:235); } }
  if(hist_seq!=fu_hist){ fu_hist=hist_seq; rect(640,296,594,146,PANEL);           // mpg for every minute, newest at the right, on an mpg scale
    text(&FONT_SML,646,314,"MPG",150);
    for(int m=0;m<=60;m+=20){ char t[4]; int y=hb_y(m); snprintf(t,sizeof t,"%d",m); text_r(&FONT_SML,712,y+8,t,130); rect(722,y,HB_R-722,1,OFF); }
    for(int i=0;i<hist_n;i++){ int x=HB_R-(i+1)*16; double m=hist[i];
      if(m<0)rect(x,HB_Y0-3,13,4,OFF); else { int h=HB_Y0-hb_y(m); if(h<4)h=4; rect(x,HB_Y0-h+1,13,h,dm<0||m>=dm?GRN:AMB); } } }
  header(c); }

// ---------------------------------------------------------------- screen 7: car
// The car's health on one page: tire pressures and temperatures, oil level, fuel trim, oil temperature and pressure, coolant,
// battery, fuel, odometer, transmission fluid, outside, and the check engine light with the trouble codes (read once, on the
// first visit). Press opens CODES. A tile whose request is not known yet (OIL LEVEL, did 0 in XREQ[]) is left out
// and the tiles after it close up; there are 8 slots, so once OIL LEVEL is found the last tile (OUTSIDE) drops off.
static char ca_k[16][48]; static int car_read;
static int ca_changed(int i,const char*s){ if(!strcmp(ca_k[i],s))return 0; snprintf(ca_k[i],sizeof ca_k[i],"%s",s); return 1; }
enum { CV_OIL_LEVEL, CV_TRIM, CV_OIL_TEMP, CV_COOLANT, CV_BATTERY, CV_FUEL, CV_MILEAGE, CV_TRANS, CV_OUTSIDE, CV_N };
static const int CV_NEED[CV_N]={X_OIL_LEVEL,-1,X_OIL_TEMP,-1,-1,-1,X_ODO,-1,-1};   // the mode 22 value each tile needs
static int ct_pos[CV_N];                                                              // slot of each tile; -1: left out
#define CT_X(i) (520+ct_pos[i]%2*355)
#define CT_Y(i) (72+ct_pos[i]/2*78)
#define CT_W 345
#define CT_H 70
static const char*CT_NAME[CV_N]={"OIL LEVEL","FUEL TRIM","OIL","COOLANT","BATTERY","FUEL","MILEAGE","TRANS FLUID","OUTSIDE"};
static const int TIRE_X[4]={205,335,205,335}, TIRE_Y[4]={140,140,280,280};
#define OIL_MIN 55
#define OIL_MAX 78
static int oil_x(int x,double mm){ double f=(mm-48)/(85-48); if(f<0)f=0; if(f>1)f=1; return x+16+(int)(f*(CT_W-32)); }   // dipstick drawn from 48 to 85 mm
static void open_codes(void);
static void car_layout(void){ int n=0; for(int i=0;i<CV_N;i++)ct_pos[i]=(CV_NEED[i]<0||XREQ[CV_NEED[i]].did)&&n<8?n++:-1; }
static void car_enter(void){ header_static("Car"); for(int i=0;i<16;i++)strcpy(ca_k[i],"\1"); car_layout();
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
    if(ca_changed(CV_N+k,k2)){ rect(TIRE_X[k],TIRE_Y[k],20,54,p<0?PANEL:p<28?RED:p<32||p>42?AMB:GRN);
      rect(left?60:365,yb-40,left?135:150,74,BG);
      if(left){ text_r(&FONT_MED,xt,yb,b,p>=0?235:110); text_r(&FONT_SML,xt,yb+27,u,150); } else { text(&FONT_MED,xt,yb,b,p>=0?235:110); text(&FONT_SML,xt,yb+27,u,150); } } }
  if(ct_pos[CV_OIL_LEVEL]>=0){ int ok=xfresh(c,X_OIL_LEVEL); double mm=ok?c->x[X_OIL_LEVEL].b[0]:-1;      // oil level. A = mm is a guess until the request is found
    int running=fresh(c,0x0C)&&c->pid[0x0C].n>=2&&(c->pid[0x0C].b[0]<<8|c->pid[0x0C].b[1])>0;              // the manual reads it engine off
    if(ok)snprintf(b,sizeof b,"%.0f MM%s",mm,running?"  ENGINE ON":mm<OIL_MIN?"  LOW":mm>OIL_MAX?"  HIGH":""); else strcpy(b,"--");
    if(ca_changed(CV_OIL_LEVEL,b)){ int x=CT_X(CV_OIL_LEVEL),y=CT_Y(CV_OIL_LEVEL); rect(x+180,y+6,CT_W-186,28,PANEL); text_r(&FONT_SML,x+CT_W-16,y+28,b,ok?220:110);
      rect(x+16,y+42,CT_W-32,16,OFF); if(ok)rect(x+16,y+42,oil_x(x,mm)-x-16,16,mm<OIL_MIN||mm>OIL_MAX?AMB:GRN);
      rect(oil_x(x,OIL_MIN)-1,y+38,3,24,WHT); rect(oil_x(x,OIL_MAX)-1,y+38,3,24,WHT); } }
  if(fresh(c,0x07)){ snprintf(b,sizeof b,"%+.0f",(c->pid[0x07].b[0]-128)*100/128.0);                     // long-term fuel trim: how far the engine computer
    if(fresh(c,0x06))snprintf(u,sizeof u,"NOW %+.0f%%",(c->pid[0x06].b[0]-128)*100/128.0); else *u=0;   // has learnt to correct the fuel; past +-10%: a leak,
    car_val(CV_TRIM,b,"%",u,235); } else car_val(CV_TRIM,"--","","",110);                                 // a sensor or an injector
  { const Pid*p=&c->x[X_OIL_P];                                                                          // oil: temperature, pressure under it
    if(xfresh(c,X_OIL_P)&&p->n>=2)snprintf(u,sizeof u,"%.0f PSI",(p->b[0]*256+p->b[1])/100.0*14.5038); else *u=0;
    if(xfresh(c,X_OIL_TEMP)&&c->x[X_OIL_TEMP].n>=2){ snprintf(b,sizeof b,"%.0f",degf((c->x[X_OIL_TEMP].b[0]*256+c->x[X_OIL_TEMP].b[1])/100.0-40)); car_val(CV_OIL_TEMP,b,"~F",u,235); }
    else car_val(CV_OIL_TEMP,"--","",u,110); }
  if(fresh(c,0x05)){ snprintf(b,sizeof b,"%.0f",degf(c->pid[0x05].b[0]-40)); car_val(CV_COOLANT,b,"~F","",235); } else car_val(CV_COOLANT,"--","","",110);
  { const Pid*d=&c->pid[0x42],*bv=&c->x[X_BATT_V],*bi=&c->x[X_BATT_I]; int soc=xfresh(c,X_BATT_SOC)?c->x[X_BATT_SOC].b[0]:-1, n=0;   // battery
    double v=xfresh(c,X_BATT_V)&&bv->n>=2?(bv->b[0]*256+bv->b[1])/1000.0:fresh(c,0x42)&&d->n>=2?(d->b[0]*256+d->b[1])/1000.0:-1;   // its own voltage, else the engine computer's
    *u=0; if(soc>=0)n=snprintf(u,sizeof u,"%d%%",soc);
    if(xfresh(c,X_BATT_I)&&bi->n>=3)snprintf(u+n,sizeof u-n,"%s%+.1f A",n?"  ":"",(bi->b[0]<<16|bi->b[1]<<8|bi->b[2])/1000.0-2000);
    if(v>=0){ snprintf(b,sizeof b,"%.1f",v); car_val(CV_BATTERY,b,"V",u,235); } else car_val(CV_BATTERY,"--","",u,110); }
  { double r=range_mi(); if(r>=0)snprintf(u,sizeof u,"RANGE %.0f MI",r); else *u=0;                       // fuel: level, range
    if(lvl>=0){ snprintf(b,sizeof b,"%.0f",lvl); car_val(CV_FUEL,b,"%",u,235); } else car_val(CV_FUEL,"--","",u,110); }
  if(xfresh(c,X_ODO)&&c->x[X_ODO].n>=3){ const uint8_t*o=c->x[X_ODO].b; snprintf(b,sizeof b,"%.0f",mi(o[0]<<16|o[1]<<8|o[2])); car_val(CV_MILEAGE,b,"","",235); } else car_val(CV_MILEAGE,"--","","",110);
  if(c->tile[T_TRANS]!=NOVAL){ snprintf(b,sizeof b,"%d",c->tile[T_TRANS]); car_val(CV_TRANS,b,"~F","",235); } else car_val(CV_TRANS,"--","","",110);   // the header's (W_TEMPS)
  { double o=outside_c(c,5); if(!isnan(o)){ snprintf(b,sizeof b,"%.0f",degf(o)); car_val(CV_OUTSIDE,b,"~F","",235); } else car_val(CV_OUTSIDE,"--","","",110); }
  { int l=fresh(c,0x01)?c->pid[0x01].b[0]:-1; char cs[48];                                     // check engine light and codes
    if(dtc_busy)strcpy(cs,"READING CODES...");
    else if(c->dtc_state==DTC_FAILED)strcpy(cs,"COULD NOT READ THE CODES");
    else if(c->dtc_state!=DTC_DONE)strcpy(cs,"");
    else if(!c->dtc_n)strcpy(cs,"NO CODES");
    else { int n=snprintf(cs,sizeof cs,"%d CODE%s:",c->dtc_n,c->dtc_n==1?"":"S"); for(int i=0;i<c->dtc_n&&i<3;i++){ char d[8]; fmt_dtc(d,sizeof d,c->dtc[i].code); n+=snprintf(cs+n,sizeof cs-n," %s",d); }
      if(c->dtc_n>3)snprintf(cs+n,sizeof cs-n," +%d",c->dtc_n-3); }
    snprintf(b,sizeof b,"%d|%s",l,cs);
    if(ca_changed(CV_N+4,b)){ rect(64,394,1152,48,PANEL); rect(76,404,28,28,l<0?OFF:l&0x80?AMB:GRN);
      text(&FONT_MED,122,436,l<0?"CHECK ENGINE --":l&0x80?"CHECK ENGINE ON":"CHECK ENGINE OFF",l<0?110:235);
      text_r(&FONT_SML,1204,428,cs,c->dtc_n?235:150); } }
  header(c); }
static int car_wants(uint8_t*want,uint8_t*xw){ static const uint8_t P[]={0x01,0x05,0x06,0x07,0x0C,0x2F,0x42,0x46}; for(unsigned i=0;i<sizeof P;i++)want[P[i]]=R_SLOW; xw[X_OUT_T]=R_SLOW;
  for(int i=0;i<X_STEER;i++)xw[i]=R_SLOW; return 0; }                                   // not DOOM's

// ---------------------------------------------------------------- the steering wheel and the brake (DOOM)
// Steering: 730 22 3302 (XREQ[X_STEER]); degrees from its straight and half-left readings (ST_CENTRE, ST_LEFT),
// + = left. Brake: five candidates from OBDb's sibling models. Which one is real is learned from the first presses: a switch
// counts once it has shown two values (the one it shows most is "off"), the pressure once it has risen 100 counts
// above its lowest. Any learned candidate that is on fires.
static const int BRAKES[5]={X_BRAKE_P,X_BRAKE_SW,X_BRAKE_LT,X_BOO,X_BPA};
typedef struct { int a, b, na, nb, lo, hi, n; } Learn;          // switch: its two values and how often each; pressure: lowest, highest
static Learn br_l[5];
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
  const Pid*s=&c->x[X_STEER]; cw_have=s->n>=2&&c->t-s->t<=1;
  if(cw_have)cw_deg=((s->b[0]<<8|s->b[1])-ST_CENTRE)*180.0/(ST_LEFT-ST_CENTRE);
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
static void doom_enter(void){ header_static("Doom"); for(int i=0;i<12;i++)strcpy(dm_k[i],"\1"); dm_shown_seq=-1; dm_lut=0;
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
  dirt(DM_X,DM_Y,2*DOOM_W,2*DOOM_H);
  for(int y=0;y<DOOM_H;y++){ const uint8_t*s=dm_pix+y*DOOM_W; uint8_t*y0=Y+(DM_Y+2*y)*W+DM_X,*y1=y0+W,*u=U+(DM_Y/2+y)*(W/2)+DM_X/2,*v=V+(DM_Y/2+y)*(W/2)+DM_X/2;
    for(int x=0;x<DOOM_W;x++){ uint8_t l=dm_ly[s[x]]; y0[2*x]=y0[2*x+1]=y1[2*x]=y1[2*x+1]=l; uint8_t*g0=BGY+(y0-Y)+2*x; g0[0]=g0[1]=g0[W]=g0[W+1]=l; u[x]=dm_lu[s[x]]; v[x]=dm_lv[s[x]]; } } }
static void dm_box(const char*a,const char*b,Col c){ rect(DM_X,DM_Y,640,400,BG); rrect(DM_X+20,DM_Y+130,600,140,12,c);
  text_c(&FONT_MED,DM_X+320,DM_Y+192,a,235); text_c(&FONT_SML,DM_X+320,DM_Y+238,b,200); }
static void doom_draw(const Car*c){ char b[48];
  const char*msg=cv_moving?"PARKED ONLY":dm_status==DOOM_NO_WAD?"NO DOOM1.WAD ON THE STICK":dm_status==DOOM_NO_PROGRAM?"NO DOOM PROGRAM ON THE STICK":
                 dm_status==DOOM_EXITED?"DOOM QUIT":dm_status!=DOOM_RUNNING||!dm_seq?"STARTING DOOM...":0;
  if(msg){ const char*sub=cv_moving?"THE GAME WAITS UNTIL THE CAR STOPS":dm_status==DOOM_NO_WAD?"PUT DOOM1.WAD ON THE STICK, PRESS":
                 dm_status==DOOM_NO_PROGRAM?"RUN STICK/MAKE_STICK.SH AGAIN":dm_status==DOOM_EXITED?"PRESS TO START AGAIN":"LOADING THE WAD";
    if(dm_changed(0,msg)){ dm_box(msg,sub,cv_moving?RED:PANEL); dm_shown_seq=-1; } }
  else { dm_k[0][0]=1; if(dm_seq!=dm_shown_seq){ doom_blit(); dm_shown_seq=dm_seq; } }
  static const char*G[4]={"BACK","STOP","WALK","RUN"}; snprintf(b,sizeof b,"%d|%d",dm_gear,!!(dm_state&DS_LEVEL));      // top to bottom: RUN .. BACK
  if(dm_changed(1,b)){ rect(40,130,260,200,BG); for(int i=3;i>=0;i--){ int y=130+(3-i)*48, on=i==dm_gear&&(dm_state&DS_LEVEL);
      if(on)rrect(40,y,170,42,8,i==0?AMB:i==3?RED:i==2?GRN:OFF); text(&FONT_MED,54,y+35,G[i],on?(i==1?235:16):90); } }
  if(dm_state&DS_LEVEL)snprintf(b,sizeof b,"%d%%",dm_health); else strcpy(b,"--");
  if(dm_changed(2,b)){ rect(40,378,260,60,BG); text(&FONT_MED,40,426,b,dm_health<25&&(dm_state&DS_LEVEL)?235:200); }
  if(cw_have)snprintf(b,sizeof b,"%+.0f~",fabs(cw_deg)<2?0:5*round(cw_deg/5)); else strcpy(b,(c->xdead>>X_STEER&1)?"NO ANSWER":"--");
  if(dm_changed(3,b)){ rect(990,130,280,60,BG); text(cw_have?&FONT_MED:&FONT_SML,990,cw_have?176:166,b,cw_have?200:110); }
  snprintf(b,sizeof b,"%03X 22 %04X",XREQ[X_STEER].tx,XREQ[X_STEER].did);
  if(dm_changed(4,b)){ rect(990,184,280,34,BG); text(&FONT_SML,990,206,b,110); }
  int learned=brake_learned(), dead_b=1; for(int k=0;k<5;k++)if(!(c->xdead>>BRAKES[k]&1))dead_b=0;
  strcpy(b,cb_on?"FIRE":learned?"OFF":cb_have?"PRESS IT ONCE":dead_b?"NOT FOUND":"--");
  if(dm_changed(5,b)){ rect(990,280,280,60,BG); if(cb_on)rrect(990,284,150,52,8,RED);
    text(cb_on||learned?&FONT_MED:&FONT_SML,cb_on?1002:990,cb_on||learned?326:316,b,cb_on?235:cb_have?200:110); }
  snprintf(b,sizeof b,"%s",learned&&cb_src>=0?(const char*[]){"760 22 2B0D","726 22 DA05","760 22 2B00","7E0 22 1101","7E0 22 A211"}[cb_src]:"");
  if(dm_changed(6,b)){ rect(990,344,280,34,BG); text(&FONT_SML,990,366,b,110); }
  header(c); }

// ---------------------------------------------------------------- screen 10: power (drivetrain and powertrain)
// Two pages in the manner of an energy monitor, both with the front of the car at the left; turning the knob flips
// between them.
// DRIVETRAIN: the car from above. Engine torque and power, the gear, the torque converter (locked or slipping), the
// rear coupling (i-ACTIV AWD's clutch ahead of the rear diff: there is no transfer case), the four wheels rolling and
// the split front/rear. Shafts carrying torque move: green driving, blue engine braking.
// POWERTRAIN: the intake as pipes (air box, turbo, intercooler, throttle, engine), the exhaust, and the radiator with
// its fan. Pipes and temperatures are coloured: intake against the outside air (green within 10 F, amber to 25 F,
// red above), charge air green under 105 F (where the engine starts pulling timing), amber, red above 130 F (where
// the air-to-water intercooler's pump is at its maximum).
// Requests: X_GEAR..X_FAN in XREQ, and mode 01. Whatever the car does not give shows --.
// The rear share is a guess until it is measured: coupling duty times COUPLING_SHARE (i-ACTIV sends at most about half).
#define COUPLING_SHARE 0.5
#define COUPLING_ON 10.0       /* duty % from which the rear counts as driven; i-ACTIV may keep a small preload. Check against logs */
// Without the lock-up flag (X_TCC): locked below this much slip. On the road the lock-up holds hard (2026-12-09: it feels locked while 200 rpm showed
// accelerating), so what remains is reading skew: engine rpm (7E0) and turbine speed (7E1) are sampled inside two
// modules at moments up to a few tenths of a second apart, worth ~200 rpm at normal acceleration. The threshold is
// LOCK_SLIP, or LOCK_FRAC of rpm, plus LOCK_LAG seconds of the rpm's rate of change. The slip is smoothed (LOCK_TAU)
// and LOCKED shows after it has stayed under the threshold for LOCK_HOLD s. An open converter slips 500+ rpm.
#define LOCK_SLIP 150.0
#define LOCK_FRAC 0.06
#define LOCK_LAG 0.3
#define LOCK_TAU 0.6
#define LOCK_HOLD 1.0
static int pw_page, pw_flip; static char pw_k[24][128];
static int pw_changed(int i,const char*s){ if(!strcmp(pw_k[i],s))return 0; snprintf(pw_k[i],sizeof pw_k[i],"%s",s); return 1; }
static int pok(const Car*c,int p,int n){ return fresh(c,p)&&c->pid[p].n>=n; }
static int xok(const Car*c,int i,int n){ return !(c->xdead>>i&1)&&xfresh(c,i)&&c->x[i].n>=n; }
static int xu16(const Car*c,int i){ return c->x[i].b[0]<<8|c->x[i].b[1]; }
static int xs16(const Car*c,int i){ return (int16_t)(c->x[i].b[0]<<8|c->x[i].b[1]); }
// Engine torque in Nm, the one place hp and torque come from. The engine computer's figure reads low against the dyno;
// TQ_CAL scales it up. fb: fall back to the transmission's torque (X_TQ_ACT) when 01 62/63 are not offered.
#define TQ_CAL 1.05
static double engine_nm(const Car*c,int fb){
  double nm=pok(c,0x62,1)&&pok(c,0x63,2)?(c->pid[0x62].b[0]-125)/100.0*(c->pid[0x63].b[0]*256+c->pid[0x63].b[1]):fb&&xok(c,X_TQ_ACT,2)?xs16(c,X_TQ_ACT)/50.0:NAN;
  return nm*TQ_CAL; }
static Col TYRE, BODY, METAL, DARK, FIN;
static double kmh_mph(double k){ return k*0.621371; }
static int ckey(Col c){ return c.y<<16|c.u<<8|c.v; }

// ---- drawing helpers for the diagrams
static void line(int x0,int y0,int x1,int y1,int t,Col c){ int dx=x1-x0,dy=y1-y0,n=abs(dx)>abs(dy)?abs(dx):abs(dy); if(!n)n=1;
  for(int i=0;i<=n;i++)rect(x0+dx*i/n-t/2,y0+dy*i/n-t/2,t,t,c); }
// a value on a coloured badge (text only touches luma, so the colour is the badge's); dark text on it
static int badge(const Font*f,int x,int yb,const char*s,Col c,int right){ int med=f==&FONT_MED, w=text_w(f,s)+(med?36:20), h=med?48:30, x0=right?x-w:x;
  rrect(x0,yb-(med?40:23),w,h,8,c); text(f,x0+(med?18:10),yb,s,c.y>120?16:235); return x0; }   // dark on light colours, white on red, grey and blue
// a shaft w x h (vertical when h > w) with dashes moving along it: dir +1 right/down, -1 left/up; on 0 still and dim
static void shaft(int x,int y,int w,int h,int dir,int on,Col c){ int len=w>h?w:h, ph=(int)fmod(T*80,24); if(dir<0)ph=23-ph;
  rect(x,y,w,h,on?PANEL:OFF); if(!on)return;
  for(int k=ph-24;k<len;k+=24){ int a=k<0?0:k, b=k+12>len?len:k+12; if(b<=a)continue; if(w>h)rect(x+a,y,b-a,h,c); else rect(x,y+a,w,b-a,c); } }
// icons, about 64 px across, centred on cx,cy: outlines, as the menus' icons
static void ic_engine(int cx,int cy,Col c){ aa_rbox(cx-30,cy-26,52,9,2,3,c); for(int k=0;k<4;k++)aa_line(cx-23+k*12,cy-15,cx-23+k*12,cy-10,3,c);   // valve cover, coils
  aa_rbox(cx-28,cy-9,48,28,3,3,c); aa_rbox(cx-22,cy+19,36,8,2,3,c); aa_ring(cx+27,cy+6,8,3,c); }                     // block, oil pan, pulley
static void ic_gear(int cx,int cy,Col c){ double p[66]; gear_pts(cx,cy,18,26,p); aa_poly(p,33,3,c); aa_ring(cx,cy,8,3,c); }
static void ic_converter(int cx,int cy,Col c,int locked){ aa_ring(cx,cy,26,3,c); aa_ring(cx,cy,10,3,c);
  if(locked){ aa_line(cx-28,cy,cx+28,cy,4,c); aa_line(cx,cy-28,cx,cy+28,4,c); } }                           // locked: the lock-up clutch joins the two halves
static void ic_clutch(int cx,int cy,Col c,int engaged){ int gap=engaged?1:6, w=6*6+5*gap; aa_line(cx-36,cy,cx+36,cy,3,METAL);   // plates on a shaft
  for(int k=0;k<6;k++){ int x=cx-w/2+k*(6+gap)+3, hh=k&1?20:26; aa_line(x,cy-hh,x,cy+hh,k&1?2:4,k&1?METAL:c); } }
static void ic_diff(int cx,int cy){ aa_ring(cx,cy,25,3,METAL); aa_ring(cx,cy,11,3,METAL);
  for(int k=0;k<8;k++){ double a=k*M_PI/4; aa_dot(cx+18*cos(a),cy+18*sin(a),2,METAL); } }
// an icon box: title across the top, the icon at the left, a medium value (and a small unit after it) and a small line
// to the right of the icon. Redrawn only when something in it changed.
enum { IC_NONE, IC_ENGINE, IC_GEAR, IC_CONV, IC_CONV_LOCKED, IC_CLUTCH, IC_CLUTCH_ON };
static void ibox(int i,int x,int y,int w,int h,int icon,Col ic,const char*title,const char*right,const char*big,const char*unit,const char*sub,int ok,Col acc){
  char k[128]; snprintf(k,sizeof k,"%d%d%s|%s|%s|%s|%s|%d|%d",icon,ckey(ic),title,right,big,unit,sub,ok,ckey(acc)); if(!pw_changed(i,k))return;
  rect(x,y,w,h,PANEL); rect(x,y,8,h,acc);
  text(&FONT_SML,x+22,y+30,title,150);
  if(*right&&text_w(&FONT_SML,title)+20+text_w(&FONT_SML,right)<=w-36)text_r(&FONT_SML,x+w-14,y+30,right,ok?220:110);
  int cx=x+54, cy=y+(h+36)/2, tx=icon?x+96:x+22, room=x+w-14-tx;
  switch(icon){ case IC_ENGINE: ic_engine(cx,cy,ic); break; case IC_GEAR: ic_gear(cx,cy,ic); break;
    case IC_CONV: case IC_CONV_LOCKED: ic_converter(cx,cy,ic,icon==IC_CONV_LOCKED); break;
    case IC_CLUTCH: case IC_CLUTCH_ON: ic_clutch(cx,cy,ic,icon==IC_CLUTCH_ON); break; }
  int bw=text_w(&FONT_MED,big), uw=*unit?8+text_w(&FONT_SML,unit):0, by=y+h-(*sub?42:22);
  if(bw+uw<=room){ text(&FONT_MED,tx,by,big,ok?235:110); if(*unit)text(&FONT_SML,tx+bw+8,by,unit,150); }
  else { char t[64]; snprintf(t,sizeof t,"%s %s",big,unit); text(&FONT_SML,tx,by-8,t,ok?235:110); }
  if(*sub)text(&FONT_SML,tx,y+h-14,sub,170); }

// ---- what the drivetrain page shows, decoded once a frame (NAN: not known)
typedef struct { double rpm, nm, hp, slip, tslip, cpl, mph, wh[4]; int gear, lever, tcc; } Dv;
static char lever_ch(int v){ switch(v){ case 10:return 'M'; case 20:return 'L'; case 40: case 46: case 103:return 'D';
  case 50: case 102:return 'N'; case 60: case 101:return 'R'; case 70: case 100:return 'P'; } return 0; }
// engine rpm at time t, from the last few readings: slip compares it with a turbine reading taken at another moment
static double rpm_h[8][2]; static int rpm_hn;
static void rpm_note(const Car*c){ const Pid*p=&c->pid[0x0C]; if(!pok(c,0x0C,2)||(rpm_hn&&rpm_h[(rpm_hn-1)%8][0]==p->t))return;
  rpm_h[rpm_hn%8][0]=p->t; rpm_h[rpm_hn%8][1]=(p->b[0]*256+p->b[1])/4.0; rpm_hn++; }
static double rpm_rate(void){ if(rpm_hn<2)return 0; const double*a=rpm_h[(rpm_hn-2)%8],*b=rpm_h[(rpm_hn-1)%8]; return b[0]>a[0]?(b[1]-a[1])/(b[0]-a[0]):0; }
static double rpm_at(double t){ if(!rpm_hn)return NAN; int n=rpm_hn<8?rpm_hn:8;
  for(int k=1;k<n;k++){ const double*a=rpm_h[(rpm_hn-1-k)%8],*b=rpm_h[(rpm_hn-k)%8];
    if(a[0]<=t&&t<=b[0])return b[0]>a[0]?a[1]+(b[1]-a[1])*(t-a[0])/(b[0]-a[0]):b[1]; }
  const double*l=rpm_h[(rpm_hn-1)%8]; return fabs(t-l[0])<0.3?l[1]:NAN; }
static void dv_read(const Car*c,Dv*d){
  d->rpm=pok(c,0x0C,2)?(c->pid[0x0C].b[0]*256+c->pid[0x0C].b[1])/4.0:NAN;
  d->nm=engine_nm(c,1);
  d->hp=!isnan(d->nm)&&!isnan(d->rpm)?d->nm*d->rpm/7121:NAN;
  rpm_note(c);
  d->slip=xok(c,X_TURBINE,2)?rpm_at(c->x[X_TURBINE].t)-xu16(c,X_TURBINE)/4.0:NAN;
  d->tslip=xok(c,X_TCC_SLIP,2)?xu16(c,X_TCC_SLIP)/1.6385:NAN;
  d->cpl=xok(c,X_COUPLING,2)?fmin(100,xu16(c,X_COUPLING)/15.0):NAN;
  static const int WX[4]={X_WH_FL,X_WH_FR,X_WH_RL,X_WH_RR}; int nw=0; double sum=0;
  for(int i=0;i<4;i++){ d->wh[i]=xok(c,WX[i],1)?kmh_mph(c->x[WX[i]].b[0]):NAN; if(!isnan(d->wh[i])){ sum+=d->wh[i]; nw++; } }
  d->mph=nw==4?sum/4:pok(c,0x0D,1)?mi(c->pid[0x0D].b[0]):NAN;
  d->gear=xok(c,X_GEAR,1)?c->x[X_GEAR].b[0]:pok(c,0xA4,3)&&(c->pid[0xA4].b[0]&1)?c->pid[0xA4].b[2]>>4:-1;
  d->lever=xok(c,X_LEVER,1)?c->x[X_LEVER].b[0]:-1;
  d->tcc=xok(c,X_TCC,1)?c->x[X_TCC].b[0]:-1; }

// ---- the engine now (FUEL's second page, and the DRIVETRAIN share of its drive bar). Efficiency: the crank's power
// (the engine computer's torque, 01 62 x 01 63, x rpm) over the fuel's (fuel rate 01 9D, with FUEL_CAL, x 43.4 kJ/g),
// smoothed over EN_TAU s; each reading also goes into the map cell of its rpm and torque. Drivetrain: the converter
// loses torque x slip (engine rpm minus X_TURBINE) unless X_TCC says locked, and all of the crank's power while standing
// in gear; the rear drive EN_AWD_LOSS of what the coupling sends back (COUPLING_SHARE, the drivetrain page's estimate).
// That loss over the crank's power plus friction (01 8E, % of 01 63) is the share of the fuel it costs. The gauge log
// has an "engine:" line every 60 s with the raw values.
#define EN_LHV 43.4            /* kJ per g of gasoline */
#define EN_AWD_LOSS 0.10       /* the transfer gear and rear diff (two hypoid sets) and the coupling's slip, of what goes back */
#define EN_FRICT_NM 30.0       /* friction when 01 8E is missing or reads below 0 */
#define EN_TAU 1.0
static void engine_update(const Car*c){ static double st=-1, lt=-1;
  const Pid*f=&c->pid[0x9D]; double gps=pok(c,0x9D,2)?(f->b[0]*256+f->b[1])*0.02*FUEL_CAL:NAN;
  Dv d; dv_read(c,&d);
  double dt=st<0?0:fmin(0.5,fmax(0,c->t-st)); st=c->t;
  if(isnan(gps)||isnan(d.rpm)||d.rpm<300||isnan(d.nm)){ en_ok=0; return; }
  en_rpm=d.rpm; en_nm=d.nm;
  if(gps<0.05){ en_ok=-1; return; }                                              // fuel cut: coasting in gear
  double ref=pok(c,0x63,2)?c->pid[0x63].b[0]*256+c->pid[0x63].b[1]:NAN, kw=d.rpm*2*M_PI/60/1000;   // kW per Nm at this rpm
  double fr=pok(c,0x8E,1)&&!isnan(ref)&&c->pid[0x8E].b[0]>=125?(c->pid[0x8E].b[0]-125)/100.0*ref:EN_FRICT_NM;
  double pb=fmax(0,d.nm)*kw, pf=fr*kw, fk=gps*EN_LHV, e=fmin(0.45,pb/fk);
  int roll=!isnan(d.mph)&&d.mph>=1; char lv=d.lever>=0?lever_ch(d.lever):d.gear>10?lever_ch(d.gear):0;
  double conv=0; if(!roll)conv=lv=='P'||lv=='N'?0:pb;                            // standing in gear: all of it churns the converter
  else if(d.tcc!=1&&!isnan(d.slip))conv=pb*fmax(0,fmin(d.slip,d.rpm))/d.rpm;
  double share=isnan(d.cpl)||d.cpl<COUPLING_ON?0:fmin(1,d.cpl/100.0)*COUPLING_SHARE, awd=roll?(pb-conv)*share*EN_AWD_LOSS:0;
  double dts=pb+pf>0?(conv+awd)/(pb+pf):0;
  double a=en_ok<=0?1:1-exp(-dt/EN_TAU);
  en_eff+=(e-en_eff)*a; en_dt+=(dts-en_dt)*a; en_ok=1; en_gear=roll&&d.gear>=1&&d.gear<=6?d.gear:0;
  if(dt>0&&d.nm>0){ int i=(int)(d.nm/EM_NM), j=(int)(d.rpm/EM_RPM); if(i>=EM_R)i=EM_R-1; if(j>=EM_C)j=EM_C-1;
    if(pok(c,0x05,1)&&c->pid[0x05].b[0]-40>=EM_WARM_C){ em_w[i][j]+=pb*dt; em_f[i][j]+=fk*dt;
      if(em_f[i][j]>EM_CAP){ double k=EM_CAP/em_f[i][j]; em_w[i][j]*=k; em_f[i][j]*=k; } } }
  if((lt<0||c->t-lt>=60)&&!*f_event){ lt=c->t;
    snprintf(f_event,sizeof f_event,"engine: rpm %.0f mph %.0f 62 %d 63 %.0f 8e %d fuel %.2fg/s eff %.0f%% tcc %d slip %.0f cpl %.0f gear %d",
      d.rpm,isnan(d.mph)?-1:d.mph,pok(c,0x62,1)?c->pid[0x62].b[0]-125:-999,isnan(ref)?-1:ref,pok(c,0x8E,1)?c->pid[0x8E].b[0]-125:-999,gps,e*100,d.tcc,isnan(d.slip)?-1:d.slip,isnan(d.cpl)?-1:d.cpl,d.gear); } }

// ---- drivetrain layout: front axle at x 140, rear at 1140, the prop shaft along y 255. Seen from above with the nose
// to the left, the car's left side is at the bottom: FL bottom left, FR top left.
#define DT_FX 140
#define DT_RX 1140
#define DT_CY 255
#define DT_TX 695                                                                      /* where the transmission's output meets the prop shaft */
static const int WH_X[4]={DT_FX-60,DT_FX-60,DT_RX-60,DT_RX-60}, WH_Y[4]={396,70,396,70};   // FL FR RL RR
#define WH_PITCH 20
#define WH_PXS 90.0                                                                    /* tread px/s at speed */
static void dt_enter(void){
  rrect(70,122,1140,266,40,BODY);                                                      // the body; the wheels outside it
  ic_diff(DT_FX,DT_CY); ic_diff(DT_RX,DT_CY);                                           // front diff (with the take-off for the prop shaft), rear diff
  text(&FONT_SML,60,472,"TURN RIGHT: POWERTRAIN",110); text_r(&FONT_SML,1220,472,"REAR SHARE IS AN ESTIMATE FROM THE COUPLING",110); }
static void dt_draw(const Car*c){ Dv d; dv_read(c,&d); char r[48],b[48],u[24],s[64];
  // the engine runs: a fresh rpm (the last one stays 5 s, so not after it stops answering); in N or P nothing reaches the wheels
  char lv=d.lever>=0?lever_ch(d.lever):d.gear>10?lever_ch(d.gear):0;
  int run=c->have&&!isnan(d.rpm)&&d.rpm>300&&c->t-c->pid[0x0C].t<2, roll=!isnan(d.mph)&&d.mph>=1, geared=lv!='N'&&lv!='P';
  int drive=run&&roll&&geared&&!isnan(d.nm)&&d.nm>8, brake=run&&roll&&geared&&!isnan(d.nm)&&d.nm<1;    // standing in D the engine makes torque, but none reaches the road. The
  // engine computer never reports negative torque: coasting in gear (fuel cut) it reads 0, so 0 on the move is engine braking
  // what turns, as on an energy monitor: engine to transmission whenever the engine runs; on to the front wheels and
  // along the prop shaft to the coupling whenever the car moves in gear (the fronts are always driven, the prop shaft
  // always turns with them); past the coupling to the rear wheels only while it is engaged. Blue, and backwards, engine braking.
  int fl=run&&roll&&geared, dir=brake?-1:1;
  double share=isnan(d.cpl)?NAN:d.cpl<COUPLING_ON?0:fmin(1,d.cpl/100.0)*COUPLING_SHARE; int rear=fl&&!isnan(share)&&share>0;
  Col fc=brake?VAC:LIVE;
  shaft(478,176,DT_TX-155-478,8,dir,run,fc);                                            // engine -> transmission
  shaft(DT_TX-4,236,8,DT_CY-4-236,dir,fl,fc);                                         // transmission down onto the shaft
  shaft(DT_FX+28,DT_CY-4,DT_TX-4-DT_FX-28,8,-dir,fl,fc);                              // .. forward to the front diff
  shaft(DT_FX-4,114,8,DT_CY-28-114,-dir,fl,fc); shaft(DT_FX-4,DT_CY+28,8,396-DT_CY-28,dir,fl,fc);   // front axle
  shaft(DT_TX+4,DT_CY-4,865-DT_TX-4,8,dir,fl,fc);                                     // .. back to the coupling
  shaft(1090,DT_CY-4,DT_RX-28-1090,8,dir,rear,fc);                                     // coupling -> rear diff
  shaft(DT_RX-4,114,8,DT_CY-28-114,-dir,rear,fc); shaft(DT_RX-4,DT_CY+28,8,396-DT_CY-28,dir,rear,fc);   // rear axle
  // wheels, seen from above: the tread runs forward (left) as they roll, faster with speed, and the tyre turns amber
  // when it turns 2.5 mph or more faster than the slowest (spinning). The step per frame stays under half the tread
  // pitch from 10 frames/s up (WH_PXS), or the tread would seem to run backwards; past ~40 mph they look alike.
  { static double ph[4], wt=-1; double dt=wt<0?0:fmin(0.5,T-wt); wt=T;
    double lo=1e9; for(int i=0;i<4;i++)if(!isnan(d.wh[i])&&d.wh[i]<lo)lo=d.wh[i];
    int back=d.lever>=0&&lever_ch(d.lever)=='R';
    for(int i=0;i<4;i++){ int ok=!isnan(d.wh[i]), spin=ok&&d.wh[i]-lo>=2.5; double v=ok?fmax(0,d.wh[i]):0;
      ph[i]=fmod(ph[i]+(back?-1:1)*WH_PXS*(1-exp(-v/15))*dt+WH_PITCH,WH_PITCH);
      snprintf(s,sizeof s,"%d|%d|%d",ok,spin,(int)ph[i]);
      if(pw_changed(i,s)){ int x=WH_X[i],y=WH_Y[i],p=(int)ph[i]; rrect(x,y,120,44,10,!ok?OFF:spin?AMB:TYRE);
        if(ok)for(int k=-p;k<120;k+=WH_PITCH){ int a=k<8?8:k, e=k+7>112?112:k+7; if(e>a)rect(x+a,y+5,e-a,34,spin?BG:DARK); } } } }
  // engine
  if(!isnan(d.nm))snprintf(b,sizeof b,"%.0f",d.nm*0.737562); else strcpy(b,"--");
  if(!isnan(d.hp))snprintf(s,sizeof s,"%.0f HP",fmax(0,d.hp)); else strcpy(s,"-- HP");
  Col ec=run?fc:OFF;
  ibox(4,178,124,300,112,IC_ENGINE,ec,"ENGINE","",b,"LB-FT",s,!isnan(d.nm),ec);
  // transmission: P, R, N as a letter; otherwise the gear
  r[0]=0; if(lv){ r[0]=lv; r[1]=0; }
  *u=0; if(lv=='P'){ strcpy(b,"P"); strcpy(u,"PARK"); } else if(lv=='R'){ strcpy(b,"R"); strcpy(u,"REVERSE"); } else if(lv=='N'){ strcpy(b,"N"); strcpy(u,"NEUTRAL"); }
  else if(d.gear>0&&d.gear<=10){ snprintf(b,sizeof b,"%d",d.gear); strcpy(u,"GEAR"); } else if(d.gear>=0)snprintf(b,sizeof b,"%02X",d.gear); else { strcpy(b,"--"); strcpy(u,"GEAR"); }
  ibox(5,DT_TX-155,124,310,112,IC_GEAR,run?fc:OFF,"TRANSMISSION",r,b,u,"",d.gear>=0||lv,run?fc:OFF);
  // torque converter: the transmission's lock-up flag (X_TCC); the smoothed slip (LOCK_*) only while the flag is missing.
  // The bottom line shows the transmission's own slip figure (X_TCC_SLIP)
  static double sf=NAN, st=-1, under=-1; static int locked;
  if(!isnan(d.slip)&&run&&c->x[X_TURBINE].t!=st){ double dt=st<0?1:c->x[X_TURBINE].t-st; st=c->x[X_TURBINE].t;
    sf=isnan(sf)?fabs(d.slip):sf+(fabs(d.slip)-sf)*fmin(1,dt/LOCK_TAU); }
  if(isnan(d.slip)||!run)sf=NAN;
  double thr=fmax(LOCK_SLIP,LOCK_FRAC*(isnan(d.rpm)?0:d.rpm))+LOCK_LAG*fabs(rpm_rate());
  if(isnan(sf)||!roll){ locked=0; under=-1; }
  else if(sf<thr){ if(under<0)under=T; if(T-under>=LOCK_HOLD)locked=1; }
  else { under=-1; if(sf>thr*1.5)locked=0; }
  int lk=-1; if(d.tcc>=0&&run)lk=roll&&d.tcc!=0; else if(!isnan(sf)&&run)lk=locked;      // 1E24: 1 locked, 0 open (logs/car57)
  *u=0; if(lk<0)strcpy(b,"--"); else if(lk)strcpy(b,"LOCKED"); else if(!isnan(sf)&&roll){ snprintf(b,sizeof b,"%.0f",sf); strcpy(u,"RPM SLIP"); } else strcpy(b,"OPEN");
  *s=0; if(!roll&&run&&!isnan(d.slip)&&d.gear>=1&&d.gear<=6&&fabs(d.slip)<150)strcpy(s,"IN D: LET GO");   // turbine near engine speed in D (logs/car55)
  if(!isnan(d.tslip)){ char t[24]; snprintf(t,sizeof t,"%sTCM %.0f",*s?"  ":"",d.tslip); if(text_w(&FONT_SML,s)+text_w(&FONT_SML,t)<=238)strcat(s,t); }
    Col cc=lk<0?OFF:lk?LIVE:AMB;
  ibox(6,502,274,348,112,lk>0?IC_CONV_LOCKED:IC_CONV,cc,"TORQUE CONVERTER","",b,u,s,lk>=0,cc);
  // the split, front at the left as on the car, and the road speed
  if(!isnan(d.mph))snprintf(r,sizeof r,"%.0f MPH",d.mph); else strcpy(r,"-- MPH");
  { double rs=isnan(share)||!fl?-1:share; char sl[32],sr[32];
    if(!isnan(d.hp)&&drive&&rs>=0){ snprintf(sl,sizeof sl,"%.0f HP",d.hp*(1-rs)); snprintf(sr,sizeof sr,"%.0f HP",d.hp*rs); }
    else { strcpy(sl,isnan(share)?"NEEDS THE COUPLING":fl?"":"NO DRIVE"); *sr=0; }
    char k[128]; snprintf(k,sizeof k,"%s|%d|%s|%s|%d",r,rs<0?-1:(int)(rs*100),sl,sr,ckey(fc));
    if(pw_changed(7,k)){ int x=178,y=274,w=300,bx=x+22,bw=w-44; rect(x,y,w,112,PANEL); rect(x,y,8,112,rear?fc:OFF);
      text(&FONT_SML,x+22,y+30,"SPLIT",150); text_r(&FONT_SML,x+w-14,y+30,r,isnan(d.mph)?110:220);
      if(rs<0)rect(bx,y+44,bw,34,OFF);
      else { int fw=(int)(bw*(1-rs)); char p[16]; rect(bx,y+44,fw,34,fc); rect(bx+fw,y+44,bw-fw,34,rs>0.005?AMB:OFF);
        snprintf(p,sizeof p,"FRONT %.0f%%",(1-rs)*100); text(&FONT_SML,bx+10,y+69,p,245);   // white on the red (or blue) front
        snprintf(p,sizeof p,bw-fw>130?"REAR %.0f%%":"%.0f%%",rs*100); text_r(&FONT_SML,bx+bw-10,y+69,p,rs<=0.005?200:bw-fw>130?16:245); }   // dark on a wide amber rear
      text(&FONT_SML,bx,y+106,sl,170); text_r(&FONT_SML,bx+bw,y+106,sr,170); } }
  // the coupling
  if(!isnan(d.cpl))snprintf(b,sizeof b,"%.0f",d.cpl); else strcpy(b,"--");
  Col kc=rear?fc:!isnan(d.cpl)?METAL:OFF;
  ibox(8,865,DT_CY-60,225,120,!isnan(d.cpl)&&d.cpl>=COUPLING_ON?IC_CLUTCH_ON:IC_CLUTCH,kc,"REAR COUPLING","",b,"%",c->xdead>>X_COUPLING&1?"NO ANSWER":"",!isnan(d.cpl),kc);
  header(c); }

// ---- powertrain: a picture of the intake. Cone filter (right) -> turbo -> along the top to the intercooler (front, left)
// -> back to the throttle -> engine; exhaust from the engine through the turbine to the catalyst; radiator bottom left.
#define TB_X 910                                                                       /* turbo centre */
#define TB_Y 165
static Col intake_col(double t,double amb){ if(isnan(t))return OFF; double d=isnan(amb)?t-90:t-amb; return d<=10?GRN:d<=25?AMB:RED; }
static Col charge_col(double t){ return isnan(t)?OFF:t<105?GRN:t<=130?AMB:RED; }
static void ic_turbo(double ang,int spin,Col blade){ disc(TB_X,TB_Y,62,METAL); disc(TB_X,TB_Y,46,DARK);   // housing, then the compressor wheel
  for(int k=0;k<7;k++){ double a=ang+k*2*M_PI/7, a2=a+0.45;                                   // swept blades
    int x1=TB_X+(int)(10*cos(a)),y1=TB_Y+(int)(10*sin(a)),x2=TB_X+(int)(26*cos(a+0.2)),y2=TB_Y+(int)(26*sin(a+0.2)),x3=TB_X+(int)(41*cos(a2)),y3=TB_Y+(int)(41*sin(a2));
    line(x1,y1,x2,y2,6,blade); line(x2,y2,x3,y3,5,blade); }
  disc(TB_X,TB_Y,9,spin?WHT:METAL); }
static void pt_enter(void){
  rect(1094,TB_Y-20,14,40,DARK); rrect(1106,TB_Y-49,10,98,4,rgb(150,158,172));         // cone filter: coupler onto the pipe, the wide base,
  for(int x=1116;x<1222;x++){ int h=45-(x-1116)*25/106; rect(x,TB_Y-h,1,2*h,(x-1116)%9<5?METAL:FIN); }   // pleats tapering
  rrect(1218,TB_Y-22,12,44,4,rgb(150,158,172));                                         // to the end cap
  tri(1236,165,1262,148,1262,182,METAL);                                                // air comes in
  text(&FONT_SML,60,472,"TURN LEFT: DRIVETRAIN",110); }
static void pt_draw(const Car*c){ char b[48],s[64],k[128];
  double baro=pok(c,0x33,1)?c->pid[0x33].b[0]:101;
  double map=pok(c,0x87,3)&&(c->pid[0x87].b[0]&1)?(c->pid[0x87].b[1]*256+c->pid[0x87].b[2])/32.0:pok(c,0x0B,1)?c->pid[0x0B].b[0]:NAN;
  double rpm=pok(c,0x0C,2)?(c->pid[0x0C].b[0]*256+c->pid[0x0C].b[1])/4.0:NAN;
  double nm=engine_nm(c,0);
  double t_in=pok(c,0x0F,1)?degf(c->pid[0x0F].b[0]-40):NAN, t_amb=degf(outside_c(c,5));
  double t_comp=xok(c,X_BOOST_AIR_T,1)?degf(c->x[X_BOOST_AIR_T].b[0]-40.0):NAN;
  double t_ic=pok(c,0x68,3)&&(c->pid[0x68].b[0]&2)?degf(c->pid[0x68].b[2]-40):xok(c,X_CAC_T,2)?degf(xs16(c,X_CAC_T)/64.0-40):NAN;
  double cool=pok(c,0x05,1)?degf(c->pid[0x05].b[0]-40):NAN, cat=pok(c,0x3C,2)?degf((c->pid[0x3C].b[0]*256+c->pid[0x3C].b[1])/10.0-40):NAN;
  double fan=xok(c,X_FAN,2)?xu16(c,X_FAN)*40.0/13107:NAN, thr=pok(c,0x11,1)?c->pid[0x11].b[0]*100/255.0:NAN;
  double bp=isnan(map)?NAN:psi(map-baro);
  int run=!isnan(rpm)&&rpm>300, boosting=!isnan(bp)&&bp>0.3;
  Col cin=intake_col(t_in,t_amb), chot=charge_col(t_comp), ccool=charge_col(t_ic), ex=run?RED:OFF;
  Col cc=isnan(cool)?OFF:cool<150?VAC:cool<230?GRN:RED;
  // pipes, 12 px, each ending where a part begins (parts are redrawn only when they change)
  rect(972,159,122,12,cin);                                                            // filter -> turbo
  rect(230,112,634,12,isnan(t_comp)?ccool:chot);                                       // turbo -> intercooler, along the top
  rect(230,226,196,12,ccool); rect(414,238,12,36,ccool);                               // intercooler -> throttle
  rect(446,294,74,12,ccool);                                                           // throttle -> engine
  rect(TB_X-6,228,12,164,ex); rect(840,380,190,12,ex);                                // engine -> turbine -> catalyst
  rect(250,428,270,10,cc);                                                             // engine <-> radiator
  // turbo: the wheel turns while there is boost
  double ang=boosting?fmod(T*(2.5+bp*0.25),2*M_PI):0.3;
  snprintf(k,sizeof k,"%d|%d",(int)(ang*100),boosting);
  if(pw_changed(0,k))ic_turbo(ang,boosting,boosting?LIVE:rgb(100,100,104));
  if(!isnan(bp))snprintf(b,sizeof b,"%.1f PSI",bp); else strcpy(b,"-- PSI");
  Col bc=isnan(bp)?OFF:bp>21?WHT:bp>18?AMB:boosting?LIVE:VAC;                          // stock peaks about 17 psi, this tune 21
  snprintf(k,sizeof k,"%s|%d",b,ckey(bc));
  if(pw_changed(1,k)){ rect(460,216,426,54,BG);           // wide enough for the label beside the widest badge
    int x0=badge(&FONT_MED,880,258,b,bc,1); text_r(&FONT_SML,x0-10,252,boosting?"BOOST":"VACUUM",150); }
  // charge air on its way to the intercooler (the compressor outlet)
  if(!isnan(t_comp))snprintf(b,sizeof b,"%.0f~F",t_comp); else strcpy(b,"--");
  snprintf(k,sizeof k,"%s|%d",b,ckey(chot));
  if(pw_changed(2,k)){ rect(330,72,440,38,BG); text_r(&FONT_SML,540,100,"FROM THE TURBO",150); badge(&FONT_SML,552,100,b,chot,0); }
  // intercooler: the end tank turns from the hot side's colour to the cool side's
  snprintf(k,sizeof k,"%d|%d",ckey(chot),ckey(ccool));
  if(pw_changed(3,k)){ rrect(60,80,170,170,8,METAL); rect(76,88,138,154,DARK); for(int y=90;y<240;y+=6)rect(76,y,138,3,FIN);
    rect(214,88,16,77,isnan(t_comp)?METAL:chot); rect(214,165,16,77,ccool); }
  if(!isnan(t_ic))snprintf(b,sizeof b,"%.0f~F",t_ic); else strcpy(b,"--");
  snprintf(k,sizeof k,"%s|%d",b,ckey(ccool));
  if(pw_changed(4,k)){ rect(246,134,400,88,BG); text(&FONT_SML,250,162,"INTERCOOLER OUT",150); badge(&FONT_MED,250,212,b,ccool,0); }
  // intake air, against the outside air
  if(!isnan(t_in))snprintf(b,sizeof b,"%.0f~F",t_in); else strcpy(b,"--");
  if(!isnan(t_amb))snprintf(s,sizeof s,"OUTSIDE %.0f~F",t_amb); else strcpy(s,"OUTSIDE --");
  snprintf(k,sizeof k,"%s|%s|%d",b,s,ckey(cin));
  if(pw_changed(5,k)){ rect(940,82,292,34,BG); text_r(&FONT_SML,1230,108,s,150);
    rect(930,218,305,56,BG); int x0=badge(&FONT_MED,1230,262,b,cin,1); text_r(&FONT_SML,x0-10,256,"INTAKE",150); }
  // throttle: the plate turns with the opening
  { int deg=isnan(thr)?0:(int)(thr*0.9);
    snprintf(k,sizeof k,"%d|%d|%.0f",deg/5,ckey(ccool),isnan(thr)?-1:thr);
    if(pw_changed(6,k)){ disc(420,300,27,METAL); disc(420,300,20,DARK); double a=deg*M_PI/180;   // closed: across the flow (vertical)
      line(420-(int)(17*sin(a)),300-(int)(17*cos(a)),420+(int)(17*sin(a)),300+(int)(17*cos(a)),6,WHT);
      rect(300,284,88,30,BG); if(!isnan(thr)){ char p[16]; snprintf(p,sizeof p,"%.0f%%",thr); text_r(&FONT_SML,386,308,p,150); } }
  }
  // engine
  if(!isnan(nm))snprintf(b,sizeof b,"%.0f",nm*0.737562); else strcpy(b,"--");
  if(!isnan(nm)&&!isnan(rpm))snprintf(s,sizeof s,"%.0f HP",fmax(0,nm*rpm/7121)); else strcpy(s,"-- HP");
  snprintf(k,sizeof k,"%s|%s|%d",b,s,run);
  if(pw_changed(8,k)){ int x=520,y=270,w=320,h=175,tx=x+112; Col ec=run?LIVE:OFF; rect(x,y,w,h,PANEL); rect(x,y,8,h,ec); text(&FONT_SML,x+22,y+30,"ENGINE",150);
    ic_engine(x+62,y+100,run?METAL:OFF); int bw=text_w(&FONT_MED,b);
    text(&FONT_MED,tx,y+98,b,isnan(nm)?110:235);
    if(tx+bw+8+text_w(&FONT_SML,"LB-FT")<=x+w-14){ text(&FONT_SML,tx+bw+8,y+98,"LB-FT",150); text(&FONT_SML,tx,y+132,s,170); }
    else { char t[64]; snprintf(t,sizeof t,"LB-FT  %s",s); text(&FONT_SML,tx,y+132,t,170); } }   // no room beside the number: the unit goes below
  // exhaust
  if(!isnan(cat))snprintf(b,sizeof b,"%.0f~F",cat); else strcpy(b,"--");
  snprintf(k,sizeof k,"%s|%d",b,run);
  if(pw_changed(9,k)){ int x=1030,y=300,w=210,h=145; rect(x,y,w,h,PANEL); rect(x,y,8,h,ex); text(&FONT_SML,x+22,y+30,"EXHAUST",150);
    text(&FONT_MED,x+22,y+90,b,isnan(cat)?110:235); text(&FONT_SML,x+22,y+124,"CATALYST",170); }
  // radiator: coolant, and the fan (turning while on)
  int fon=!isnan(fan)&&fan>1, fph=fon?(int)(T*4)&1:0;
  if(!isnan(cool))snprintf(b,sizeof b,"%.0f~F",cool); else strcpy(b,"--");
  if(isnan(fan))strcpy(s,"--"); else if(fon)snprintf(s,sizeof s,"%.0f%%",fan); else strcpy(s,"OFF");
  snprintf(k,sizeof k,"%s|%s|%d|%d",b,s,fph,ckey(cc));
  if(pw_changed(10,k)){ int x=60,y=270,w=190,h=175, cx=x+142, cy=y+128; Col fb=fon?LIVE:OFF;
    rect(x,y,w,h,PANEL); rect(x,y,8,h,cc); text(&FONT_SML,x+22,y+30,"RADIATOR",150); text(&FONT_MED,x+22,y+76,b,isnan(cool)?110:235);
    text(&FONT_SML,x+22,y+128,"FAN",150); text(&FONT_SML,x+22,y+156,s,fon?235:170);
    disc(cx,cy,38,DARK);
    if(!fph){ rect(cx-32,cy-6,64,12,fb); rect(cx-6,cy-32,12,64,fb); }
    else for(int j=-22;j<=22;j++){ rect(cx+j-6,cy+j,12,1,fb); rect(cx+j-6,cy-j,12,1,fb); }
    disc(cx,cy,8,WHT); }
  header(c); }

// ---- VIRTUAL DYNO (BOOST's third page, once SHIFT POINTS): what to shift at, from the car's own full-throttle pulls. Each reading of the engine computer's
// torque (01 62) taken with the pedal floored, in a gear (not within SH_SETTLE s of a shift: the torque is cut
// through one), above 5 mph and warm, goes into its gear's bin by the rpm at that moment: crank hp and boost. At the
// same road speed the wheels' pull is the engine's power over that speed whatever the gear, so the best gear is the
// one with the most power: shift from g to g+1 where g+1, at the rpm it would land on, makes as much power as g.
// A boost cut in a low gear shows as a lower curve and peak psi there, and moves its shift point.
// The chart, after a dyno sheet: the engine's hp (red) and lb-ft (blue) against rpm, the best any gear made at each
// rpm; a gear more than SH_UNDER hp under it (a boost cut) gets a thin line of its own in its colour. Each shift is a
// white line from where it leaves gear g to where it lands in g+1, a tick down to its label. Peaks in the header.
// Right: per gear the shift rpm ("+": still ahead at the highest rpm the next gear was seen at, so at least that) and
// its peak boost, amber when 3 psi under the best gear's. The engine now: a grey dotted line at its rpm,
// up to the learned curve, with a red dot at its hp and a blue one at its lb-ft (live, any throttle).
#define SH_PED 4.0             /* pedal points under its floored reading that still count as floored */
#define SH_PFLOOR 75.0         /* the floored reading must reach this before anything is learned (part-throttle stays out; the owner expects about 93) */
#define SH_SETTLE 0.6
#define SH_X0 110              /* the chart: rpm SH_RLO-SH_RHI over SH_W px from x SH_X0; hp and lb-ft 0-SH_MAX over SH_H px up from y SH_Y0 */
#define SH_W 760
#define SH_RLO 1000.0
#define SH_RHI 7000.0
#define SH_Y0 400
#define SH_H 320
#define SH_MAX 400.0
#define SH_UNDER 8.0
#define SH_GAP 3               /* bins a line may bridge */
static int sh_full; static double sh_full_t=-9, sh_rpm=-1; static int sh_gear;
static double sh_boost(const Car*c){ double baro=pok(c,0x33,1)?c->pid[0x33].b[0]:101;          // psi; 01 87 reads past 01 0B's 255 kPa
  if(pok(c,0x87,3)&&(c->pid[0x87].b[0]&1))return ((c->pid[0x87].b[1]*256+c->pid[0x87].b[2])/32.0-baro)*0.145038;
  return tp_psi; }
static void sh_update(const Car*c){ static double t62=-1, gt=-9; static int lg=-1;
  Dv d; dv_read(c,&d); int g=d.gear>=1&&d.gear<=6?d.gear:0;
  if(g!=lg){ lg=g; gt=c->t; }
  sh_gear=g; sh_rpm=isnan(d.rpm)?-1:d.rpm;
  if(pok(c,0x49,1)){ double p=c->pid[0x49].b[0]*100/255.0;
    if(p>sh_pmax+0.5){ sh_pmax=p; f_dirty=1; if(!*f_event)snprintf(f_event,sizeof f_event,"shift points: pedal (01 49) highest seen %.1f%%",p); }
    sh_full=sh_pmax>=SH_PFLOOR&&p>=sh_pmax-SH_PED; } else sh_full=0;
  if(sh_full)sh_full_t=c->t;
  const Pid*q=&c->pid[0x62];
  if(!sh_full||!g||c->t-gt<SH_SETTLE||isnan(d.mph)||d.mph<5||!pok(c,0x62,1)||q->t==t62)return; t62=q->t;
  if(!pok(c,0x05,1)||c->pid[0x05].b[0]-40<EM_WARM_C)return;
  double r=rpm_at(q->t), nm=engine_nm(c,0), psi=sh_boost(c); if(isnan(r)||isnan(nm)||nm<=0||psi==NOVAL)return;
  int j=(int)lround((r-SH_R0)/SH_RPM); if(j<0||j>=SH_N)return;
  double n=fmin(sh_n[g-1][j]+1,SH_CAP); sh_hp[g-1][j]+=(nm*r/7121-sh_hp[g-1][j])/n; sh_psi[g-1][j]+=(psi-sh_psi[g-1][j])/n;
  sh_n[g-1][j]=n; sh_seq++; f_dirty=1; }
// the pedal always; while floored (and 3 s after) rpm and torque as often as the link allows, so a 2-second pull in
// 1st still fills its bins
static void sh_wants(uint8_t*want,uint8_t*xw){ int hot=T-sh_full_t<3;
  if(want[0x49]<R_MED)want[0x49]=R_MED; if(!want[0x05])want[0x05]=R_SLOW;
  if(!hot)return;
  if(want[0x0C]<R_FAST)want[0x0C]=R_FAST; if(want[0x62]<R_FAST)want[0x62]=R_FAST; if(want[0x63]<R_SLOW)want[0x63]=R_SLOW;
  int b=offered(0x87)?0x87:0x0B; if(want[b]<R_MED)want[b]=R_MED; if(want[0x0D]<R_MED)want[0x0D]=R_MED;
  if(xw[X_GEAR]<R_MED)xw[X_GEAR]=R_MED; }
static int sh_ok(int g,int j){ return j>=0&&j<SH_N&&sh_n[g][j]>=1; }
// gear g's (0-5) hp at rpm r, between learned bins at most SH_GAP apart; -1 where not known
static double sh_at(int g,double r){ double f=(r-SH_R0)/SH_RPM; int a=(int)floor(f),b;
  while(a>=0&&!sh_ok(g,a)&&f-a<SH_GAP)a--; if(!sh_ok(g,a))return -1;
  if(f-a<1e-6)return sh_hp[g][a];
  for(b=a+1;b<SH_N&&!sh_ok(g,b)&&b-a<=SH_GAP;b++); if(!sh_ok(g,b)||b-a>SH_GAP)return -1;
  return sh_hp[g][a]+(sh_hp[g][b]-sh_hp[g][a])*(f-a)/(b-a); }
// shift g (0-4) to g+1: the lowest rpm from 3000 where g+1 makes as much power at the same speed; *atleast when g
// stayed ahead everywhere both were seen (then the highest such rpm). 0: they were never seen at the same speed.
static int sh_shift(int g,int*atleast){ int last=0; *atleast=0;
  for(int r=3000;r<=SH_R0+(SH_N-1)*SH_RPM;r+=50){ double a=sh_at(g,r), b=a<0?-1:sh_at(g+1,r*GR[g+1]/GR[g]);
    if(b<0)continue; if(b>=a)return r; last=r; }
  *atleast=last>0; return last; }
static double sh_peak(int g){ double m=NOVAL; for(int j=0;j<SH_N;j++)if(sh_ok(g,j)&&(m==NOVAL||sh_psi[g][j]>m))m=sh_psi[g][j]; return m; }
static int sh_x(double r){ return SH_X0+(int)((fmin(fmax(r,SH_RLO),SH_RHI)-SH_RLO)*SH_W/(SH_RHI-SH_RLO)); }
static int sh_y(double v){ return SH_Y0-(int)(fmin(fmax(v,0),SH_MAX)*SH_H/SH_MAX); }
static Col sh_col(int g){ static const int C[6][3]={{235,235,235},{190,190,192},{140,140,144},{240,205,130},{240,160,32},{196,118,24}};   // white to grey to amber: clear of hp red and torque blue
  return rgb(C[g][0],C[g][1],C[g][2]); }
static Col SH_HPC, SH_TQC;
static int sh_drawn=-1; static double sh_drawn_t=-9; static char sh_tk[6][48];
// The live cursor moves over the chart, so the chart is kept as drawn (luma, BGY and chroma) and the strip the cursor
// left is copied back from it; the chart itself is redrawn only when the bins change.
#define SH_DOT 7
#define SH_SW (SH_W+1)
#define SH_SH (SH_H+1)
#define SH_CW (SH_SW/2+2)
#define SH_CH (SH_SH/2+2)
static uint8_t sh_sy[SH_SH*SH_SW], sh_sb[SH_SH*SH_SW], sh_su[SH_CH*SH_CW], sh_sv[SH_CH*SH_CW];
static char sh_mk[48]; static int sh_cx=-1, sh_lhave; static double sh_lv[2], sh_lt;
static void sh_save(void){ int y0=SH_Y0-SH_H, cx0=SH_X0/2, cy0=y0/2;
  for(int j=0;j<SH_SH;j++){ memcpy(sh_sy+j*SH_SW,Y+(y0+j)*W+SH_X0,SH_SW); memcpy(sh_sb+j*SH_SW,BGY+(y0+j)*W+SH_X0,SH_SW); }
  for(int j=0;j<SH_CH&&cy0+j<H/2;j++){ memcpy(sh_su+j*SH_CW,U+(cy0+j)*(W/2)+cx0,SH_CW); memcpy(sh_sv+j*SH_CW,V+(cy0+j)*(W/2)+cx0,SH_CW); } }
static void sh_restore(int x0,int y0,int x1,int y1){ int ty=SH_Y0-SH_H;   // x1, y1 exclusive; clipped to the chart
  if(x0<SH_X0)x0=SH_X0; if(x1>SH_X0+SH_SW)x1=SH_X0+SH_SW; if(y0<ty)y0=ty; if(y1>ty+SH_SH)y1=ty+SH_SH; if(x1<=x0||y1<=y0)return;
  dirt(x0,y0,x1-x0,y1-y0);
  for(int j=y0;j<y1;j++){ memcpy(Y+j*W+x0,sh_sy+(j-ty)*SH_SW+x0-SH_X0,x1-x0); memcpy(BGY+j*W+x0,sh_sb+(j-ty)*SH_SW+x0-SH_X0,x1-x0); }
  int cx0=SH_X0/2, cy0=ty/2, a=x0/2, b=(x1+1)/2; if(b>cx0+SH_CW)b=cx0+SH_CW;
  for(int j=y0/2;j<(y1+1)/2&&j-cy0<SH_CH;j++){ memcpy(U+j*(W/2)+a,sh_su+(j-cy0)*SH_CW+a-cx0,b-a); memcpy(V+j*(W/2)+a,sh_sv+(j-cy0)*SH_CW+a-cx0,b-a); } }
// the best hp any gear made at rpm r, -1 where none was seen
static double sh_best(double r){ double m=-1; for(int g=0;g<6;g++){ double h=sh_at(g,r); if(h>m)m=h; } return m; }
static void sh_chart(void){ int w=SH_W+1, top=SH_Y0-SH_H;
  rect(SH_X0,top,w,SH_H+1,PANEL);
  for(int v=100;v<=SH_MAX;v+=100)rect(SH_X0,sh_y(v),w,1,OFF);
  for(int r=2000;r<=SH_RHI;r+=1000)rect(sh_x(r),top,1,SH_H+1,OFF);
  // a gear well under the best: its own thin line where it is
  for(int g=0;g<6;g++){ int px=-1,py=0; Col cl=sh_col(g);
    for(double r=SH_RLO;r<=SH_RHI;r+=SH_RPM/2){ double h=sh_at(g,r), b=sh_best(r); if(h<0||h>b-SH_UNDER){ px=-1; continue; }
      int x=sh_x(r), y=sh_y(h); if(px>=0)line(px,py,x,y,2,cl); px=x; py=y; } }
  // the engine: torque under, power over
  double pk_h=0, pk_t=0; int hx=-1,hy=0,tx=-1,ty=0;
  for(double r=SH_RLO;r<=SH_RHI;r+=SH_RPM/2){ double h=sh_best(r); if(h<0){ hx=tx=-1; continue; }
    double t=h*5252/r; int x=sh_x(r), yh=sh_y(h), yt=sh_y(t); if(h>pk_h)pk_h=h; if(t>pk_t)pk_t=t;
    if(tx>=0)line(tx,ty,x,yt,3,SH_TQC); tx=x; ty=yt;
    if(hx>=0)line(hx,hy,x,yh,3,SH_HPC); hx=x; hy=yh; }
  // the shifts: out of g at r, into g+1 at r x its ratio; labels along the bottom, stacked where they would touch
  int lx[5], ln=0;
  for(int g=0;g<5;g++){ int al, r=sh_shift(g,&al); if(!r)continue; double r2=r*GR[g+1]/GR[g], a=sh_at(g,r), b=sh_at(g+1,r2);
    if(a<0)continue; if(b<0)b=sh_best(r2); int x=sh_x(r), y=sh_y(a);
    char t[8]; snprintf(t,sizeof t,"%d-%d",g+1,g+2); int bw=text_w(&FONT_SML,t)+16, lv=0;
    for(int k=0;k<ln;k++)if(abs(lx[k]-x)<bw+4)lv++; lx[ln++]=x;
    int yb=SH_Y0-8-lv*32;
    if(b>=0){ int x2=sh_x(r2), y2=sh_y(b); line(x,y,x2,y2,1,GRY); disc(x2,y2,4,sh_col(g+1)); }   // where it lands
    rect(x-1,y,2,yb-21-y,WHT);
    badge(&FONT_SML,x-bw/2,yb,t,sh_col(g),0); }
  // the peaks, bottom right of the chart
  rect(500,448,SH_X0+SH_W-500+1,32,BG);
  if(pk_h>0){ char t[24]; snprintf(t,sizeof t,"%.0f LB-FT",pk_t); int x=badge(&FONT_SML,SH_X0+SH_W,472,t,SH_TQC,1);
    snprintf(t,sizeof t,"%.0f HP",pk_h); badge(&FONT_SML,x-10,472,t,SH_HPC,1); } }
static void sh_enter(void){ SH_HPC=rgb(255,70,60); SH_TQC=rgb(70,150,255);
  for(int v=100;v<=SH_MAX;v+=100){ char t[8]; snprintf(t,sizeof t,"%d",v); text_r(&FONT_SML,SH_X0-10,sh_y(v)+8,t,130); text(&FONT_SML,SH_X0+SH_W+8,sh_y(v)+8,t,130); }
  for(int r=2000;r<=SH_RHI;r+=1000){ char t[8]; snprintf(t,sizeof t,"%d",r); text_c(&FONT_SML,sh_x(r),438,t,130); }
  text(&FONT_SML,SH_X0,438,"RPM",130);
  text_r(&FONT_SML,1126,100,"SHIFT AT",150); text_r(&FONT_SML,1206,100,"PSI",150);
  text(&FONT_SML,60,472,"TURN LEFT: HP AND TORQUE",110);
  sh_drawn=-1; sh_cx=-1; sh_mk[0]=0; sh_lhave=0; memset(sh_tk,0,sizeof sh_tk); }
static void sh_draw(const Car*c){ char k[64];
  if(sh_drawn<0||(sh_seq!=sh_drawn&&T-sh_drawn_t>=2)){ sh_drawn=sh_seq; sh_drawn_t=T; sh_chart(); sh_save(); sh_cx=-1; sh_mk[0]=0; }
  double best=NOVAL; for(int g=0;g<6;g++){ double p=sh_peak(g); if(p!=NOVAL&&(best==NOVAL||p>best))best=p; }
  for(int g=0;g<6;g++){ int al=0, r=g<5?sh_shift(g,&al):0; double p=sh_peak(g); int cut=p!=NOVAL&&best!=NOVAL&&best>5&&p<best-3;
    char s[12]="", ps[8]="--"; if(g<5)snprintf(s,sizeof s,r?"%d":"--",r); if(p!=NOVAL)snprintf(ps,sizeof ps,"%.0f",p);
    snprintf(k,sizeof k,"%d|%s|%d|%s|%d",g+1==sh_gear,s,al,ps,cut); if(!strcmp(sh_tk[g],k))continue; snprintf(sh_tk[g],sizeof sh_tk[g],"%s",k);
    int yb=150+g*52, y=yb-36; rect(930,y,290,46,g+1==sh_gear?OFF:PANEL); rect(930,y,8,46,sh_col(g));
    char t[4]; snprintf(t,sizeof t,"%d",g+1); text(&FONT_MED,954,yb,t,235);
    if(*s){ text_r(&FONT_MED,1126,yb,s,r?235:110); if(al)text(&FONT_SML,1130,yb-14,"+",235); }
    if(cut)badge(&FONT_SML,1210,yb-5,ps,AMB,1); else text_r(&FONT_SML,1206,yb-5,ps,p!=NOVAL?220:110); }
  // the engine now: a grey dotted line at its rpm, a dot on it for hp and one for lb-ft
  double rpm=pok(c,0x0C,2)?(c->pid[0x0C].b[0]*256+c->pid[0x0C].b[1])/4.0:NAN, nm=engine_nm(c,1), dt=c->t-sh_lt, kl=dt>0&&dt<1?fmin(1,dt/0.25):1;   // smoothed as HP AND TORQUE's dials
  int ok=c->have&&!isnan(rpm)&&rpm>=300; sh_lt=c->t;
  if(ok&&!isnan(nm)){ double v[2]={fmax(0,nm*rpm/7121),fmax(0,nm*0.737562)}; for(int d=0;d<2;d++)sh_lv[d]=sh_lhave?sh_lv[d]+(v[d]-sh_lv[d])*kl:v[d]; sh_lhave=1; }
  else if(!ok)sh_lhave=0;
  int x=ok?sh_x(rpm):-1, yh=sh_lhave&&ok?sh_y(sh_lv[0]):-1, yt=sh_lhave&&ok?sh_y(sh_lv[1]):-1;
  if(x>=0){ x=x<SH_X0+SH_DOT?SH_X0+SH_DOT:x>SH_X0+SH_W-SH_DOT?SH_X0+SH_W-SH_DOT:x; }
  if(yh>=0){ int lo=SH_Y0-SH_H+SH_DOT, hi=SH_Y0-SH_DOT; yh=yh<lo?lo:yh>hi?hi:yh; yt=yt<lo?lo:yt>hi?hi:yt; }
  int ytop=SH_Y0;                                    // the line reaches up to the learned curve (hp or lb-ft, the higher), or the dots
  if(x>=0){ double b=sh_best(rpm); if(b>=0){ int y=sh_y(fmax(b,b*5252/rpm)); if(y<ytop)ytop=y; }
    if(yh>=0){ if(yh<ytop)ytop=yh; if(yt<ytop)ytop=yt; } }
  char mk[48]; snprintf(mk,sizeof mk,"%d|%d|%d|%d",x,yh,yt,ytop);
  if(strcmp(mk,sh_mk)){ snprintf(sh_mk,sizeof sh_mk,"%s",mk);
    if(sh_cx>=0)sh_restore(sh_cx-SH_DOT,SH_Y0-SH_H,sh_cx+SH_DOT+1,SH_Y0+1); sh_cx=x;
    if(x>=0){ Col gc=GRY;
      for(int y=SH_Y0-6;y>ytop-6;y-=12){ int t=y<ytop?ytop:y; rect(x-1,t,3,y+6-t,gc); }    // dashes from the bottom up
      if(yh>=0){ disc(x,yt,SH_DOT,WHT); disc(x,yt,SH_DOT-2,SH_TQC); disc(x,yh,SH_DOT,WHT); disc(x,yh,SH_DOT-2,SH_HPC); } } }
  header(c); }

static void power_enter(void){ header_static(pw_page?"Powertrain":"Drivetrain"); for(int i=0;i<24;i++)strcpy(pw_k[i],"\1");
  TYRE=rgb(72,72,76); BODY=rgb(20,20,22); METAL=rgb(128,128,131); DARK=rgb(30,30,32); FIN=rgb(76,76,80);
  if(pw_page)pt_enter(); else dt_enter(); }
static int power_input(int code){
  if(code==IN_LEFT||code==IN_RIGHT||code==IN_TILT_LEFT||code==IN_TILT_RIGHT){ int p=code==IN_RIGHT||code==IN_TILT_RIGHT;   // right: page 2, left: page 1
    if(p!=pw_page){ pw_page=p; pw_flip=1; } return 1; }
  return code==IN_PRESS||code==IN_RELEASE; }
static void power_draw(const Car*c){ if(pw_flip){ pw_flip=0; power_enter(); } if(pw_page)pt_draw(c); else dt_draw(c); }
static int power_wants(uint8_t*want,uint8_t*xw){
  if(!pw_page){ want[0x0C]=want[0x62]=R_MED; want[0x63]=want[0x0D]=want[0xA4]=R_SLOW;
    xw[X_WH_FR]=xw[X_WH_FL]=xw[X_WH_RR]=xw[X_WH_RL]=xw[X_COUPLING]=xw[X_GEAR]=xw[X_TURBINE]=xw[X_TCC_SLIP]=R_MED;
    xw[X_TCC]=R_MED; xw[X_LEVER]=xw[X_TQ_ACT]=R_SLOW; }
  else { want[offered(0x87)?0x87:0x0B]=R_MED; want[0x0C]=R_MED;
    static const uint8_t P[]={0x33,0x46,0x0F,0x68,0x11,0x05,0x3C,0x62,0x63}; for(unsigned i=0;i<sizeof P;i++)want[P[i]]=R_SLOW; xw[X_OUT_T]=R_SLOW;
    xw[X_BOOST_AIR_T]=xw[X_CAC_T]=xw[X_FAN]=R_SLOW; }
  return 0; }
// ---- BOOST, second page: power and torque on two dials after BMW's sport displays, and a third gauge (tilt up or
// down): a G meter, boost or rpm. Torque is the
// engine computer's own figure (01 62 x 01 63, else the transmission's 7E1 22 1EE4): its model of crank torque from the
// air it meters, so it follows the extra boost, but a tune can bend it (docs/gauge.md). Crank, not wheel.
#define HP_R 150                                       /* ring outer radius */
#define HP_T 14                                        /* ring thickness */
#define HP_CY 290
#define HP_SEGS 48                                     /* over a 240 degree sweep, 5 degrees each */
#define HP_TAU 0.25                                    /* smoothing, s: one odd reading should not set the peak */
#define HP_K 0.66                                      /* the numbers: FONT_BIG at two thirds */
static const int HP_CX[2]={200,640}; static const double HP_MAX[2]={400,480};
static const char*HP_UNIT[2]={"HP","LB-FT"};
static double hp_v[2], hp_pk[2], hp_t; static int hp_ok; static uint8_t hp_st[2][HP_SEGS]; static char hp_k[3][2][24];
// G: the dot shows the force felt, right in a left turn and up under braking. Along the car from the slope of the
// speed readings (Car.spd_*, whole km/h, so fitted over the last G_FIT s); across from yaw rate x speed.
#define G_CX 1080
#define G_CY 255
#define G_R 130                                        /* the panel: 3.4 g */
#define G_PX 38                                        /* px per g: rings at 1, 2 and 3 g; the dot stops at 3.05 */
#define G_BAD 3.5                                      /* more than this is a bad reading, not the car */
#define G_FIT 0.6
#define G_TAU 0.3
static double g_lat, g_lon, g_pk; static int g_ok, g_dx, g_dy, g_on=-1;     // g_dx..g_on: the dot as last drawn (g_on -1: not yet)
// The third gauge (g3): the G meter, boost (BOOST's own reading, W_BOOST) or rpm, on a dial the size of the other two
static const char*G3_TITLE[G3_N]={"Hp, torque and g","Hp, torque and boost","Hp, torque and rpm"};
#define D3_CX 1080                                     /* the same spacing, size and height as the hp and torque dials */
#define D3_R HP_R
#define D3_T HP_T
#define D3_SEGS 35                                     /* 1 psi or 200 rpm each */
#define RPM_AMB 5000                                   /* the 2.5T's redline is about 6000 */
#define RPM_RED 5800
static const double D3_LO[G3_N]={0,-10,0}, D3_HI[G3_N]={1,25,7000}, D3_TICK[G3_N]={1,5,1000};
static double d3_pk; static uint8_t d3_st[D3_SEGS];
static void hp_reset(void){ hp_pk[0]=hp_pk[1]=0; g_pk=0; d3_pk=0; }
static double hp_ang(int d,double v){ return (210-240*v/HP_MAX[d])*M_PI/180; }
static void hp_pt(int d,double r,double a,int*x,int*y){ *x=HP_CX[d]+(int)lround(r*cos(a)); *y=HP_CY-(int)lround(r*sin(a)); }
static void hp_seg(int d,int i,Col c){ double st=HP_MAX[d]/HP_SEGS, a0=hp_ang(d,i*st), a1=hp_ang(d,(i+0.8)*st); int x[4],y[4];
  hp_pt(d,HP_R,a0,&x[0],&y[0]); hp_pt(d,HP_R,a1,&x[1],&y[1]); hp_pt(d,HP_R-HP_T,a1,&x[2],&y[2]); hp_pt(d,HP_R-HP_T,a0,&x[3],&y[3]);
  tri(x[0],y[0],x[1],y[1],x[2],y[2],c); tri(x[0],y[0],x[2],y[2],x[3],y[3],c); }
static void ring(int cx,int cy,int r,Col c){ int n=(int)(2*M_PI*r);
  for(int k=0;k<n;k++){ double a=2*M_PI*k/n; rect(cx+(int)lround(r*cos(a))-1,cy+(int)lround(r*sin(a))-1,2,2,c); } }
// the G panel, redrawn whole when the dot moves: the same pixels everywhere else, so the encoder sees only the dot
static void g_panel(int dx,int dy,int on){ disc(G_CX,G_CY,G_R,PANEL);
  rect(G_CX-G_R+8,G_CY-1,2*G_R-16,2,OFF); rect(G_CX-1,G_CY-G_R+8,2,2*G_R-16,OFF);
  for(int k=1;k<=3;k++){ char b[4]; snprintf(b,sizeof b,"%d",k); ring(G_CX,G_CY,k*G_PX,OFF); text(&FONT_SML,G_CX+k*G_PX+4,G_CY-5,b,110); }
  disc(G_CX+dx,G_CY+dy,12,on?RED:OFF); }
static double g_long(const Car*c){ int n=c->spd_n; if(n<4)return NAN; double tl=c->spd_t[(n-1)%SPD_N], t0=0;
  if(c->t-tl>1)return NAN;                                                              // speed not being read
  double st=0,sv=0,stt=0,stv=0; int m=0;
  for(int k=0;k<n&&k<SPD_N;k++){ int i=(n-1-k)%SPD_N; double t=c->spd_t[i]-tl; if(t<-G_FIT)break; double v=c->spd_kmh[i];
    st+=t; sv+=v; stt+=t*t; stv+=t*v; m++; t0=t; }
  double den=m*stt-st*st; if(m<4||t0>-G_FIT/2||den<=0)return NAN;
  return (m*stv-st*sv)/den/3.6/9.81; }                                                  // km/h per s -> g
static double d3_ang(double v){ return (210-240*(v-D3_LO[g3])/(D3_HI[g3]-D3_LO[g3]))*M_PI/180; }
static void d3_pt(double r,double a,int*x,int*y){ *x=D3_CX+(int)lround(r*cos(a)); *y=HP_CY-(int)lround(r*sin(a)); }
static void d3_seg(int i,Col c){ double st=(D3_HI[g3]-D3_LO[g3])/D3_SEGS, a0=d3_ang(D3_LO[g3]+i*st), a1=d3_ang(D3_LO[g3]+(i+0.8)*st); int x[4],y[4];
  d3_pt(D3_R,a0,&x[0],&y[0]); d3_pt(D3_R,a1,&x[1],&y[1]); d3_pt(D3_R-D3_T,a1,&x[2],&y[2]); d3_pt(D3_R-D3_T,a0,&x[3],&y[3]);
  tri(x[0],y[0],x[1],y[1],x[2],y[2],c); tri(x[0],y[0],x[2],y[2],x[3],y[3],c); }
// the third gauge's static part (and the page title, which names it); the rest of the page stays as it is
static void g3_enter(void){ g3_flip=0; rect(40,8,450,50,BG); text(&FONT_SML,60,42,G3_TITLE[g3],150);
  rect(866,66,414,414,BG); memset(hp_k[2],0,sizeof hp_k[2]); memset(d3_st,255,sizeof d3_st); d3_pk=0; g_ok=0; g_on=-1;
  if(g3==G3_G){ text_c(&FONT_SML,G_CX,G_CY-G_R-12,"BRAKING",110); return; }
  for(double v=D3_LO[g3];v<=D3_HI[g3]+1e-6;v+=D3_TICK[g3]/2){ int maj=fmod(v-D3_LO[g3],D3_TICK[g3])<1e-6, x0,y0,x1,y1; double a=d3_ang(v);
    d3_pt(D3_R+4,a,&x0,&y0); d3_pt(D3_R+(maj?14:9),a,&x1,&y1); line(x0,y0,x1,y1,maj?3:2,maj?GRY:OFF);
    if(maj){ char b[8]; snprintf(b,sizeof b,"%.0f",g3==G3_RPM?v/1000:v); d3_pt(D3_R+30,a,&x0,&y0); text_c(&FONT_SML,x0,y0+9,b,150); } }
  text_c(&FONT_MED,D3_CX,HP_CY+72,g3==G3_RPM?"RPM":"PSI",150); }
static void hp_enter(void){ header_static(G3_TITLE[g3]); memset(hp_st,255,sizeof hp_st); memset(hp_k,0,sizeof hp_k);
  for(int d=0;d<2;d++){ for(int v=0;v<=HP_MAX[d]+0.5;v+=40){ int maj=v%80==0, x0,y0,x1,y1; double a=hp_ang(d,v);
      hp_pt(d,HP_R+4,a,&x0,&y0); hp_pt(d,HP_R+(maj?14:9),a,&x1,&y1); line(x0,y0,x1,y1,maj?3:2,maj?GRY:OFF);
      if(maj){ char b[8]; snprintf(b,sizeof b,"%d",v); hp_pt(d,HP_R+30,a,&x0,&y0); text_c(&FONT_SML,x0,y0+9,b,150); } }
    text_c(&FONT_MED,HP_CX[d],HP_CY+72,HP_UNIT[d],150); }
  g3_enter();
  text(&FONT_SML,60,472,"TURN: BOOST, VIRTUAL DYNO     TILT: G, BOOST, RPM",110); }
static void hp_text(int i,int j,int x,int y,int w,int h,const char*s,const Font*f,double k,int luma){ if(!strcmp(s,hp_k[i][j]))return;
  strcpy(hp_k[i][j],s); rect(x-w/2,y-h,w,h+(k<1?6:8),BG); if(k<1)text_kc(f,x,y,s,luma,k); else text_c(f,x,y,s,luma); }
// boost or rpm on the third dial: segments lit from 0 to the value (boost: down to it in vacuum), the peak in white
static void d3_draw(const Car*c,double rpm){ char b[24]; double lo=D3_LO[g3], sw=(D3_HI[g3]-lo)/D3_SEGS, v=g3==G3_BOOST?c->boost_psi:rpm;
  int ok=c->have&&!isnan(v); if(ok&&v>d3_pk)d3_pk=v;
  int pk=d3_pk>(g3==G3_BOOST?0.2:100)?(int)((d3_pk-lo)/sw-1e-9):-1;
  for(int i=0;i<D3_SEGS;i++){ double p=lo+i*sw; int lit=ok&&((p>=0&&p<v)||(p<0&&p+sw>v));
    int ci=g3==G3_BOOST?(p<0?0:p<18?1:p<22?2:3):(p<RPM_AMB?1:p<RPM_RED?2:3); const Col cl[6]={OFF,VAC,LIVE,AMB,WHT,WHT};
    uint8_t st=lit?(uint8_t)(1+ci):i==pk?5:0; if(st==d3_st[i])continue; d3_st[i]=st;      // only segments that changed
    d3_seg(i,cl[st]); }
  if(!ok)strcpy(b,g3==G3_BOOST?"--.-":"--"); else if(g3==G3_BOOST)snprintf(b,sizeof b,"%.1f",v); else snprintf(b,sizeof b,"%.0f",round(v/50)*50);
  hp_text(2,0,D3_CX,HP_CY+25,236,80,b,&FONT_BIG,strlen(b)>3?0.56:HP_K,ok?235:110);
  if(d3_pk<=(g3==G3_BOOST?0.2:100))strcpy(b,"PEAK --"); else if(g3==G3_BOOST)snprintf(b,sizeof b,"PEAK %.1f",d3_pk); else snprintf(b,sizeof b,"PEAK %.0f",round(d3_pk/50)*50);
  hp_text(2,1,D3_CX,HP_CY+106,180,20,b,&FONT_SML,1,170); }
static void hp_draw(const Car*c){ char b[24];
  if(g3_flip)g3_enter();
  double rpm=pok(c,0x0C,2)?(c->pid[0x0C].b[0]*256+c->pid[0x0C].b[1])/4.0:NAN;
  double nm=engine_nm(c,1);
  int ok=c->have&&!isnan(nm)&&!isnan(rpm); double dt=c->t-hp_t, k=hp_ok&&dt>0&&dt<1?fmin(1,dt/HP_TAU):1, kg=g_ok&&dt>0&&dt<1?fmin(1,dt/G_TAU):1; hp_t=c->t;
  if(ok){ double v[2]={fmax(0,nm*rpm/7121),fmax(0,nm*0.737562)};
    for(int d=0;d<2;d++){ hp_v[d]+=(v[d]-hp_v[d])*k; if(hp_v[d]>hp_pk[d])hp_pk[d]=hp_v[d]; } }
  hp_ok=ok;
  for(int d=0;d<2;d++){ double st=HP_MAX[d]/HP_SEGS; int n=ok?(int)(hp_v[d]/st+0.5):0, pk=(int)(hp_pk[d]/st+0.5)-1;
    for(int i=0;i<HP_SEGS;i++){ uint8_t s=i<n?1:i==pk?2:0; if(s==hp_st[d][i])continue; hp_st[d][i]=s;      // only segments that changed
      hp_seg(d,i,s==1?RED:s==2?WHT:rgb(58,20,20)); }
    if(ok)snprintf(b,sizeof b,"%.0f",hp_v[d]); else strcpy(b,"--");
    hp_text(d,0,HP_CX[d],HP_CY+25,236,80,b,&FONT_BIG,HP_K,ok?235:110);
    if(hp_pk[d]>0.5)snprintf(b,sizeof b,"PEAK %.0f",hp_pk[d]); else strcpy(b,"PEAK --");
    hp_text(d,1,HP_CX[d],HP_CY+106,180,20,b,&FONT_SML,1,170); }
  if(g3!=G3_G){ d3_draw(c,rpm); header(c); return; }
  // G: yaw rate (deg/s, left positive) x speed is the pull to the left; felt to the right, so the dot goes right
  double lon=g_long(c), kmh=c->spd_n?c->spd_kmh[(c->spd_n-1)%SPD_N]:NAN, yaw=xok(c,X_YAW,2)?xs16(c,X_YAW)/5.0:NAN;
  double lat=isnan(yaw)||isnan(kmh)?0:yaw*M_PI/180*kmh/3.6/9.81;
  int gok=c->have&&!isnan(lon)&&fabs(lon)<G_BAD&&fabs(lat)<G_BAD;
  if(gok){ g_lat+=(lat-g_lat)*kg; g_lon+=(lon-g_lon)*kg; double m=hypot(g_lat,g_lon); if(m>g_pk)g_pk=m; } else g_lat=g_lon=0;
  g_ok=gok;
  { double x=g_lat*G_PX, y=g_lon*G_PX, m=hypot(x,y), lim=G_R-14; if(m>lim){ x*=lim/m; y*=lim/m; }      // accelerating pushes you back: down
    int dx=(int)lround(x), dy=(int)lround(y);
    if(dx!=g_dx||dy!=g_dy||gok!=g_on){ g_dx=dx; g_dy=dy; g_on=gok; g_panel(dx,dy,gok); } }
  if(gok)snprintf(b,sizeof b,"%.2f G",hypot(g_lat,g_lon)); else strcpy(b,"-- G");
  hp_text(2,0,G_CX,G_CY+G_R+46,300,36,b,&FONT_MED,1,gok?235:110);
  if(g_pk>0.005)snprintf(b,sizeof b,"PEAK %.2f",g_pk); else strcpy(b,"PEAK --");
  hp_text(2,1,G_CX,G_CY+G_R+80,220,20,b,&FONT_SML,1,170);
  header(c); }
static int hp_wants(uint8_t*want,uint8_t*xw){ want[0x62]=R_FAST; want[0x0C]=R_FAST; want[0x63]=R_SLOW;
  if(!offered(0x62)||!offered(0x63))xw[X_TQ_ACT]=R_FAST;
  if(g3==G3_G){ want[0x0D]=R_FAST; xw[X_YAW]=R_FAST; xw[X_LATG]=xw[X_LATG2]=R_SLOW; }
  return g3==G3_BOOST?W_BOOST:0; }                                                       // boost: the pressure set BOOST reads

// The stop-light question, in the background: for the first 3 minutes of each standstill (after the car has moved
// this run), the transmission values at about 1 a second, which tools/gauge.c logs (stop_log).
static double pw_stop_at=-1; static int pw_moved;
static void pw_stop_update(const Car*c){ const Pid*s=&c->pid[0x0D]; if(!s->n||c->t-s->t>3)return;
  if(s->b[0]>0){ pw_moved=1; pw_stop_at=-1; } else if(pw_stop_at<0)pw_stop_at=c->t; }
static void pw_stop_wants(uint8_t*want,uint8_t*xw){ if(!pw_moved||pw_stop_at<0||T-pw_stop_at>180)return;
  if(!want[0x0C])want[0x0C]=R_SLOW; if(!want[0x04])want[0x04]=R_SLOW;
  static const int X[]={X_GEAR,X_LEVER,X_LINE_P,X_TURBINE,X_TCC,X_TQ_ACT}; for(unsigned i=0;i<sizeof X/sizeof*X;i++)if(!xw[X[i]])xw[X[i]]=R_SLOW; }

// ---------------------------------------------------------------- SETTINGS
// The settings in settings.txt on the stick (docs/stick.md), one "name = on" or "name = off" a line; a setting with
// a list of values (ch) is "name = number" instead, and a press steps to the next value. The platform
// passes the file's text once at start (screen_settings_load). A change here asks it to store the file and apply what
// it can at once (ACT_SETTINGS); it gets the new text from screen_settings_save. Lines this code does not know are
// kept as they are, so notes written into the file on a computer survive.
typedef struct { const char*key,*label,*desc,*note; int def, shown, live; const int*ch; } Setting;   // ch: values, 0-ended
static const int FPS_CH[]={10,15,20,25,30,40,50,60,0};
static const Setting SET[]={
  // shown: 0 not on the screen, else its tab (ST_TABS). Rows show in this order.
  //  name             on the screen                description under it                                                   note written above it in the file                         default tab live
  { "temps",           "Temperatures at the top",   "Coolant, oil, transmission and intake air, top right on every screen.", "Coolant, oil, trans and IAT2 at the top of every screen but BOOST",       1, 1, 1 },
  { "clock",           "Clock",                     "The time at the top of every screen.",                                  "The time at the top of every screen",                                     1, 1, 1 },
  { "fps",             "Frame rate",                "Frames a second on our screens. Lower it if CarPlay audio stutters.",   "Frames a second on our screens: 10, 15, 20, 25, 30, 40, 50 or 60", 20, 1, 1, FPS_CH },
  { "song_banner",     "Song pop-up",               "The new song's title and artist, top right, for 4 seconds.",           "The phone's song title and artist for 4 s when it changes",              1, 1, 1 },
  { "fades",           "Fades",                     "Screens and the selected row blend in rather than jump.",               "Blend into a new screen, page, selected row or song pop-up instead of cutting", 1, 1, 1 },
  { "nav_fix",         "Navigation fix",            "Keeps CarPlay directions running when the car tries to take over.",     "Hold back the car's turn-by-turn claim (docs/protocol.md)",               1, 2, 0 },
  { "airplay",         "AirPlay receiver",          "Shows up as Mazda Mirror on the phone, for the Mirror app.",            "AirPlay receiver \"Mazda Mirror\" for the MIRROR app",                    1, 2, 1 },
  { "fuel_background", "Fuel while CarPlay shows",  "Keeps counting trip and tank fuel while CarPlay is on screen.",         "Read fuel use while CarPlay shows, for FUEL's trip and tank totals",      1, 2, 1 },
  { "radar",           "Radar detector",            "Connects to the DS1 over Bluetooth. Its key is in ds1key.txt.",         "Connect to the Radenso DS1 radar detector for the RADAR app (docs/radar.md)", 0, 4, 1 },
  { "radar_show",      "Pop up for Ka and laser", "Switches from CarPlay to Radar for a loud Ka or laser alert, and back.", "Switch from CarPlay to RADAR for a loud Ka or laser alert, and back after", 0, 4, 1 },
  { "ssh",             "SSH server",                "Lets a computer on the dongle's Wi-Fi log in on port 22.",            "SSH server on port 22 (keys from authorized_keys)",                       1, 3, 1 },
  { "developer",       "Developer mode",            "Shows Radar, the Tests apps and OBD readings per second.",                "Developer mode: RADAR, the TESTS apps and OBD readings per second (default off)", 0, 3, 1 },
  // not on the screen: switched off from here, nothing but the file could bring the screens back
  { "gauge",           "Our screens",               "",                                                                      "Our screens and the gauges (off: call decline shows a test clip instead)", 1, 0, 0 },
};
#define NSET ((int)(sizeof SET/sizeof*SET))
static int set_val[NSET], set_boot[NSET], set_ok;              // now; as read at start; values set (defaults until loaded)
static char set_txt[4096];                                     // the file as read, for the lines this code does not know
static void set_defaults(void){ if(set_ok)return; for(int i=0;i<NSET;i++)set_val[i]=set_boot[i]=SET[i].def; set_ok=1; }
// the setting a line is about (-1 none) and its value (-1: neither on nor off, or not one of its values)
static int set_line(const char*s,const char*e,int*val){ char k[32],v[8]; int n=0;
  while(s<e&&(*s==' '||*s=='\t'))s++;
  while(s<e&&n<31&&*s!='='&&*s>' ')k[n++]=(char)(*s>='A'&&*s<='Z'?*s+32:*s),s++; k[n]=0;
  while(s<e&&(*s==' '||*s=='\t'))s++; if(s>=e||*s!='=')return -1; s++;
  while(s<e&&(*s==' '||*s=='\t'))s++; n=0; while(s<e&&n<7&&*s>' ')v[n++]=(char)(*s>='A'&&*s<='Z'?*s+32:*s),s++; v[n]=0;
  *val=!strcmp(v,"on")||!strcmp(v,"yes")||!strcmp(v,"1")||!strcmp(v,"true")?1:!strcmp(v,"off")||!strcmp(v,"no")||!strcmp(v,"0")||!strcmp(v,"false")?0:-1;
  for(int i=0;i<NSET;i++)if(!strcmp(k,SET[i].key)){ if(SET[i].ch){ int x=atoi(v); *val=-1; for(const int*c=SET[i].ch;*c;c++)if(*c==x)*val=x; } return i; }
  return -1; }
static const char*set_str(int i){ static char b[12]; if(SET[i].ch){ snprintf(b,sizeof b,"%d",set_val[i]); return b; } return set_val[i]?"on":"off"; }
void screen_settings_load(const char*t){ set_ok=0; set_defaults(); snprintf(set_txt,sizeof set_txt,"%s",t?t:"");
  for(const char*s=set_txt;*s;){ const char*e=strchr(s,'\n'); if(!e)e=s+strlen(s); int v,i=set_line(s,e,&v); if(i>=0&&v>=0)set_val[i]=set_boot[i]=v; s=*e?e+1:e; } }
int screen_settings_save(char*b,int max){ int n=0, seen[NSET]={0}; set_defaults();
#define PUT(...) do{ if(n<max)n+=snprintf(b+n,max-n,__VA_ARGS__); }while(0)
  if(!set_txt[0]){ PUT("# Settings for the Mazda dongle, one a line: name = on, or name = off.\n");
    PUT("# Read when the dongle starts. The SETTINGS app in the car rewrites the values; other lines are kept.\n");
    PUT("# If a setting breaks something, change it here on a computer and put the stick back in.\n"); }
  for(const char*s=set_txt;*s;){ const char*e=strchr(s,'\n'); if(!e)e=s+strlen(s); int v,i=set_line(s,e,&v);
    if(i>=0){ seen[i]=1; PUT("%s = %s\n",SET[i].key,set_str(i)); } else { int l=(int)(e-s); if(l&&s[l-1]=='\r')l--; PUT("%.*s\n",l,s); }
    s=*e?e+1:e; }
  for(int i=0;i<NSET;i++)if(!seen[i])PUT("\n# %s\n%s = %s\n",SET[i].note,SET[i].key,set_str(i));
#undef PUT
  if(n>=max)return 0; snprintf(set_txt,sizeof set_txt,"%s",b); return n; }
static int set_dev(void){ for(int i=0;i<NSET;i++)if(!strcmp(SET[i].key,"developer"))return set_val[i]; return 0; }
// radar and radar_show count only in developer mode: off there, they read as off (the file keeps their values)
int screen_setting(const char*key){ set_defaults(); for(int i=0;i<NSET;i++)if(!strcmp(key,SET[i].key))
    return !strncmp(key,"radar",5)&&!set_dev()?0:set_val[i]; return -1; }
// The screen, as Mazda's own settings: a list of sections; a press opens one, a row a setting. Tilt left/right in a
// section goes to the one before or after. The pane shows the section's icon and sentence, or the selected setting's
// picture (it follows the value) and sentence. A press switches an on/off setting. A setting with values (FRAME RATE)
// is selected by a press: then turning raises or lowers it, in effect at once (the platform reads screen_setting), and
// a press or Back stores it. A change that only counts from the next start says so under the sentence.
static const char*const ST_TABS[]={"Display","CarPlay","System","Radar"};
static const int ST_IC[]={LI_DISPLAY,LI_CARPLAY,LI_SYSTEM,LI_RADAR};
static const char*const ST_SAY[]={"What our screens show, and how smoothly they draw.","How the dongle behaves while CarPlay shows.",
                                  "Remote access and developer tools.","The Radenso DS1 radar detector."};
#define ST_NT (set_dev()?4:3)                                  // the Radar section only in developer mode
static int st_lvl, st_tab, st_sel, st_top, st_edit;            // st_lvl 0: the sections, 1: a section's settings
static char st_k[LS_VIS][64], st_kp[64], st_kf[32]; static int st_kfr=-1;   // what each row, the pane and the frame (level, section) show; st_kfr: the top row drawn, -1 all
static int st_rows(int t,int*o){ int n=0; for(int i=0;i<NSET;i++)if(SET[i].shown==t+1)o[n++]=i; return n; }
static void st_follow(void){ if(st_sel<st_top)st_top=st_sel; if(st_sel>=st_top+LS_VIS)st_top=st_sel-LS_VIS+1; }
static void settings_enter(void){ set_defaults(); st_edit=0; if(st_tab>=ST_NT){ st_tab=ST_NT-1; st_sel=st_top=0; } st_kfr=-1; }
static int st_step(int i,int d){ const int*c=SET[i].ch; int k=0; while(c[k]&&c[k]!=set_val[i])k++; if(!c[k])k=0;   // the next value up or down, stopping at the ends
  k+=d; if(k<0)k=0; if(!c[k])k--; return c[k]; }
static int settings_input(int code){ int o[NSET], n=st_rows(st_tab,o);
  if(st_lvl==0){
    if(code==IN_LEFT||code==IN_TILT_UP){ if(st_tab>0)st_tab--; return 1; }
    if(code==IN_RIGHT||code==IN_TILT_DOWN){ if(st_tab<ST_NT-1)st_tab++; return 1; }
    if(code==IN_PRESS){ st_lvl=1; st_sel=st_top=0; return 1; }
    return code==IN_RELEASE||code==IN_TILT_LEFT||code==IN_TILT_RIGHT; }
  if(st_edit){ int i=o[st_sel];
    if(code==IN_LEFT){ set_val[i]=st_step(i,-1); return 1; }
    if(code==IN_RIGHT){ set_val[i]=st_step(i,1); return 1; }
    if(code==IN_PRESS||code==IN_BACK){ st_edit=0; pending_action=ACT_SETTINGS; return 1; }
    if(code==IN_HOME){ st_edit=0; pending_action=ACT_SETTINGS; return 0; }                 // stored, and Home still goes home
    return code==IN_RELEASE||code==IN_TILT_LEFT||code==IN_TILT_RIGHT||code==IN_TILT_UP||code==IN_TILT_DOWN; }
  if(code==IN_LEFT||code==IN_TILT_UP){ if(st_sel>0)st_sel--; st_follow(); return 1; }
  if(code==IN_RIGHT||code==IN_TILT_DOWN){ if(st_sel<n-1)st_sel++; st_follow(); return 1; }
  if(code==IN_TILT_LEFT){ if(st_tab>0){ st_tab--; st_sel=st_top=0; } return 1; }
  if(code==IN_TILT_RIGHT){ if(st_tab<ST_NT-1){ st_tab++; st_sel=st_top=0; } return 1; }
  if(code==IN_BACK){ st_lvl=0; return 1; }
  if(code==IN_PRESS&&n){ int i=o[st_sel]; if(SET[i].ch)st_edit=1; else { set_val[i]^=1; pending_action=ACT_SETTINGS; } return 1; }
  return code==IN_RELEASE; }
// pictures for the pane, about 360 x 220 around (PX, 220)
static void mini_screen(int x,int y,int w,int h){ aa_rbox(x,y,w,h,8,2,grey(122)); rect(x+20,y+h*55/100,w*35/100,6,grey(58)); rect(x+20,y+h*72/100,w/2,6,grey(58)); }
static void chevron(double x,double y,int dir,Col c){ aa_line(x,y-14,x+dir*14,y,4,c); aa_line(x+dir*14,y,x,y+14,4,c); }   // dir 1 points right
static void set_pic(int i){ const char*k=SET[i].key; int on=set_val[i]; char b[32];
  if(!strcmp(k,"temps")){ mini_screen(PX-170,130,340,180); if(on)text_r(&FONT_TXT,PX+150,168,"194~  212~  186~  104~",224); }
  else if(!strcmp(k,"clock")){ mini_screen(PX-170,130,340,180); if(on)text_c(&FONT_TXT,PX,168,"6:42 pm",240); }
  else if(!strcmp(k,"fps")){ int n=on/5; if(n<1)n=1; double w=340.0/n;
    double bw=w-8, r=fmin(11,bw/2-4), sw=fmin(40,bw-2*r-8);          // the dot and its travel shrink with the boxes, so it stays inside
    for(int f=0;f<n;f++){ double x=PX-170+f*w; aa_rbox(x+4,150,bw,110,4,2,grey(106)); aa_dot(x+w/2-sw/2+sw*f/(n>1?n-1:1),205,r,f==n-1?MRED:grey(208)); }
    snprintf(b,sizeof b,"%d a second",on); text_c(&FONT_TXT,PX,306,b,230); }
  else if(!strcmp(k,"song_banner")){ mini_screen(PX-170,130,340,180);
    if(on){ aa_rbox(PX-10,142,168,52,6,2,MRED); aa_dot(PX+10,176,5,grey(230)); aa_line(PX+14,176,PX+14,156,2.5,grey(230)); rect(PX+32,154,100,6,grey(200)); rect(PX+32,172,64,6,grey(122)); } }
  else if(!strcmp(k,"fades")){ for(int f=0;f<3;f++){ int v=on?(f==0?70:f==1?140:230):(f<2?0:230);   // on: an old picture blending into a new one
      if(v)aa_rbox(PX-170+f*50,140+f*25,240,150,8,2,grey(v)); } }
  else if(!strcmp(k,"nav_fix")){ aa_line(PX-120,330,PX-40,140,3,grey(106)); aa_line(PX+120,330,PX+40,140,3,grey(106));
    Col c=on?grey(240):grey(80); aa_line(PX,300,PX,210,8,c); aa_line(PX,206,PX-26,232,8,c); aa_line(PX,206,PX+26,232,8,c); }
  else if(!strcmp(k,"airplay")){ aa_rbox(PX-170,150,70,130,12,3,grey(208)); Col c=on?MRED:grey(80);
    aa_arc(PX-90,215,22,3,-.9,.9,c); aa_arc(PX-90,215,42,3,-.9,.9,c); mini_screen(PX-10,150,180,130); }
  else if(!strcmp(k,"fuel_background")){ line_icon(LI_FUEL,PX-90,215,110,2.6,grey(208));
    snprintf(b,sizeof b,"%.1f",trip[TR_TANK].gal); text(&FONT_N64,PX,232,b,on?244:90); text(&FONT_TXT,PX,264,"gal this tank",138); }
  else if(!strcmp(k,"ssh")){ aa_rbox(PX-180,150,360,130,8,2,grey(122)); text(&FONT_TXT,PX-160,200,"root@dongle:~#",on?230:90); if(on)rect(PX+16,180,12,24,MRED); }
  else if(!strcmp(k,"developer"))line_icon(LI_TESTS,PX,215,120,2.6,on?grey(230):grey(100));
  else if(!strcmp(k,"radar")){ line_icon(LI_RADAR,PX-40,215,120,2.6,grey(208)); Col c=on?MRED:grey(80); chevron(PX+50,215,1,c); chevron(PX+80,215,1,c); }
  else if(!strcmp(k,"radar_show")){ mini_screen(PX-200,160,150,100); line_icon(LI_CARPLAY,PX-125,200,40,2,grey(138));
    Col c=on?MRED:grey(80); aa_line(PX-30,210,PX+26,210,4,c); chevron(PX+16,210,1,c); aa_rbox(PX+50,160,150,100,8,2,grey(122)); text_c(&FONT_ROW,PX+125,222,"Ka",on?244:100); }
  else line_icon(ST_IC[SET[i].shown-1],PX,210,130,2.6,grey(230)); }
static void settings_draw(const Car*c){ int o[NSET], n=st_rows(st_tab,o); char k[64];
  if(st_lvl==0){ snprintf(k,sizeof k,"0|%d",ST_NT);
    if(st_kfr==-1||strcmp(k,st_kf)){ ls_frame("Settings"); ls_arc(0,ST_NT); for(int v=0;v<LS_VIS;v++)st_k[v][0]=0; strcpy(st_kf,k); st_kfr=0; st_kp[0]=0; }
    for(int v=0;v<LS_VIS;v++){ snprintf(k,sizeof k,"%d|%d",v<ST_NT,v==st_tab); if(!strcmp(k,st_k[v]))continue; strcpy(st_k[v],k);
      if(v>=ST_NT){ ls_row(v,0,0,0); continue; } LsRow r={ST_TABS[v],ST_IC[v],LR_MORE}; ls_row(v,&r,v==st_tab,0); }
    snprintf(k,sizeof k,"S%d",st_tab); if(strcmp(k,st_kp)){ strcpy(st_kp,k); pane_clear(); line_icon(ST_IC[st_tab],PX,210,130,2.6,grey(230)); pane_say(ST_SAY[st_tab],372,176); }
    hdr_ui(c); return; }
  snprintf(k,sizeof k,"1|%d|%d",st_tab,n);
  if(st_kfr==-1||strcmp(k,st_kf)){ ls_frame(ST_TABS[st_tab]); strcpy(st_kf,k); st_kfr=-2; st_kp[0]=0; }
  if(st_kfr!=st_top){ st_kfr=st_top; ls_arc(st_top,n); for(int v=0;v<LS_VIS;v++)st_k[v][0]=0; }                      // a scroll: every row again
  for(int v=0;v<LS_VIS;v++){ int r=st_top+v;
    if(r>=n){ if(st_k[v][0]!='-'){ strcpy(st_k[v],"-"); ls_row(v,0,0,0); } continue; }
    int i=o[r], sel=r==st_sel, ed=sel&&st_edit; snprintf(k,sizeof k,"%d|%d|%d|%d",i,set_val[i],sel,ed); if(!strcmp(k,st_k[v]))continue; strcpy(st_k[v],k);
    LsRow w={SET[i].label,LI_NONE,SET[i].ch?LR_VALUE:LR_CHECK,set_val[i]}; if(SET[i].ch)snprintf(w.val,sizeof w.val,"%d",set_val[i]);
    ls_row(v,&w,sel,ed); }
  if(n){ int i=o[st_sel], nx=!SET[i].live&&set_val[i]!=set_boot[i];
    snprintf(k,sizeof k,"P%d|%d|%d|%d",i,set_val[i],st_edit,nx);
    if(strcmp(k,st_kp)){ strcpy(st_kp,k); pane_clear(); set_pic(i); pane_say(SET[i].desc,388,176);
      if(nx)text_c(&FONT_TXT,PX,458,"At the next start",230), rect(PX-110,446,8,8,MRED);
      if(st_edit){ int lo=set_val[i]==SET[i].ch[0], hi=set_val[i]==st_step(i,1); chevron(PX-235,216,-1,lo?grey(51):MRED); chevron(PX+235,216,1,hi?grey(51):MRED); } } }
  hdr_ui(c); }

// ---------------------------------------------------------------- EJECT: make the stick safe to pull
// Opening it (the tile, or Back held 5 s anywhere: mitm sends IN_EJECT) asks the platform to stop writing to the stick
// and remount it read-only whatever the engine does (ACT_EJECT); Car.stick says how that went. A press undoes it.
// Leaving the screen keeps the stick read-only until a press here, or the next start.
static int ej_on, ej_drawn;
static void eject_enter(void){ header_static("Eject"); ej_on=1; pending_action=ACT_EJECT; ej_drawn=-1; }
static int eject_input(int code){
  if(code==IN_PRESS){ ej_on^=1; pending_action=ej_on?ACT_EJECT:ACT_EJECT_CANCEL; return 1; }
  return code==IN_RELEASE||code==IN_LEFT||code==IN_RIGHT||code==IN_TILT_LEFT||code==IN_TILT_RIGHT||code==IN_TILT_UP||code==IN_TILT_DOWN; }
static void eject_draw(const Car*c){ int st=ej_on?(c->stick==STICK_IN_USE?STICK_WAIT:c->stick):STICK_IN_USE;
  if(st!=ej_drawn){ ej_drawn=st; static const char*big[]={"THE STICK IS IN USE","FINISHING WRITES...","SAFE TO REMOVE THE STICK","NOT SAFE YET","NO STICK"};
    static const char*sub[]={"WRITTEN ONCE A MINUTE, READ-ONLY IN BETWEEN.  PRESS TO MAKE IT SAFE TO PULL",
                             "SAVING THE FUEL TOTALS AND THE LAST LOG LINES, THEN READ-ONLY",
                             "PRESS TO KEEP USING IT.  OTHERWISE READ-ONLY UNTIL THE NEXT START",
                             "A PROGRAM HAS A FILE OPEN ON IT (SEE car.log).  PRESS TWICE TO RETRY",
                             "NOTHING IS MOUNTED: IT IS ALREADY OUT, OR NEVER WAS IN"};
    Col bg=st==STICK_SAFE?GRN:st==STICK_BUSY?AMB:st==STICK_WAIT?LIVE:PANEL; int dark=st==STICK_SAFE||st==STICK_BUSY;
    rect(0,78,W,H-78,BG); rrect(60,110,W-120,250,18,bg);
    text_c(&FONT_MED,W/2,250,big[st],dark?16:235); rect(0,400,W,80,BG); text_c(&FONT_SML,W/2,440,sub[st],170); }
  header(c); }

// ---------------------------------------------------------------- RADAR: the Radenso DS1 radar detector
// Shown while radar = on in SETTINGS (the platform runs ds1test, docs/radar.md). Two pages, tilt left/right:
// ALERTS: the alert now (band, frequency in big digits, a RISK score and what made it), a camera ahead from the DS1's
//   GPS database, the link and the DS1's volume. A press, or the wheel's hang-up button on
//   any screen, mutes (ACT_RADAR_MUTE). Tilt down, or hang-up twice during an alert, locks the alert out: the DS1 is
//   asked to remember it (ACT_RADAR_LOCK, its "mute memory") and we note the place as locked too.
// DETECTOR: the DS1's settings in five sections, as SETTINGS (Back or tilt left on the sections: ALERTS), written back one at a
//   time (ACT_RADAR_SET).
// Firmware 1.21 sends strength 1-3 so far (logs/car77), id 00 for every alert and no direction, so none is drawn.


// the alerts lately, newest first, for RISK: first strength, seen here before, locked, how long, the slowest speed meanwhile
#define RH_N 6
typedef struct { char band[8], freq[12]; int first, before, locked, spot; double t0, t1, minmph; } RHist;   // spot: its place, -1 none
static RHist rh[RH_N]; static int rh_n;
#define RT_N 32
#define RECENT_S 900
static double rt[RT_N]; static int rt_i;                         // when the last alerts started (Car.t), for "N ALERTS IN THE LAST 15 MIN"
static Ds1Alert ra_now[DS1_AN]; static int ra_now_n;            // the alerts in the last Car, for screen_radar_lock
static RHist*rh_of(const Car*c,const Ds1Alert*a){ for(int j=0;j<rh_n;j++)if(!strcmp(a->band,rh[j].band)&&!strcmp(a->freq,rh[j].freq)&&c->t-rh[j].t1<3)return &rh[j]; return 0; }
// RISK, 0-100: how likely an alert is police. Band first (laser and Ka are almost never anything else; K is mostly
// door openers and other cars' blind-spot sensors), then strength, an instant-on start (a gun switched on at us
// starts strong; a fixed source rises slowly as we near it), a K or X source that stays with us for 20 s at 15 mph or
// more (another car's sensor), and a place where the same source was seen before or was locked out.
static int risk(const Ds1Alert*a,const RHist*h,char*why,int wn){ int r, m=0; const char*b=a->band; int K=!strcmp(b,"K")||!strcmp(b,"X"), las=b[0]=='L';
#define WHY(...) do{ if(m<wn)m+=snprintf(why+m,wn-m,__VA_ARGS__); }while(0)
  int base=las?90:!strcmp(b,"KA")?65:!strncmp(b,"MR",2)?55:!strcmp(b,"K")?25:!strcmp(b,"X")?10:30; r=base; WHY("%s +%d",las?"LASER":b,base);
  double f=atof(a->freq); if(!strcmp(b,"KA")&&((f>=33.7&&f<=33.9)||(f>=34.6&&f<=34.8)||(f>=35.4&&f<=35.6))){ r+=10; WHY("   POLICE FREQUENCY +10"); }
  int s=(a->rssi>1?a->rssi-1:0)*8; if(s>24)s=24; if(s){ r+=s; WHY("   STRENGTH %d +%d",a->rssi,s); }
  if(h&&h->first>=3&&!las){ r+=20; WHY("   INSTANT-ON +20"); }
  if(h&&K&&h->t1-h->t0>=20&&h->minmph>=15){ r-=25; WHY("   MOVING WITH US -25"); }
  if(h&&h->locked){ r-=50; WHY("   LOCKED OUT HERE -50"); }
  else if(h&&h->before>=2){ int n=h->before>4?4:h->before, k=(K?10:5)*n; r-=k; WHY("   SEEN HERE %dX -%d",h->before,k); }
#undef WHY
  return r<0?0:r>100?100:r; }
static void radar_update(const Car*c){ double mph=car_mph(c);
  ra_now_n=0;
  for(int i=0;i<c->ds1_n&&i<DS1_AN&&c->ds1==DS1_CONNECTED;i++){ const Ds1Alert*a=&c->ds1_a[i]; RHist*h=rh_of(c,a); ra_now[ra_now_n++]=*a;
    if(!h){ if(rh_n<RH_N)rh_n++; memmove(rh+1,rh,(rh_n-1)*sizeof*rh); h=&rh[0]; memset(h,0,sizeof*h);
      snprintf(h->band,sizeof h->band,"%s",a->band); snprintf(h->freq,sizeof h->freq,"%s",a->freq); h->t0=h->t1=c->t; h->first=a->rssi; h->minmph=1e9; h->spot=-1; rt[rt_i++%RT_N]=c->t;
      if(gps_fresh(c)){ int k=sp_find(c,a->band,a->freq); if(k<0)k=sp_add(c,a->band,a->freq);
        if(k>=0){ Spot*s=&sp[k]; h->spot=k; h->before=s->n; h->locked=s->locked; if(c->t-s->seen>600){ s->n++; s->seen=c->t; sp_dirty=1; } } } }
    h->t1=c->t; if(mph>=0&&mph<h->minmph)h->minmph=mph;
    if(h->spot>=0&&h->spot<sp_n){ char w[4]; int r=risk(a,h,w,0); if(r>sp[h->spot].maxr){ sp[h->spot].maxr=r; sp_dirty=1; } } } }
static void radar_lock_now(void){
  for(int i=0;i<ra_now_n;i++){ const Ds1Alert*a=&ra_now[i];
    for(int j=0;j<rh_n;j++)if(!strcmp(a->band,rh[j].band)&&!strcmp(a->freq,rh[j].freq)&&T-rh[j].t1<3)rh[j].locked=1; }
  sp_dirty|=ra_now_n>0; }
// places get locked in screen_update's next call, where the Car (and its GPS) is at hand
static int ra_lock_req;
static void radar_lock_places(const Car*c){ if(!ra_lock_req)return; ra_lock_req=0; if(!gps_fresh(c))return;
  for(int i=0;i<ra_now_n;i++){ int k=sp_find(c,ra_now[i].band,ra_now[i].freq); if(k<0)k=sp_add(c,ra_now[i].band,ra_now[i].freq); if(k>=0){ sp[k].locked=1; if(!sp[k].n)sp[k].n=1; } }
  sp_dirty=1; }
void screen_radar_lock(void){ radar_lock_now(); ra_lock_req=1; }

static Col band_col(const char*b){ return !strcmp(b,"KA")||b[0]=='L'?RED:!strcmp(b,"K")||!strcmp(b,"X")?AMB:VAC; }
static const char*cam_name(const char*p){ return !strcmp(p,"SPEEDCAM")?"SPEED CAMERA":!strcmp(p,"REDLIGHT")?"RED LIGHT CAM":!strcmp(p,"USERMARK")?"YOUR MARK":"LIGHT + SPEED"; }
static void fit_c(const Font*f,int xc,int y,const char*s,int luma,int maxw){ int w=text_w(f,s);   // centred, shrunk to fit maxw
  if(w<=maxw)text_c(f,xc,y,s,luma); else text_kc(f,xc,y,s,luma,(double)maxw/w); }
static int has_freq(const char*f){ return atof(f)>0; }               // a laser alert comes with frequency 0
static Col risk_col(int r){ return r>=60?RED:r>=30?AMB:GRN; }
static const char*risk_word(int r){ return r>=60?"HIGH":r>=30?"MEDIUM":"LOW"; }

// ---- the DETECTOR page: the DS1's settings (byte n of the settings line is setting n; BTreqSETC:n=v writes it)
enum { DK_BOOL, DK_NUM, DK_LIST, DK_ACT };
typedef struct { int num; const char*label; int kind, lo, hi, step, mul; const char*const*names; } DsSet;   // shown value = v * mul (mul 0: 1)
static const char*const DS_MODE[]={"Auto / City","Custom"}, *const DS_LOCKB[]={"K and X","All bands"};
static const DsSet DSS[]={                                                       // in section order, see DS_T0
  { 65,"Volume",DK_NUM,0,9,1 },                     { 61,"Auto mute",DK_BOOL },
  { 62,"Auto mute after",DK_NUM,0,2,1,-1 },         { 63,"Auto mute volume",DK_NUM,0,5,1,10 },
  { 3,"Low speed mute below",DK_NUM,0,60,5 },       { 79,"Ka low speed mute below",DK_NUM,0,60,5 },
  { 0,"Mode",DK_LIST,0,1,1,0,DS_MODE },
  { 5,"Laser",DK_BOOL }, { 6,"Ka",DK_BOOL }, { 8,"K",DK_BOOL }, { 9,"X",DK_BOOL }, { 7,"MRCD photo radar",DK_BOOL },
  { 27,"K filter",DK_BOOL }, { 26,"Ka filter",DK_BOOL }, { 28,"TSR filter",DK_BOOL },
  { 43,"GPS",DK_BOOL },
  { 48,"Red light cameras",DK_BOOL }, { 49,"Speed cameras",DK_BOOL }, { 50,"Red light + speed",DK_BOOL },
  { 4,"Overspeed warning above",DK_NUM,0,100,5 },
  { 45,"Auto lockouts",DK_BOOL }, { 69,"Lockouts for",DK_LIST,0,1,1,0,DS_LOCKB },
  { 54,"Delete the DS1's lockouts",DK_ACT },        { -1,"Forget our places",DK_ACT },
};
#define DS_N ((int)(sizeof DSS/sizeof*DSS))
// the pane's sentence for each, in DSS order
static const char*const DS_SAY[]={
  "The DS1's own speaker, 0 to 9.", "Turns an alert down after a few beeps.", "Beeps at full volume before it turns down.",
  "How loud an alert stays once it is turned down.", "Alerts stay quiet below this speed, in town and in traffic.",
  "The same for Ka alone. Off keeps Ka loud at any speed.", "Auto/City filters for driving in town; Custom uses the bands.",
  "Police lidar guns. Leave it on.", "The band most police radar uses.", "Some police radar, and many door and car sensors.",
  "Old radar; today mostly shop doors.", "Low-power photo radar used by speed cameras.",
  "Ignores the blind-spot radar of nearby cars.", "Ignores Ka signals that don't look like a police gun.",
  "Ignores traffic sensors on poles over the road.", "Needed for cameras, lockouts and the speed mutes.",
  "Warns before a known red light camera.", "Warns before a known speed camera.", "Cameras that do both.",
  "Beeps when you pass this speed. Off: never.", "Learns alerts that repeat in one place, such as a store door.",
  "Which bands it may learn. Ka and laser are safer left out.", "Forgets every place the DS1 learned. Press twice.",
  "Forgets the places we noted as seen or locked. Press twice." };
// The page is a drill-down like SETTINGS: the sections, then a section's settings, each written back to the DS1 on
// its own (ACT_RADAR_SET). Tilt left/right in a section goes to the one before or after; Back, or tilt left on the
// sections, goes back to ALERTS.
static const char*const DS_TABS[]={"Sound","Bands","Filters","GPS","Lockouts"};
static const int DS_IC[]={LI_SOUND,LI_BANDS,LI_FILTERS,LI_GPS,LI_LOCK};
static const char*const DS_TSAY[]={"How loud the DS1 is, and when it quiets itself.","Which kinds of radar and laser the DS1 listens for.",
  "Ignore what isn't police.","Cameras and speeds from the DS1's GPS.","False alerts the DS1 learns to ignore."};
static const int DS_T0[]={0,6,12,15,20,DS_N};                                   // section t is DSS[DS_T0[t]] .. DSS[DS_T0[t+1]-1]
#define DS_NT 5
static int ds_lvl, ds_tab, ds_sel, ds_top, ds_edit, ds_ev, ds_armed=-1, ds_req_n, ds_req_v, ds_want[DS_N]; static double ds_want_t[DS_N];
static char ds_k[LS_VIS][96], ds_kp[128], ds_kf[32];                             // what each row, the pane and the frame show
static int ra_page;                                                // 0 ALERTS, 1 DETECTOR
void screen_radar_setting(int*num,int*val){ *num=ds_req_n; *val=ds_req_v; }
static int ds_val(const Car*c,int i){ int n=DSS[i].num; return n>=0&&n<c->ds1_set_n?c->ds1_set[n]:-1; }
static void ds_show(const DsSet*d,int v,char*b,int n){
  if(v<0){ snprintf(b,n,"--"); return; }
  if(d->kind==DK_BOOL)snprintf(b,n,"%s",v?"On":"Off");
  else if(d->kind==DK_LIST)snprintf(b,n,"%s",v>=d->lo&&v<=d->hi?d->names[v]:"?");
  else if(d->num==3||d->num==79||d->num==4){ if(v)snprintf(b,n,"%d mph",v); else snprintf(b,n,"Off"); }
  else if(d->mul>0)snprintf(b,n,"%d%%",v*d->mul);
  else snprintf(b,n,"%d",d->mul<0?v+1:v); }
static void ds_write(int i,int v){ ds_req_n=DSS[i].num; ds_req_v=v; ds_want[i]=v; ds_want_t[i]=T; pending_action=ACT_RADAR_SET; }
static void ds_follow(void){ int r=ds_sel-DS_T0[ds_tab]; if(r<ds_top)ds_top=r; if(r>=ds_top+LS_VIS)ds_top=r-LS_VIS+1; }
static int ds_input(int code){ const DsSet*d=&DSS[ds_sel];
  if(ds_lvl==0){
    if(code==IN_LEFT||code==IN_TILT_UP){ if(ds_tab>0)ds_tab--; return 1; }
    if(code==IN_RIGHT||code==IN_TILT_DOWN){ if(ds_tab<DS_NT-1)ds_tab++; return 1; }
    if(code==IN_PRESS){ ds_lvl=1; ds_sel=DS_T0[ds_tab]; ds_top=0; ds_armed=-1; return 1; }
    if(code==IN_TILT_LEFT||code==IN_BACK){ ra_page=0; return 1; }
    return code==IN_RELEASE||code==IN_TILT_RIGHT; }
  if(ds_edit){ if(code==IN_LEFT||code==IN_RIGHT){ int v=ds_ev+(code==IN_RIGHT?d->step:-d->step); ds_ev=v<d->lo?d->lo:v>d->hi?d->hi:v; return 1; }
    if(code==IN_PRESS){ ds_edit=0; ds_write(ds_sel,ds_ev); return 1; }
    if(code==IN_BACK){ ds_edit=0; return 1; }
    return code==IN_RELEASE||code==IN_TILT_UP||code==IN_TILT_DOWN||code==IN_TILT_LEFT||code==IN_TILT_RIGHT; }
  if(code==IN_LEFT||code==IN_TILT_UP){ if(ds_sel>DS_T0[ds_tab])ds_sel--; ds_armed=-1; ds_follow(); return 1; }
  if(code==IN_RIGHT||code==IN_TILT_DOWN){ if(ds_sel<DS_T0[ds_tab+1]-1)ds_sel++; ds_armed=-1; ds_follow(); return 1; }
  if(code==IN_TILT_RIGHT){ if(ds_tab<DS_NT-1){ ds_tab++; ds_sel=DS_T0[ds_tab]; ds_top=0; ds_armed=-1; } return 1; }
  if(code==IN_TILT_LEFT){ if(ds_tab>0){ ds_tab--; ds_sel=DS_T0[ds_tab]; ds_top=0; ds_armed=-1; } return 1; }
  if(code==IN_BACK){ if(ds_armed>=0)ds_armed=-1; else ds_lvl=0; return 1; }
  if(code!=IN_PRESS)return code==IN_RELEASE;
  if(d->kind==DK_ACT){ if(ds_armed!=ds_sel){ ds_armed=ds_sel; return 1; } ds_armed=-1;
    if(d->num<0){ sp_n=0; sp_dirty=1; } else ds_write(ds_sel,1); return 1; }
  ds_edit=-1; return 1; }                                                          // -1: ds_draw switches it or starts the edit from the value shown
// pictures for the pane, about 360 x 220 around (PX, 220); v is the value shown (-1: not known)
static void speaker(double x,double y,int muted){ double p[]={x,y-14,x+14,y-14,x+32,y-30,x+32,y+30,x+14,y+14,x,y+14,x,y-14}; aa_poly(p,7,3,grey(230));
  if(muted){ aa_line(x+46,y-16,x+76,y+14,4,MRED); aa_line(x+76,y-16,x+46,y+14,4,MRED); } }
static void chip(int x,int y,int w,const char*label,int on,const char*sub){
  if(on)rrect(x-w/2,y,w,70,12,MRED); else aa_rbox(x-w/2,y,w,70,12,2.5,grey(106));
  text_c(&FONT_N64,x,y+58,label,on?255:150); if(sub)text_c(&FONT_TXT,x,y+108,sub,154); }
static void speedo(int v,int max,int above){ const double cx=PX,cy=300,r=140; char b[16];
#define SA(x) (M_PI+M_PI*fmin((x),max)/max)
  aa_arc(cx,cy,r,14,M_PI,2*M_PI,grey(43));
  if(v>0){ if(above)aa_arc(cx,cy,r,14,SA(v),2*M_PI,MRED); else aa_arc(cx,cy,r,14,M_PI,SA(v),MRED); }
  for(int k=0;k<=6;k++){ double a=SA(max*k/6.0); aa_line(cx+(r+10)*cos(a),cy+(r+10)*sin(a),cx+(r+18)*cos(a),cy+(r+18)*sin(a),2,grey(119));
    snprintf(b,sizeof b,"%d",max*k/6); text_c(&FONT_TXT,(int)(cx+(r+40)*cos(a)),(int)(cy+(r+40)*sin(a))+8,b,136); }
  if(v>0){ double a=SA(v); aa_line(cx+(r-22)*cos(a),cy+(r-22)*sin(a),cx+(r+6)*cos(a),cy+(r+6)*sin(a),4,grey(255)); snprintf(b,sizeof b,"%d",v); }
  else strcpy(b,"Off");
  text_c(&FONT_N64,(int)cx,(int)cy-14,b,244); if(v>0)text_c(&FONT_TXT,(int)cx,(int)cy+16,"mph",154);
#undef SA
}
static void ds_pic(int i,int v){ const DsSet*d=&DSS[i]; int on=v>0; Col w=grey(208);
  switch(i){
  case 0: speaker(PX-190,215,0); for(int k=0;k<9;k++){ int h=(k+1)*11; rect(PX-100+k*32,250-h,22,h,k<v?(k==v-1?MRED:grey(230)):grey(43)); } break;
  case 1: speaker(PX-60,215,on); break;
  case 2: for(int k=0;k<=(v<0?1:v);k++)aa_dot(PX-150+k*50,215,14,grey(230)); speaker(PX+60,215,1); break;
  case 3: speaker(PX-200,215,0); rect(PX-110,205,280,20,grey(43)); if(v>0)rect(PX-110,205,280*v/5,20,MRED); break;
  case 4: case 5: speedo(v<0?0:v,60,0); break;
  case 19: speedo(v<0?0:v,100,1); break;
  case 6: chip(PX-105,170,190,"Auto",v==0,0); chip(PX+105,170,190,"Custom",v==1,0); break;
  case 7: chip(PX,160,220,"Laser",on,"904 nm"); break;
  case 8: chip(PX,160,220,"Ka",on,"33.4 to 36.0 GHz"); break;
  case 9: chip(PX,160,220,"K",on,"24.05 to 24.25 GHz"); break;
  case 10: chip(PX,160,220,"X",on,"10.5 GHz"); break;
  case 11: chip(PX,160,240,"MRCD",on,"24.1 GHz"); break;
  case 12: line_icon(LI_CAR,PX-90,215,110,2.6,w); aa_arc(PX-30,215,30,3,-.9,.9,grey(136)); aa_arc(PX-30,215,52,3,-.9,.9,grey(136)); if(on)aa_line(PX+50,165,PX+50,265,5,MRED); break;
  case 13: chip(PX,160,220,"Ka",0,on?"filtered":"all of it"); if(on)aa_line(PX-120,195,PX+120,195,4,MRED); break;
  case 14: aa_line(PX,320,PX,150,5,grey(189)); aa_line(PX,150,PX+90,150,5,grey(189)); rect(PX+80,150,30,20,grey(189));
    if(on){ aa_line(PX+40,290,PX+100,230,4,MRED); aa_line(PX+100,290,PX+40,230,4,MRED); } break;
  case 15: line_icon(LI_GPS,PX,215,120,2.6,on?grey(230):grey(100)); break;
  case 16: aa_rbox(PX-35,140,70,170,12,3,w); aa_dot(PX,178,20,on?MRED:grey(51)); aa_dot(PX,225,20,grey(51)); aa_dot(PX,272,20,grey(51)); break;
  case 17: aa_rbox(PX-80,170,130,80,10,3,w); aa_ring(PX-15,210,24,3,w); { double p[]={PX+50,190,PX+90,170,PX+90,250,PX+50,230}; aa_poly(p,4,3,w); } if(on)aa_dot(PX+70,150,8,MRED); break;
  case 18: aa_rbox(PX-140,150,50,130,10,3,w); aa_dot(PX-115,180,14,on?MRED:grey(51)); aa_dot(PX-115,215,14,grey(51)); aa_dot(PX-115,250,14,grey(51));
    aa_rbox(PX-40,180,120,70,10,3,w); aa_ring(PX+20,215,20,3,w); break;
  case 20: line_icon(LI_GPS,PX-40,210,110,2.6,w); line_icon(LI_LOCK,PX+50,250,56,3,on?MRED:grey(100)); break;
  case 21: chip(PX-110,170,200,"K, X",v==0,0); chip(PX+110,170,200,"All",v==1,0); break;
  case 22: { double p[]={PX-40,160,PX-32,290,PX+32,290,PX+40,160}; aa_poly(p,4,3,w); aa_line(PX-50,160,PX+50,160,3,w); double q[]={PX-20,160,PX-20,146,PX+20,146,PX+20,160}; aa_poly(q,4,3,w); break; }
  case 23: { char b[48]; int nl=0; for(int j=0;j<sp_n;j++)nl+=sp[j].locked; line_icon(LI_GPS,PX,200,110,2.6,w);
    aa_line(PX+40,236,PX+76,272,4,MRED); aa_line(PX+76,236,PX+40,272,4,MRED); snprintf(b,sizeof b,"Our places: %d, locked: %d",sp_n,nl); text_c(&FONT_TXT,PX,320,b,189); break; }
  default: line_icon(DS_IC[ds_tab],PX,210,130,2.6,grey(230)); }
  (void)d; }
static void ds_enter(void){ ds_kf[0]=0; }
static void ds_draw(const Car*c){ char v[32], k[128]; int on=c->ds1==DS1_CONNECTED&&c->ds1_set_n>0;
  if(ds_edit==-1){ const DsSet*d=&DSS[ds_sel]; int cur=ds_val(c,ds_sel); ds_edit=0;
    if(on&&cur>=0){ if(d->kind==DK_BOOL)ds_write(ds_sel,!cur); else { ds_edit=1; ds_ev=cur<d->lo?d->lo:cur>d->hi?d->hi:cur; } } }
  if(ds_lvl==0){
    if(strcmp(ds_kf,"0")){ strcpy(ds_kf,"0"); ls_frame("Detector"); ls_arc(0,DS_NT); for(int r=0;r<LS_VIS;r++)ds_k[r][0]=0; ds_kp[0]=0; }
    for(int r=0;r<LS_VIS;r++){ snprintf(k,sizeof k,"%d|%d",r<DS_NT,r==ds_tab); if(!strcmp(k,ds_k[r]))continue; strcpy(ds_k[r],k);
      if(r>=DS_NT){ ls_row(r,0,0,0); continue; } LsRow w={DS_TABS[r],DS_IC[r],LR_MORE}; ls_row(r,&w,r==ds_tab,0); }
    snprintf(k,sizeof k,"S%d|%d",ds_tab,on);
    if(strcmp(k,ds_kp)){ strcpy(ds_kp,k); pane_clear(); line_icon(DS_IC[ds_tab],PX,210,130,2.6,grey(230)); pane_say(DS_TSAY[ds_tab],372,176);
      if(!on){ rect(PX-112,446,8,8,MRED); text_c(&FONT_TXT,PX,458,"DS1 not connected",230); } }
    return; }
  int t0=DS_T0[ds_tab], n=DS_T0[ds_tab+1]-t0; ds_follow();
  static int ds_topdrawn=-1; snprintf(k,sizeof k,"1|%d",ds_tab);
  if(strcmp(k,ds_kf)){ strcpy(ds_kf,k); ls_frame(DS_TABS[ds_tab]); ds_topdrawn=-1; ds_kp[0]=0; }
  if(ds_topdrawn!=ds_top){ ds_topdrawn=ds_top; ls_arc(ds_top,n); for(int r=0;r<LS_VIS;r++)ds_k[r][0]=0; }                 // a scroll: every row again
  int shown_sel=-1, pend_sel=0;
  for(int r=0;r<LS_VIS;r++){ int i=t0+ds_top+r;
    if(ds_top+r>=n){ if(ds_k[r][0]!='-'){ strcpy(ds_k[r],"-"); ls_row(r,0,0,0); } continue; }
    const DsSet*d=&DSS[i]; int sel=i==ds_sel, ed=sel&&ds_edit==1, cur=ds_val(c,i), pend=ds_want_t[i]>0&&T-ds_want_t[i]<4&&cur!=ds_want[i]&&d->kind!=DK_ACT;
    if(ds_want_t[i]>0&&(cur==ds_want[i]||T-ds_want_t[i]>=4))ds_want_t[i]=0;
    int val=ed?ds_ev:pend?ds_want[i]:on?cur:-1; if(sel){ shown_sel=val; pend_sel=pend; }
    LsRow w={d->label,LI_NONE,LR_VALUE}; w.vlum=pend?255:0;
    if(d->kind==DK_ACT)snprintf(w.val,sizeof w.val,"%s",ds_armed==i?"Press again":"");
    else if(d->kind==DK_BOOL&&val>=0){ w.kind=LR_CHECK; w.on=val; }
    else ds_show(d,val,w.val,sizeof w.val);
    snprintf(k,sizeof k,"%d|%d|%d|%d|%d|%s",i,sel,ed,w.kind,w.on,w.val); if(!strcmp(k,ds_k[r]))continue; strcpy(ds_k[r],k);
    ls_row(r,&w,sel,ed); }
  const DsSet*d=&DSS[ds_sel]; int nl=0; for(int j=0;j<sp_n;j++)nl+=sp[j].locked;
  snprintf(k,sizeof k,"P%d|%d|%d|%d|%d|%d|%d|%d",ds_sel,shown_sel,ds_edit,pend_sel,on,ds_armed==ds_sel,sp_n,nl);
  if(strcmp(k,ds_kp)){ strcpy(ds_kp,k); pane_clear(); ds_pic(ds_sel,shown_sel);
    if(ds_armed==ds_sel)pane_say("Press again to do it. Turn or Back to cancel.",388,230); else pane_say(DS_SAY[ds_sel],388,176);
    if(!on&&d->num>=0){ rect(PX-112,446,8,8,MRED); text_c(&FONT_TXT,PX,458,"DS1 not connected",230); }
    else if(pend_sel)text_c(&FONT_TXT,PX,458,"Sending to the DS1",230);
    if(ds_edit==1){ int lo=ds_ev<=d->lo, hi=ds_ev>=d->hi; chevron(PX-235,216,-1,lo?grey(51):MRED); chevron(PX+235,216,1,hi?grey(51):MRED); } }
  (void)v; }

static char ra_kst[64], ra_kmain[64], ra_krisk[32], ra_kcam[64], ra_kfoot[16]; static int ra_drawn_page=-1;
static void radar_enter(void){ ra_drawn_page=ra_page; if(ra_page){ ds_enter(); return; } header_static("Radar");
  ra_kst[0]=ra_kmain[0]=ra_krisk[0]=ra_kcam[0]=ra_kfoot[0]=0; }
static int radar_input(int code){
  if(ra_page==1)return ds_input(code);                              // radar_draw notices a change of page
  if(code==IN_TILT_RIGHT){ ra_page=1; ds_lvl=0; return 1; }
  if(code==IN_PRESS){ pending_action=ACT_RADAR_MUTE; return 1; }
  if(code==IN_TILT_DOWN){ if(ra_now_n){ radar_lock_now(); ra_lock_req=1; pending_action=ACT_RADAR_LOCK; } return 1; }
  return code==IN_RELEASE||code==IN_LEFT||code==IN_RIGHT||code==IN_TILT_LEFT||code==IN_TILT_UP; }
// The area risk map (tools/risk_map.py: speed crashes, traffic and fines per resident), one byte a cell of 1/360
// degree, in whole-degree tiles the platform hands over as the car moves (screen.h). RISK_SLOTS covers the 3 x 3
// around the car and a few more, so going back and forth over a tile edge does not reload.
#define RISK_SLOTS 12
static struct { int lat, lon, held; unsigned last; unsigned char*c; } rmap[RISK_SLOTS]; static unsigned rmap_clock;
static int rmap_find(int lat0,int lon0){ for(int i=0;i<RISK_SLOTS;i++)if(rmap[i].held&&rmap[i].lat==lat0&&rmap[i].lon==lon0){ rmap[i].last=++rmap_clock; return i; } return -1; }
int screen_risk_has(int lat0,int lon0){ return rmap_find(lat0,lon0)>=0; }
void screen_risk_tile(int lat0,int lon0,const unsigned char*cells){ int i=rmap_find(lat0,lon0);
  if(i<0){ i=0; for(int k=1;k<RISK_SLOTS;k++)if(!rmap[k].held||(rmap[i].held&&rmap[k].last<rmap[i].last))i=k; }   // a free slot, else the one unused longest
  if(cells){ if(!rmap[i].c)rmap[i].c=malloc(RISK_N*RISK_N); if(!rmap[i].c){ rmap[i].held=0; return; } memcpy(rmap[i].c,cells,RISK_N*RISK_N); }
  else { free(rmap[i].c); rmap[i].c=0; }
  rmap[i].lat=lat0; rmap[i].lon=lon0; rmap[i].held=1; rmap[i].last=++rmap_clock; }
static int heat_at(double la,double lo){ int y0=(int)floor(la), x0=(int)floor(lo), i=rmap_find(y0,x0);   // the map's score here, 0 if none
  if(i<0||!rmap[i].c)return 0;
  int r=(int)((la-y0)*RISK_N), k=(int)((lo-x0)*RISK_N); if(r<0)r=0; if(r>=RISK_N)r=RISK_N-1; if(k<0)k=0; if(k>=RISK_N)k=RISK_N-1;
  return rmap[i].c[r*RISK_N+k]; }
// AREA RISK, between alerts: the area risk map's score here (up to 90), plus our own places within a mile (nearer counts
// more) where an alert once scored HIGH (60+) and was not locked out. At least 10.
static int area_r=-1; static double area_t=-1;
static int area_risk(const Car*c){
  if(c->t-area_t<1&&area_t>=0)return area_r; area_t=c->t;
  if(!gps_fresh(c)){ area_r=-1; return area_r; }
  double w=0;
  for(int i=0;i<sp_n;i++){ if(sp[i].locked||sp[i].maxr<60)continue; double d=sp_dist(c->gps_lat,c->gps_lon,sp[i].lat,sp[i].lon); if(d>=1609)continue;
    w+=(1-d/1609)*sp[i].maxr/100.0; }
  int base=heat_at(c->gps_lat,c->gps_lon)*9/10; if(base<10)base=10;
  int r=(int)(base+40*w+0.5); area_r=r>100?100:r; return area_r; }
// ALERTS: the link and the DS1's volume on top; the alert, or ALL CLEAR with the AREA RISK, below; a camera panel at
// the right only while the DS1 says a camera is ahead
// a box coloured by the risk, with the score big and its word under it: read at a glance while driving
static void risk_box(int x,int y,const char*title,int rk,Col around){
  rect(x-8,y-4,198,196,around); rrect(x-2,y,186,184,16,BG);
  if(rk<0){ rrect(x+3,y+5,176,174,12,PANEL); fit_c(&FONT_SML,x+91,y+60,title,170,136); fit_c(&FONT_MED,x+91,y+128,"NO GPS",170,136); return; }
  char b[8]; snprintf(b,sizeof b,"%d",rk);
  rrect(x+3,y+5,176,174,12,risk_col(rk)); fit_c(&FONT_SML,x+91,y+42,title,16,136);
  double k=0.6; int w=text_w(&FONT_BIG,b); if(w*k>136)k=136.0/w; text_kc(&FONT_BIG,x+91,y+124,b,16,k); fit_c(&FONT_SML,x+91,y+162,risk_word(rk),16,136); }
static void icon_muted(int x,int y,Col c){ rect(x,y+18,16,22,c); tri(x+14,y+18,x+34,y+2,x+34,y+56,c); tri(x+14,y+40,x+34,y+56,x+14,y+18,c);   // a speaker, crossed out
  line(x+44,y+16,x+68,y+42,6,c); line(x+44,y+42,x+68,y+16,6,c); }
static void radar_draw(const Car*c){ char b[160], k[160]; int st=c->ds1<DS1_OFF||c->ds1>DS1_FAILED?DS1_FAILED:c->ds1, on=st==DS1_CONNECTED;
  if(ra_drawn_page!=ra_page)radar_enter();
  if(ra_page==1){ ds_draw(c); hdr_ui(c); return; }
  int n=on?(c->ds1_n<0?0:c->ds1_n>DS1_AN?DS1_AN:c->ds1_n):0, top=0;
  for(int i=1;i<n;i++)if(c->ds1_a[i].loud>c->ds1_a[top].loud||(c->ds1_a[i].loud==c->ds1_a[top].loud&&c->ds1_a[i].rssi>c->ds1_a[top].rssi))top=i;   // the loudest, then strongest
  const Ds1Alert*a=n?&c->ds1_a[top]:0; const RHist*h=a?rh_of(c,a):0; char why[4]; int rk=a?risk(a,h,why,0):on?area_risk(c):0;
  int cam=on&&c->ds1_cam[0], over=cam&&!strcmp(c->ds1_flag,"OVERSPEED"), R=cam?828:1220;   // R: the main panel's right edge
  snprintf(k,sizeof k,"%d|%d|%d",st,c->ds1_mute,c->ds1_volume);                               // the status line
  if(strcmp(k,ra_kst)){ strcpy(ra_kst,k); rect(0,66,W,50,BG);
    static const char*SN[]={"RADAR OFF","LOOKING FOR THE DS1","DS1 CONNECTED","RADAR PROGRAM STOPPED"};
    Col sc=st==DS1_CONNECTED?GRN:st==DS1_FAILED?AMB:st==DS1_LOOKING?GRY:OFF; rrect(60,72,330,40,10,sc); fit_c(&FONT_SML,225,100,SN[st],st==DS1_OFF?200:16,290);
    if(on&&c->ds1_mute==DS1M_VOLUME)text_r(&FONT_SML,1220,100,"VOLUME 0",235);
    else if(on&&c->ds1_volume>=0){ snprintf(b,sizeof b,"VOLUME %d",c->ds1_volume); text_r(&FONT_SML,1220,100,b,c->ds1_volume?170:235); } }
  // the main panel: the alert now, or why there is none
  int recent=0; for(int i=0;i<RT_N;i++)if(rt[i]>0&&c->t-rt[i]<RECENT_S)recent++;
  if(a)snprintf(k,sizeof k,"A|%s|%s|%d|%d",a->band,a->freq,a->loud,cam); else snprintf(k,sizeof k,"S|%d|%d|%d",st,recent,cam);
  if(strcmp(k,ra_kmain)){ strcpy(ra_kmain,k); ra_krisk[0]=0; rect(54,120,1172,320,BG); ra_kcam[0]=0;
    if(!a){ static const char*BIG[]={"RADAR IS OFF","LOOKING FOR THE DS1","ALL CLEAR","THE RADAR PROGRAM STOPPED"};
      static const char*SUB[]={"TURN IT ON IN SETTINGS > RADAR","IS IT ON AND IN THE CAR?  TRIES EVERY 45 S",0,"ds1test QUIT OR IS MISSING: SEE gauge.log"};
      int cx=on?(60+R-210)/2:(60+R)/2; rrect(60,126,R-60,306,16,PANEL); int tw=(on?R-210:R)-60-48; fit_c(&FONT_MED,cx,250,BIG[st],on?220:200,tw);
      if(SUB[st])snprintf(b,sizeof b,"%s",SUB[st]); else if(!recent)snprintf(b,sizeof b,"NO ALERTS IN THE LAST %d MIN",RECENT_S/60);
      else snprintf(b,sizeof b,"%d ALERT%s IN THE LAST %d MIN",recent,recent==1?"":"S",RECENT_S/60);
      fit_c(&FONT_SML,cx,300,b,150,tw); }
    else { Col bc=band_col(a->band); char f[12]; snprintf(f,sizeof f,"%.6s",a->freq);
      rrect(60,126,R-60,306,16,a->loud?bc:PANEL); int bw=text_w(&FONT_MED,a->band)+48; if(bw<150)bw=150; if(bw>400)bw=400; rrect(84,146,bw,58,12,a->loud?BG:bc); fit_c(&FONT_MED,84+bw/2,190,a->band,a->loud?235:16,bw-40);
      if(!a->loud)icon_muted(84+bw+22,146,WHT);
      if(has_freq(a->freq)){ double kk=0.72; int w=(int)(text_w(&FONT_BIG,f)*kk); text_kc(&FONT_BIG,84+w/2,380,f,a->loud?16:150,kk); text(&FONT_MED,84+w+12,380,"GHZ",a->loud?16:150); }
      else text(&FONT_MED,84,350,"LIGHT, NOT RADIO",a->loud?16:150); } }
  if(a||on){ int ar=a?rk:area_r; snprintf(k,sizeof k,"%d|%d",ar,a?a->loud:2);                            // the RISK box
    if(strcmp(k,ra_krisk)){ strcpy(ra_krisk,k); risk_box(R-198,230,a?"RISK":"AREA RISK",ar,a?(a->loud?band_col(a->band):PANEL):PANEL); } }
  // the camera panel, only while one is ahead (the DS1's GPS database)
  snprintf(k,sizeof k,"%d|%s|%d|%d|%d",cam,c->ds1_cam,c->ds1_cam_dist,c->ds1_cam_limit,over);
  if(cam&&strcmp(k,ra_kcam)){ strcpy(ra_kcam,k); rect(846,120,380,320,BG); rrect(852,126,368,306,16,over?RED:AMB);
    fit_c(&FONT_MED,1036,220,cam_name(c->ds1_cam),16,300);
    if(c->ds1_cam_dist!=NOVAL){ snprintf(b,sizeof b,"%d AHEAD",c->ds1_cam_dist); fit_c(&FONT_MED,1036,290,b,16,300); }
    if(c->ds1_cam_limit!=NOVAL&&c->ds1_cam_limit>0){ snprintf(b,sizeof b,"LIMIT %d%s",c->ds1_cam_limit,over?":  TOO FAST":""); fit_c(&FONT_SML,1036,350,b,16,300); } }
  // the footer
  snprintf(k,sizeof k,"%d|%d",a?1:0,on&&!strcmp(c->ds1_flag,"LOWBATT"));
  if(strcmp(k,ra_kfoot)){ strcpy(ra_kfoot,k); rect(0,446,W,34,BG);
    text(&FONT_SML,60,470,a?"PRESS OR HANG-UP: MUTE.   TILT DOWN OR HANG-UP TWICE: LOCK OUT":"HANG-UP: MUTE, TWICE: LOCK OUT.   TILT RIGHT: DETECTOR SETTINGS",110);
    if(k[2]=='1')text_r(&FONT_SML,1220,470,"DS1: LOW BATTERY",235); }
  header(c); }

// ---------------------------------------------------------------- MODULE SCAN (TESTS > SCAN): which modules answer on this car
// A press asks the platform to scan (ACT_SCAN): Tester Present to every 11-bit address 700-7FF, about 20 s, then each
// module found is asked who it is (up to 17 s more), then the head unit's sessions, services and seed levels (~10 s);
// nothing else is read meanwhile. Bottom right: how far the head unit sweep that runs while driving has got. Each module found is a cell: the
// address it is asked on, a name, and what it said it is (its part number), or the address it answers from until
// then. The name is ours where we know the module, else guessed from the part number's group. Amber: it refused
// Tester Present (it is there all the same; the code is in the log). The starting point for identifier sweeps.
#define MS_N 28                                                 /* cells: 4 x 7 */
static int ms_state=-1, ms_at=-1, ms_n=-1; static uint64_t ms_named;   /* ms_named bit i: cell i shows its part number */
// Mazda part numbers: 4 letters or digits, then the group that says what the part is (BCKA-67-5X0: 67, body electrics), named after Mazda's parts catalogue sections
static int ms_group(const char*s){ for(int i=0;i<4;i++){ char c=s[i]; if(!((c>='A'&&c<='Z')||(c>='0'&&c<='9')))return -1; }
  if(s[4]=='-')s++; return s[4]>='0'&&s[4]<='9'&&s[5]>='0'&&s[5]<='9'?(s[4]-'0')*10+s[5]-'0':-1; }
static const char*ms_name(const ScanHit*h){ switch(h->tx){ case 0x7E0: return "ENGINE"; case 0x7E1: return "TRANS"; case 0x726: return "BODY";
  case 0x730: return "STEER"; case 0x760: return "ABS"; case 0x720: return "METER"; case 0x7B2: return "HUD"; case 0x784: return "HEAD"; }
  switch(ms_group(h->id)){ case 18: return "ENGINE"; case 21: return "TRANS"; case 32: return "STEER"; case 43: return "BRAKES";
  case 51: return "LAMPS"; case 55: return "METER"; case 57: return "AIRBAG"; case 61: return "HVAC"; case 66: return "AUDIO";
  case 67: return "ELEC"; default: return ""; } }
static int ms_hu=-1;
static void modules_enter(void){ header_static("Module scan"); ms_state=ms_at=ms_n=ms_hu=-1;
  text(&FONT_SML,60,462,"PARKED, ENGINE RUNNING.  RAW ANSWERS IN THE LOG",110); }
static int modules_input(int code){
  if(code==IN_PRESS){ if(ms_state!=SCAN_BUSY&&ms_state!=SCAN_NAMING&&ms_state!=SCAN_PROBING)pending_action=ACT_SCAN; return 1; }
  return code==IN_RELEASE||code==IN_LEFT||code==IN_RIGHT||code==IN_TILT_LEFT||code==IN_TILT_RIGHT||code==IN_TILT_UP||code==IN_TILT_DOWN; }
static void modules_draw(const Car*c){ char b[80]; int st=c->scan_state, n=c->scan_n<0?0:c->scan_n>SCAN_MAX?SCAN_MAX:c->scan_n;
  if(st!=ms_state||((st==SCAN_BUSY||st==SCAN_NAMING||st==SCAN_PROBING)&&c->scan_at!=ms_at)||n!=ms_n){ rect(0,76,W,62,BG);
    if(st==SCAN_BUSY){ int at=c->scan_at<0x700?0x700:c->scan_at>0x800?0x800:c->scan_at, w=(at-0x700)*1160/256;
      rect(60,82,1160,10,PANEL); rect(60,82,w,10,LIVE); snprintf(b,sizeof b,"ASKING %03X ...  %d FOUND",at>0x7FF?0x7FF:at,n); text(&FONT_MED,60,128,b,235); }
    else if(st==SCAN_NAMING){ int at=c->scan_at<0?0:c->scan_at>n?n:c->scan_at;
      rect(60,82,1160,10,PANEL); if(n)rect(60,82,at*1160/n,10,LIVE);
      snprintf(b,sizeof b,"ASKING WHO %03X IS ...  %d OF %d",at<n?c->scan[at].tx:0,at+1>n?n:at+1,n); text(&FONT_MED,60,128,b,235); }
    else if(st==SCAN_PROBING){ int i=c->scan_at>>12, k=c->scan_at&4095; if(k>512)k=512;
      rect(60,82,1160,10,PANEL); rect(60,82,k*1160/512,10,LIVE);
      snprintf(b,sizeof b,"READING %03X ...",i>=0&&i<n?c->scan[i].tx:0); text(&FONT_MED,60,128,b,235); }
    else if(st==SCAN_IDLE)text(&FONT_MED,60,128,"PRESS THE KNOB TO SCAN",235);
    else if(st==SCAN_FAILED)text(&FONT_MED,60,128,"SCAN FAILED: NO ADAPTER?  PRESS TO RETRY",235);
    else { int o=snprintf(b,sizeof b,"%d MODULE%s",n,n==1?"":"S"); if(n>MS_N)o+=snprintf(b+o,sizeof b-o," (%d ONLY IN THE LOG)",n-MS_N);
      snprintf(b+o,sizeof b-o,".  PRESS TO SCAN AGAIN"); text(&FONT_MED,60,128,b,235); } }
  int fresh=ms_n<0; if(n<ms_n||(st==SCAN_BUSY&&ms_state!=SCAN_BUSY)){ rect(0,146,W,298,BG); ms_named=0; fresh=1; }   // a new scan: clear the cells
  for(int i=0;i<n&&i<MS_N;i++){ const ScanHit*h=&c->scan[i]; int x=60+i%4*295, y=148+i/4*42, named=h->id[0]!=0;
    if(!fresh&&i<ms_n&&named==(int)(ms_named>>i&1))continue;                      // drawn already, and nothing new
    rect(x,y,275,37,PANEL); rect(x,y,8,37,h->code?AMB:GRN);
    snprintf(b,sizeof b,"%03X %s",h->tx,ms_name(h)); text(&FONT_SML,x+20,y+27,b,235); int lw=text_w(&FONT_SML,b);
    if(named){ char id[16]; const char*p=h->id; if(ms_group(p)>=0)p+=p[4]=='-'?5:4;   // a part number: from the group on ("67-560")
      snprintf(id,sizeof id,"%s",p); int k=(int)strlen(id);
      while(k>0&&text_w(&FONT_SML,id)>262-(20+lw)-8)id[--k]=0;                       // cut to fit beside the name
      text_r(&FONT_SML,x+262,y+27,id,170); ms_named|=1ull<<i; }
    else { snprintf(b,sizeof b,"%03X",h->rx); text_r(&FONT_SML,x+262,y+27,b,130); ms_named&=~(1ull<<i); } }
  if(c->hu_sweep!=ms_hu){ int p=c->hu_sweep<0?0:c->hu_sweep>1000?1000:c->hu_sweep; ms_hu=c->hu_sweep;     // the driving sweep
    rect(860,440,W-860,32,BG); if(p>=1000)snprintf(b,sizeof b,"HEAD UNIT SWEEP DONE"); else snprintf(b,sizeof b,"HEAD UNIT SWEEP %d.%d%%",p/10,p%10);
    text_r(&FONT_SML,1220,462,b,p>=1000?235:170); }
  ms_state=st; ms_at=c->scan_at; ms_n=n; header(c); }

// ---------------------------------------------------------------- screen 12: acceleration timer
// 0-30 and 0-60 mph, 60 ft, 1/8 and 1/4 mile from a standing start, from vehicle speed (01 0D, whole km/h) read as
// often as the bus allows, every reading (Car.spd_*), not only the one a frame sees. Standing still for AC_ARM s arms
// it; the first reading above 0 starts a run. The car moves before it reads 1 km/h, so the start is where the line
// through the first two moving readings meets 0, but not before the last standing reading. Distance is speed
// integrated reading to reading, and each mark is interpolated between the readings either side of it. A run ends at
// the 1/4 mile, on a lift (AC_LIFT below its top speed), on a stop, or when readings stop; it becomes LAST only if it
// reached 30 mph, so creeping in traffic does not wipe the last run. BEST is this drive's. No rollout: a drag strip
// starts its clock about a foot in, which takes 0.2-0.3 s off a 0-60.
#define AC_ARM 1.0
#define AC_LIFT 5              /* km/h */
#define AC_MAX 1024            /* readings in one run, 50 s at 20 a second */
enum { AK_30, AK_60, AK_60FT, AK_8TH, AK_4TH, AK_N };
static const char*AK_NAME[AK_N]={"0-30 MPH","0-60 MPH","60 FT","1/8 MILE","1/4 MILE"};
static const double AK_MARK[AK_N]={30/0.621371,60/0.621371,18.288,201.168,402.336};    // km/h for the first two, metres for the rest
typedef struct { double t[AK_N], mph[AK_N]; } Run;                                    // seconds, and speed at the mark; t < 0: not reached
enum { AC_WAIT, AC_READY, AC_RUN };
static int ac_state, ac_seen, ac_n; static double ac_t[AC_MAX], ac_v[AC_MAX], ac_still=-1, ac_ts, ac_vmax, ac_dist, ac_el;   // ac_t[0]: the last standing reading
static Run ac_cur, ac_last={{-1,-1,-1,-1,-1}}, ac_best={{-1,-1,-1,-1,-1}};
static void ac_compute(void){ Run*r=&ac_cur; for(int k=0;k<AK_N;k++)r->t[k]=-1;
  double ts=(ac_t[0]+ac_t[1])/2;
  if(ac_n>=3&&ac_v[2]>ac_v[1])ts=fmax(ac_t[0],ac_t[1]-ac_v[1]*(ac_t[2]-ac_t[1])/(ac_v[2]-ac_v[1]));
  double pt=ts,pv=0,pd=0;
  for(int i=1;i<ac_n;i++){ double t=ac_t[i],v=ac_v[i],d=pd+(pv+v)/2/3.6*(t-pt);
    for(int k=0;k<AK_N;k++){ double a=k<AK_60FT?pv:pd, b=k<AK_60FT?v:d; if(r->t[k]>=0||b<AK_MARK[k]||b<=a)continue;
      double f=(AK_MARK[k]-a)/(b-a); r->t[k]=pt+f*(t-pt)-ts; r->mph[k]=mi(pv+f*(v-pv)); }
    pt=t; pv=v; pd=d; }
  ac_ts=ts; ac_dist=pd; }
static void ac_end(void){ ac_state=AC_WAIT; ac_still=-1; ac_el=ac_cur.t[AK_4TH]>=0?ac_cur.t[AK_4TH]:ac_t[ac_n-1]-ac_ts;
  if(ac_cur.t[AK_30]<0)return; ac_last=ac_cur;
  for(int k=0;k<AK_N;k++)if(ac_cur.t[k]>=0&&(ac_best.t[k]<0||ac_cur.t[k]<ac_best.t[k])){ ac_best.t[k]=ac_cur.t[k]; ac_best.mph[k]=ac_cur.mph[k]; } }
static void ac_feed(double t,int kmh){
  if(ac_state!=AC_RUN){
    if(!kmh){ if(ac_still<0)ac_still=t; ac_t[0]=t; ac_v[0]=0; if(t-ac_still>=AC_ARM&&ac_state!=AC_READY){ ac_state=AC_READY; ac_el=0; } return; }
    ac_still=-1; if(ac_state!=AC_READY)return;
    ac_state=AC_RUN; ac_n=1; ac_vmax=0; }
  ac_t[ac_n]=t; ac_v[ac_n]=kmh; ac_n++; if(kmh>ac_vmax)ac_vmax=kmh; ac_compute();
  if(ac_cur.t[AK_4TH]>=0||!kmh||kmh<=ac_vmax-AC_LIFT||ac_n>=AC_MAX)ac_end(); }
static void ac_update(const Car*c,int here){ int n=c->spd_n;
  if(!here){ if(ac_state==AC_RUN)ac_end(); ac_state=AC_WAIT; ac_still=-1; ac_seen=n; return; }
  if(n-ac_seen>SPD_N)ac_seen=n-SPD_N;
  for(;ac_seen<n;ac_seen++){ int i=ac_seen%SPD_N; ac_feed(c->spd_t[i],c->spd_kmh[i]); }
  if(T-ac_t[ac_state==AC_RUN?ac_n-1:0]>1.5){ if(ac_state==AC_RUN)ac_end(); ac_state=AC_WAIT; ac_still=-1; } }

static char ac_k[16][64];
static int ac_changed(int i,const char*s){ if(!strcmp(ac_k[i],s))return 0; snprintf(ac_k[i],sizeof ac_k[i],"%s",s); return 1; }
#define AC_RY(k) (116+(k)*64)                                                          /* top of row k */
static void accel_enter(void){ header_static("Acceleration"); for(int i=0;i<16;i++)strcpy(ac_k[i],"\1");
  text_r(&FONT_SML,1206,100,"BEST",150);
  for(int k=0;k<AK_N;k++){ rect(590,AC_RY(k),630,56,PANEL); text(&FONT_SML,606,AC_RY(k)+37,AK_NAME[k],150); }
  text(&FONT_SML,60,470,"STOP UNTIL READY, THEN GO.   PRESS: CLEAR THE TIMES",110); }
static int accel_input(int code){ if(code!=IN_PRESS)return 0;
  for(int k=0;k<AK_N;k++)ac_last.t[k]=ac_best.t[k]=-1; return 1; }
static int accel_wants(uint8_t*want,uint8_t*xw){ (void)xw; want[0x0D]=R_FAST; return 0; }
static void ac_cell(int i,int xr,int k,const Run*r){ char a[16],b[16],key[40];
  *b=0; if(r->t[k]<0)strcpy(a,"--"); else { snprintf(a,sizeof a,"%.2f",r->t[k]); if(k>AK_60FT)snprintf(b,sizeof b," @ %.0f",r->mph[k]); }
  snprintf(key,sizeof key,"%s%s",a,b); if(!ac_changed(i,key))return;
  int y=AC_RY(k)+44, wb=text_w(&FONT_SML,b); rect(xr-228,AC_RY(k)+4,228,48,PANEL);
  text_r(&FONT_MED,xr-wb,y,a,r->t[k]<0?110:235); if(*b)text_r(&FONT_SML,xr,y,b,170); }
static void accel_draw(const Car*c){ char b[48];
  int n=c->spd_n, live=n&&T-c->spd_t[(n-1)%SPD_N]<=1.5, run=ac_state==AC_RUN;
  const char*st=!live?"NO SPEED":run?"GO":ac_state==AC_READY?"READY":"STOP TO ARM";
  if(ac_changed(0,st)){ rect(40,76,540,56,BG); Col bc=!live?OFF:run?AMB:ac_state==AC_READY?GRN:OFF;
    int w=text_w(&FONT_MED,st)+32; rrect(60,80,w,50,10,bc); text(&FONT_MED,76,121,st,bc.y==OFF.y?200:16); }
  snprintf(b,sizeof b,"%.1f",run?fmax(0,T-ac_ts):ac_el);
  if(ac_changed(1,b)){ rect(40,140,540,150,BG); int x=text(&FONT_BIG,60,282,b,run?235:200); text(&FONT_MED,x+10,282,"S",150); }
  if(live)snprintf(b,sizeof b,"%.0f MPH",mi(c->spd_kmh[(n-1)%SPD_N])); else strcpy(b,"-- MPH");
  if(ac_changed(2,b)){ rect(40,320,300,60,BG); text(&FONT_MED,60,366,b,live?220:110); }
  if(run||ac_el>0)snprintf(b,sizeof b,"%.0f FT",ac_dist*3.28084); else *b=0;
  if(ac_changed(3,b)){ rect(340,320,240,60,BG); text_r(&FONT_MED,560,366,b,180); }
  if(ac_changed(4,run?"THIS RUN":"LAST")){ rect(760,76,220,34,BG); text_r(&FONT_SML,975,100,run?"THIS RUN":"LAST",150); }
  for(int k=0;k<AK_N;k++){ ac_cell(5+k,975,k,run?&ac_cur:&ac_last); ac_cell(10+k,1206,k,&ac_best); }
  header(c); }

// ---------------------------------------------------------------- icons


// ---------------------------------------------------------------- Home's previews: each app, small, in the pane
// pv_X(c,full): full after the pane was cleared; otherwise only what changed, found by comparing a key of what is drawn.
static char pv_k[64];
static double pv_ang(double v,double lo,double hi){ if(v<lo)v=lo; if(v>hi)v=hi; return .75*M_PI+1.5*M_PI*(v-lo)/(hi-lo); }   // a 270 degree dial
// BOOST: a ring as on Mazda's cluster: the value lit along it with a dot at its end, the number alone in the middle.
// -10 to 25 psi (the tune reaches 24); red from 17, this car's stock peak; a long white mark at 0.
// The ring's pixels are worked out once (rg_build): where each lies along the dial, 0-65535, and how much of it the
// 8 px stroke covers. A new value repaints only the pixels between the old value and the new (and round the dot),
// with no trig, and only their blocks go to the encoder; a full ring of anti-aliased arcs cost ~1 ms a frame even
// on a PC, far more on the dongle.
#define BR_CX PX
#define BR_CY 250
#define BR_R 128
#define BR_LO (-10.0)
#define BR_HI 25.0
#define BR_WARN 17.0
#define RG_MAX 20000
typedef struct { int o; uint16_t pos; uint8_t cov; } RingPx;            // o: y*W+x
static RingPx rg[RG_MAX]; static int rg_n=-1;
static int rg_cmp(const void*a,const void*b){ return (int)((const RingPx*)a)->pos-(int)((const RingPx*)b)->pos; }
static int rg_pos(double v){ return (int)((pv_ang(v,BR_LO,BR_HI)-.75*M_PI)/(1.5*M_PI)*65535+.5); }
static void rg_build(void){ rg_n=0;                                     // every pixel within 13 px of the circle, on the dial's 270 degrees
  for(int y=BR_CY-BR_R-14;y<=BR_CY+BR_R+14;y++)for(int x=BR_CX-BR_R-14;x<=BR_CX+BR_R+14;x++){
    double dx=x+.5-BR_CX, dy=y+.5-BR_CY, d=fabs(sqrt(dx*dx+dy*dy)-BR_R); if(d>13.5||rg_n>=RG_MAX)continue;
    double a=atan2(dy,dx); while(a<.75*M_PI)a+=2*M_PI; if(a>2.25*M_PI)continue;
    rg[rg_n].o=y*W+x; rg[rg_n].pos=(uint16_t)((a-.75*M_PI)/(1.5*M_PI)*65535+.5); rg[rg_n].cov=(uint8_t)cov(4.5-d); rg_n++; }
  qsort(rg,rg_n,sizeof*rg,rg_cmp); }
static double br_v; static int br_have;                                 // the value the ring shows
// repaint the ring's pixels from pos p0 to p1: lit from 0 to the value (white, red from 17; grey below 0), else the
// track (dark grey, dark red from 17); black off the stroke
static void rg_paint(int p0,int p1){ if(p0<0)p0=0; if(p1>65535)p1=65535; if(p1<p0)return;
  int pz=rg_pos(0), pv=rg_pos(br_v), pw=rg_pos(BR_WARN), lo=br_v>=0?pz:pv, hi=br_v>=0?pv:pz;
  Col fill=br_v>=BR_WARN?MRED:br_v>=0?grey(232):grey(138), track=rgb(38,38,40), warn=rgb(74,28,26);
  int i=0, j=rg_n; while(i<j){ int m=(i+j)/2; if(rg[m].pos<p0)i=m+1; else j=m; }        // the first at p0
  for(;i<rg_n&&rg[i].pos<=p1;i++){ const RingPx*q=&rg[i]; int x=q->o%W, y=q->o/W;
    Col c=br_have&&q->pos>=lo&&q->pos<=hi?fill:q->pos>=pw?warn:track;
    uint8_t yv=(uint8_t)(16+(c.y-16)*q->cov/255); Y[q->o]=yv; BGY[q->o]=yv; dirty[(y/16)*(W/16)+x/16]=1;
    if(!(x&1)&&!(y&1)){ int o=(y/2)*(W/2)+x/2; U[o]=(uint8_t)(128+(c.u-128)*q->cov/255); V[o]=(uint8_t)(128+(c.v-128)*q->cov/255); } }
  if(pz>=p0-1400&&pz<=p1+1400){ double z=pv_ang(0,BR_LO,BR_HI); aa_line(BR_CX+(BR_R-11)*cos(z),BR_CY+(BR_R-11)*sin(z),BR_CX+(BR_R+11)*cos(z),BR_CY+(BR_R+11)*sin(z),3,grey(230)); } }   // 0: boost from here
static int pw_boost(uint8_t*want,uint8_t*xw){ (void)want; (void)xw; return W_BOOST; }
static void pv_boost(const Car*c,int full){ const double cx=BR_CX,cy=BR_CY,r=BR_R; char b[16],k[32];
  #define DOTW 1400                                                    /* the dot's half width (12 px) in pos units */
  double v=round(c->boost_psi*10)/10; int have=c->have, ov=rg_pos(br_v), ohave=br_have, ofill=br_v>=BR_WARN?2:br_v>=0;
  if(full){ pv_k[0]=0; if(rg_n<0)rg_build();
    for(int p=-10;p<=25;p+=5){ double a=pv_ang(p,BR_LO,BR_HI); aa_line(cx+(r+17)*cos(a),cy+(r+17)*sin(a),cx+(r+23)*cos(a),cy+(r+23)*sin(a),2,grey(106)); }
    static const int LB[]={-10,0,10,17,25};
    for(int i=0;i<5;i++){ double a=pv_ang(LB[i],BR_LO,BR_HI); snprintf(b,sizeof b,"%d",LB[i]); text_c(&FONT_TXT,(int)(cx+(r+46)*cos(a)),(int)(cy+(r+46)*sin(a))+9,b,LB[i]==17?190:122); }
    { double a=pv_ang(BR_WARN,BR_LO,BR_HI); aa_line(cx+(r+16)*cos(a),cy+(r+16)*sin(a),cx+(r+26)*cos(a),cy+(r+26)*sin(a),3,MRED); }
    text_c(&FONT_TXT,(int)cx,(int)cy+52,"psi boost",154); }
  snprintf(k,sizeof k,"%.1f",have?v:-99); if(!full&&!strcmp(k,pv_k))return; strcpy(pv_k,k);
  br_v=v; br_have=have; int nv=rg_pos(v), nfill=v>=BR_WARN?2:v>=0;
  if(full||have!=ohave||nfill!=ofill)rg_paint(0,65535);                // everything: the lit part changed colour, or appeared
  else rg_paint((ov<nv?ov:nv)-DOTW,(ov>nv?ov:nv)+DOTW);                 // only what moved, and round the old dot
  if(have){ double a=pv_ang(v,BR_LO,BR_HI); aa_dot(cx+r*cos(a),cy+r*sin(a),11,BLK); aa_dot(cx+r*cos(a),cy+r*sin(a),8,v>=BR_WARN?MREDH:grey(255)); }
  if(have)snprintf(b,sizeof b,"%.1f",v); else strcpy(b,"--");
  rect((int)cx-98,(int)cy-48,196,68,BLK); text_c(&FONT_N64,(int)cx,(int)cy+16,b,244);
  #undef DOTW
}
// FUEL: this trip's mpg, and a bar for each of the last ten minutes (the newest red)
static void pv_fuel(const Car*c,int full){ char b[16],k[48]; (void)c;
  if(full){ pv_k[0]=0; text_c(&FONT_TXT,PX,275,"mpg this trip",154); rect(PX-206,412,412,2,grey(68)); }
  double m=trip_mpg(&trip[TR_TRIP]); snprintf(k,sizeof k,"%.1f|%d|%d",m,hist_seq,hist_n);
  if(!strcmp(k,pv_k))return; strcpy(pv_k,k);
  if(m>0)snprintf(b,sizeof b,"%.1f",m); else strcpy(b,"--"); rect(PX-220,140,440,106,BLK); text_c(&FONT_NUM,PX,235,b,244);
  rect(PX-206,296,412,116,BLK);
  for(int i=0;i<10;i++){ int j=9-i; double h=j<hist_n?hist[j]:-1; if(h<=0)continue; int bh=(int)fmin(112,h*2.2); rect(PX-200+i*40,412-bh,28,bh,j==0?MRED:grey(90)); } }
// CAR: the car from above with the four tire pressures
static int pw_car(uint8_t*want,uint8_t*xw){ (void)want; for(int i=0;i<4;i++)xw[X_TIRE_FL+i]=R_SLOW; return 0; }
static void pv_car(const Car*c,int full){ char k[48],b[8]; int p[4], n=0;
  if(full){ pv_k[0]=0; aa_rbox(PX-55,130,110,250,40,3,grey(208)); aa_line(PX-40,195,PX+40,195,2,grey(119)); aa_line(PX-40,320,PX+40,320,2,grey(119));
    for(int i=0;i<4;i++){ int sx=i&1?1:-1, sy=i>>1; rect(sx<0?PX-72:PX+62,sy?300:150,10,44,grey(189)); text_c(&FONT_TXT,PX+sx*150,(sy?345:190)+30,"psi",136); } }
  for(int i=0;i<4;i++){ const Pid*pp=&c->x[X_TIRE_FL+i]; p[i]=xfresh(c,X_TIRE_FL+i)&&pp->b[0]<254?(int)lround(pp->b[0]/5.0):-1; n+=snprintf(k+n,sizeof k-n,"%d|",p[i]); }
  if(!strcmp(k,pv_k))return; strcpy(pv_k,k);
  for(int i=0;i<4;i++){ int sx=i&1?1:-1, sy=i>>1; if(p[i]<0)strcpy(b,"--"); else snprintf(b,sizeof b,"%d",p[i]); rect(PX+sx*150-64,sy?298:143,128,52,BLK); text_c(&FONT_N64,PX+sx*150,sy?345:190,b,p[i]<0?106:236); } }
// POWER: the gear, the engine's torque, and whether the converter is locked
static int pw_power(uint8_t*want,uint8_t*xw){ xw[X_GEAR]=xw[X_TCC]=xw[X_TQ_ACT]=R_MED; want[0x62]=R_MED; want[0x63]=R_SLOW; return 0; }
static void pv_power(const Car*c,int full){ char k[48],b[16];
  if(full){ pv_k[0]=0; aa_ring(PX-120,250,80,3,grey(208)); text_c(&FONT_TXT,PX-120,362,"gear",154); text(&FONT_TXT,PX+10,262,"lb-ft",154); text(&FONT_TXT,PX+50,313,"Lock-up",208); }
  int g=xok(c,X_GEAR,1)?c->x[X_GEAR].b[0]:-1, tcc=xok(c,X_TCC,1)?c->x[X_TCC].b[0]:-1; double nm=engine_nm(c,1); int tq=isnan(nm)?-9999:(int)lround(nm*0.737562);
  snprintf(k,sizeof k,"%d|%d|%d",g,tq,tcc); if(!strcmp(k,pv_k))return; strcpy(pv_k,k);
  rect(PX-175,195,110,110,BLK); rect(PX+8,176,220,62,BLK);
  if(g>=1&&g<=6){ snprintf(b,sizeof b,"%d",g); text_c(&FONT_NUM,PX-120,286,b,244); }
  else text_c(&FONT_N64,PX-120,272,g==0x3C?"R":g==0x46?"P":"--",g<0?106:244);
  if(tq>-9999)snprintf(b,sizeof b,"%d",tq); else strcpy(b,"--"); text(&FONT_N64,PX+10,232,b,tq>-9999?244:106);
  checkbox(PX+12,292,24,tcc==1); }
// 0-60: this drive's best
static void pv_accel(const Car*c,int full){ char k[48],b[64],t30[12],t4[12]; (void)c;
  if(full){ pv_k[0]=0; text_c(&FONT_TXT,PX,292,"best 0-60 this drive, s",154); }
  snprintf(k,sizeof k,"%.1f|%.1f|%.1f",ac_best.t[AK_60],ac_best.t[AK_30],ac_best.t[AK_4TH]); if(!strcmp(k,pv_k))return; strcpy(pv_k,k);
  if(ac_best.t[AK_60]>0)snprintf(b,sizeof b,"%.1f",ac_best.t[AK_60]); else strcpy(b,"--"); rect(PX-220,150,440,106,BLK); text_c(&FONT_NUM,PX,252,b,ac_best.t[AK_60]>0?244:106);
  if(ac_best.t[AK_30]>0)snprintf(t30,sizeof t30,"%.1f",ac_best.t[AK_30]); else strcpy(t30,"--");
  if(ac_best.t[AK_4TH]>0)snprintf(t4,sizeof t4,"%.1f",ac_best.t[AK_4TH]); else strcpy(t4,"--");
  snprintf(b,sizeof b,"0-30  %s        1/4 mile  %s",t30,t4); rect(PX-240,344,480,38,BLK); text_c(&FONT_TXT,PX,372,b,189); }
// RADAR: the alert now, or all clear and the area's risk
static void pv_radar(const Car*c,int full){ char k[64],b[48]; int st=c->ds1<DS1_OFF||c->ds1>DS1_FAILED?DS1_FAILED:c->ds1, n=st==DS1_CONNECTED?c->ds1_n:0;
  int ar=st==DS1_CONNECTED?area_risk(c):-1;
  snprintf(k,sizeof k,"%d|%d|%s|%s|%d",st,n,n?c->ds1_a[0].band:"",n?c->ds1_a[0].freq:"",ar);
  if(!full&&!strcmp(k,pv_k))return; strcpy(pv_k,k); pane_clear();
  static const char*BIG[]={"Radar off","Looking","All clear","Stopped"}, *SUB[]={"Switch it on in Settings","Looking for the DS1","DS1 connected","The radar program stopped"};
  if(n){ text_c(&FONT_N64,PX,220,c->ds1_a[0].band,244); snprintf(b,sizeof b,"%s GHz",c->ds1_a[0].freq); text_c(&FONT_TXT,PX,262,has_freq(c->ds1_a[0].freq)?b:"Laser",189); }
  else { text_c(&FONT_N64,PX,220,BIG[st],st==DS1_CONNECTED?240:189); text_c(&FONT_TXT,PX,262,SUB[st],138); }
  if(ar>=0){ rect(PX-180,318,360,10,grey(43)); rect(PX-180,318,(int)(360*fmin(ar,100)/100),10,MRED); snprintf(b,sizeof b,"Area risk %d",ar); text_c(&FONT_TXT,PX,370,b,189); } }
// EJECT: whether the stick is in use
static void pv_eject(const Car*c,int full){ static const char*S[]={"Stick in use","Finishing writes","Safe to pull","Not safe yet","No stick"};
  int st=c->stick<STICK_IN_USE||c->stick>STICK_NONE?STICK_IN_USE:c->stick; char k[8]; snprintf(k,sizeof k,"%d",st);
  if(!full&&!strcmp(k,pv_k))return; strcpy(pv_k,k); pane_clear();
  aa_rbox(PX-36,146,72,120,8,3,grey(208)); aa_rbox(PX-22,118,44,28,3,3,grey(208));
  text_c(&FONT_ROW,PX,322,S[st],240); pane_say(st==STICK_SAFE?"Press to keep using it.":"Press to make it safe to pull.",362,176); }

// ---------------------------------------------------------------- the shell
// A row in a menu is an app (enter/input/draw), a folder of more rows (MENU) or a request to the platform (action).
// ic: its line icon. pv: optional, a small live view of the app for the Home pane (full: the pane was just cleared,
// draw everything; else only what changed), and pw: what pv needs read while it shows, as an app's wants.
enum { APP, MENU, ACTION };
typedef struct { const char*name; const char*label; const char*desc; int kind, parent, action, ic;
                 void(*enter)(void); int(*input)(int); void(*draw)(const Car*); int(*wants)(uint8_t*,uint8_t*);
                 void(*pv)(const Car*,int); int(*pw)(uint8_t*,uint8_t*); } App;
enum { A_HOME, A_BOOST, A_FUEL, A_CAR, A_POWER, A_ACCEL, A_RADAR, A_DATA, A_MIRRORING, A_TESTS, A_DOOM, A_CARPLAY, A_KNOB, A_CODES, A_SETTINGS, A_EJECT, A_MODULES };     // index into APPS[]
static const App APPS[]={
  //  name            label       sentence in the pane (at most two lines)                    kind    in folder action       icon
  { "home",         "Home",     "",                                                           MENU,   -1,     0,           LI_NONE },
  { "boost",        "Boost",    "Boost and temperatures; turn for power, torque and the dyno.",  APP, A_HOME, 0,           LI_BOOST, boost_enter, boost_input, boost_draw, boost_wants, pv_boost, pw_boost },
  { "fuel",         "Fuel",     "Mpg, the trip and tank totals, and the range.",              APP,    A_HOME, 0,           LI_FUEL, fuel_enter, fuel_input, fuel_draw, 0, pv_fuel, 0 },
  { "car",          "Car",      "Tires, oil, battery, odometer and trouble codes.",           APP,    A_HOME, 0,           LI_CAR, car_enter, car_input, car_draw, car_wants, pv_car, pw_car },
  { "power",        "Power",    "The drivetrain and the air path.",                           APP,    A_HOME, 0,           LI_POWER, power_enter, power_input, power_draw, power_wants, pv_power, pw_power },
  { "acceleration", "0-60",     "Standing-start times, from 0-30 to the quarter mile.",       APP,    A_HOME, 0,           LI_TIMER, accel_enter, accel_input, accel_draw, accel_wants, pv_accel, 0 },
  { "radar",        "Radar",    "Radenso DS1 alerts and cameras.",                            APP,    A_HOME, 0,           LI_RADAR, radar_enter, radar_input, radar_draw, 0, pv_radar, 0 },
  { "engine data",  "Data",     "Every value the engine computer offers.",                    APP,    A_TESTS, 0,          LI_DATA, data_enter, data_input, data_draw, data_wants },
  { "mirroring",    "Mirror",   "Shows the phone's own screen. Parked only.",                 APP,    A_HOME, 0,           LI_MIRROR, mm_enter, mm_input, mm_draw },
  { "tests",        "Tests",    "Knob test, engine data and a module scan.",                  MENU,   A_HOME, 0,           LI_TESTS },
  { "doom",         "Doom",     "Steer with the wheel, fire with the brake. Parked only.",    APP,    A_HOME, 0,           LI_DOOM, doom_enter, doom_input, doom_draw, doom_wants },
  { "carplay",      "CarPlay",  "Back to the phone. Hold call decline to come back.",         ACTION, A_HOME, ACT_CARPLAY, LI_CARPLAY },
  { "commander",    "Knob",     "Shows what every knob and button sends.",                    APP,    A_TESTS, 0,          LI_KNOB, test_enter, test_input, test_draw },
  { "trouble codes","Codes",    "Read and clear trouble codes.",                              APP,    A_CAR,  0,           LI_NONE, codes_enter, codes_input, codes_draw, codes_wants },   // opened from CAR
  { "settings",     "Settings", "Switches for the dongle, kept on the stick.",                APP,    A_HOME, 0,           LI_SETTINGS, settings_enter, settings_input, settings_draw },
  { "eject",        "Eject",    "Makes the stick safe to pull. Shortcut: hold Back for 5 s.", APP,    A_HOME, 0,           LI_EJECT, eject_enter, eject_input, eject_draw, 0, pv_eject, 0 },
  { "modules",      "Scan",     "Which modules answer on this car.",                          APP,    A_TESTS, 0,          LI_SCAN, modules_enter, modules_input, modules_draw },
};
#define NAPPS ((int)(sizeof APPS/sizeof*APPS))
static int cur=A_BOOST, entered;
static int msel[NAPPS], mtop[NAPPS];                           // per menu: the selected row (an index into APPS[]), the first row shown

// A menu is the list (ls_row): its rows, and in the pane the selected app's preview, or its icon and sentence.
static int kids(int m,int*out){ int n=0; for(int i=0;i<NAPPS;i++)if(APPS[i].parent==m&&((i!=A_TESTS&&i!=A_RADAR)||screen_setting("developer")==1))out[n++]=i; return n; }
static int slot(int m,int a){ int k[NAPPS],n=kids(m,k); for(int i=0;i<n;i++)if(k[i]==a)return i; return 0; }
static int mn_sel, mn_top, mn_n, mn_pane;                      // what the screen shows; -1: draw it again
static void menu_row(const int*k,int n,int i,int s,int top){ if(i<top||i>=top+LS_VIS)return;
  if(i>=n){ ls_row(i-top,0,0,0); return; }
  LsRow r={APPS[k[i]].label,APPS[k[i]].ic,APPS[k[i]].kind==MENU?LR_MORE:LR_PLAIN}; r.big=cur==A_HOME; ls_row(i-top,&r,i==s,0); }
static void menu_enter(void){ ls_frame(APPS[cur].label); mn_sel=mn_top=mn_n=mn_pane=-1; }
static void menu_draw(const Car*c){ int k[NAPPS],n=kids(cur,k), s=slot(cur,msel[cur]), top=mtop[cur];
  if(s<top)top=s; if(s>=top+LS_VIS)top=s-LS_VIS+1; if(top>n-LS_VIS)top=n-LS_VIS; if(top<0)top=0; mtop[cur]=top;
  if(top!=mn_top||n!=mn_n){ for(int i=top;i<top+LS_VIS;i++)menu_row(k,n,i,s,top); ls_arc(top,n); }
  else if(s!=mn_sel){ menu_row(k,n,mn_sel,s,top); menu_row(k,n,s,s,top); }
  mn_sel=s; mn_top=top; mn_n=n;
  int a=n?k[s]:-1;
  if(a!=mn_pane){ mn_pane=a; pane_clear();
    if(a>=0&&APPS[a].pv)APPS[a].pv(c,1);
    else if(a>=0){ line_icon(APPS[a].ic,PX,210,130,2.6,grey(230)); pane_say(APPS[a].desc,372,176); } }
  else if(a>=0&&APPS[a].pv)APPS[a].pv(c,0);
  hdr_ui(c); }

static void go(int a){ cur=a; entered=0; cd_armed=0; fu_armed=0; }
static void open_codes(void){ eat_release=1; go(A_CODES); }   // the release of the press that opened it is not for CODES
static void go_up(void){ int p=APPS[cur].parent; if(p<0)return; msel[p]=cur; go(p); }
static void open_tile(int a){ if(APPS[a].kind==ACTION){ pending_action=APPS[a].action; return; } if(APPS[a].kind==MENU&&!msel[a]){ int k[NAPPS]; if(kids(a,k))msel[a]=k[0]; } go(a); }
// turn or tilt up/down: the row above or below, stopping at the ends. HOME is the top: there Back and Home go to its first row.
static int menu_input(int code){ int k[NAPPS],n=kids(cur,k), s=slot(cur,msel[cur]), t=s;
  if(code==IN_LEFT||code==IN_TILT_UP)t=s-1; else if(code==IN_RIGHT||code==IN_TILT_DOWN)t=s+1;
  else if(code==IN_TILT_LEFT||code==IN_TILT_RIGHT)return 1;
  else if((code==IN_HOME||code==IN_BACK)&&cur==A_HOME)t=0;
  else if(code==IN_PRESS){ if(n){ eat_release=1; open_tile(k[s]); } return 1; }
  else return 0;
  if(t<0)t=0; if(t>=n)t=n-1; if(n)msel[cur]=k[t]; return 1; }

void screen_init(uint8_t*y,uint8_t*u,uint8_t*v){ Y=y;U=u;V=v; colors(); entered=0; memset(dirty,1,sizeof dirty); memcpy(BGY,Y,sizeof BGY); memset(ts,0,sizeof ts); }
// DOOM: what goes to the game this frame. Leaving DOOM (or the car moving, or CarPlay taking the screen) sends one
// DK_PAUSE, which opens doom's menu and so pauses it.
int screen_doom_in(DoomIn*in,int shown){ int on=shown&&cur==A_DOOM;
  memset(in,0,sizeof*in); in->magic=DOOM_IN_MAGIC;
  if(!on||cv_moving){ dm_n=0; if(dm_was&&!dm_paused){ in->n=1; in->ev[0]=DK_PAUSE; dm_paused=1; dm_was=on; return dm_status==DOOM_RUNNING; } dm_was=on; return on; }
  dm_was=1; dm_paused=0;
  in->n=(uint8_t)dm_n; memcpy(in->ev,dm_ev,dm_n); dm_n=0;
  if(cw_have){ double x=(fabs(cw_deg)-ST_DEAD)/(ST_FULL-ST_DEAD); x=x<0?0:x>1?1:x;
    in->turn=(int16_t)((cw_deg<0?-1:1)*ST_MAXT*pow(x,1.6)); in->flags|=DF_STEER; }
  if(cb_on)in->flags|=DF_BRAKE;
  return 1; }
const char*screen_name(void){ return APPS[cur].name; }
int screen_select(const char*name){ for(int i=0;i<NAPPS;i++)if(!strcmp(APPS[i].name,name)&&APPS[i].kind!=ACTION){ go(i); return 1; } return 0; }
void screen_input(int code){
  if(code==IN_EJECT){ if(cur!=A_EJECT)go(A_EJECT); else { ej_on=1; pending_action=ACT_EJECT; } return; }   // Back held 5 s
  if(code==IN_RELEASE&&eat_release){ eat_release=0; return; }       // the release of the press that opened this screen
  if(code==IN_PRESS)eat_release=0;
  if(APPS[cur].kind==MENU?menu_input(code):APPS[cur].input(code))return;
  if(code==IN_BACK)go_up();
  else if(code==IN_HOME){ if(cur!=A_HOME){ msel[A_HOME]=cur; for(int a=cur;a>=0&&APPS[a].parent>=0;a=APPS[a].parent)msel[A_HOME]=a; go(A_HOME); } }
}
int screen_wants(uint8_t want[256],uint8_t xwant[X_COUNT],int shown){ const App*a=&APPS[cur]; int r=0; memset(want,0,256); memset(xwant,0,X_COUNT);
  if(shown&&a->kind==APP&&a->wants)r=a->wants(want,xwant);
  if(shown&&a->kind==MENU){ int k[NAPPS],n=kids(cur,k); if(n){ const App*h=&APPS[k[slot(cur,msel[cur])]]; if(h->pw)r|=h->pw(want,xwant); } }   // the preview in the pane
  if(shown&&(cur!=A_BOOST||bs_page))r|=W_TEMPS;                                                    // the header's four temperatures
  fuel_wants(want);                                                                      // the fuel totals, always
  went_wants(want,xwant,shown&&cur==A_BOOST&&(!bs_page||(bs_page==1&&g3==G3_BOOST)),shown&&cur==A_FUEL&&fu_page);                  // where the fuel goes and the engine map, always
  sh_wants(want,xwant);                                                                  // shift points: learned on every drive
  pw_stop_wants(want,xwant);                                                             // the stop-light log, always
  walk_wants(xwant);
  if(sup_cn)for(int p=0;p<256;p++)if(want[p]&&!offered(p))want[p]=R_OFF;                  // an unanswered request costs a timeout
  for(int i=0;i<X_COUNT;i++)if(!XREQ[i].did)xwant[i]=R_OFF;
  return r; }
void screen_update(const Car*c){ T=c->t; controls_update(c);
  sup_cn=c->sup_n<0?0:c->sup_n>7?7:c->sup_n; memcpy(sup_c,c->sup,sizeof sup_c);
  dtc_busy=c->dtc_state==DTC_BUSY; if(c->dtc_state==DTC_DONE&&c->dtc_seq!=dtc_seen){ dtc_seen=c->dtc_seq; dtc_t=c->t; }
  went_update(c); sh_update(c); fuel_update(c); pw_stop_update(c); walk_update(c); ac_update(c,cur==A_ACCEL); radar_update(c); radar_lock_places(c); }
// ---------------------------------------------------------------- song banner
// SETTINGS > DISPLAY > SONG POP-UP (song_banner). When the phone's song changes while one of our screens shows, its title and artist sit in a small box at the top
// right, over the header, for 4 s. The screen keeps drawing underneath: before each draw the box's area gets back what
// the screen last drew there (sb_under), after it that is kept again and the box put back (sb_over), so its blocks
// change only when it comes and goes. Both lines are FONT_SML, which has every ASCII character ('~' aside: a degree sign).
#define SB_X 768
#define SB_Y 0
#define SB_W 496
#define SB_H 64
#define SB_SECS 4
static uint8_t sb_under[SB_W*SB_H*3/2], sb_over[SB_W*SB_H*3/2]; static int sb_on, sb_seq=-1; static double sb_t, sb_last=-9;
static void sb_copy(uint8_t*b,int to_screen){ uint8_t*pl[3]={Y,U,V}; int o=0;     // the box's area, Y then U then V
  for(int k=0;k<3;k++){ int s=k?2:1, w=SB_W/s, st=W/s; uint8_t*p=pl[k]+(SB_Y/s)*st+SB_X/s;
    for(int j=0;j<SB_H/s;j++,o+=w){ if(to_screen)memcpy(p+j*st,b+o,w); else memcpy(b+o,p+j*st,w); } } }
static void sb_fit(const Font*f,char*s,int max){ int n=(int)strlen(s); if(text_w(f,s)<=max)return;   // cut to max pixels, ending in ...
  while(n>0&&(text_w(f,s)+text_w(f,"...")>max||s[n-1]==' '))s[--n]=0; strcat(s,"..."); }
static void sb_paint(const Car*c){ char t[72], a[72]; int x=SB_X+56, cx=SB_X+28, cy=SB_Y+32;
  snprintf(t,sizeof t,"%s",c->np_title); snprintf(a,sizeof a,"%s",c->np_artist);
  for(char*p=t;*p;p++)if(*p=='~')*p='-'; for(char*p=a;*p;p++)if(*p=='~')*p='-';
  sb_fit(&FONT_SML,t,SB_X+SB_W-16-x); sb_fit(&FONT_SML,a,SB_X+SB_W-16-x);
  rrect(SB_X,SB_Y+3,SB_W,SB_H-6,12,MREDH); rrect(SB_X+2,SB_Y+5,SB_W-4,SB_H-10,10,PANEL);
  disc(cx-4,cy+8,6,MREDH); rect(cx,cy-13,4,22,MREDH); rect(cx,cy-13,12,5,MREDH);      // a note
  if(*a){ text(&FONT_SML,x,SB_Y+29,t,235); text(&FONT_SML,x,SB_Y+53,a,150); }
  else text(&FONT_SML,x,SB_Y+41,t,235); }
static void sb_before(void){ if(sb_on)sb_copy(sb_under,1); }
// the box faded in and out over SB_FADE s: k/256 of the way from the screen beneath to the box
#define SB_FADE 0.2
static int sb_k;
static void sb_mix(int k){ uint8_t*pl[3]={Y,U,V}; int o=0;
  for(int p=0;p<3;p++){ int s=p?2:1, w=SB_W/s, st=W/s; uint8_t*q=pl[p]+(SB_Y/s)*st+SB_X/s;
    for(int j=0;j<SB_H/s;j++,o+=w){ uint8_t*d=q+j*st; for(int i=0;i<w;i++)d[i]=(uint8_t)(sb_under[o+i]+(((sb_over[o+i]-sb_under[o+i])*k)>>8)); } } }
// a song that changed within the last 2 s, while we were drawing (not one from while CarPlay showed), starts it
static void sb_after(const Car*c){ int start=0;
  if(c->np_seq!=sb_seq){ sb_seq=c->np_seq; start=screen_setting("song_banner")==1&&c->np_title[0]&&c->np_t>=0&&c->t-c->np_t<2&&c->t-sb_last<2; }
  sb_last=c->t;
  if(!sb_on&&!start)return;
  sb_copy(sb_under,0);
  if(start){ sb_on=1; sb_t=fmax(T_prev,c->t-.1); sb_paint(c); sb_copy(sb_over,0); sb_k=-1; }   // from the last frame: this one already shows it
  double a=c->t-sb_t, e=fmin(1,fmin(a,SB_SECS-a)/(screen_setting("fades")==0?1e-6:SB_FADE));
  if(e<=0){ sb_on=0; dirt(SB_X,SB_Y,SB_W,SB_H); return; }                          // gone: the screen's own pixels are back
  e=e*e*(3-2*e); int k=(int)(e*256);
  if(k>=256)sb_copy(sb_over,1); else sb_mix(k);
  if(k!=sb_k){ sb_k=k; dirt(SB_X,SB_Y,SB_W,SB_H); } }
// ---------------------------------------------------------------- the cross-fade between screens
// A new screen or page (anything that clears the whole screen: header_static, ls_frame, or opening an app) blends the
// last picture of the old one into the new one over XF_T s. The new screen draws as always, into the real planes; after its draw that picture is kept (xf_cur) and the planes get the blend; before the
// next draw they get xf_cur back. Only blocks where the two screens differ are blended and marked: both screens are
// mostly black, and black on both sides stays the same block, which the encoder skips.
#ifndef XF_T
#define XF_T 0.24
#endif
#define XF_N (W*H*3/2)
static _Alignas(16) uint8_t xf_old[XF_N], xf_cur[XF_N];
static uint8_t xf_was[(W/16)*(H/16)]; static int xf_on, xf_have; static double xf_t0, xf_fr=-1;
static void xf_copy(uint8_t*b,int to_screen){ int n=W*H, m=W*H/4;
  if(to_screen){ memcpy(Y,b,n); memcpy(U,b+n,m); memcpy(V,b+n+m,m); } else { memcpy(b,Y,n); memcpy(b+n,U,m); memcpy(b+n+m,V,m); } }
static int xf_same(const uint8_t*a,const uint8_t*b,int st,int w,int h){   // a w x h box, 4 bytes at a time
  for(int j=0;j<h;j++){ const uint32_t*p=(const uint32_t*)(a+j*st),*q=(const uint32_t*)(b+j*st); for(int i=0;i<w/4;i++)if(p[i]!=q[i])return 0; } return 1; }
static void xf_mix(uint8_t*d,const uint8_t*a,const uint8_t*b,int st,int w,int h,int k){
  for(int j=0;j<h;j++){ uint8_t*o=d+j*st; const uint8_t*p=a+j*st,*q=b+j*st; for(int i=0;i<w;i++)o[i]=(uint8_t)(p[i]+(((q[i]-p[i])*k)>>8)); } }
static void xf_begin(void){ if(XF_T<=0||!xf_have||screen_setting("fades")==0||(xf_on&&xf_fr==T))return;   // once a frame
  xf_copy(xf_old,0); xf_on=1; xf_fr=T; xf_t0=fmax(T_prev,T-.1); memset(xf_was,0,sizeof xf_was); }   // from the last frame: this one already moves
static void xf_step(double t){ double e=(t-xf_t0)/XF_T; int n=W*H, m=W*H/4, k;
  if(e>=1){ xf_on=0; for(int b=0;b<(W/16)*(H/16);b++)if(xf_was[b])dirt(b%(W/16)*16,b/(W/16)*16,16,16); return; }   // the new screen's own pixels are back
  xf_copy(xf_cur,0); e=e<0?0:e; e=e*e*(3-2*e); k=(int)(e*256);
  for(int b=0;b<(W/16)*(H/16);b++){ int x=b%(W/16)*16, y=b/(W/16)*16, oy=y*W+x, oc=(y/2)*(W/2)+x/2;
    int d=!xf_same(xf_old+oy,xf_cur+oy,W,16,16)||!xf_same(xf_old+n+oc,xf_cur+n+oc,W/2,8,8)||!xf_same(xf_old+n+m+oc,xf_cur+n+m+oc,W/2,8,8);
    if(d){ xf_mix(Y+oy,xf_old+oy,xf_cur+oy,W,16,16,k); xf_mix(U+oc,xf_old+n+oc,xf_cur+n+oc,W/2,8,8,k); xf_mix(V+oc,xf_old+n+m+oc,xf_cur+n+m+oc,W/2,8,8,k); }
    if(d||xf_was[b])dirt(x,y,16,16); xf_was[b]=(uint8_t)d; } }
void screen_draw(const Car*car){ const App*a=&APPS[cur];                 // screen_update has run with this Car
  if(xf_on)xf_copy(xf_cur,1);
  hdr_temps=cur!=A_BOOST||bs_page;
  sb_before();
  if(!entered){ xf_begin(); ls_forget(); if(a->kind==MENU)menu_enter(); else a->enter(); entered=1; }
  if(a->kind==MENU)menu_draw(car); else a->draw(car);
  ls_fade(car->t);
  sb_after(car);
  if(xf_on)xf_step(car->t);
  xf_have=1; T_prev=car->t; }
