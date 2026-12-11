// Tactrix OpenPort 2.0 from user space, through usbfs (the dongle's kernel has no USB serial driver).
// Shared by optest.c and gauge.c. Everything is static: include it in exactly one .c file per program.
// OpenPort protocol as in the open-source driver github.com/dschultzca/j2534:
//   text commands "ati", "ata", "ato6 <flags> <baud> 0", "atf6 ...", "att6 <len> <txflags>" + bytes
//   replies "ari ...", "aro", and binary packets  'a' 'r' <channel> <len> <type> <4-byte time> <data>
// Seen on a 2019+ Mazda 3: the OBD port is silent until asked (gateway); 7E8 = engine, 7E9 = transmission;
// ISO 15765 answers arrive as packet type 0x40, the echo of our own request as type 0x10.
#ifndef OPENPORT_H
#define OPENPORT_H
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
// one request to a module (tx = its request address, rx = its answer address), wait for the positive answer.
// Returns the answer length, -1 timeout, -3 refused by the module (ans[0] = its reason code), -9 USB link failed.
static int obd_to(uint32_t tx,uint32_t rx,const uint8_t*req,int n,uint8_t*ans,int ms){ char h[40]; uint8_t m[80]; int hl=snprintf(h,sizeof h,"att6 %d 64\r\n",n+4); memcpy(m,h,hl); m[hl]=tx>>24;m[hl+1]=tx>>16;m[hl+2]=tx>>8;m[hl+3]=tx; memcpy(m+hl+4,req,n);
  if(send_bytes(m,hl+4+n)<0)return -9; double end=now()+ms/1000.0; Rx x;
  for(;;){ while(next(&x)){ if(x.kind==2&&(x.type==0x00||x.type==0x40)&&x.id==rx&&x.dn>=1){   /* 0x40 = "message complete": what this adapter really sends for ISO 15765 answers */
        if(x.d[0]==(req[0]|0x40)&&(n<2||x.dn<2||x.d[1]==req[1])){ memcpy(ans,x.d,x.dn); return x.dn; }
        if(x.d[0]==0x7f&&x.dn>=3&&x.d[1]==req[0]){ if(x.d[2]==0x78)continue; ans[0]=x.d[2]; return -3; } } }     /* 7F .. 78 = "wait, answer coming" */
    double left=end-now(); if(left<=0)return -1; fill((int)(left*1000)+1); } }
// engine computer: request 7E0, answer 7E8
static int obd(const uint8_t*req,int n,uint8_t*ans,int ms){ return obd_to(0x7E0,0x7E8,req,n,ans,ms); }
// The ISO 15765 channel and its filters for the engine computer (7E0 / 7E8) and the transmission (7E1 / 7E9).
// op_connect opens it; the module scan opens it again after its raw CAN channel (other modules' filters are then gone).
static int op_iso_open(void){ char r[200];
  send_txt("ato6 0 500000 0\r\n"); if(expect("aro",0,2000))return -4;
  { const char*h="atf6 3 64 4\r\n"; uint8_t m[40]; int hl=strlen(h); memcpy(m,h,hl); const uint8_t f[12]={0xff,0xff,0xff,0xff, 0,0,7,0xE8, 0,0,7,0xE0}; memcpy(m+hl,f,12); send_bytes(m,hl+12); expect("arf",r,2000); }
  { const char*h="atf6 3 64 4\r\n"; uint8_t m[40]; int hl=strlen(h); memcpy(m,h,hl); const uint8_t f[12]={0xff,0xff,0xff,0xff, 0,0,7,0xE9, 0,0,7,0xE1}; memcpy(m+hl,f,12); send_bytes(m,hl+12); expect("arf",r,2000); }   // second module (transmission): 7E1 / 7E9
  return 0; }
// Raw CAN (J2534 protocol 5) on the same pins, in place of the ISO 15765 channel, for the module scan: every 11-bit
// frame 700-7FF passes (a pass filter, mask and pattern 700). Frames arrive as packets on channel '5'. Close it with
// op_can_close, then op_iso_open. Commands as in github.com/dschultzca/j2534: "ato<protocol> <flags> <baud> 0",
// "atf<ch> <type> <txflags> <size>" + mask + pattern, "att<ch> <size> <txflags>" + 4-byte id + data.
static int op_can_open(void){ char r[200]; uint8_t m[40];
  send_txt("atc6\r\n"); expect("aro",0,300);
  send_txt("ato5 0 500000 0\r\n"); if(expect("aro",0,2000))return -1;
  const char*h="atf5 1 0 4\r\n"; int hl=strlen(h); memcpy(m,h,hl); const uint8_t f[8]={0,0,7,0, 0,0,7,0}; memcpy(m+hl,f,8);
  if(send_bytes(m,hl+8)<0)return -9; if(expect("arf",r,2000))return -2; return 0; }
static int op_can_send(uint32_t id,const uint8_t d[8]){ const char*h="att5 12 0\r\n"; uint8_t m[40]; int hl=strlen(h); memcpy(m,h,hl);
  m[hl]=id>>24; m[hl+1]=id>>16; m[hl+2]=id>>8; m[hl+3]=id; memcpy(m+hl+4,d,8); return send_bytes(m,hl+12); }
static void op_can_close(void){ send_txt("atc5\r\n"); expect("aro",0,300); }
// Open the adapter and an ISO 15765 (OBD-II over CAN, 500 kbit/s) channel to the engine computer.
// Returns 0 when ready for obd(); version (>=200 bytes) receives the adapter's version reply.
static int op_connect(char*version){ char r[200]; uint8_t junk[1024]; rn=0; ep_in=ep_out=data_if=-1;
  fd=open_dev(); if(fd<0)return -1;
  if(find_eps()){ close(fd); fd=-1; return -2; }
  for(int i=0;i<2;i++){ struct usbdevfs_ioctl dc={.ifno=i,.ioctl_code=USBDEVFS_DISCONNECT,.data=0}; ioctl(fd,USBDEVFS_IOCTL,&dc); unsigned ifn=i; ioctl(fd,USBDEVFS_CLAIMINTERFACE,&ifn); }
  { struct usbdevfs_ctrltransfer c={.bRequestType=0x21,.bRequest=0x22,.wValue=3,.wIndex=0,.wLength=0,.timeout=500,.data=0}; ioctl(fd,USBDEVFS_CONTROL,&c); }
  while(bulk(ep_in,junk,sizeof junk,50)>0);
  send_txt("\r\n\r\nati\r\n"); if(expect("ari",r,2000)){ close(fd); fd=-1; return -3; } if(version)strcpy(version,r);
  send_txt("ata\r\n"); expect("aro",0,2000);
  send_txt("atc6\r\n"); expect("aro",0,300);                                   // in case a previous run left the channel open
  if(op_iso_open()){ close(fd); fd=-1; return -4; }
  return 0; }
// One more ISO 15765 flow-control filter, for a module other than the two op_connect sets up: answers on rx reach
// us, our flow-control frames go out on tx. Returns the adapter's filter id (>=0), -1 no reply, -2 refused (for
// example out of filters), -4 acknowledged without an id. Filters last until the channel is reopened.
static int op_filter_add(uint32_t tx,uint32_t rx){ char r[200]; const char*h="atf6 3 64 4\r\n"; uint8_t m[40]; int hl=strlen(h); memcpy(m,h,hl);
  const uint8_t f[12]={0xff,0xff,0xff,0xff, rx>>24,rx>>16,rx>>8,rx, tx>>24,tx>>16,tx>>8,tx}; memcpy(m+hl,f,12); if(send_bytes(m,hl+12)<0)return -1;
  int e=expect("arf",r,1000); if(e)return e;
  char*p=r; while(*p&&*p!=' ')p++; char*q; long id=strtol(p,&q,10); return q==p?-4:(int)id; }
static void op_close(void){ if(fd<0)return; send_txt("atc6\r\n"); expect("aro",0,300); send_txt("atz\r\n"); expect("aro",0,300); for(unsigned i=0;i<2;i++)ioctl(fd,USBDEVFS_RELEASEINTERFACE,&i); close(fd); fd=-1; }
#endif
