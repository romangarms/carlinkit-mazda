// Stand-in "head unit" for the Carlinkit hub. Listens on the local socket that
// fakeiOSDevice normally owns, speaks the 55AA55AA protocol, logs every message and
// saves video payloads as raw H.264.  Runs entirely in RAM; touches no files on flash.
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
#include <sys/mman.h>

static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static double t0;
#define LOG(...) do{printf("[%8.3f] ",now()-t0);printf(__VA_ARGS__);printf("\n");fflush(stdout);}while(0)

static int readn(int fd, void *buf, size_t n){size_t g=0;while(g<n){ssize_t r=read(fd,(char*)buf+g,n-g);if(r==0)return -1;if(r<0){if(errno==EINTR)continue;return -1;}g+=r;}return 0;}
static int writen(int fd, const void *buf, size_t n){size_t g=0;while(g<n){ssize_t r=write(fd,(const char*)buf+g,n-g);if(r<0){if(errno==EINTR)continue;return -1;}g+=r;}return 0;}
static int send_msg(int fd, uint32_t type, const void *data, uint32_t len){
  uint32_t h[4]={0x55aa55aa,len,type,~type};
  if(writen(fd,h,16))return -1; if(len&&writen(fd,data,len))return -1; return 0;}
static void hexdump(const uint8_t *p, uint32_t n, uint32_t max){char s[3*64+1];uint32_t m=n<max?n:max;if(m>64)m=64;for(uint32_t i=0;i<m;i++)sprintf(s+3*i,"%02x ",p[i]);s[3*m]=0;LOG("    data[%u]: %s%s",n,s,n>m?"...":"");}


static void pump_cmds(int c){
  FILE*f=fopen("/tmp/hu.cmd","r"); if(!f)return; char line[1024];
  while(fgets(line,sizeof line,f)){unsigned type; char hex[900]=""; uint8_t buf[450]; int n=0;
    if(sscanf(line,"%i %899s",&type,hex)<1)continue;
    for(char*p=hex;p[0]&&p[1];p+=2){unsigned v; sscanf(p,"%2x",&v); buf[n++]=v;}
    int r=send_msg(c,type,buf,n); LOG("-> injected type=%u len=%d : %s",type,n,r?"FAIL":"ok");}
  fclose(f); unlink("/tmp/hu.cmd");}
int main(int argc,char**argv){
  const char *path="/var/run/phonemirror", *out="/tmp/hu_video.h264";
  int w=1280,h=480,fps=30,mode=2,do_open=1,secs=60,fmt=5,pktmax=49152,boxver=2,autofocus=0;
  for(int i=1;i<argc;i++){
    if(!strcmp(argv[i],"-p"))path=argv[++i]; else if(!strcmp(argv[i],"-o"))out=argv[++i];
    else if(!strcmp(argv[i],"-w"))w=atoi(argv[++i]); else if(!strcmp(argv[i],"-h"))h=atoi(argv[++i]);
    else if(!strcmp(argv[i],"-f"))fps=atoi(argv[++i]); else if(!strcmp(argv[i],"-m"))mode=atoi(argv[++i]);
    else if(!strcmp(argv[i],"-t"))secs=atoi(argv[++i]); else if(!strcmp(argv[i],"-n"))do_open=0; else if(!strcmp(argv[i],"-F"))autofocus++;
    else {fprintf(stderr,"usage: hu [-p sock] [-o out.h264] [-w W] [-h H] [-f FPS] [-m phoneWorkMode] [-t seconds] [-n (listen only, send nothing)]\n");return 2;}
  }
  signal(SIGPIPE,SIG_IGN); t0=now();
  int ls=socket(AF_UNIX,SOCK_STREAM,0); struct sockaddr_un a; memset(&a,0,sizeof a); a.sun_family=AF_UNIX; strncpy(a.sun_path,path,sizeof a.sun_path-1);
  unlink(path);
  if(bind(ls,(struct sockaddr*)&a,sizeof a)||listen(ls,4)){perror("bind/listen");return 1;}
  chmod(path,0777);
  LOG("listening on %s for %d s (open=%d %dx%d@%d mode=%d)",path,secs,do_open,w,h,fps,mode);
  FILE *vf=fopen(out,"wb"); unsigned long vframes=0,vbytes=0,msgs=0; double end=now()+secs;
  while(now()<end){
    struct pollfd pl={ls,POLLIN,0}; if(poll(&pl,1,500)<=0)continue;
    int c=accept(ls,0,0); if(c<0)continue;
    struct ucred cr; socklen_t cl=sizeof cr; if(!getsockopt(c,SOL_SOCKET,SO_PEERCRED,&cr,&cl))LOG("client connected: pid=%d",cr.pid); else LOG("client connected");
    if(do_open){uint32_t o[7]={w,h,fps,fmt,pktmax,boxver,mode}; int r=send_msg(c,1,o,sizeof o); LOG("-> Open %dx%d@%d fmt=%d pktmax=%d boxver=%d mode=%d : %s",w,h,fps,fmt,pktmax,boxver,mode,r?"FAIL":"ok");}
    double lasthb=now(), lastfocus=0; int released=0;
    while(now()<end){
      if(do_open&&now()-lasthb>=2.0){send_msg(c,0xaa,0,0);lasthb=now();}
      pump_cmds(c);
      struct pollfd p={c,POLLIN,0}; int pr=poll(&p,1,250); if(pr==0)continue; if(pr<0||(p.revents&(POLLERR|POLLNVAL)))break;
      uint32_t hd[4]; char cbuf[CMSG_SPACE(sizeof(int)*4)]; struct iovec iov={hd,16}; struct msghdr m; memset(&m,0,sizeof m); m.msg_iov=&iov;m.msg_iovlen=1;m.msg_control=cbuf;m.msg_controllen=sizeof cbuf;
      ssize_t r=recvmsg(c,&m,0); if(r<=0){LOG("client closed (r=%d errno=%d)",(int)r,errno);break;}
      if(r<16&&readn(c,(char*)hd+r,16-r)){LOG("short header");break;}
      int pfd=-1; for(struct cmsghdr*cm=CMSG_FIRSTHDR(&m);cm;cm=CMSG_NXTHDR(&m,cm)) if(cm->cmsg_level==SOL_SOCKET&&cm->cmsg_type==SCM_RIGHTS)memcpy(&pfd,CMSG_DATA(cm),sizeof(int));
      if((hd[0]!=0x55aa55aa&&hd[0]!=0x55bb55bb)||hd[3]!=~hd[2]){LOG("BAD header %08x %08x %08x %08x (fd=%d) - stopping",hd[0],hd[1],hd[2],hd[3],pfd);break;}
      uint32_t len=hd[1],type=hd[2]; uint8_t *data=0,*map=0; size_t maplen=0; uint32_t off=0; msgs++;
      if(pfd>=0){ // payload handed over as shared memory
        struct stat st; if(len&&!fstat(pfd,&st)){maplen=st.st_size; map=mmap(0,maplen,PROT_READ,MAP_SHARED,pfd,0); if(map==MAP_FAILED){map=0;LOG("mmap failed errno=%d size=%ld",errno,(long)maplen);}
          if(readn(c,&off,4)){LOG("no offset word");break;} if(map&&(size_t)off+len<=maplen)data=map+off;}
      } else if(len){ if(len>(64u<<20)){LOG("absurd len %u",len);break;} data=malloc(len); if(readn(c,data,len)){LOG("short payload");break;} }
      if(type==6&&data&&len>=20){uint32_t*v=(uint32_t*)data; fwrite(data+20,1,len-20,vf); fflush(vf); vframes++; vbytes+=len-20;
        if(vframes<=5||vframes%60==0)LOG("<- VideoFrame #%lu %ux%u flags=%u u1=%u u2=%u h264=%u bytes%s",vframes,v[0],v[1],v[2],v[3],v[4],len-20,pfd>=0?" (shm)":"");}
      else if(type==7){static unsigned long ac; if(++ac<=3||ac%500==0)LOG("<- AudioFrame #%lu len=%u",ac,len);
        // stutter check: the gaps between audio data frames (over 32 bytes; shorter ones are stream commands). Every
        // 10 s: frames, mean and longest gap, and how many gaps ran past 60, 120 and 250 ms. A gap over 2 s is a pause.
        static double al=0,at=0,asum=0,amax=0; static unsigned long an=0,g60=0,g120=0,g250=0; double t=now();
        if(len>32){ if(al>0&&t-al<2.0){ double g=t-al; asum+=g; if(g>amax)amax=g; an++; g60+=g>0.06; g120+=g>0.12; g250+=g>0.25; } al=t; }
        if(!at)at=t; if(t-at>=10&&an){ LOG("audio gaps: %lu frames in %.0f s, mean %.1f ms, longest %.0f ms; over 60 ms: %lu, over 120: %lu, over 250: %lu",an,t-at,asum/an*1000,amax*1000,g60,g120,g250);
          at=t; asum=amax=0; an=g60=g120=g250=0; } }
      else if(type==40){static unsigned long pc; if(++pc<=2||pc%100==0)LOG("<- iAP2 plist #%lu len=%u",pc,len);}
      else if(type==0x99&&data&&len>8){uint32_t nl; memcpy(&nl,data,4); if(nl<200&&nl+8<=len){uint32_t cl2; memcpy(&cl2,data+4+nl,4); LOG("<- SendFile \"%.*s\" %u bytes magic=%08x%s",(int)nl,data+4,cl2,hd[0],pfd>=0?" (shm)":""); if(cl2<=16)hexdump(data+8+nl,cl2,16);} }
      else {LOG("<- type=%u(0x%x) len=%u magic=%08x fd=%d off=%u maplen=%lu",type,type,len,hd[0],pfd,off,(unsigned long)maplen); if(data)hexdump(data,len,48);}
      if(type==2){released=0; LOG("   (new phone session)");}
      if(autofocus&&type==16&&len==24&&data){ uint32_t*st=(uint32_t*)data;
        LOG("   screen owner=%u audio owner=%u (1=phone 2=car side)",st[0],st[1]);
        // The dongle starts each session with the car side "borrowing" the screen. Release it exactly once
        // per session with a CarPlay changeModes (11 ints: screen{type,priority,take,borrow}, audio{...}, speech, phone, turns).
        if(st[0]==2&&!released){ uint32_t cm[11]; memset(cm,0,sizeof cm); cm[0]=4;cm[1]=500;cm[4]=4;cm[5]=500;
          int r=send_msg(c,16,cm,sizeof cm); released=1; LOG("-> changeModes: unborrow screen+audio : %s",r?"FAIL":"ok"); }
        else if(st[0]==1&&vframes==0&&autofocus>1&&now()-lastfocus>3.0){uint32_t v=12; send_msg(c,8,&v,4); lastfocus=now(); LOG("-> Command 12 (key frame)");} }
      if(map)munmap(map,maplen); else free(data); if(pfd>=0)close(pfd);
    }
    close(c);
  }
  LOG("done: %lu messages, %lu video frames, %lu bytes -> %s",msgs,vframes,vbytes,out);
  fclose(vf); close(ls); unlink(path); return 0;
}
