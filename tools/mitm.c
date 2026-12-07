// Man-in-the-middle for the Carlinkit hub <-> head-unit socket.
// Sits between the hub (ARMadb-driver) and whatever plays the head unit (the real
// fakeiOSDevice, or the stand-in), passes every message through, and can replace the
// phone's video frames with frames from an H.264 file.  Runs in RAM only.
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static double t0; static volatile int stopflag=0; static void onsig(int x){(void)x;stopflag=1;}
// each line: seconds since start, then the dongle's wall clock (same clock as /tmp/ttyLog, so the two logs can be lined up)
static const char*wall(void){ static char b[16]; time_t t=time(0); struct tm*m=gmtime(&t); snprintf(b,sizeof b,"%02d:%02d:%02d",m->tm_hour,m->tm_min,m->tm_sec); return b; }
#define LOG(...) do{printf("[%8.3f %s] ",now()-t0,wall());printf(__VA_ARGS__);printf("\n");fflush(stdout);}while(0)
static int readn(int fd, void *buf, size_t n){size_t g=0;while(g<n){ssize_t r=read(fd,(char*)buf+g,n-g);if(r==0)return -1;if(r<0){if(errno==EINTR)continue;return -1;}g+=r;}return 0;}
static int writen(int fd, const void *buf, size_t n){size_t g=0;while(g<n){ssize_t r=write(fd,(const char*)buf+g,n-g);if(r<0){if(errno==EINTR)continue;return -1;}g+=r;}return 0;}

// ---- toggle gesture (-T): the steering-wheel "hang up / decline" button ----
// Seen two ways. (1) Every press reaches the hub as CarPlayControl 301; two presses within 0.6 s = toggle.
// (2) The car-facing program logs press and release ("onButton: 0b, 26, 01" / "... 00") to /tmp/ttyLog;
//     following that file gives us "held for 0.7 s" = toggle. The 301 itself is always passed on, so the
//     button still hangs up calls.
static int toggle_on, toggle_req; static double last301, last_toggle;
static void ask_toggle(const char*why){ if(now()-last_toggle<1.0)return; last_toggle=now(); toggle_req=1; LOG("toggle gesture: %s",why); }
static void follow_ttylog(void){ static int fd=-1; static off_t pos; static char ln[400]; static int n; static double down; static int fired; static double lastopen;
  if(fd<0){ if(now()-lastopen<2)return; lastopen=now(); fd=open("/tmp/ttyLog",O_RDONLY); if(fd<0)return; pos=lseek(fd,0,SEEK_END); n=0; }
  struct stat st; if(fstat(fd,&st)||st.st_size<pos){ close(fd); fd=-1; return; }                      // log was rotated: reopen
  char b[4096]; ssize_t r;
  while(pos<st.st_size&&(r=pread(fd,b,sizeof b,pos))>0){ pos+=r;
    for(ssize_t i=0;i<r;i++){ if(b[i]=='\n'){ ln[n]=0; n=0; char*q=strstr(ln,"onButton: 0b, 26, 0"); if(q){ if(q[19]=='1'){down=now();fired=0;} else down=0; } } else if(n<(int)sizeof ln-1)ln[n++]=b[i]; } }
  if(down&&!fired&&now()-down>=0.7){ fired=1; ask_toggle("hang-up button held"); }
}
// ---- log what the head-unit side sends towards the hub (knob, buttons, touch ...) without altering it ----
// Bytes are relayed untouched; this only follows the 16-byte framing to print type + first payload bytes.
static void sniff_up(const uint8_t*b,ssize_t r){ static uint8_t hd[16],pl[480]; static uint32_t hn,need,got,type,len; static unsigned long lines,sync_lost;
  for(ssize_t i=0;i<r;i++){
    if(hn<16){ hd[hn++]=b[i]; if(hn<16)continue; uint32_t m; memcpy(&m,hd,4); memcpy(&len,hd+4,4); memcpy(&type,hd+8,4);
      if((m!=0x55aa55aa&&m!=0x55bb55bb)||len>(64u<<20)){ if(!sync_lost++)LOG("HU->hub: lost framing (magic %08x)",m); memmove(hd,hd+1,15); hn=15; continue; }
      need=len; got=0; if(need)continue; }
    else { if(got<sizeof pl)pl[got]=b[i]; got++; if(got<need)continue; }
    hn=0;
    if(type!=0xAA&&type!=7&&lines<20000){ static char x[2*sizeof pl+1]; uint32_t n=need<sizeof pl?need:sizeof pl; x[0]=0; for(uint32_t k=0;k<n;k++)sprintf(x+2*k,"%02x",pl[k]);
      lines++; LOG("HU->hub type 0x%02x len %u: %s%s",type,need,x,need>sizeof pl?"...":""); }
    if(toggle_on&&type==8&&need==4&&pl[0]==0x2d&&pl[1]==0x01&&pl[2]==0&&pl[3]==0){ if(now()-last301<0.6)ask_toggle("hang-up button pressed twice"); last301=now(); }
  }
}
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

int main(int argc,char**argv){
  const char *lpath="/var/run/phonemirror",*upath="/var/run/phonemirror.real",*vid=0,*livepath=0; int fps=30,secs=120,after=0,dur=0,restore=0,force=0;
  for(int i=1;i<argc;i++){
    if(!strcmp(argv[i],"-l"))lpath=argv[++i]; else if(!strcmp(argv[i],"-u"))upath=argv[++i]; else if(!strcmp(argv[i],"-v"))vid=argv[++i];
    else if(!strcmp(argv[i],"-f"))fps=atoi(argv[++i]); else if(!strcmp(argv[i],"-t"))secs=atoi(argv[++i]); else if(!strcmp(argv[i],"-a"))after=atoi(argv[++i]); else if(!strcmp(argv[i],"-d"))dur=atoi(argv[++i]); else if(!strcmp(argv[i],"-R"))restore=1; else if(!strcmp(argv[i],"-x"))force=1; else if(!strcmp(argv[i],"-T"))toggle_on=1; else if(!strcmp(argv[i],"-L")&&i+1<argc)livepath=argv[++i];
    else {fprintf(stderr,"usage: mitm [-l listen.sock] [-u upstream.sock] [-v video.h264] [-f fps] [-a start-after-N-phone-frames] [-d inject-seconds, then back to the phone] [-R put the real socket back on exit] [-T toggle injection with the hang-up button: hold 0.7 s or press twice] [-L socket: take live frames from a program connecting there (preferred over the clip)] [-x inject even if the clip was not prepared for this phone's SPS/PPS] [-t seconds]\n");return 2;}
  }
  signal(SIGPIPE,SIG_IGN); signal(SIGTERM,onsig); signal(SIGINT,onsig); t0=now();
  if(vid){int n=load_h264(vid); if(n<=0){LOG("cannot load %s",vid);return 1;} LOG("loaded %d frames from %s (first is %s)",n,vid,frames[0].key?"a key frame":"NOT a key frame");
    char a[210],b[210]; ps_hex(&clip_sps,a); ps_hex(&clip_pps,b); LOG("clip was prepared for SPS %s PPS %s",a,b);}
  int ls=socket(AF_UNIX,SOCK_STREAM,0); struct sockaddr_un a; memset(&a,0,sizeof a); a.sun_family=AF_UNIX; strncpy(a.sun_path,lpath,sizeof a.sun_path-1);
  unlink(lpath); if(bind(ls,(struct sockaddr*)&a,sizeof a)||listen(ls,4)){perror("bind/listen");return 1;} chmod(lpath,0777);
  int live_ls=-1, live_fd=-1;
  if(livepath){ live_ls=socket(AF_UNIX,SOCK_STREAM,0); struct sockaddr_un la; memset(&la,0,sizeof la); la.sun_family=AF_UNIX; strncpy(la.sun_path,livepath,sizeof la.sun_path-1);
    unlink(livepath); if(bind(live_ls,(struct sockaddr*)&la,sizeof la)||listen(live_ls,2)){ LOG("cannot listen for a live source on %s",livepath); close(live_ls); live_ls=-1; } else LOG("waiting for a live source on %s",livepath); }
  LOG("listening on %s, upstream %s, %d s",lpath,upath,secs); double end=now()+secs;
  unsigned long passed=0,dropped=0,sent=0,up2hub=0;
  while(now()<end&&!stopflag){
    struct pollfd pl={ls,POLLIN,0}; if(poll(&pl,1,500)<=0)continue;
    int h=accept(ls,0,0); if(h<0)continue; int u=uconnect(upath); if(u<0){LOG("upstream connect failed");close(h);continue;}
    LOG("hub connected; upstream connected");
    uint8_t vh[20]; int have_vh=0; unsigned long phonevid=0; int injecting=0, fi=0, donecycle=0, waitkey=0, askedkey=0, manual=0, src_live=0, live_wait_key=0, fail=0; unsigned long livesent=0; double nextf=0, injstart=0; phone_sps.n=phone_pps.n=0;
    while(now()<end&&!stopflag){
      int tmo=toggle_on?80:250; if(injecting&&!src_live){double d=nextf-now(); tmo=d<=0?0:(int)(d*1000);} 
      struct pollfd p[4]={{h,POLLIN,0},{u,POLLIN,0},{live_ls,POLLIN,0},{live_fd,POLLIN,0}}; int pr=poll(p,4,tmo); if(pr<0)break;
      if(p[1].revents&POLLIN){ uint8_t b[65536]; ssize_t r=read(u,b,sizeof b); if(r<=0){LOG("upstream closed");break;} if(writen(h,b,r)){LOG("hub write failed");break;} up2hub+=r; sniff_up(b,r); }
      else if(p[1].revents&(POLLHUP|POLLERR)){LOG("upstream hung up");break;}
      if(p[0].revents&POLLIN){ uint32_t hd[4]; if(readn(h,hd,16)){LOG("hub closed");break;}
        if((hd[0]!=0x55aa55aa&&hd[0]!=0x55bb55bb)||hd[3]!=~hd[2]){LOG("bad header from hub %08x %08x %08x - stopping",hd[0],hd[1],hd[2]);break;}
        uint32_t len=hd[1],type=hd[2]; uint8_t*data=0; if(len){if(len>(64u<<20)){LOG("absurd len");break;} data=malloc(len); if(readn(h,data,len)){free(data);LOG("short payload");break;}}
        int drop=0;
        if(type!=6&&type!=7){ static unsigned long hl; if(hl++<20000){ static char x[961]; uint32_t n=len<480?len:480; x[0]=0; for(uint32_t k=0;k<n;k++)sprintf(x+2*k,"%02x",data[k]); LOG("hub->HU type 0x%02x len %u: %s%s",type,len,x,len>480?"...":""); } }
        if(type==6&&len>=20){ memcpy(vh,data,20); have_vh=1; phonevid++; scan_phone_ps(data+20,len-20);
          if(vid&&!injecting&&!donecycle&&phonevid>(unsigned long)after){
            if(!force&&(!phone_sps.n||!phone_pps.n)){ if(!askedkey){askedkey=1; uint32_t k[5]={0x55aa55aa,4,8,~8u,12}; writen(h,k,20); LOG("have not seen the phone's SPS/PPS yet; asked the phone for a key frame and waiting");} }
            else if(!force&&(!ps_same(&clip_sps,&phone_sps)||!ps_same(&clip_pps,&phone_pps))){ char a[210],b[210]; ps_hex(&phone_sps,a); ps_hex(&phone_pps,b); donecycle=1;
              LOG("NOT injecting: this phone session uses SPS %s PPS %s, and the clip was prepared for different ones. Re-run clip/h264_retarget.py against a capture of this session.",a,b); }
            else {injecting=1;fi=0;nextf=now();injstart=now();LOG("phone video seen (%lu frames), SPS/PPS match the clip; switching to injected video",phonevid);} }
          if(injecting)drop=1;
          else if(waitkey){ int key=0; for(uint32_t i=20;i+4<len&&i<200;i++) if(data[i]==0&&data[i+1]==0&&data[i+2]==1){int t=data[i+3]&0x1f; if(t==7||t==5){key=1;} break;}
            if(key){waitkey=0;LOG("phone key frame arrived; phone video is back");} else drop=1; } }
        if(type==4){ if(injecting)LOG("phone unplugged; injection stopped"); if(src_live&&live_fd>=0){ uint8_t c='P'; if(write(live_fd,&c,1)<0){} } src_live=0; injecting=0; manual=0; donecycle=0; waitkey=0; askedkey=0; phonevid=0; phone_sps.n=phone_pps.n=0; }
        if(drop)dropped++; else { if(writen(u,hd,16)||(len&&writen(u,data,len))){free(data);LOG("upstream write failed");break;} passed++; }
        free(data);
      } else if(p[0].revents&(POLLHUP|POLLERR)){LOG("hub hung up");break;}
      if(live_ls>=0&&(p[2].revents&POLLIN)){ int nf=accept(live_ls,0,0); if(nf>=0){ if(live_fd>=0)close(live_fd); live_fd=nf; LOG("live source connected"); } }
      else if(live_fd>=0&&(p[3].revents&(POLLIN|POLLHUP|POLLERR))){ uint8_t lh[5]; uint32_t ll=0; int bad=readn(live_fd,lh,5); if(!bad){ memcpy(&ll,lh,4); if(!ll||ll>(4u<<20))bad=1; }
        uint8_t*au=bad?0:malloc(ll); if(!bad&&readn(live_fd,au,ll))bad=1;
        int stop=0;
        if(bad){ close(live_fd); live_fd=-1; LOG("live source went away"); stop=injecting&&src_live; }
        else if(injecting&&src_live&&have_vh){ uint8_t*o=malloc(ll+64); Ps lp; int key; uint32_t on=strip_au(au,ll,o,&lp,&key);
          if(lp.n&&!force&&!ps_same(&lp,&phone_pps)){ char a[210],b[210]; ps_hex(&lp,a); ps_hex(&phone_pps,b); LOG("live source PPS %s differs from the phone's %s: not showing it",a,b); stop=1; }
          else if(on&&(!live_wait_key||key)){ live_wait_key=0; uint32_t hd[4]={0x55aa55aa,20+on,6,~6u}; uint8_t v[20]; memcpy(v,vh,20); memcpy(v+12,&on,4);
            if(writen(u,hd,16)||writen(u,v,20)||writen(u,o,on)){ LOG("inject write failed"); fail=1; }
            sent++; livesent++; if(livesent<=2||livesent%300==0)LOG("-> live frame #%lu (%u bytes%s)",livesent,on,key?", key":""); }
          free(o); }
        free(au); if(fail)break;
        if(stop){ if(live_fd>=0){ uint8_t c='P'; if(write(live_fd,&c,1)<0){} } injecting=0; manual=0; src_live=0; donecycle=1; waitkey=1; uint32_t k[5]={0x55aa55aa,4,8,~8u,12}; writen(h,k,20); LOG("back to the phone's video (asked it for a key frame)"); } }
      if(toggle_on){ follow_ttylog();
        if(toggle_req){ toggle_req=0;
          if(injecting){ if(src_live&&live_fd>=0){ uint8_t c='P'; if(write(live_fd,&c,1)<0){} } src_live=0;
            injecting=0; manual=0; donecycle=1; waitkey=1; uint32_t k[5]={0x55aa55aa,4,8,~8u,12}; writen(h,k,20); LOG("toggle: back to the phone's video (asked it for a key frame)"); }
          else if(!have_vh)LOG("toggle ignored: no phone video seen yet");
          else if(live_fd>=0){ int fnb=0,pocb=0;
            if(sps_layout(&phone_sps,&fnb,&pocb)||!pocb)LOG("toggle ignored: this phone session's SPS cannot be matched by the live source");
            else { uint8_t c[3]={'R',(uint8_t)fnb,(uint8_t)pocb}; if(write(live_fd,c,3)==3){ injecting=1; manual=1; src_live=1; live_wait_key=1; waitkey=0; livesent=0; injstart=now(); LOG("toggle: showing the live source (frame_num %d bits, picture order count %d bits)",fnb,pocb); } } }
          else if(!vid)LOG("toggle ignored: no live source connected and no clip loaded");
          else if(!force&&(!ps_same(&clip_sps,&phone_sps)||!ps_same(&clip_pps,&phone_pps)))LOG("toggle ignored: the clip does not match this phone session's SPS/PPS");
          else { injecting=1; manual=1; waitkey=0; fi=0; nextf=now(); injstart=now(); LOG("toggle: showing injected video until toggled back"); } } }
      if(injecting&&!manual&&dur>0&&now()-injstart>=dur){ injecting=0; donecycle=1; waitkey=1; uint32_t k[5]={0x55aa55aa,4,8,~8u,12};
        writen(h,k,20); LOG("injection window over after %lu frames; asked the phone for a key frame and resumed pass-through",sent); }
      if(injecting&&!src_live&&have_vh&&now()>=nextf){ Frame*f=&frames[fi]; uint32_t hd[4]={0x55aa55aa,20+f->n,6,~6u}; uint8_t v[20]; memcpy(v,vh,20); memcpy(v+12,&f->n,4);
        if(writen(u,hd,16)||writen(u,v,20)||writen(u,f->p,f->n)){LOG("inject write failed");break;}
        sent++; if(sent<=3||sent%150==0)LOG("-> injected frame #%lu (%u bytes%s)",sent,f->n,f->key?", key":"");
        fi=(fi+1)%nframes; nextf+=1.0/fps; if(nextf<now()-0.5)nextf=now(); }
    }
    if(src_live&&live_fd>=0){ uint8_t c='P'; if(write(live_fd,&c,1)<0){} }
    close(h); close(u); LOG("link closed: passed=%lu dropped=%lu injected=%lu, upstream->hub bytes=%lu",passed,dropped,sent,up2hub);
  }
  close(ls); unlink(lpath); if(restore){int r=rename(upath,lpath); LOG("restored %s -> %s : %s",upath,lpath,r?"FAILED":"ok");} LOG("done"); return 0;
}
