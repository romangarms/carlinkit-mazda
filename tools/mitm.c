// Man-in-the-middle for the Carlinkit hub <-> head-unit socket.
// Sits between the hub (ARMadb-driver) and whatever plays the head unit (the real
// fakeiOSDevice, or the stand-in), passes every message through, and can replace the
// phone's video frames with frames from an H.264 file.  Runs in RAM only.
#define _GNU_SOURCE
#include <sys/inotify.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/wait.h>

static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static double t0; static volatile int stopflag=0; static void onsig(int x){(void)x;stopflag=1;}
// each line: seconds since start, then the dongle's wall clock (same clock as /tmp/ttyLog, so the two logs can be lined up)
static const char*wall(void){ static char b[16]; time_t t=time(0); struct tm*m=gmtime(&t); snprintf(b,sizeof b,"%02d:%02d:%02d",m->tm_hour,m->tm_min,m->tm_sec); return b; }
#define LOG(...) do{printf("[%8.3f %s] ",now()-t0,wall());printf(__VA_ARGS__);printf("\n");fflush(stdout);}while(0)
static int readn(int fd, void *buf, size_t n){size_t g=0;while(g<n){ssize_t r=read(fd,(char*)buf+g,n-g);if(r==0)return -1;if(r<0){if(errno==EINTR)continue;return -1;}g+=r;}return 0;}
static int writen(int fd, const void *buf, size_t n){size_t g=0;while(g<n){ssize_t r=write(fd,(const char*)buf+g,n-g);if(r<0){if(errno==EINTR)continue;return -1;}g+=r;}return 0;}

// ---- toggle gesture (-T): the steering-wheel "hang up / decline" button ----
// Every press reaches the hub as CarPlayControl 301, but releases do not. The car-facing program logs press and
// release ("onButton: 0b, 26, 01" / "... 00") to /tmp/ttyLog; following that file gives us "held for 0.7 s" =
// toggle. Two presses no longer toggle (2026-12-11): during a radar alert they lock it out. The 301 itself is
// always passed on, so the button still hangs up calls.
static int toggle_on, toggle_req; static double last301, last_toggle;
// The car taking or borrowing the screen (AirPlayModeChanges, screen type 1 or 3: the reverse camera borrows it) while
// our picture shows rebooted the dongle (2026-12-08, logs/car42). So our picture goes away the moment the car asks,
// and the toggle is ignored until the car gives the screen back (type 2 or 4). It does not come back by itself.
// Holding the car's Home button takes the screen (type 1) and the car never sends the untake: going back to CarPlay
// shows only as the hub's mode state turning from "car owns the screen" to "phone owns it" (2026-12-09, logs/car54).
// It rebooted once more (2026-12-09, logs/car59, our screen up 18 s, reverse) with nothing after the borrow in the log.
// Since then, while the car has the screen: no frame of ours is written, even one already read in the same pass; no key
// frame is asked of the phone (the hub was handling that request while it tore the screen stream down, car52 ttyLog),
// only 1 s after the screen is back if the phone has not sent one by itself; and the mirroring switch waits.
static int car_screen, car_took, hub_car_owns;
static void ask_toggle(const char*why){ if(now()-last_toggle<1.0)return; last_toggle=now(); toggle_req=1; LOG("toggle gesture: %s",why); }
// Back held 5 s ("onButton: 0c, 224, 01" .. "00", the HID consumer key AC Back) = EJECT: gauge opens its EJECT screen
// (input 0x10004, IN_EJECT in screen.h) and we show our screens if CarPlay is up. The press itself still goes to
// whoever has the screen, as always. Without gauge we make /tmp/quiet ourselves, so the stick still goes read-only.
static int eject_req;
static void follow_ttylog(void){ static int fd=-1; static off_t pos; static char ln[400]; static int n; static double down, bdown; static int fired, bfired; static double lastopen;
  if(fd<0){ if(now()-lastopen<2)return; lastopen=now(); fd=open("/tmp/ttyLog",O_RDONLY); if(fd<0)return; pos=lseek(fd,0,SEEK_END); n=0; }
  struct stat st; if(fstat(fd,&st)||st.st_size<pos){ close(fd); fd=-1; return; }                      // log was rotated: reopen
  char b[4096]; ssize_t r;
  while(pos<st.st_size&&(r=pread(fd,b,sizeof b,pos))>0){ pos+=r;
    for(ssize_t i=0;i<r;i++){ if(b[i]=='\n'){ ln[n]=0; n=0; char*q=strstr(ln,"onButton: 0b, 26, 0"); if(q){ if(q[19]=='1'){down=now();fired=0;} else down=0; }
        q=strstr(ln,"onButton: 0c, 224, 0"); if(q){ if(q[20]=='1'){bdown=now();bfired=0;} else bdown=0; } } else if(n<(int)sizeof ln-1)ln[n++]=b[i]; } }
  if(down&&!fired&&now()-down>=0.7){ fired=1; ask_toggle("hang-up button held"); }
  if(bdown&&!bfired&&now()-bdown>=5.0){ bfired=1; eject_req=1; }
}
// ---- log what the head-unit side sends towards the hub (knob, buttons, touch ...) without altering it ----
// Bytes are relayed untouched; this only follows the 16-byte framing to print type + first payload bytes.
// Messages from the head-unit side are forwarded one whole message at a time, so that some can be held back:
//  * -N: the car's "I am navigating" claim. About 3 s after the phone starts a route, the Mazda sends a mode
//    change that takes turn-by-turn for itself (44 bytes, last field 1, nothing else set); the phone then drops
//    its route. That is the "navigation quits by itself" bug. Dropping the claim lets the phone keep navigating.
//  * while OUR screen is shown: commander turns, presses, tilts and Back (codes 100-199) are kept from the phone
//    and passed to the live source instead ('I' + code). Home and the NAV / MEDIA keys go through and also
//    switch back to CarPlay. The hang-up button (301) always goes through.
// ---- puppet mode (experiments towards screen mirroring, docs/airplay.md) ----
// Commands are lines written to /tmp/mitm.cmd, picked up within a quarter second:
//   hold 1|0                 1: nothing passes between hub and head unit except heartbeats (we speak for the hub)
//   send TYPE [HEX]          send one message to the head-unit side, e.g. "send 3 08000000" (phase 8 = phone video starting)
//   send10                   repeat the mode message the hub sent just before the phone's video first started
//   clip FILE W H FPS SECS   send an Annex-B file as video WITH its own SPS/PPS (first frame only), looping, for SECS seconds
//   stopclip
static int pup_hold; static uint8_t last10[24], snap10[24]; static int have_last10, have_snap10;
typedef struct { uint8_t*p; uint32_t n, skip; } PF;   // skip = bytes of SPS/PPS/SEI in front of the picture
static PF *pf; static int pfn, pfi, pf_on; static uint32_t pf_w, pf_h; static double pf_next, pf_end, pf_dt; static unsigned long pf_sent;
static int pup_load(const char*path){ FILE*f=fopen(path,"rb"); if(!f)return -1; fseek(f,0,SEEK_END); long n=ftell(f); fseek(f,0,SEEK_SET); uint8_t*r=malloc(n+4); if(!r||fread(r,1,n,f)!=(size_t)n){fclose(f);return -1;} fclose(f);
  // Every NAL must start with the 4-byte start code: the car-facing program only looks for 00 00 00 01, so a 3-byte one
  // makes it treat two NALs as one (a PPS that "contains" the key frame overflows its buffer and it crashes).
  uint8_t*d=malloc(n+n/3+16); long m=0; if(!d){free(r);return -1;}
  for(long i=0;i<n;){ if(i+2<n&&r[i]==0&&r[i+1]==0&&r[i+2]==1){ if(!(i>0&&r[i-1]==0))d[m++]=0; d[m++]=0; d[m++]=0; d[m++]=1; i+=3; } else d[m++]=r[i++]; }
  free(r); n=m;
  free(pf); pf=0; pfn=0; int cap=0; long start=0, s=-1, vcl=-1;
  for(long i=0;i+3<=n;i++){ int sc=(i+3<n&&d[i]==0&&d[i+1]==0&&d[i+2]==1)?3:0; if(i+4<n&&d[i]==0&&d[i+1]==0&&d[i+2]==0&&d[i+3]==1)sc=4; int end=(i+3>=n);
    if(!sc&&!end)continue;
    if(s>=0){ int t=d[s]&0x1f; long nalend=end?n:i; if(t==1||t==5){ if(pfn==cap){cap=cap?cap*2:256; pf=realloc(pf,cap*sizeof*pf);} pf[pfn].p=d+start; pf[pfn].n=nalend-start; pf[pfn].skip=vcl-start; pfn++; start=nalend; vcl=-1; } }
    if(end)break;
    if(sc){ int t=d[i+sc]&0x1f; if(vcl<0&&(t==1||t==5))vcl=i; s=i+sc; i+=sc-1; } }
  return pfn; }
static void pup_send(int u,uint32_t type,const uint8_t*p,uint32_t n){ uint32_t hd[4]={0x55aa55aa,n,type,~type}; if(writen(u,hd,16)||(n&&writen(u,p,n)))LOG("puppet: write failed"); }
static void pup_commands(int u){ FILE*f=fopen("/tmp/mitm.cmd","r"); if(!f)return; char ln[2200]; static char hex[2100];
  while(fgets(ln,sizeof ln,f)){ char a[400]; unsigned t; int w,h,sec; double fps;
    ln[strcspn(ln,"\r\n")]=0; if(!ln[0])continue;
    if(sscanf(ln,"hold %d",&w)==1){ pup_hold=w; LOG("puppet: hold %d",w); }
    else if(!strcmp(ln,"send10")){ if(have_snap10){ pup_send(u,0x10,snap10,24); LOG("puppet: sent the saved mode message"); } else LOG("puppet: no saved mode message"); }
    else if(sscanf(ln,"send %i %2099s",&t,hex)>=1){ static uint8_t b[1050]; uint32_t n=0; if(sscanf(ln,"send %i %2099s",&t,hex)==2){ for(;hex[2*n]&&hex[2*n+1]&&n<sizeof b;n++){ unsigned v; sscanf(hex+2*n,"%2x",&v); b[n]=v; } } pup_send(u,t,b,n); LOG("puppet: sent type 0x%02x len %u",t,n); }
    else if(sscanf(ln,"clip %399s %d %d %lf %d",a,&w,&h,&fps,&sec)==5){ int n=pup_load(a); if(n<=0)LOG("puppet: cannot load %s",a); else { pf_on=1; pfi=0; pf_w=w; pf_h=h; pf_dt=1.0/fps; pf_next=now(); pf_end=now()+sec; pf_sent=0; LOG("puppet: clip %s, %d frames, sent as %dx%d at %.0f/s for %d s, with its own SPS/PPS on the first frame",a,n,w,h,fps,sec); } }
    else if(!strcmp(ln,"stopclip")){ pf_on=0; LOG("puppet: clip stopped after %lu frames",pf_sent); }
    else LOG("puppet: did not understand '%s'",ln); }
  fclose(f); unlink("/tmp/mitm.cmd"); }
static void pup_clip(int u,const uint8_t*vh,int have_vh){ if(!pf_on||car_screen||now()<pf_next)return; if(now()>=pf_end){ pf_on=0; LOG("puppet: clip finished after %lu frames",pf_sent); return; }
  const uint8_t*p=pf[pfi].p; uint32_t n=pf[pfi].n; if(pf_sent){ p+=pf[pfi].skip; n-=pf[pfi].skip; }      // parameter sets only the first time round
  uint32_t v[5]={pf_w,pf_h,0,n,1}; if(have_vh){ memcpy(v,vh,20); v[0]=pf_w; v[1]=pf_h; v[3]=n; }
  uint32_t hd[4]={0x55aa55aa,20+n,6,~6u}; if(writen(u,hd,16)||writen(u,v,20)||writen(u,p,n)){ LOG("puppet: video write failed"); pf_on=0; return; }
  pf_sent++; if(pf_sent<=2||pf_sent%150==0)LOG("puppet: -> clip frame #%lu (%u bytes)",pf_sent,n); pfi=(pfi+1)%pfn; pf_next+=pf_dt; if(pf_next<now()-0.5)pf_next=now(); }

// ---- audio (type 0x07) passes untouched; we only note what it looks like, to learn its format (GOALS: our own chime) ----
// A run = messages in one direction with the same first 12 bytes (believed to be {decodeType, volume, audioType}, as in
// Carlinkit's USB protocol). Logged when it starts, with its first 32 bytes, and when it ends (1 s without a message or a
// different header): messages, bytes, length range, and the loudest 16-bit sample after byte 12 (0 = silence or not PCM).
// Messages of 32 bytes or less are taken to be commands (stream start/stop) and logged one by one.
typedef struct { int on; uint8_t key[12]; unsigned long n, bytes; uint32_t lmin, lmax; int peak; double t0, last; } ARun;
static ARun arun[2]; static unsigned long a_lines;
static const char*adir(int d){ return d?"HU->hub":"hub->HU"; }
// While the engine is off, gauge keeps /tmp/quiet: the stick may be pulled at any moment then (docs/stick.md), so the
// routine message and audio lines are not written; events (toggles, the car taking the screen, errors) still are.
static int quiet(void){ static double at=-9; static int q; if(now()-at>2){ at=now(); q=access("/tmp/quiet",F_OK)==0; } return q; }
static void ahex(const uint8_t*p,uint32_t n,char*o){ o[0]=0; for(uint32_t k=0;k<n;k++)sprintf(o+2*k,"%02x",p[k]); }
static void audio_end(int d){ ARun*a=&arun[d]; if(!a->on)return; a->on=0;
  LOG("audio %s: run ended: %lu messages, %lu bytes in %.1f s, lengths %u-%u, loudest sample %d",adir(d),a->n,a->bytes,a->last-a->t0,a->lmin,a->lmax,a->peak); }
static void audio_note(int d,const uint8_t*p,uint32_t n){ ARun*a=&arun[d]; char x[65];
  if(n<=32){ audio_end(d); if(!quiet()&&a_lines++<5000){ ahex(p,n,x); LOG("audio %s: short message len %u: %s",adir(d),n,x); } return; }
  if(a->on&&(memcmp(p,a->key,12)||now()-a->last>1.0))audio_end(d);
  if(!a->on){ memset(a,0,sizeof *a); a->on=1; memcpy(a->key,p,12); a->t0=now(); a->lmin=a->lmax=n;
    if(!quiet()&&a_lines++<5000){ ahex(p,32,x); LOG("audio %s: run started, len %u: %s",adir(d),n,x); } }
  a->n++; a->bytes+=n; a->last=now(); if(n<a->lmin)a->lmin=n; if(n>a->lmax)a->lmax=n;
  for(uint32_t i=12;i+1<n;i+=2){ int16_t s; memcpy(&s,p+i,2); int v=s<0?-s:s; if(v>a->peak)a->peak=v; }
  if(a->last-a->t0>=120){ audio_end(d); }                                          // a long run is summed up every 2 minutes
}
static void audio_tick(void){ for(int d=0;d<2;d++) if(arun[d].on&&now()-arun[d].last>1.0)audio_end(d); }
// Frequent iAP2 messages that tell us nothing new, about two thirds of a car log (car46, car50): the phone's play
// position (hub->HU, several a second while media plays) and the car's GPS (HU->hub, about once a second,
// docs/protocol.md). The first of each is printed, then only a count every 1000.
static int quiet_28(const uint8_t*p,uint32_t n){ static unsigned long pos, gps; unsigned long*c=0; const char*what=0;
  if(n<240&&memmem(p,n,"playbackElapsedTime",19)){ c=&pos; what="play position updates"; }
  else if(memmem(p,n,"LocationInformation",19)){ c=&gps; what="car GPS messages"; }
  if(!c)return 0; ++*c; if(*c%1000==0)LOG("%lu %s so far (not printed)",*c,what); return *c>1; }

static int live_fd=-1, ours_shown, live_shown, nav_fix, mir_block; static unsigned long nav_dropped, keys_held;
static int radar_alert;                  // gauge says a radar alert shows ('A' / 'a'): hang-up twice then locks it out
// The car's GPS (iAP2 LocationInformation, about once a second) holds NMEA text; the $GPRMC sentence goes to gauge as
// 'G' + lat, lon (double, degrees, south/west negative) + speed (float, knots) + course (float, degrees), with a fix only.
static void car_gps(const uint8_t*p,uint32_t n){ const uint8_t*q=memmem(p,n,"$GPRMC,",7); if(!q||live_fd<0)return;
  char b[128]; size_t l=0; while(q+l<p+n&&l<sizeof b-1&&q[l]>=' '&&q[l]!='*'){ b[l]=q[l]; l++; } b[l]=0;
  char*f[13]; int k=0; for(char*c=b;k<13;){ f[k++]=c; c=strchr(c,','); if(!c)break; *c++=0; }
  if(k<9||strcmp(f[2],"A")||!f[3][0]||!f[5][0])return;
  double la=atof(f[3]), lo=atof(f[5]); la=(int)(la/100)+fmod(la,100)/60; lo=(int)(lo/100)+fmod(lo,100)/60;
  if(f[4][0]=='S')la=-la; if(f[6][0]=='W')lo=-lo; float kn=atof(f[7]), co=atof(f[8]);
  uint8_t m[25]={'G'}; memcpy(m+1,&la,8); memcpy(m+9,&lo,8); memcpy(m+17,&kn,4); memcpy(m+21,&co,4); if(write(live_fd,m,25)<0){} }
// The phone's now playing (iAP2 NowPlayingInfo, hub->HU type 0x28): each iAP2 message is uint16 id (0x5001), uint16,
// uint32 length, then a binary plist of {friendlyName, value} dicts nested through "value" arrays. A new song brings
// mediaItemTitle and mediaItemArtist (other updates carry neither); they go to gauge as 'T' <uint8 n> title <uint8 n>
// artist, in ASCII, when the title or artist changes. A small reader for just what these plists use.
typedef struct { const uint8_t*b; uint64_t n, nobj, ot; int osz, rsz; } Bp;
static uint64_t bp_be(const uint8_t*p,int k){ uint64_t v=0; while(k-->0)v=v<<8|*p++; return v; }
static const uint8_t*bp_obj(const Bp*p,uint64_t i){ if(i>=p->nobj)return 0; uint64_t o=bp_be(p->b+p->ot+i*p->osz,p->osz); return o<p->n-32?p->b+o:0; }
static int bp_len(const Bp*p,const uint8_t**q,uint64_t*l){ const uint8_t*o=*q, *e=p->b+p->n-32; *l=o[0]&15; o++;   // count in the marker, or 0xF then an int
  if(*l==15){ if(o>=e||(o[0]>>4)!=1)return 0; int k=1<<(o[0]&15); if(k>8||o+1+k>e)return 0; *l=bp_be(o+1,k); o+=1+k; }
  *q=o; return 1; }
// object i as ASCII text: accented Latin letters lose the accent, curly quotes and dashes become plain, the rest is dropped
static int bp_str(const Bp*p,uint64_t i,char*s,int max){ const uint8_t*o=bp_obj(p,i), *e=p->b+p->n-32; uint64_t l; int t, k=0;
  static const char L1[]="AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
  if(!o||((t=o[0]>>4)!=5&&t!=6)||!bp_len(p,&o,&l)||o+l*(t==6?2:1)>e)return 0;
  for(uint64_t j=0;j<l&&k<max-1;j++){ unsigned c=t==5?o[j]:(unsigned)(o[2*j]<<8|o[2*j+1]);
    if(c>=0xC0&&c<=0xFF)c=(unsigned char)L1[c-0xC0]; else if(c==0x2018||c==0x2019)c='\''; else if(c==0x201C||c==0x201D)c='"'; else if(c>=0x2010&&c<=0x2015)c='-'; else if(c==0xA0||c==0x2009||c==0x202F)c=' '; else if(c==0x2032)c='\''; else if(c==0x2033)c='"';
    if(c==0x2026&&k<max-3){ memcpy(s+k,"...",3); k+=3; } else if(c>=32&&c<127&&!(c==' '&&k&&s[k-1]==' '))s[k++]=(char)c; }
  s[k]=0; return 1; }
static int64_t bp_get(const Bp*p,uint64_t i,const char*key){ const uint8_t*o=bp_obj(p,i), *e=p->b+p->n-32; uint64_t l; char k[32];   // dict i's value for key, -1 none
  if(!o||(o[0]>>4)!=0xD||!bp_len(p,&o,&l)||o+2*l*p->rsz>e)return -1;
  for(uint64_t j=0;j<l;j++)if(bp_str(p,bp_be(o+j*p->rsz,p->rsz),k,sizeof k)&&!strcmp(k,key))return bp_be(o+(l+j)*p->rsz,p->rsz);
  return -1; }
static void bp_walk(const Bp*p,uint64_t i,int depth,char*title,char*artist){ char nm[32]; int64_t v=bp_get(p,i,"value"); if(v<0||depth>6)return;
  int64_t f=bp_get(p,i,"friendlyName"); if(f>=0&&bp_str(p,f,nm,sizeof nm)){ if(!strcmp(nm,"mediaItemTitle"))bp_str(p,v,title,64); else if(!strcmp(nm,"mediaItemArtist"))bp_str(p,v,artist,64); }
  const uint8_t*o=bp_obj(p,v), *e=p->b+p->n-32; uint64_t l; if(!o||(o[0]>>4)!=0xA||!bp_len(p,&o,&l)||o+l*p->rsz>e)return;
  for(uint64_t j=0;j<l;j++)bp_walk(p,bp_be(o+j*p->rsz,p->rsz),depth+1,title,artist); }
static void now_playing(const uint8_t*d,uint32_t n){ static char last[130]; if(live_fd<0||!memmem(d,n,"mediaItemTitle",14))return;
  for(uint32_t o=0;o+8<=n;){ uint32_t l; memcpy(&l,d+o+4,4); if(l>n-o-8)l=n-o-8; const uint8_t*b=d+o+8; o+=8+l;
    if(l<40||memcmp(b,"bplist00",8))continue;
    Bp p={b,l,0,0,b[l-26],b[l-25]}; p.nobj=bp_be(b+l-24,8); p.ot=bp_be(b+l-8,8); uint64_t top=bp_be(b+l-16,8);
    if(p.osz<1||p.osz>8||p.rsz<1||p.rsz>8||p.ot<8||p.ot>l-32||p.nobj>(l-32-p.ot)/p.osz)continue;
    char t[64]="", a[64]=""; bp_walk(&p,top,0,t,a); if(!*t)continue;
    char k[130]; snprintf(k,sizeof k,"%s\n%s",t,a); if(!strcmp(k,last))continue; strcpy(last,k);
    LOG("now playing: %s / %s",t,*a?a:"(no artist)");
    uint8_t m[132]; int tl=strlen(t), al=strlen(a); m[0]='T'; m[1]=tl; memcpy(m+2,t,tl); m[2+tl]=al; memcpy(m+3+tl,a,al);
    if(write(live_fd,m,3+tl+al)<0){} } }
static int relay_up(int h,const uint8_t*b,ssize_t r){ static uint8_t hd[16],*msg; static uint32_t hn,need,got,type,cap; static int raw; static unsigned long lines;
  if(raw)return writen(h,b,r);
  for(ssize_t i=0;i<r;i++){
    if(hn<16){ hd[hn++]=b[i]; if(hn<16)continue; uint32_t m; memcpy(&m,hd,4); memcpy(&need,hd+4,4); memcpy(&type,hd+8,4);
      if((m!=0x55aa55aa&&m!=0x55bb55bb)||need>(8u<<20)){ LOG("HU->hub: framing not understood (magic %08x, length %u); passing everything through untouched from here on",m,need); raw=1;
        if(writen(h,hd,16))return -1; return i+1<r?writen(h,b+i+1,r-i-1):0; }
      if(need+16>cap){ cap=need+16+4096; msg=realloc(msg,cap); if(!msg){ LOG("out of memory"); return -1; } }
      memcpy(msg,hd,16); got=0; if(need)continue; }
    else { uint32_t take=need-got; if(take>(uint32_t)(r-i))take=r-i; memcpy(msg+16+got,b+i,take); got+=take; i+=take-1; if(got<need)continue; }
    hn=0; const uint8_t*pl=msg+16; int drop=0; uint32_t code=0; if(type==8&&need>=4)memcpy(&code,pl,4);
    if(type==7&&need)audio_note(1,pl,need);
    if(type!=0xAA&&type!=7&&lines<20000&&!quiet()&&!(type==0x28&&quiet_28(pl,need))){ static char x[961]; uint32_t n=need<480?need:480; x[0]=0; for(uint32_t k=0;k<n;k++)sprintf(x+2*k,"%02x",pl[k]);
      lines++; LOG("HU->hub type 0x%02x len %u: %s%s",type,need,x,need>480?"...":""); }
    if(type==8&&need==4&&code==301){ int twice=now()-last301<0.6; last301=twice?0:now();
      // each press mutes a radar alert ('H'); two during an alert lock it out ('L'). The press still reaches the phone.
      if(twice&&radar_alert&&live_fd>=0){ uint8_t c='L'; if(write(live_fd,&c,1)<0){} LOG("hang-up button pressed twice during a radar alert: lock it out"); }
      else if(live_fd>=0){ uint8_t c='H'; if(write(live_fd,&c,1)<0){} } }
    if(type==0x28&&need>40)car_gps(pl,need);
    if(type==0x10&&need==44){ uint32_t s0; memcpy(&s0,pl,4);
      if(s0==1||s0==3){ if(!car_screen)LOG("the car %s the screen (reverse camera?)",s0==3?"borrows":"takes"); car_screen=1; car_took=1; hub_car_owns=0; }
      else if(s0==2||s0==4){ if(car_screen)LOG("the car gives the screen back"); car_screen=0; } }
    if(nav_fix&&type==0x10&&need==44){ uint32_t f[11]; memcpy(f,pl,44); if(f[10]==1&&f[0]==0&&f[4]==0){ drop=1; nav_dropped++; LOG("held back the car's turn-by-turn claim (#%lu) so the phone's navigation keeps running",nav_dropped); } }
    if((ours_shown||mir_block)&&type==8){
      // Ours while we are shown: knob/press/Back/tilt (100-199), Home (200) and the NAV / MEDIA keys (RequestHostUI with a URL).
      // Everything else still reaches the phone: call answer / hang-up, track skip, the talk button, key-frame requests, status.
      uint32_t in=0;
      if(need==4&&code>=100&&code<=200)in=code;
      else if(need>4&&code==3){ const uint8_t*u=pl+4; size_t n=need-4; in=(n>=5&&!memcmp(u,"maps:",5))?0x10001:(n>=11&&!memcmp(u,"nowplaying:",11))?0x10002:0x10003; }
      if(in){ drop=1; keys_held++; if(live_shown&&live_fd>=0){ uint8_t c[5]={'I'}; memcpy(c+1,&in,4); if(write(live_fd,c,5)<0){} } } }
    if(pup_hold&&type!=0xAA)drop=1;
    if(!drop&&writen(h,msg,16+need))return -1;
  }
  return 0; }
// ---- split an Annex-B H.264 file into access units (one slice per frame) ----
// The car-facing program sends the phone's SPS/PPS to the car once and drops every later one, so
// injected frames are decoded with the PHONE's parameter sets. The clip must be prepared for them
// (clip/h264_retarget.py). Its SPS/PPS are kept only to check against the live session, never sent.
typedef struct { uint8_t *p; uint32_t n; int key; } Frame;
static Frame *frames; static int nframes;
typedef struct { uint8_t b[256]; int n; } Ps;
static Ps clip_sps, clip_pps, phone_sps, phone_pps;
static void ps_set(Ps*x,const uint8_t*p,long n){ if(n>256)n=256; memcpy(x->b,p,n); x->n=n; }
static int ps_same(const Ps*a,const Ps*b){ return a->n==b->n&&a->n>1&&!memcmp(a->b+1,b->b+1,a->n-1); }   // ignore the header byte (priority bits)
// ---- live source (-L): another program (tools/gauge.c) encodes frames and sends them over a Unix socket ----
// It is told how the phone's SPS lays out slice headers, so it needs just enough SPS parsing here:
typedef struct { const uint8_t*b; int n,p; } Bits;
static int gb(Bits*s){ if(s->p>=s->n*8)return 0; int v=(s->b[s->p>>3]>>(7-(s->p&7)))&1; s->p++; return v; }
static unsigned gu(Bits*s,int n){ unsigned v=0; while(n--)v=v<<1|gb(s); return v; }
static unsigned gue(Bits*s){ int z=0; while(!gb(s)&&z<32)z++; return (1u<<z)-1+(z?gu(s,z):0); }
// 0 on success: *fnb = frame_num bits, *pocb = picture-order-count lsb bits (0 if the stream does not use type 0)
static int sps_layout(const Ps*x,int*fnb,int*pocb){ uint8_t r[256]; int n=0;
  for(int i=1;i<x->n;i++){ if(i+2<x->n&&x->b[i]==0&&x->b[i+1]==0&&x->b[i+2]==3){ r[n++]=0; r[n++]=0; i+=2; } else r[n++]=x->b[i]; }
  if(n<4)return -1; Bits s={r,n,0}; int prof=gu(&s,8); gu(&s,16); gue(&s);
  if(prof==100||prof==110||prof==122||prof==244||prof==44||prof==83||prof==86||prof==118||prof==128){ if(gue(&s)==3)gb(&s); gue(&s); gue(&s); gb(&s); if(gb(&s))return -1; }
  *fnb=gue(&s)+4; int pt=gue(&s); *pocb=pt==0?(int)gue(&s)+4:0; return (*fnb>=4&&*fnb<=16)?0:-1; }
// copy an access unit without parameter sets / SEI / delimiters, 4-byte start codes; notes its PPS and whether it is a key frame
static uint32_t strip_au(const uint8_t*d,uint32_t n,uint8_t*o,Ps*pps,int*key){ uint32_t on=0; long s=-1; *key=0; pps->n=0;
  for(uint32_t i=0;i<=n;i++){ int sc=(i+3<=n&&d[i]==0&&d[i+1]==0&&d[i+2]==1); if(!sc&&i<n)continue;
    if(s>=0){ long e=i; if(i<n)while(e>s&&d[e-1]==0)e--; if(e>s){ int t=d[s]&0x1f; if(t==8)ps_set(pps,d+s,e-s); if(t==5)*key=1;
        if(t!=6&&t!=7&&t!=8&&t!=9){ o[on++]=0;o[on++]=0;o[on++]=0;o[on++]=1; memcpy(o+on,d+s,e-s); on+=e-s; } } }
    if(i>=n)break; s=i+3; i+=2; }
  return on; }
static void ps_hex(const Ps*x,char*o){ for(int i=0;i<x->n&&i<100;i++)sprintf(o+2*i,"%02x",x->b[i]); if(!x->n)strcpy(o,"(none)"); }
// remember the SPS/PPS found near the start of a phone video message
static void scan_phone_ps(const uint8_t*d,uint32_t len){ uint32_t lim=len<1024?len:1024; long s=-1; int t=0;
  for(uint32_t i=0;i+3<lim;i++) if(d[i]==0&&d[i+1]==0&&d[i+2]==1){ if(s>=0&&(t==7||t==8)){long e=i; while(e>s&&d[e-1]==0)e--; ps_set(t==7?&phone_sps:&phone_pps,d+s,e-s);} s=i+3; t=d[s]&0x1f; if(t==1||t==5)return; i+=2; }
}
static int load_h264(const char *path){
  FILE*f=fopen(path,"rb"); if(!f)return -1; fseek(f,0,SEEK_END); long sz=ftell(f); fseek(f,0,SEEK_SET);
  uint8_t*d=malloc(sz); if(fread(d,1,sz,f)!=(size_t)sz){fclose(f);return -1;} fclose(f);
  long *st=malloc(sizeof(long)*(sz/4+2)); int nn=0;            // NAL payload starts
  for(long i=0;i+3<sz;i++) if(d[i]==0&&d[i+1]==0&&d[i+2]==1){st[nn++]=i+3;i+=2;}
  frames=calloc(nn+1,sizeof(Frame)); uint8_t*cur=0; uint32_t cn=0; int ckey=0;
  for(int k=0;k<nn;k++){
    long s=st[k], e=(k+1<nn)?st[k+1]-3:sz; while(e>s&&d[e-1]==0)e--;   // trim zero padding before next start code
    int t=d[s]&0x1f; if(t==6||t==9)continue;                           // drop SEI / AUD
    if(t==7){ if(!clip_sps.n)ps_set(&clip_sps,d+s,e-s); continue; }      // parameter sets: remembered, never injected
    if(t==8){ if(!clip_pps.n)ps_set(&clip_pps,d+s,e-s); continue; }
    if(!cur){cur=malloc(sz+16);cn=0;ckey=0;}
    cur[cn++]=0;cur[cn++]=0;cur[cn++]=0;cur[cn++]=1; memcpy(cur+cn,d+s,e-s); cn+=e-s;
    if(t==5)ckey=1;
    if(t==1||t==5){frames[nframes].p=realloc(cur,cn);frames[nframes].n=cn;frames[nframes].key=ckey;nframes++;cur=0;}
  }
  free(st); free(d); return nframes;
}

static int uconnect(const char*path){int s=socket(AF_UNIX,SOCK_STREAM,0);struct sockaddr_un a;memset(&a,0,sizeof a);a.sun_family=AF_UNIX;strncpy(a.sun_path,path,sizeof a.sun_path-1);
  for(int i=0;i<50;i++){if(!connect(s,(struct sockaddr*)&a,sizeof a))return s;usleep(100000);} close(s);return -1;}

// ---- screen mirroring (-M socket, fed by tools/airmirror.c; docs/airplay.md) ----
// The phone's mirrored H.264 goes to the car untouched, so the car needs that stream's own SPS/PPS. The car-facing program
// only takes new ones when phone video (re)starts, so each time they change (mirroring starts, the phone rotates, mirroring
// ends) we tell it "phone left, phone back" ourselves, while the real CarPlay session carries on behind us:
//   type 0x04, then 0x02 + phase 7, the saved mode message + phase 8, then the first frame, which carries the SPS/PPS.
// While mirroring: the phone's CarPlay video is dropped, its audio and everything else passes, commander inputs stay with us.
// Message from the source: uint32 length, uint8 flags (1 key frame, 2 carries SPS/PPS, 0x80 mirroring ended), uint16 w, uint16 h.
enum { MIR_IDLE, MIR_TO_MIRROR, MIR_ON, MIR_TO_PHONE };
typedef struct { uint8_t*p; uint32_t n; uint16_t w,h; } MF;
static int mir_ls=-1, mir_fd=-1, mir_state, mir_step, mir_suspend, mir_need_phone_ps, mir_real_gone; static double mir_at;
// iOS will not start Screen Mirroring while it runs CarPlay in a car (it opens only the audio part, logs/car46). So the
// MIRROR screen asks us ('M' from the live source) to stop CarPlay on the phone side first (/script/phone_link_deamon.sh
// CarPlay stop: the phone stays on the dongle's Wi-Fi, hub and car-facing program stay up; tested 2026-12-07). mir_phone_off
// is then set, and CarPlay is started again when mirroring ends, when call decline is held, or after MIR_WAIT s without it.
#define MIR_WAIT 240
static int mir_phone_off; static double mir_off_until;
static void run_bg(const char*cmd){ pid_t p=fork(); if(p<0){ LOG("could not start: %s",cmd); return; }   // without our sockets, so a daemon it starts cannot hold them open
  if(p==0){ for(int fd=3;fd<1024;fd++)close(fd); setsid(); if(fork()==0){ execl("/bin/sh","sh","-c",cmd,(char*)0); _exit(127); } _exit(0); }
  int st; waitpid(p,&st,0); }
#define CP_ENV "export PATH=/tmp/bin:/sbin:/usr/sbin:/bin:/usr/bin LD_LIBRARY_PATH=/tmp/lib:/lib:/usr/lib; "
static void phone_carplay_off(void){ mir_phone_off=1; mir_off_until=now()+MIR_WAIT; run_bg(CP_ENV "/script/phone_link_deamon.sh CarPlay stop >/dev/null 2>&1");
  LOG("mirror: stopping CarPlay on the phone so it can start Screen Mirroring; CarPlay comes back when mirroring ends, on call decline held, or after %d s",MIR_WAIT); }
static void phone_carplay_on(const char*why){ mir_phone_off=0; run_bg(CP_ENV "ps | grep -q '[p]hone_link_deamon.sh CarPlay' || /script/phone_link_deamon.sh CarPlay start >/dev/null 2>&1");
  LOG("mirror: starting CarPlay on the phone again (%s); if it does not reconnect, tap the dongle on the phone",why); }
// CarPlay coming back on the phone while it mirrors (tapped on the phone, or started again by us) ends mirroring at once:
// before, its "phone connected" was dropped like the rest, and ending mirroring later told the car side the phone had left
// while CarPlay ran (2026-12-09). The car side is told the phone left, and 0.6 s later gets the hub's own "phone connected";
// the rest of the real start-up (phases 7 and 8, the first frame with its SPS/PPS) then passes as usual.
static uint8_t mir_p2[64]; static uint32_t mir_p2n; static double mir_p2_at; static int mir_p2_on;
static MF *mq; static int mqn, mqcap; static unsigned long mir_sent; static uint16_t mir_w, mir_h; static uint8_t mir_ps[256]; static uint32_t mir_psn;
static void mq_clear(void){ for(int i=0;i<mqn;i++)free(mq[i].p); mqn=0; }
static void mq_push(uint8_t*p,uint32_t n,uint16_t w,uint16_t h){ if(mqn==mqcap){ mqcap=mqcap?mqcap*2:64; mq=realloc(mq,mqcap*sizeof*mq); } mq[mqn].p=p; mq[mqn].n=n; mq[mqn].w=w; mq[mqn].h=h; mqn++; }
static int mir_video(int u,const uint8_t*vh,int have_vh,const uint8_t*p,uint32_t n,uint16_t w,uint16_t h){ uint32_t v[5]={w,h,0,n,1}; if(have_vh){ memcpy(v,vh,20); v[0]=w; v[1]=h; v[3]=n; }
  uint32_t hd[4]={0x55aa55aa,20+n,6,~6u}; mir_sent++; return writen(u,hd,16)||writen(u,v,20)||writen(u,p,n); }
static uint32_t ps_len(const uint8_t*p,uint32_t n){ for(uint32_t i=0;i+4<n;i++) if(p[i]==0&&p[i+1]==0&&p[i+2]==1){ int t=p[i+3]&0x1f; if(t==1||t==5)return i>0&&p[i-1]==0?i-1:i; } return n; }
static int has_nal(const uint8_t*p,uint32_t n,int want){ for(uint32_t i=0;i+4<n;i++) if(p[i]==0&&p[i+1]==0&&p[i+2]==1){ if((p[i+3]&0x1f)==want)return 1; i+=3; } return 0; }
// The switch itself runs in mir_tick, and not while the car has the screen (reverse camera): telling the car side "phone left,
// phone back" then is the kind of surprise that rebooted the dongle. pup_hold is let go here so that a switch started
// halfway through another one never keeps everything from passing while it waits.
static void mir_begin(int to,int u){ (void)u; pup_hold=0; mir_state=to; mir_step=0; mir_at=now(); }
static void mir_tick(int u,int h,const uint8_t*vh,int have_vh){ if((mir_state!=MIR_TO_MIRROR&&mir_state!=MIR_TO_PHONE)||now()<mir_at||car_screen)return;
  if(mir_step==0&&mir_state==MIR_TO_PHONE&&(mir_real_gone||mir_phone_off)){ // CarPlay is not running behind us: just end it
    pup_hold=0; mir_block=0; mir_real_gone=0; pup_send(u,4,0,0); mir_state=MIR_IDLE; LOG("mirror: ended; the phone's CarPlay was not running, so the car side is told the phone left");
    if(mir_phone_off)phone_carplay_on("mirroring ended"); return; }
  if(mir_step==0){ pup_hold=1; mir_block=1; pup_send(u,4,0,0); LOG("mirror: switching to %s: told the car side the phone left",mir_state==MIR_TO_MIRROR?"the mirrored screen":"CarPlay"); mir_at=now()+0.6; }
  else if(mir_step==1){ uint8_t a[8]={3,0,0,0,1,0,0,0}, b[4]={7,0,0,0}; pup_send(u,2,a,8); pup_send(u,3,b,4); mir_at=now()+1.0; }
  else if(mir_step==2){ uint8_t b[4]={8,0,0,0}; if(have_snap10)pup_send(u,0x10,snap10,24); pup_send(u,3,b,4); mir_at=now()+0.3; }
  else { pup_hold=0;
    if(mir_state==MIR_TO_MIRROR){ int n=mqn, bad=0; for(int i=0;i<mqn;i++){ bad|=mir_video(u,vh,have_vh,mq[i].p,mq[i].n,mq[i].w,mq[i].h); free(mq[i].p); } mqn=0; mir_state=MIR_ON;
      LOG("mirror: on, %ux%u (%d frames had queued up)%s",mir_w,mir_h,n,bad?" - WRITE FAILED":""); }
    else { mir_block=0; mir_need_phone_ps=1; mir_state=MIR_IDLE; uint32_t k[5]={0x55aa55aa,4,8,~8u,12}; writen(h,k,20); LOG("mirror: off; asked the phone for a key frame to bring CarPlay's picture back"); }
    return; }
  mir_step++; }
static void mir_read(int u,const uint8_t*vh,int have_vh){ uint8_t hd[9];
  if(readn(mir_fd,hd,9)){ close(mir_fd); mir_fd=-1; mir_suspend=0; mq_clear(); LOG("mirror source went away"); if(mir_state==MIR_ON||mir_state==MIR_TO_MIRROR)mir_begin(MIR_TO_PHONE,u); return; }
  uint32_t n; uint16_t w,hh; memcpy(&n,hd,4); memcpy(&w,hd+5,2); memcpy(&hh,hd+7,2); uint8_t fl=hd[4];
  if(fl&0x80){ LOG("mirror: the phone stopped mirroring after %lu frames",mir_sent); mir_suspend=0; mir_psn=0; mq_clear(); if(mir_state==MIR_ON||mir_state==MIR_TO_MIRROR)mir_begin(MIR_TO_PHONE,u); return; }
  uint8_t*p=n&&n<(8u<<20)?malloc(n):0; if(!p||readn(mir_fd,p,n)){ free(p); close(mir_fd); mir_fd=-1; LOG("mirror source: bad message"); return; }
  if(mir_suspend){ free(p); return; }
  if(fl&2){ uint32_t pl=ps_len(p,n); int same=mir_psn&&pl==mir_psn&&pl<=sizeof mir_ps&&!memcmp(p,mir_ps,pl);
    if(same&&mir_state==MIR_ON&&!mqn){ if(mir_video(u,vh,have_vh,p,n,w,hh))LOG("mirror: write failed"); free(p); return; }     // a repeat of the same SPS/PPS: the car side drops them by itself
    if(!same||mir_state==MIR_IDLE||mir_state==MIR_TO_PHONE){ LOG("mirror: stream is %ux%u%s",w,hh,mir_state==MIR_ON?" (changed: the phone rotated?)":""); mir_psn=pl<=sizeof mir_ps?pl:0; if(mir_psn)memcpy(mir_ps,p,mir_psn);
      mq_clear(); mq_push(p,n,w,hh); mir_w=w; mir_h=hh; if(mir_state!=MIR_TO_MIRROR)mir_begin(MIR_TO_MIRROR,u); return; }
    mq_clear(); mq_push(p,n,w,hh); return; }
  if(mir_state==MIR_ON&&!mqn){ if(mir_video(u,vh,have_vh,p,n,mir_w,mir_h))LOG("mirror: write failed"); if(mir_sent%900==0)LOG("mirror: %lu frames so far",mir_sent); free(p); }
  else if(mqn&&mqn<1500)mq_push(p,n,mir_w,mir_h); else free(p); }

int main(int argc,char**argv){
  const char *lpath="/var/run/phonemirror",*upath="/var/run/phonemirror.real",*vid=0,*livepath=0,*mirpath=0; int fps=30,secs=120,after=0,dur=0,restore=0,force=0,waitsock=0;
  for(int i=1;i<argc;i++){
    if(!strcmp(argv[i],"-l"))lpath=argv[++i]; else if(!strcmp(argv[i],"-u"))upath=argv[++i]; else if(!strcmp(argv[i],"-v"))vid=argv[++i];
    else if(!strcmp(argv[i],"-W"))waitsock=atoi(argv[++i]); else if(!strcmp(argv[i],"-M"))mirpath=argv[++i]; else if(!strcmp(argv[i],"-f"))fps=atoi(argv[++i]); else if(!strcmp(argv[i],"-t"))secs=atoi(argv[++i]); else if(!strcmp(argv[i],"-a"))after=atoi(argv[++i]); else if(!strcmp(argv[i],"-d"))dur=atoi(argv[++i]); else if(!strcmp(argv[i],"-R"))restore=1; else if(!strcmp(argv[i],"-x"))force=1; else if(!strcmp(argv[i],"-T"))toggle_on=1; else if(!strcmp(argv[i],"-N"))nav_fix=1; else if(!strcmp(argv[i],"-L")&&i+1<argc)livepath=argv[++i];
    else {fprintf(stderr,"usage: mitm [-l listen.sock] [-u upstream.sock] [-v video.h264] [-f fps] [-a start-after-N-phone-frames] [-d inject-seconds, then back to the phone] [-R put the real socket back on exit] [-T toggle injection with the hang-up button: hold 0.7 s] [-N hold back the car's turn-by-turn claim (fixes navigation quitting)] [-L socket: take live frames from a program connecting there (preferred over the clip)] [-x inject even if the clip was not prepared for this phone's SPS/PPS] [-t seconds]\n");return 2;}
  }
  signal(SIGPIPE,SIG_IGN); signal(SIGTERM,onsig); signal(SIGINT,onsig); t0=now();
  if(vid){int n=load_h264(vid); if(n<=0){LOG("cannot load %s",vid);return 1;} LOG("loaded %d frames from %s (first is %s)",n,vid,frames[0].key?"a key frame":"NOT a key frame");
    char a[210],b[210]; ps_hex(&clip_sps,a); ps_hex(&clip_pps,b); LOG("clip was prepared for SPS %s PPS %s",a,b);}
  if(waitsock){ // -W seconds: wait for the car-facing program to create its socket and take its place at once.
    // The hub connects within tens of milliseconds of the socket appearing; a shell loop polling for it lost that race
    // about one boot in ten (the hub then talks to the real socket and none of our features work until a replug).
    struct stat st0; int had=!stat(lpath,&st0); char dir[200]; strncpy(dir,lpath,sizeof dir-1); dir[sizeof dir-1]=0; char*sl=strrchr(dir,'/'); const char*base=lpath; if(sl){ *sl=0; base=sl+1; }
    int in=inotify_init(); if(in>=0)inotify_add_watch(in,sl?dir:".",IN_CREATE|IN_MOVED_TO);
    double until=now()+waitsock; int got=0; struct stat st;
    while(now()<until){ if(!stat(lpath,&st)&&(!had||st.st_ino!=st0.st_ino)){ got=1; break; }
      struct pollfd pw={in,POLLIN,0}; if(in>=0&&poll(&pw,1,20)>0){ char ev[2048]; if(read(in,ev,sizeof ev)<0){} } else if(in<0)usleep(1000); }
    if(!got){ LOG("no new socket at %s within %d s: nothing changed",lpath,waitsock); return 1; }
    if(rename(lpath,upath)){ LOG("could not move %s aside",lpath); return 1; }
    (void)base; if(in>=0)close(in); }
  int ls=socket(AF_UNIX,SOCK_STREAM,0); struct sockaddr_un a; memset(&a,0,sizeof a); a.sun_family=AF_UNIX; strncpy(a.sun_path,lpath,sizeof a.sun_path-1);
  unlink(lpath); if(bind(ls,(struct sockaddr*)&a,sizeof a)||listen(ls,4)){perror("bind/listen");return 1;} chmod(lpath,0777);
  int live_ls=-1;
  if(livepath){ live_ls=socket(AF_UNIX,SOCK_STREAM,0); struct sockaddr_un la; memset(&la,0,sizeof la); la.sun_family=AF_UNIX; strncpy(la.sun_path,livepath,sizeof la.sun_path-1);
    unlink(livepath); if(bind(live_ls,(struct sockaddr*)&la,sizeof la)||listen(live_ls,2)){ LOG("cannot listen for a live source on %s",livepath); close(live_ls); live_ls=-1; } else LOG("waiting for a live source on %s",livepath); }
  if(mirpath){ mir_ls=socket(AF_UNIX,SOCK_STREAM,0); struct sockaddr_un ma; memset(&ma,0,sizeof ma); ma.sun_family=AF_UNIX; strncpy(ma.sun_path,mirpath,sizeof ma.sun_path-1);
    unlink(mirpath); if(bind(mir_ls,(struct sockaddr*)&ma,sizeof ma)||listen(mir_ls,2)){ LOG("cannot listen for a mirror source on %s",mirpath); close(mir_ls); mir_ls=-1; } else LOG("waiting for a mirror source on %s",mirpath); }
  if(waitsock)LOG("took the place of the car-facing program's socket as soon as it appeared");
  if(secs>0)LOG("listening on %s, upstream %s, %d s",lpath,upath,secs); else LOG("listening on %s, upstream %s, until stopped",lpath,upath);
  double end=secs>0?now()+secs:1e300;   // -t 0: no limit (car mode: stopping drops the hub, and the dongle reboots)
  unsigned long passed=0,dropped=0,sent=0,up2hub=0;
  while(now()<end&&!stopflag){
    struct pollfd pl={ls,POLLIN,0}; if(poll(&pl,1,500)<=0)continue;
    int h=accept(ls,0,0); if(h<0)continue; int u=uconnect(upath); if(u<0){LOG("upstream connect failed");close(h);continue;}
    LOG("hub connected; upstream connected");
    uint8_t vh[20]; int have_vh=0; unsigned long phonevid=0; int injecting=0, fi=0, donecycle=0, waitkey=0, askedkey=0, manual=0, src_live=0, live_wait_key=0, fail=0; unsigned long livesent=0; double nextf=0, injstart=0, key_after_car=0; int car_screen_was=car_screen; phone_sps.n=phone_pps.n=0;
    while(now()<end&&!stopflag){
      int tmo=toggle_on?80:250; if(injecting&&!src_live){double d=nextf-now(); tmo=d<=0?0:(int)(d*1000);} 
      pup_commands(u); pup_clip(u,vh,have_vh); if(pf_on){ double d=pf_next-now(); int m=d<=0?0:(int)(d*1000); if(m<tmo)tmo=m; }

      audio_tick(); mir_tick(u,h,vh,have_vh); if(mir_state==MIR_TO_MIRROR||mir_state==MIR_TO_PHONE){ if(tmo>40)tmo=40; }
      if(mir_state!=MIR_IDLE&&injecting){ if(src_live&&live_fd>=0){ uint8_t c='P'; if(write(live_fd,&c,1)<0){} } injecting=0; manual=0; src_live=0; LOG("mirror: our own screen put away"); }
      struct pollfd p[6]={{h,POLLIN,0},{u,POLLIN,0},{live_ls,POLLIN,0},{live_fd,POLLIN,0},{mir_ls,POLLIN,0},{mir_fd,POLLIN,0}}; int pr=poll(p,6,tmo); if(pr<0)break;
      if(mir_ls>=0&&(p[4].revents&POLLIN)){ int nf=accept(mir_ls,0,0); if(nf>=0){ if(mir_fd>=0)close(mir_fd); mir_fd=nf; LOG("mirror source connected"); } }
      else if(mir_fd>=0&&(p[5].revents&(POLLIN|POLLHUP|POLLERR)))mir_read(u,vh,have_vh);
      if(p[1].revents&POLLIN){ uint8_t b[65536]; ssize_t r=read(u,b,sizeof b); if(r<=0){LOG("upstream closed");break;} if(relay_up(h,b,r)){LOG("hub write failed");break;} up2hub+=r; }
      else if(p[1].revents&(POLLHUP|POLLERR)){LOG("upstream hung up");break;}
      // the car taking the screen is acted on here, before a live frame read later in this same pass could still be sent
      if(car_took){ car_took=0;
        if(mir_state==MIR_ON||mir_state==MIR_TO_MIRROR){ mir_suspend=1; mq_clear(); mir_begin(MIR_TO_PHONE,u); LOG("the car took the screen: mirroring put away, the switch back waits until the car gives it back"); }
        if(injecting){ if(src_live&&live_fd>=0){ uint8_t c='P'; if(write(live_fd,&c,1)<0){} } src_live=0;
          injecting=0; manual=0; donecycle=1; waitkey=1; key_after_car=0; LOG("the car took the screen: back to the phone's video once it sends a key frame, toggle again to return"); } }
      if(p[0].revents&POLLIN){ uint32_t hd[4]; if(readn(h,hd,16)){LOG("hub closed");break;}
        if((hd[0]!=0x55aa55aa&&hd[0]!=0x55bb55bb)||hd[3]!=~hd[2]){LOG("bad header from hub %08x %08x %08x - stopping",hd[0],hd[1],hd[2]);break;}
        uint32_t len=hd[1],type=hd[2]; uint8_t*data=0; if(len){if(len>(64u<<20)){LOG("absurd len");break;} data=malloc(len); if(readn(h,data,len)){free(data);LOG("short payload");break;}}
        int drop=0;
        if(type==7&&len)audio_note(0,data,len);
        if(type==0x28&&len>40)now_playing(data,len);
        if(type!=6&&type!=7&&!quiet()&&!(type==0x28&&quiet_28(data,len))){ static unsigned long hl; if(hl++<20000){ static char x[961]; uint32_t n=len<480?len:480; x[0]=0; for(uint32_t k=0;k<n;k++)sprintf(x+2*k,"%02x",data[k]); LOG("hub->HU type 0x%02x len %u: %s%s",type,len,x,len>480?"...":""); } }
        if(type==0x10&&len==24){ memcpy(last10,data,24); have_last10=1; uint32_t sc; memcpy(&sc,data,4);
          if(sc==2&&car_screen)hub_car_owns=1;
          else if(sc==1&&car_screen&&hub_car_owns){ car_screen=0; hub_car_owns=0; LOG("the phone has the screen again"); } }
        if(type==6&&len>=20&&!phonevid&&have_last10){ memcpy(snap10,last10,24); have_snap10=1; }
        if(pup_hold&&type!=0xAA)drop=1;
        if(type==6&&len>=20){ memcpy(vh,data,20); have_vh=1; phonevid++; scan_phone_ps(data+20,len-20);
          if(vid&&!injecting&&!donecycle&&phonevid>(unsigned long)after){
            if(!force&&(!phone_sps.n||!phone_pps.n)){ if(!askedkey){askedkey=1; uint32_t k[5]={0x55aa55aa,4,8,~8u,12}; writen(h,k,20); LOG("have not seen the phone's SPS/PPS yet; asked the phone for a key frame and waiting");} }
            else if(!force&&(!ps_same(&clip_sps,&phone_sps)||!ps_same(&clip_pps,&phone_pps))){ char a[210],b[210]; ps_hex(&phone_sps,a); ps_hex(&phone_pps,b); donecycle=1;
              LOG("NOT injecting: this phone session uses SPS %s PPS %s, and the clip was prepared for different ones. Re-run clip/h264_retarget.py against a capture of this session.",a,b); }
            else {injecting=1;fi=0;nextf=now();injstart=now();LOG("phone video seen (%lu frames), SPS/PPS match the clip; switching to injected video",phonevid);} }
          if(injecting)drop=1;
          else if(waitkey){ int key=0; for(uint32_t i=20;i+4<len&&i<200;i++) if(data[i]==0&&data[i+1]==0&&data[i+2]==1){int t=data[i+3]&0x1f; if(t==7||t==5){key=1;} break;}
            if(key){waitkey=0;LOG("phone key frame arrived; phone video is back");} else drop=1; } }
        if(mir_p2_on&&(type==2||type==3||type==6||type==4)){ mir_p2_on=0; if(type!=4)pup_send(u,2,mir_p2,mir_p2n); }   // never out of order
        if(type==2&&len<=sizeof mir_p2&&(mir_real_gone||mir_phone_off)&&!car_screen&&(mir_state==MIR_ON||(mir_state==MIR_TO_PHONE&&!pup_hold))){
          mir_suspend=1; mq_clear(); mir_state=MIR_IDLE; mir_block=0; mir_real_gone=0; mir_phone_off=0; mir_psn=0; mir_need_phone_ps=0;
          pup_send(u,4,0,0); memcpy(mir_p2,data,len); mir_p2n=len; mir_p2_on=1; mir_p2_at=now()+0.6; drop=1;
          LOG("mirror: CarPlay is back on the phone: mirroring ended, the car side is told the phone left and then that it is back"); }
        if(type==2&&mir_phone_off&&mir_state==MIR_IDLE){ mir_phone_off=0; LOG("mirror: CarPlay is back on the phone before mirroring started: no longer waiting for it"); }
        if(mir_state==MIR_ON||mir_state==MIR_TO_MIRROR||mir_state==MIR_TO_PHONE){ if(type==4)mir_real_gone=1; else if(type==2)mir_real_gone=mir_phone_off=0; if(type==6||type==2||type==3||type==4)drop=1; }
        if(mir_need_phone_ps&&type==6&&len>20&&!drop&&has_nal(data+20,len-20,5)){ mir_need_phone_ps=0;       // CarPlay's first key frame after mirroring must carry its SPS/PPS again
          if(!has_nal(data+20,len-20,7)&&phone_sps.n&&phone_pps.n){ uint32_t add=8+phone_sps.n+phone_pps.n; uint8_t*nd=malloc(len+add); if(nd){ static const uint8_t sc[4]={0,0,0,1}; uint32_t o=20; memcpy(nd,data,20);
              memcpy(nd+o,sc,4); o+=4; memcpy(nd+o,phone_sps.b,phone_sps.n); o+=phone_sps.n; memcpy(nd+o,sc,4); o+=4; memcpy(nd+o,phone_pps.b,phone_pps.n); o+=phone_pps.n; memcpy(nd+o,data+20,len-20);
              free(data); data=nd; len+=add; hd[1]=len; uint32_t pl=len-20; memcpy(data+12,&pl,4); LOG("mirror: gave CarPlay's key frame its SPS/PPS back"); } } }
        if(type==4){ if(injecting)LOG("phone unplugged; injection stopped"); if(src_live&&live_fd>=0){ uint8_t c='P'; if(write(live_fd,&c,1)<0){} } src_live=0; injecting=0; manual=0; donecycle=0; waitkey=0; askedkey=0; phonevid=0; phone_sps.n=phone_pps.n=0; }
        if(drop)dropped++; else { if(writen(u,hd,16)||(len&&writen(u,data,len))){free(data);LOG("upstream write failed");break;} passed++; }
        free(data);
      } else if(p[0].revents&(POLLHUP|POLLERR)){LOG("hub hung up");break;}
      ours_shown=injecting&&manual; live_shown=src_live;
      if(live_ls>=0&&(p[2].revents&POLLIN)){ int nf=accept(live_ls,0,0); if(nf>=0){ if(live_fd>=0)close(live_fd); live_fd=nf; LOG("live source connected"); } }
      else if(live_fd>=0&&(p[3].revents&(POLLIN|POLLHUP|POLLERR))){ uint8_t lh[5]; uint32_t ll=0; int bad=readn(live_fd,lh,5), ctl=0; if(!bad){ memcpy(&ll,lh,4); if(!ll&&(lh[4]=='C'||lh[4]=='M'||lh[4]=='S'||lh[4]=='A'||lh[4]=='a'))ctl=lh[4]; else if(!ll||ll>(4u<<20))bad=1; }
        uint8_t*au=bad||ctl?0:malloc(ll); if(!bad&&!ctl&&readn(live_fd,au,ll))bad=1;
        int stop=0;
        if(bad){ close(live_fd); live_fd=-1; LOG("live source went away"); stop=injecting&&src_live; }
        else if(ctl=='M'){                                                                // length 0 + 'M': the MIRROR screen
          // the receiver keeps its connection open from start-up, so none means it is off or failed to start; CarPlay stays then
          if(mir_ls<0||mir_fd<0){ LOG("live source asked for mirroring, but %s: CarPlay left running",mir_ls<0?"there is no mirror socket (-M)":"no AirPlay receiver is connected (airplay = off in settings.txt, or airmirror failed: see carN.mirror.log)");
            uint8_t c='N'; if(write(live_fd,&c,1)<0){} }
          else if(mir_phone_off||mir_state!=MIR_IDLE){ stop=injecting&&src_live; LOG("live source asked for mirroring: already on"); }
          else { stop=injecting&&src_live; phone_carplay_off(); } }
        else if(ctl=='A'||ctl=='a')radar_alert=ctl=='A';                              // length 0 + 'A' / 'a': a radar alert shows / ended
        else if(ctl=='S'){ if(!injecting&&toggle_on){ toggle_req=1; LOG("live source asked to be shown (RADAR: a Ka or laser alert)"); } }   // length 0 + 'S'
        else if(ctl){ LOG("live source asked for CarPlay"); stop=injecting&&src_live; }   // length 0 + 'C': the CARPLAY tile
        else if(injecting&&src_live&&have_vh&&!car_screen){ uint8_t*o=malloc(ll+64); Ps lp; int key; uint32_t on=strip_au(au,ll,o,&lp,&key);
          if(lp.n&&!force&&!ps_same(&lp,&phone_pps)){ char a[210],b[210]; ps_hex(&lp,a); ps_hex(&phone_pps,b); LOG("live source PPS %s differs from the phone's %s: not showing it",a,b); stop=1; }
          else if(on&&(!live_wait_key||key)){ live_wait_key=0; uint32_t hd[4]={0x55aa55aa,20+on,6,~6u}; uint8_t v[20]; memcpy(v,vh,20); memcpy(v+12,&on,4);
            if(writen(u,hd,16)||writen(u,v,20)||writen(u,o,on)){ LOG("inject write failed"); fail=1; }
            sent++; livesent++; if(livesent<=2||livesent%300==0)LOG("-> live frame #%lu (%u bytes%s)",livesent,on,key?", key":""); }
          free(o); }
        free(au); if(fail)break;
        if(stop){ if(live_fd>=0){ uint8_t c='P'; if(write(live_fd,&c,1)<0){} } injecting=0; manual=0; src_live=0; donecycle=1; waitkey=1; uint32_t k[5]={0x55aa55aa,4,8,~8u,12}; writen(h,k,20); LOG("back to the phone's video (asked it for a key frame)"); } }
      if(mir_phone_off&&mir_state==MIR_IDLE&&now()>mir_off_until)phone_carplay_on("no mirroring started");
      if(mir_p2_on&&now()>=mir_p2_at){ mir_p2_on=0; pup_send(u,2,mir_p2,mir_p2n); LOG("mirror: passed on the hub's \"phone connected\""); }
      if(car_screen!=car_screen_was){ car_screen_was=car_screen; if(!car_screen&&waitkey)key_after_car=now()+1.0; }
      if(key_after_car&&now()>=key_after_car){ key_after_car=0;
        if(waitkey&&!car_screen){ uint32_t k[5]={0x55aa55aa,4,8,~8u,12}; writen(h,k,20); LOG("the screen is back but the phone sent no key frame: asked it for one"); } }
      if(toggle_on){ follow_ttylog();
        if(eject_req){ eject_req=0;
          if(live_fd<0){ FILE*q=fopen("/tmp/quiet","w"); if(q)fclose(q); LOG("Back held 5 s: no gauge connected, so /tmp/quiet made here (the stick goes read-only; nothing on screen)"); }
          else { uint32_t code=0x10004; uint8_t c[5]={'I'}; memcpy(c+1,&code,4); if(write(live_fd,c,5)<0){}
            if(!injecting&&!car_screen&&mir_state==MIR_IDLE&&!mir_phone_off){ toggle_req=1; LOG("Back held 5 s: EJECT, showing our screens"); }
            else LOG("Back held 5 s: EJECT (the screen is left as it is)"); } }
        if(toggle_req&&car_screen){ toggle_req=0; LOG("toggle ignored: the car has the screen"); }
        if(toggle_req&&mir_phone_off&&mir_state==MIR_IDLE){ toggle_req=0; phone_carplay_on("call decline held while waiting for mirroring"); }
        if(toggle_req&&(mir_state==MIR_ON||mir_state==MIR_TO_MIRROR)){ toggle_req=0; mir_suspend=1; mq_clear(); mir_begin(MIR_TO_PHONE,u); LOG("toggle during mirroring: back to CarPlay until mirroring is started again on the phone"); }
        if(toggle_req){ toggle_req=0;
          if(injecting){ if(src_live&&live_fd>=0){ uint8_t c='P'; if(write(live_fd,&c,1)<0){} } src_live=0;
            injecting=0; manual=0; donecycle=1; waitkey=1; uint32_t k[5]={0x55aa55aa,4,8,~8u,12}; writen(h,k,20); LOG("toggle: back to the phone's video (asked it for a key frame)"); }
          else if(!have_vh)LOG("toggle ignored: no phone video seen yet");
          else if(live_fd>=0){ int fnb=0,pocb=0;
            if(!phone_sps.n)LOG("toggle ignored: no picture from the phone in this session yet (CarPlay not back?)");
            else if(sps_layout(&phone_sps,&fnb,&pocb)||!pocb)LOG("toggle ignored: this phone session's SPS cannot be matched by the live source");
            else { uint8_t c[3]={'R',(uint8_t)fnb,(uint8_t)pocb}; if(write(live_fd,c,3)==3){ injecting=1; manual=1; src_live=1; live_wait_key=1; waitkey=0; livesent=0; injstart=now(); LOG("toggle: showing the live source (frame_num %d bits, picture order count %d bits)",fnb,pocb); } } }
          else if(!vid)LOG("toggle ignored: no live source connected and no clip loaded");
          else if(!force&&(!ps_same(&clip_sps,&phone_sps)||!ps_same(&clip_pps,&phone_pps)))LOG("toggle ignored: the clip does not match this phone session's SPS/PPS");
          else { injecting=1; manual=1; waitkey=0; fi=0; nextf=now(); injstart=now(); LOG("toggle: showing injected video until toggled back"); } } }
      if(injecting&&!manual&&dur>0&&now()-injstart>=dur){ injecting=0; donecycle=1; waitkey=1; uint32_t k[5]={0x55aa55aa,4,8,~8u,12};
        writen(h,k,20); LOG("injection window over after %lu frames; asked the phone for a key frame and resumed pass-through",sent); }
      if(injecting&&!src_live&&have_vh&&!car_screen&&now()>=nextf){ Frame*f=&frames[fi]; uint32_t hd[4]={0x55aa55aa,20+f->n,6,~6u}; uint8_t v[20]; memcpy(v,vh,20); memcpy(v+12,&f->n,4);
        if(writen(u,hd,16)||writen(u,v,20)||writen(u,f->p,f->n)){LOG("inject write failed");break;}
        sent++; if(sent<=3||sent%150==0)LOG("-> injected frame #%lu (%u bytes%s)",sent,f->n,f->key?", key":"");
        fi=(fi+1)%nframes; nextf+=1.0/fps; if(nextf<now()-0.5)nextf=now(); }
    }
    if(src_live&&live_fd>=0){ uint8_t c='P'; if(write(live_fd,&c,1)<0){} }
    audio_end(0); audio_end(1); mq_clear(); mir_state=MIR_IDLE; mir_block=0; pup_hold=0; mir_need_phone_ps=0; mir_p2_on=0; mir_real_gone=0; mir_psn=0;
    close(h); close(u); LOG("link closed: passed=%lu dropped=%lu injected=%lu, upstream->hub bytes=%lu",passed,dropped,sent,up2hub);
  }
  close(ls); unlink(lpath); if(restore){int r=rename(upath,lpath); LOG("restored %s -> %s : %s",upath,lpath,r?"FAILED":"ok");} LOG("done"); return 0;
}
