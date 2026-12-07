// Talk to a Tactrix OpenPort 2.0 from the dongle with no kernel serial driver, straight through usbfs,
// and time how fast one OBD-II value (manifold pressure -> boost) can be polled.
//   optest [-t seconds of polling, default 15] [-v (dump every packet)]
// Read-only: it sends only standard OBD-II mode 01 requests (the same ones a scan gauge sends).
// OpenPort protocol as in the open-source driver github.com/dschultzca/j2534:
//   text commands "ati", "ata", "ato6 <flags> <baud> 0", "atf6 ...", "att6 <len> <txflags>" + bytes
//   replies "ari ...", "aro", and binary packets  'a' 'r' <channel> <len> <type> <4-byte time> <data>
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <linux/usbdevice_fs.h>
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static double t0; static int verbose;
#define LOG(...) do{printf("[%7.3f] ",now()-t0);printf(__VA_ARGS__);printf("\n");fflush(stdout);}while(0)
static int fd=-1, ep_in=-1, ep_out=-1, data_if=-1;
static void hex(const char*tag,const uint8_t*b,int n){ printf("[%7.3f] %s %d bytes:",now()-t0,tag,n); for(int i=0;i<n&&i<96;i++)printf(" %02x",b[i]); printf("  |"); for(int i=0;i<n&&i<96;i++)putchar(b[i]>=32&&b[i]<127?b[i]:'.'); printf("|\n"); fflush(stdout); }
static int rdfile(const char*p,char*o,int n){ int f=open(p,O_RDONLY); if(f<0)return -1; int r=read(f,o,n-1); close(f); if(r<0)return -1; o[r]=0; while(r>0&&(o[r-1]=='\n'||o[r-1]==' '))o[--r]=0; return r; }
// find the OpenPort (0403:cc4d) in sysfs, open its usbfs node (creating one in /tmp if /dev has none)
static int open_dev(void){ DIR*d=opendir("/sys/bus/usb/devices"); if(!d)return -1; struct dirent*e; char p[300],v[32],pr[32],dv[32];
  while((e=readdir(d))){ snprintf(p,sizeof p,"/sys/bus/usb/devices/%s/idVendor",e->d_name); if(rdfile(p,v,sizeof v)<0)continue;
    snprintf(p,sizeof p,"/sys/bus/usb/devices/%s/idProduct",e->d_name); if(rdfile(p,pr,sizeof pr)<0)continue;
    if(strcasecmp(v,"0403")||strcasecmp(pr,"cc4d"))continue;
    snprintf(p,sizeof p,"/sys/bus/usb/devices/%s/dev",e->d_name); if(rdfile(p,dv,sizeof dv)<0)continue; int ma,mi; if(sscanf(dv,"%d:%d",&ma,&mi)!=2)continue;
    char bn[16],dn[16]; snprintf(p,sizeof p,"/sys/bus/usb/devices/%s/busnum",e->d_name); rdfile(p,bn,sizeof bn); snprintf(p,sizeof p,"/sys/bus/usb/devices/%s/devnum",e->d_name); rdfile(p,dn,sizeof dn);
    snprintf(p,sizeof p,"/dev/bus/usb/%03d/%03d",atoi(bn),atoi(dn)); int f=open(p,O_RDWR);
    if(f<0){ unlink("/tmp/openport.usb"); mknod("/tmp/openport.usb",S_IFCHR|0600,makedev(ma,mi)); f=open("/tmp/openport.usb",O_RDWR); snprintf(p,sizeof p,"/tmp/openport.usb (%d:%d)",ma,mi); }
    LOG("OpenPort found at usb %s, opened %s: %s",e->d_name,p,f<0?strerror(errno):"ok"); closedir(d); return f; }
  closedir(d); return -1; }
// read the descriptors usbfs hands back and pick the bulk endpoints of the CDC data interface
static int find_eps(void){ uint8_t b[512]; lseek(fd,0,SEEK_SET); int n=read(fd,b,sizeof b); if(n<18)return -1; int i=0,cur_if=-1,cls=-1;
  while(i+2<=n&&b[i]>=2){ int l=b[i],t=b[i+1]; if(i+l>n)break;
    if(t==4){cur_if=b[i+2];cls=b[i+5];}
    if(t==5&&cls==0x0a&&(b[i+3]&3)==2){ if(b[i+2]&0x80)ep_in=b[i+2]; else ep_out=b[i+2]; data_if=cur_if; }
    i+=l; }
  LOG("data interface %d, bulk in 0x%02x, bulk out 0x%02x",data_if,ep_in,ep_out); return (ep_in>=0&&ep_out>=0)?0:-1; }
static int bulk(int ep,void*buf,int len,int ms){ struct usbdevfs_bulktransfer b={.ep=ep,.len=len,.timeout=ms,.data=buf}; return ioctl(fd,USBDEVFS_BULK,&b); }
static int send_bytes(const void*b,int n){ uint8_t t[600]; memcpy(t,b,n); if(verbose)hex("->",t,n); int r=bulk(ep_out,t,n,1000); if(r<0)LOG("send failed: %s",strerror(errno)); return r; }
static int send_txt(const char*s){ return send_bytes(s,strlen(s)); }
// ---- receive side: a byte buffer split into text replies and binary channel packets ----
static uint8_t rb[8192]; static int rn;
static int fill(int ms){ if(rn>(int)sizeof rb-1024)rn=0; int r=bulk(ep_in,rb+rn,1024,ms); if(r>0){ if(verbose)hex("<-",rb+rn,r); rn+=r; } return r; }
typedef struct { int kind; /*0 none 1 text 2 packet*/ char txt[200]; int ch,type; uint32_t id; uint8_t d[64]; int dn; } Rx;
static int next(Rx*x){ x->kind=0;
  while(rn>=3){
    if(rb[0]!='a'||rb[1]!='r'){ memmove(rb,rb+1,--rn); continue; }           // resync
    if(rb[2]>='3'&&rb[2]<='6'){ if(rn<5)return 0; int len=rb[3],tot=len+4; if(rn<tot)return 0;
      x->kind=2; x->ch=rb[2]; x->type=rb[4]; x->id=0; x->dn=0;
      if(len>=9){ x->id=(uint32_t)rb[9]<<24|rb[10]<<16|rb[11]<<8|rb[12]; x->dn=len-9; if(x->dn>64)x->dn=64; memcpy(x->d,rb+13,x->dn); }
      memmove(rb,rb+tot,rn-=tot); return 1; }
    uint8_t*nl=memchr(rb,'\n',rn); if(!nl)return 0; int l=nl-rb+1; int c=l<199?l:199; memcpy(x->txt,rb,c); x->txt[c]=0; for(int i=c-1;i>=0&&(x->txt[i]=='\r'||x->txt[i]=='\n');i--)x->txt[i]=0;
    x->kind=1; memmove(rb,rb+l,rn-=l); return 1; }
  return 0; }
// wait for a text reply starting with `want` (binary packets met on the way are ignored)
static int expect(const char*want,char*out,int ms){ double end=now()+ms/1000.0; Rx x;
  for(;;){ while(next(&x)){ if(x.kind==1){ if(verbose)LOG("reply \"%s\"",x.txt); if(!strncmp(x.txt,want,strlen(want))){ if(out)strcpy(out,x.txt); return 0; } if(!strncmp(x.txt,"are",3)){ LOG("adapter error reply: \"%s\"",x.txt); return -2; } } }
    double left=end-now(); if(left<=0)return -1; fill((int)(left*1000)+1); } }
// one OBD-II request to the engine computer (7E0), wait for the positive answer from 7E8
static int obd(const uint8_t*req,int n,uint8_t*ans,int ms){ char h[40]; uint8_t m[80]; int hl=snprintf(h,sizeof h,"att6 %d 64\r\n",n+4); memcpy(m,h,hl); m[hl]=0;m[hl+1]=0;m[hl+2]=7;m[hl+3]=0xE0; memcpy(m+hl+4,req,n);
  if(send_bytes(m,hl+4+n)<0)return -1; double end=now()+ms/1000.0; Rx x;
  for(;;){ while(next(&x)){ if(x.kind==2&&x.type==0x00&&x.id==0x7E8&&x.dn>=1){ if(x.d[0]==(req[0]|0x40)){ memcpy(ans,x.d,x.dn); return x.dn; } if(x.d[0]==0x7f){ LOG("engine computer refused request %02x: code %02x",req[0],x.dn>2?x.d[2]:0); return -3; } } }
    double left=end-now(); if(left<=0)return -1; fill((int)(left*1000)+1); } }
static int selftest(void){ // parser check with made-up bytes: text, a tx-done packet, an answer packet split across reads
  const uint8_t a[]={'a','r','o','\r','\n','a','r','6',9,0x10,0,0,0,1,0,0,7,0xE0,'a','r','6',12,0x00,0,0,0,2,0,0,7}; const uint8_t b[]={0xE8,0x41,0x0B,0x65,'a','r','i',' ','1','.','1','7','\r','\n'};
  memcpy(rb,a,sizeof a); rn=sizeof a; Rx x; int ok=1; ok&=next(&x)&&x.kind==1&&!strcmp(x.txt,"aro"); ok&=next(&x)&&x.kind==2&&x.type==0x10&&x.id==0x7E0&&x.dn==0; ok&=!next(&x);
  memcpy(rb+rn,b,sizeof b); rn+=sizeof b; ok&=next(&x)&&x.kind==2&&x.type==0&&x.id==0x7E8&&x.dn==3&&x.d[2]==0x65; ok&=next(&x)&&x.kind==1&&!strcmp(x.txt,"ari 1.17"); ok&=!next(&x)&&rn==0;
  printf("selftest %s\n",ok?"passed":"FAILED"); return !ok; }
int main(int argc,char**argv){ double secs=15; t0=now(); setvbuf(stdout,0,_IOLBF,0);
  for(int i=1;i<argc;i++){ if(!strcmp(argv[i],"-t")&&i+1<argc)secs=atof(argv[++i]); else if(!strcmp(argv[i],"-v"))verbose=1; else if(!strcmp(argv[i],"-selftest"))return selftest(); }
  fd=open_dev(); if(fd<0){ LOG("no OpenPort (USB 0403:cc4d) found"); return 1; }
  if(find_eps()){ LOG("could not find the bulk endpoints"); return 1; }
  for(int i=0;i<2;i++){ struct usbdevfs_ioctl dc={.ifno=i,.ioctl_code=USBDEVFS_DISCONNECT,.data=0}; ioctl(fd,USBDEVFS_IOCTL,&dc); unsigned ifn=i; if(ioctl(fd,USBDEVFS_CLAIMINTERFACE,&ifn)<0)LOG("claim interface %d: %s",i,strerror(errno)); }
  { struct usbdevfs_ctrltransfer c={.bRequestType=0x21,.bRequest=0x22,.wValue=3,.wIndex=0,.wLength=0,.timeout=500,.data=0}; ioctl(fd,USBDEVFS_CONTROL,&c); }   // serial "DTR on"; harmless if ignored
  char r[200]; uint8_t junk[1024]; while(bulk(ep_in,junk,sizeof junk,50)>0);                                      // drain anything stale
  send_txt("\r\n\r\nati\r\n"); if(expect("ari",r,2000)){ LOG("RESULT: the adapter did not answer the version request"); return 2; }
  LOG("RESULT: adapter answered: \"%s\"",r);
  send_txt("ata\r\n"); LOG("open adapter: %s",expect("aro",0,2000)?"no acknowledgement":"ok");
  send_txt("atr 16\r\n"); if(!expect("arr",r,2000))LOG("RESULT: OBD pin 16 voltage reply: \"%s\" (millivolts; near 0 = not plugged into a car)",r); else LOG("no voltage reply");
  send_txt("ato6 0 500000 0\r\n"); if(expect("aro",0,2000)){ LOG("RESULT: could not open the CAN channel"); goto out; }
  { const char*h="atf6 3 64 4\r\n"; uint8_t m[40]; int hl=strlen(h); memcpy(m,h,hl); const uint8_t f[12]={0xff,0xff,0xff,0xff, 0,0,7,0xE8, 0,0,7,0xE0}; memcpy(m+hl,f,12); send_bytes(m,hl+12);
    LOG("set reply filter: %s",expect("arf",r,2000)?"no acknowledgement":r); }
  { uint8_t a[64]; int n; const uint8_t q0[]={0x01,0x00};
    n=obd(q0,2,a,1500); if(n<0){ LOG("RESULT: no answer from the engine computer (ignition on? plugged into the OBD port?)"); goto close; }
    LOG("RESULT: engine computer answers. Supported-values bitmap: %02x %02x %02x %02x",a[2],a[3],a[4],a[5]);
    const uint8_t qb[]={0x01,0x33}; int baro=101; n=obd(qb,2,a,500); if(n>=3){baro=a[2]; LOG("barometric pressure: %d kPa",baro);} else LOG("barometric pressure not answered; assuming 101 kPa");
    const uint8_t qr[]={0x01,0x0C}; n=obd(qr,2,a,500); if(n>=4)LOG("engine speed: %d rpm",(a[2]*256+a[3])/4);
    const uint8_t qm[]={0x01,0x0B}; int cnt=0,fail=0,mn=999,mx=-1; double s=now(),worst=0,last=s;
    while(now()-s<secs){ double q=now(); n=obd(qm,2,a,300); double d=now()-q; if(n>=3){ cnt++; if(d>worst)worst=d; if(a[2]<mn)mn=a[2]; if(a[2]>mx)mx=a[2];
        if(now()-last>=1.0){ last=now(); LOG("manifold %3d kPa  boost %+5.1f psi   (%d readings so far)",a[2],(a[2]-baro)*0.145038,cnt); } } else if(++fail>20){ LOG("too many unanswered requests; stopping"); break; } }
    double el=now()-s; if(cnt)LOG("RESULT: %d manifold-pressure readings in %.1f s = %.1f per second (slowest %.0f ms, %d unanswered). Range %d..%d kPa.",cnt,el,cnt/el,worst*1000,fail,mn,mx);
    const uint8_t q3[]={0x01,0x0B,0x0C,0x33}; n=obd(q3,4,a,500); if(n>0){ char hx[200]=""; for(int i=0;i<n&&i<40;i++)sprintf(hx+3*i,"%02x ",a[i]); LOG("three values in one request: %s",hx); } else LOG("three values in one request: not answered"); }
close: send_txt("atc6\r\n"); expect("aro",0,1000);
out:   send_txt("atz\r\n"); expect("aro",0,1000); for(unsigned i=0;i<2;i++)ioctl(fd,USBDEVFS_RELEASEINTERFACE,&i); close(fd); return 0; }
