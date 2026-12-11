// Talk to a Radenso DS1 radar detector over Bluetooth Low Energy from the dongle, with no BlueZ user space (the
// dongle's BlueZ is 3.36 and has no LE tools): scan with raw HCI commands, connect an L2CAP ATT socket, find the
// DS1's characteristics, subscribe to alerts, and print every alert line and the "etc" line (GPS camera data,
// speed, voltage) as they come. Protocol notes: docs/radar.md.
//   ds1test [-a XX:XX:XX:XX:XX:XX [-r]] [-s scan seconds, 20] [-t run seconds, 0 = until Ctrl-C]
//           [-e seconds between etc reads, 2] [-k key file] [-R] [-S state file] [-c "BTreqSETC:n=v"] [-v] [-selftest]
//   -a  skip the scan and connect to this address (-r: it is a random address)
//   -c  write one command to the DS1 and print its answer. Without -c nothing is written to the DS1 except the
//       switch that turns its alert notifications on.
//   -k  key file. If it holds a key, encrypt with it (LE Start Encryption) instead of pairing, so the DS1 need not
//       be in pairing mode. If not, pair (DS1 in pairing mode) and write the key the DS1 hands over into it.
//       With a key and no -a, the address in the key file is used and there is no scan.
//   -R  keep going: after a failed connect or a lost link, wait 5 s and connect again (for logging on drives)
//   -S  keep the state for gauge's RADAR screen in this file, rewritten on every change:
//         <state> <alerts so far> <newest alert>          state off / looking / connected
//         a <band> <freq> <strength> <loud>               one line per alert now (loud 0: muted)
//         e <volts> <camera> <distance> <limit> <heading> <speed> <altitude> <gps> <flag>   the etc line, '-' = none
//         m <mute> <volume>                               mute 0 none, 1 muted by BTreqMUTE, 2 volume turned down
//         s <hex>                                         the settings bytes (81 on firmware 1.21; layout in docs/radar.md)
//   -V  volume to put back if the DS1 reads volume 0 at a connect (a mute by volume cut short by a power loss), 3
//   -v  print every ATT packet in hex
// SIGUSR1 mutes the alerts showing now (the steering wheel's hang-up button, through gauge): BTreqMUTE first; if the
// alerts are still loud a second later (or the DS1 answers NAK), the volume goes to 0 until 5 s after the last alert.
// SIGUSR2: do what <state file>.cmd says, one per line, then delete it: "set <n> <v>" writes setting n
// (BTreqSETC:n=v) and reads the settings back; "lock" asks the DS1 to remember the alerts now as false (BTreqMMEM,
// "mute memory"; its form is a guess, the answer is logged).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <time.h>
#include <sys/socket.h>

#define AF_BT 31
#define BTPROTO_L2CAP 0
#define BTPROTO_HCI 1
#define SOL_HCI 0
#define HCI_FILTER 2
#define ATT_CID 4
#define BDADDR_LE_PUBLIC 1
#define BDADDR_LE_RANDOM 2
#define SOL_BLUETOOTH 274
#define BT_SECURITY 4
struct bt_security { uint8_t level, key_size; };   // level 2 = encrypted, "Just Works" pairing done by the kernel

struct sockaddr_hci { sa_family_t family; unsigned short dev, channel; };
struct sockaddr_l2 { sa_family_t family; unsigned short psm; uint8_t bdaddr[6]; unsigned short cid; uint8_t bdaddr_type; };
struct hci_filter { uint32_t type_mask, event_mask[2]; uint16_t opcode; };

static int verbose; static volatile int stop; static double t0;
static double now(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec+t.tv_nsec/1e9; }
#define LOG(...) do{ printf("%7.1f ",now()-t0); printf(__VA_ARGS__); printf("\n"); }while(0)
static void onsig(int s){ (void)s; stop=1; }
static volatile sig_atomic_t mute_req, cmd_req; static void onusr1(int s){ (void)s; mute_req=1; } static void onusr2(int s){ (void)s; cmd_req=1; }
static void hex(const char*tag,const uint8_t*p,int n){ printf("%7.1f %s",now()-t0,tag); for(int i=0;i<n;i++)printf(" %02x",p[i]); printf("\n"); }
static void addr_str(const uint8_t*a,char*o){ sprintf(o,"%02X:%02X:%02X:%02X:%02X:%02X",a[5],a[4],a[3],a[2],a[1],a[0]); } // bdaddr is little-endian
static int addr_parse(const char*s,uint8_t*a){ unsigned b[6]; if(sscanf(s,"%x:%x:%x:%x:%x:%x",&b[0],&b[1],&b[2],&b[3],&b[4],&b[5])!=6)return -1; for(int i=0;i<6;i++)a[5-i]=b[i]; return 0; }

// ---- The DS1's text formats (from Radenso Nexus 1.57, com.nolimits.ds1library.DS1Service) ----

// Alerts: one entry per alert, joined by '&'. Entry: detected(0/1),id,band,rssi,raw,freq,dir(F/S/R),unmuted(1)
typedef struct { int detected,id,rssi,raw,unmuted; char band[16],freq[16],dir; } Alert;
static int split(char*s,const char*seps,char**f,int max){ int n=0; char*p=s; f[n++]=p; while(*p&&n<max){ if(strchr(seps,*p)){ *p=0; f[n++]=p+1; } p++; } return n; }
static int parse_alert(const char*in,Alert*a){ char b[128],*f[8]; memset(a,0,sizeof*a); snprintf(b,sizeof b,"%s",in); int n=split(b,",",f,8);
  a->detected=strcmp(f[0],"0")!=0; if(!a->detected)return 0; if(n<8)return -1;
  a->id=atoi(f[1]); snprintf(a->band,sizeof a->band,"%s",f[2]); a->rssi=atoi(f[3]); a->raw=atoi(f[4]); snprintf(a->freq,sizeof a->freq,"%s",f[5]);
  a->dir=f[6][0]?f[6][0]:'F'; a->unmuted=!strcmp(f[7],"1"); return 0; }
static const char*statef; static int st_alerts; static char st_last[48]; static const char*st_now="off";
#define NCUR 8
static Alert cur[NCUR]; static int ncur;                         // the alerts in the last alert line
static char e_line[200]="- - - - - - - - -";                     // the etc line for the state file
static uint8_t setv[128]; static int setn;                       // the settings bytes as last read
static int muted_by, volume=-1;                                  // 0 not muted by us, 1 BTreqMUTE, 2 volume turned down; the DS1's volume (settings byte 65)
static void state(const char*st){ st_now=st; if(!statef)return; char tmp[300]; snprintf(tmp,sizeof tmp,"%s.new",statef); FILE*f=fopen(tmp,"w"); if(!f)return;
  fprintf(f,"%s %d %s\n",st,st_alerts,st_last);
  if(!strcmp(st,"connected")){ for(int i=0;i<ncur;i++)fprintf(f,"a %s %s %d %d\n",cur[i].band,cur[i].freq,cur[i].rssi,cur[i].unmuted); fprintf(f,"e %s\nm %d %d\n",e_line,muted_by,volume);
    if(setn){ fprintf(f,"s "); for(int i=0;i<setn;i++)fprintf(f,"%02x",setv[i]); fprintf(f,"\n"); } }
  fclose(f); rename(tmp,statef); }
// The id is 00 for every alert on firmware 1.21 (logs/car77), so an alert is told apart by band and frequency: one
// not in the previous line is a new alert.
static int same_alert(const Alert*a,const Alert*b){ return !strcmp(a->band,b->band)&&!strcmp(a->freq,b->freq); }
static double last_alert_at;
static void show_alerts(const char*s){ char b[600],*e[32]; snprintf(b,sizeof b,"%s",s); int n=split(b,"&",e,32); Alert nw[NCUR]; int nn=0;
  LOG("ALERTS \"%s\"",s);
  for(int i=0;i<n;i++){ Alert a; if(parse_alert(e[i],&a)<0){ LOG("  entry %d not understood: \"%s\"",i,e[i]); continue; } if(!a.detected)continue;
    LOG("  #%d %-5s freq %-8s strength %d (raw %d) dir %c %s",a.id,a.band,a.freq,a.rssi,a.raw,a.dir,a.unmuted?"":"muted");
    for(char*c=a.band;*c;c++)if(*c>='a'&&*c<='z')*c-=32;
    int seen=0; for(int k=0;k<ncur;k++)seen|=same_alert(&cur[k],&a);
    if(!seen){ st_alerts++; snprintf(st_last,sizeof st_last,"%s %s STRENGTH %d",a.band,a.freq,a.rssi); }
    if(nn<NCUR)nw[nn++]=a; }
  memcpy(cur,nw,sizeof nw); ncur=nn; if(nn)last_alert_at=now();
  if(!nn)LOG("  (no alert)");
  state(st_now); }

// Etc: volt*10,POI(0/USERMARK/SPEEDCAM/REDLIGHT/other),poi distance,poi speed limit,heading(N..NW),speed,altitude,
//      GPS(C = connected),flag(OVERSPEED/LOWBATT),scan count; split on '&' or ','
// Firmware 1.21 groups them with '&': volts & POI[,distance,limit] & heading,speed,altitude,GPS & flag & count, and
// with no camera the POI group is just "0": "00.0&0&NE,27,-6,C&0&17" (logs/car77). Speed looks like mph, altitude
// like feet (whole metres times 3.28: steps of 3).
static void show_etc(const char*s){ char b[300],*g[8],*f[12]; snprintf(b,sizeof b,"%s",s); int ng=split(b,"&",g,8), n=0;
  const char*no="-"; const char*volts=no,*poi=no,*dist=no,*lim=no,*hd=no,*spd=no,*alt=no,*gps=no,*flag=no,*cnt=no;
  if(ng==5){ char*p[4]; int np=split(g[1],",",p,4), nq=split(g[2],",",f,4); volts=g[0]; poi=p[0]; if(np>1)dist=p[1]; if(np>2)lim=p[2];
    if(nq==4){ hd=f[0]; spd=f[1]; alt=f[2]; gps=f[3]; } flag=g[3]; cnt=g[4]; n=10; }
  else { snprintf(b,sizeof b,"%s",s); n=split(b,"&,",f,12);
    if(n==10){ volts=f[0]; poi=f[1]; dist=f[2]; lim=f[3]; hd=f[4]; spd=f[5]; alt=f[6]; gps=f[7]; flag=f[8]; cnt=f[9]; } }
  if(n!=10){ LOG("ETC \"%s\" (not understood)",s); return; }
  double v=strchr(volts,'.')?atof(volts):atoi(volts)/10.0; int cam=strcmp(poi,"0")&&strcmp(poi,no);
  LOG("ETC \"%s\"  %.1f V, camera %s%s%s%s%s, heading %s, speed %s, altitude %s, GPS %s, flag %s, count %s",s,v,cam?poi:"none",cam?" at ":"",cam?dist:"",cam?" limit ":"",cam?lim:"",
      hd,spd,alt,strcmp(gps,"C")?"not locked":"locked",flag,cnt);
  #define W1(x) (*(x)&&!strchr(x,' ')?(x):"-")
  snprintf(e_line,sizeof e_line,"%.1f %s %s %s %s %s %s %s %s",v,cam?W1(poi):"-",cam?W1(dist):"-",cam?W1(lim):"-",W1(hd),W1(spd),W1(alt),W1(gps),strcmp(flag,"0")?W1(flag):"-");
  #undef W1
  state(st_now); }

static int selftest(void){ Alert a; int ok=1;
  ok&=parse_alert("1,3,Ka,5,812,34.712,F,1",&a)==0&&a.detected&&a.id==3&&!strcmp(a.band,"Ka")&&a.rssi==5&&a.raw==812&&!strcmp(a.freq,"34.712")&&a.dir=='F'&&a.unmuted;
  ok&=parse_alert("1,4,K,2,100,24.150,R,0",&a)==0&&a.dir=='R'&&!a.unmuted;
  ok&=parse_alert("0",&a)==0&&!a.detected;
  ok&=parse_alert("1,4,K",&a)<0;
  show_alerts("1,3,Ka,5,812,34.712,F,1&1,4,K,2,100,24.150,S,0"); show_alerts("0");
  show_etc("138&SPEEDCAM,1200,45,NE,61,320,C,0,17"); show_etc("125,0,0,0,N,0,0,N,LOWBATT,0"); show_etc("garbage");
  show_etc("00.0&0&NE,27,-6,C&0&17"); show_etc("13.8&SPEEDCAM,1200,45&NE,61,320,C&OVERSPEED&3");
  ok&=!strcmp(e_line,"13.8 SPEEDCAM 1200 45 NE 61 320 C OVERSPEED");
  printf("selftest %s\n",ok?"passed":"FAILED"); return !ok; }

// ---- Scan: raw HCI LE commands, LE advertising reports, match a name containing "DS1" ----

static int hci_cmd(int fd,int ogf,int ocf,const uint8_t*p,int n){ uint8_t b[260]; uint16_t op=ogf<<10|ocf;
  b[0]=1; b[1]=op; b[2]=op>>8; b[3]=n; memcpy(b+4,p,n); if(write(fd,b,4+n)!=4+n)return -1;
  double end=now()+2; while(now()<end){ struct pollfd pf={fd,POLLIN,0}; if(poll(&pf,1,200)<=0)continue; int r=read(fd,b,sizeof b);
    if(r>=7&&b[0]==4&&b[1]==0x0E&&(b[4]|b[5]<<8)==op)return b[6];        // command complete: status
    if(r>=7&&b[0]==4&&b[1]==0x0F&&(b[5]|b[6]<<8)==op&&b[3])return b[3]; } // command status: failed
  return -2; }
// Kernel 3.14 pairs over LE (SMP) only with its HCI_LE_ENABLED flag set. Modern bluetoothd sets it through the
// management interface; the dongle's hcid 3.36 never does. The kernel also sets it when it sees Write LE Host
// Supported succeed, so send that over raw HCI. RAM only; gone at the next power-up.
static void le_host(int on){ int fd=socket(AF_BT,SOCK_RAW,BTPROTO_HCI); struct sockaddr_hci sa={AF_BT,0,0};
  if(fd<0||bind(fd,(struct sockaddr*)&sa,sizeof sa)<0){ LOG("raw HCI: %s",strerror(errno)); if(fd>=0)close(fd); return; }
  struct hci_filter f={1u<<4,{0xffffffffu,0xffffffffu},0}; setsockopt(fd,SOL_HCI,HCI_FILTER,&f,sizeof f);
  const uint8_t p[2]={(uint8_t)on,0}; int r=hci_cmd(fd,3,0x6D,p,2); if(r)LOG("Write LE Host Supported failed (status %d)",r); close(fd); }
typedef struct { uint8_t a[6],type; char name[32]; int rssi; } Seen;
static int scan(double secs,uint8_t*addr,uint8_t*type){
  int fd=socket(AF_BT,SOCK_RAW,BTPROTO_HCI); if(fd<0){ LOG("HCI socket: %s (is Bluetooth in this kernel?)",strerror(errno)); return -1; }
  struct sockaddr_hci sa={AF_BT,0,0}; if(bind(fd,(struct sockaddr*)&sa,sizeof sa)<0){ LOG("bind hci0: %s",strerror(errno)); close(fd); return -1; }
  struct hci_filter f={1u<<4,{0xffffffffu,0xffffffffu},0}; setsockopt(fd,SOL_HCI,HCI_FILTER,&f,sizeof f);
  const uint8_t off[2]={0,0}, on[2]={1,0}, prm[7]={1, 0x60,0, 0x30,0, 0, 0}; // active scan, interval 60 ms, window 30 ms, public own address, accept all
  hci_cmd(fd,8,0x0C,off,2);
  int r=hci_cmd(fd,8,0x0B,prm,7); if(r){ LOG("LE Set Scan Parameters failed (status %d)",r); close(fd); return -1; }
  r=hci_cmd(fd,8,0x0C,on,2); if(r){ LOG("LE Set Scan Enable failed (status %d)",r); close(fd); return -1; }
  LOG("scanning for a DS1 for up to %.0f s",secs);
  Seen seen[40]; int ns=0, found=-1; double end=now()+secs;
  while(now()<end&&found<0&&!stop){ uint8_t b[260]; struct pollfd pf={fd,POLLIN,0}; if(poll(&pf,1,200)<=0)continue; int n=read(fd,b,sizeof b);
    if(n<6||b[0]!=4||b[1]!=0x3E||b[3]!=0x02)continue;                     // LE meta event, advertising report
    uint8_t*p=b+5,*e=b+n; for(int k=0;k<b[4]&&p+10<=e;k++){ int dl=p[8]; if(p+10+dl>e)break;
      int i; for(i=0;i<ns;i++)if(!memcmp(seen[i].a,p+2,6))break;
      if(i==ns){ if(ns==40){ p+=10+dl; continue; } memset(&seen[ns],0,sizeof seen[0]); memcpy(seen[ns].a,p+2,6); seen[ns].type=p[1]; ns++; }
      seen[i].rssi=(int8_t)p[9+dl];
      for(uint8_t*d=p+9;d<p+9+dl&&d[0];d+=d[0]+1){ if(d+d[0]+1>p+9+dl)break; if((d[1]==8||d[1]==9)&&!seen[i].name[0]){ int l=d[0]-1<31?d[0]-1:31; memcpy(seen[i].name,d+2,l); seen[i].name[l]=0;
          char s[20]; addr_str(seen[i].a,s); LOG("  %s %s \"%s\" rssi %d",s,seen[i].type?"random":"public",seen[i].name,seen[i].rssi);
          if(strstr(seen[i].name,"DS1"))found=i; } }
      p+=10+dl; } }
  hci_cmd(fd,8,0x0C,off,2); close(fd);
  if(found<0){ int named=0; for(int i=0;i<ns;i++)named+=seen[i].name[0]!=0; LOG("RESULT: no DS1 found (%d devices advertised, %d with a name)",ns,named); return -1; }
  { char s[20]; addr_str(seen[found].a,s); LOG("RESULT: found \"%s\" at %s, rssi %d",seen[found].name,s,seen[found].rssi); }
  memcpy(addr,seen[found].a,6); *type=seen[found].type; return 0; }

// ---- ATT client over the L2CAP fixed channel 4 ----

static int afd=-1, mtu=23, hfd=-1;
static uint8_t key_ltk[16], key_ediv[2], key_rand[8]; static int key_got, enc_status=-1, enc_on;  // hfd: raw HCI socket that shows the controller's events with -v
static void hci_events(void){ if(hfd<0)return; uint8_t b[260]; struct pollfd pf={hfd,POLLIN,0};
  while(poll(&pf,1,0)>0){ int n=read(hfd,b,sizeof b); if(n<=0)break;
    if(n>=9&&b[0]==2&&(b[7]|b[8]<<8)==6){ if(verbose)hex("smp",b+9,n-9);   // ACL on the LE pairing channel
      // we ask for no keys of our own, so key packets are the DS1's: 06 = LTK, 07 = EDIV + Rand
      if(n>=9+17&&b[9]==0x06){ memcpy(key_ltk,b+10,16); key_got|=1; } if(n>=9+11&&b[9]==0x07){ memcpy(key_ediv,b+10,2); memcpy(key_rand,b+12,8); key_got|=2; } continue; }
    if(n>=7&&b[0]==4&&b[1]==0x08){ enc_status=b[3]; enc_on=b[6]; }          // encryption change
    if(!verbose)continue;
    if(n>=3&&b[0]==4&&b[1]!=0x3E&&b[1]!=0x13)hex("hci event",b+1,n-1);
    else if(n>=4&&b[0]==4&&b[1]==0x3E&&b[3]!=0x02)hex("hci LE event",b+1,n-1);
    if(n>=7&&b[0]==4&&b[1]==0x05&&verbose)LOG("  disconnected by the link layer: reason 0x%02x",b[6]); } }
static void hci_monitor(void){ hfd=socket(AF_BT,SOCK_RAW,BTPROTO_HCI); struct sockaddr_hci sa={AF_BT,0,0}; if(hfd<0||bind(hfd,(struct sockaddr*)&sa,sizeof sa)<0){ hfd=-1; return; }
  struct hci_filter f={1u<<4|1u<<2,{0xffffffffu,0xffffffffu},0}; setsockopt(hfd,SOL_HCI,HCI_FILTER,&f,sizeof f); }
static int h_alert, h_etc, h_resp, h_set=-1;   // value handles we print notifications for; h_set: the settings
static void on_response(const char*s); static void settings_note(const uint8_t*v,int n);
static int att_recv(uint8_t*b,int max,int ms){ struct pollfd pf={afd,POLLIN,0}; int r=poll(&pf,1,ms); hci_events(); if(r<=0)return 0;
  int n=read(afd,b,max); if(n<=0){ usleep(100000); hci_events(); LOG("disconnected (%s)",n<0?strerror(errno):"link closed"); return -1; } if(verbose)hex("rx",b,n); return n; }
static int att_send(const uint8_t*p,int n){ if(verbose)hex("tx",p,n); return write(afd,p,n)==n?0:-1; }
static void value(int h,const uint8_t*v,int n){ char s[600]; if(n>599)n=599; memcpy(s,v,n); s[n]=0;
  if(h==h_alert)show_alerts(s); else if(h==h_etc)show_etc(s); else if(h==h_resp){ LOG("RESPONSE \"%s\"",s); on_response(s); } else if(h==h_set)settings_note(v,n); else { LOG("notification on handle 0x%04x:",h); hex("  ",v,n); } }
static void on_pdu(const uint8_t*b,int n){                   // anything that is not the response we wait for
  if((b[0]==0x1B||b[0]==0x1D)&&n>=3){ value(b[1]|b[2]<<8,b+3,n-3); if(b[0]==0x1D){ uint8_t c=0x1E; att_send(&c,1); } return; }
  if(b[0]==0x02){ uint8_t r[3]={0x03,(uint8_t)mtu,(uint8_t)(mtu>>8)}; att_send(r,3); return; }      // the DS1 asks for an MTU
  if(!(b[0]&1)&&!(b[0]&0x40)){ uint8_t r[5]={0x01,b[0],0,0,0x06}; att_send(r,5); }                   // other requests: not supported
}
static int att_req(const uint8_t*q,int qn,uint8_t rsp,uint8_t*out,int max){   // >0 length, -1 link, -2 timeout, -(0x100+code) error
  if(att_send(q,qn))return -1; double end=now()+5;
  while(now()<end){ uint8_t b[600]; int n=att_recv(b,sizeof b,200); if(n<0)return -1; if(!n)continue;
    if(b[0]==rsp){ if(n>max)n=max; memcpy(out,b,n); return n; }
    if(b[0]==0x01&&n>=5&&b[1]==q[0])return -(0x100|b[4]);
    on_pdu(b,n); }
  return -2; }
static int att_read(int h,uint8_t*v,int max){                // whole value, with Read Blob for long ones
  uint8_t q[5]={0x0A,(uint8_t)h,(uint8_t)(h>>8)}, b[600]; int n=att_req(q,3,0x0B,b,sizeof b); if(n<1)return n; int len=n-1; if(len>max)len=max; memcpy(v,b+1,len);
  while(n-1==mtu-1&&len<max){ q[0]=0x0C; q[3]=len; q[4]=len>>8; n=att_req(q,5,0x0D,b,sizeof b); if(n<1)break; int k=n-1; if(len+k>max)k=max-len; memcpy(v+len,b+1,k); len+=k; }
  return len; }

// UUIDs as 16 little-endian bytes, as ATT carries them
static void uuid_parse(const char*s,uint8_t*u){ int k=15; for(;*s&&k>=0;s++){ if(*s=='-')continue; unsigned x; sscanf(s,"%2x",&x); u[k--]=x; s++; } }
static void uuid16(int v,uint8_t*u){ uuid_parse("00000000-0000-1000-8000-00805f9b34fb",u); u[12]=v; u[13]=v>>8; }
typedef struct { uint16_t start,end; uint8_t u[16]; } Svc;
typedef struct { uint16_t decl,val,end; uint8_t props,u[16]; } Chr;
static Svc svc[24]; static int nsvc; static Chr chr[64]; static int nchr;
static int discover(void){ uint8_t b[600]; int start=1;
  while(start<=0xFFFF&&nsvc<24){ uint8_t q[7]={0x10,(uint8_t)start,(uint8_t)(start>>8),0xFF,0xFF,0x00,0x28}; int n=att_req(q,7,0x11,b,sizeof b);
    if(n==-(0x100|0x0A))break; if(n<2){ LOG("service discovery failed (%d)",n); return -1; }
    int len=b[1]; if(len!=6&&len!=20)break;
    for(int i=2;i+len<=n&&nsvc<24;i+=len){ Svc*s=&svc[nsvc++]; s->start=b[i]|b[i+1]<<8; s->end=b[i+2]|b[i+3]<<8; if(len==6)uuid16(b[i+4]|b[i+5]<<8,s->u); else memcpy(s->u,b+i+4,16); start=s->end+1; }
    if(svc[nsvc-1].end==0xFFFF)break; }
  for(int k=0;k<nsvc;k++){ int st=svc[k].start; int first=nchr;
    while(st<=svc[k].end&&nchr<64){ uint8_t q[7]={0x08,(uint8_t)st,(uint8_t)(st>>8),(uint8_t)svc[k].end,(uint8_t)(svc[k].end>>8),0x03,0x28}; int n=att_req(q,7,0x09,b,sizeof b);
      if(n<2)break; int len=b[1]; if(len!=7&&len!=21)break;
      for(int i=2;i+len<=n&&nchr<64;i+=len){ Chr*c=&chr[nchr++]; c->decl=b[i]|b[i+1]<<8; c->props=b[i+2]; c->val=b[i+3]|b[i+4]<<8; if(len==7)uuid16(b[i+5]|b[i+6]<<8,c->u); else memcpy(c->u,b+i+5,16); st=c->decl+1; } }
    for(int i=first;i<nchr;i++)chr[i].end=i+1<nchr?chr[i+1].decl-1:svc[k].end; }
  return 0; }
static Chr*find_chr(const char*uuid){ uint8_t u[16]; uuid_parse(uuid,u); for(int i=0;i<nchr;i++)if(!memcmp(chr[i].u,u,16))return &chr[i]; return 0; }
static int subscribe(Chr*c){ uint8_t b[600]; int cccd=0;             // find the 0x2902 descriptor, write 0x0001
  if(c->end>c->val){ uint8_t q[5]={0x04,(uint8_t)(c->val+1),(uint8_t)((c->val+1)>>8),(uint8_t)c->end,(uint8_t)(c->end>>8)}; int n=att_req(q,5,0x05,b,sizeof b);
    if(n>=2&&b[1]==1)for(int i=2;i+4<=n;i+=4)if((b[i+2]|b[i+3]<<8)==0x2902)cccd=b[i]|b[i+1]<<8; }
  if(!cccd)cccd=c->val+1;
  uint8_t w[5]={0x12,(uint8_t)cccd,(uint8_t)(cccd>>8),1,0}; return att_req(w,5,0x13,b,sizeof b)>0?0:-1; }

#define DS1_ALERTS   "6eb675ab-8bd1-1b9a-7444-621e52ec6823"
#define DS1_ETC      "6c290d2e-1c03-aca1-ab48-a9b908bae79e"
#define DS1_SETTINGS "2d86686a-53dc-25b3-0c4a-f0e10c8dee20"
#define DS1_COMMAND  "2c86686a-53dc-25b3-0c4a-f0e10c8dee20"
#define DS1_RESPONSE "5987b4ef-3bfa-76a8-e642-92933c31434f"
#define DIS_FIRMWARE "00002a28-0000-1000-8000-00805f9b34fb"

// -P <hex>: experiment. Keep the kernel's own pairing code out (LE host off), connect, send these bytes on the LE
// pairing channel (SMP, CID 6) over raw HCI, and log what the DS1 answers.
static const char*smp_probe;
static void send_smp(int handle,const char*hx){ uint8_t b[64]; int n=0; for(const char*q=hx;q[0]&&q[1]&&n<50;){ unsigned x; if(sscanf(q,"%2x",&x)!=1)break; b[9+n++]=x; q+=2; while(*q==' '||*q==':')q++; }
  b[0]=2; b[1]=handle; b[2]=handle>>8; b[3]=n+4; b[4]=0; b[5]=n; b[6]=0; b[7]=6; b[8]=0;
  if(write(hfd,b,9+n)!=9+n)LOG("raw ACL write: %s",strerror(errno)); else hex("smp sent",b+9,n); }
// Key file: one line "ADDR LTK EDIV RAND" in hex, bytes as they go over the air (little-endian).
static void hexs(const uint8_t*p,int n,char*o){ for(int i=0;i<n;i++)sprintf(o+2*i,"%02x",p[i]); }
static int unhex(const char*s,uint8_t*p,int n){ for(int i=0;i<n;i++){ unsigned x; if(sscanf(s+2*i,"%2x",&x)!=1)return -1; p[i]=x; } return 0; }
static int key_load(const char*f,const char*as){ FILE*fp=fopen(f,"r"); if(!fp)return -1; char a[32],l[40],e[8],r[20]; int ok=fscanf(fp,"%31s %39s %7s %19s",a,l,e,r)==4; fclose(fp);
  if(!ok||strcasecmp(a,as)||unhex(l,key_ltk,16)||unhex(e,key_ediv,2)||unhex(r,key_rand,8))return -1; return 0; }
static void key_save(const char*f,const char*as){ char l[40],e[8],r[20]; hexs(key_ltk,16,l); hexs(key_ediv,2,e); hexs(key_rand,8,r);
  FILE*fp=fopen(f,"w"); if(!fp){ LOG("cannot write %s: %s",f,strerror(errno)); return; } fprintf(fp,"%s %s %s %s\n",as,l,e,r); fclose(fp); LOG("RESULT: key saved to %s",f); }
static int start_encryption(int handle){ uint8_t p[28]; p[0]=handle; p[1]=handle>>8; memcpy(p+2,key_rand,8); memcpy(p+10,key_ediv,2); memcpy(p+12,key_ltk,16);
  uint8_t b[40]={1,0x19,0x20,28}; memcpy(b+4,p,28); enc_status=-1; if(write(hfd,b,32)!=32){ LOG("LE Start Encryption: %s",strerror(errno)); return -1; }
  double e=now()+5; while(now()<e&&enc_status<0){ struct pollfd pf={hfd,POLLIN,0}; poll(&pf,1,100); hci_events(); }
  if(enc_status!=0){ LOG("RESULT: encryption with the saved key failed (status %d); pair again with the DS1 in pairing mode",enc_status); return -1; }
  LOG("RESULT: encrypted with the saved key"); return 0; }
static void clock_line(const char*what){ time_t t=time(0); struct tm*m=gmtime(&t); char b[40]; strftime(b,sizeof b,"%Y-%m-%d %H:%M:%S UTC",m); LOG("%s; clock %s",what,b); }

// ---- Mute (SIGUSR1). Nexus never sends BTreqMUTE, so whether it mutes is found out here: it worked if the alerts
// turn muted (last field not 1) within a second. Otherwise, or on RDrespNAK, the volume (setting 65, 0-9) goes to 0
// and comes back 5 s after the last alert, at a stop, or at the next connect if it still reads 0 then.
static int h_cmd=-1, mute_mode, vol_back=3, vol_saved=-1;       // mute_mode 0 not known yet, 1 BTreqMUTE works, 2 use the volume
static double mute_check_at;
static int send_cmd(const char*c){ if(h_cmd<0){ LOG("no command characteristic: cannot send \"%s\"",c); return -1; }
  uint8_t q[300], b[16]; int l=strlen(c); if(l>mtu-3)l=mtu-3; q[0]=0x12; q[1]=h_cmd; q[2]=h_cmd>>8; memcpy(q+3,c,l);
  int r=att_req(q,3+l,0x13,b,sizeof b); LOG("command \"%.*s\": %s",l,c,r>0?"written":"refused"); return r>0?0:-1; }
static int loud_alerts(void){ int k=0; for(int i=0;i<ncur;i++)k+=cur[i].unmuted; return k; }
static void volume_down(void){ if(volume>0)vol_saved=volume; else if(vol_saved<0)vol_saved=vol_back;
  if(!send_cmd("BTreqSETC:65=0")){ muted_by=2; LOG("RESULT: muted by turning the volume from %d to 0 until 5 s after the last alert",vol_saved); state(st_now); } }
static void volume_back(const char*why){ char c[32]; snprintf(c,sizeof c,"BTreqSETC:65=%d",vol_saved>0?vol_saved:vol_back);
  if(!send_cmd(c)){ LOG("volume back to %d (%s)",vol_saved>0?vol_saved:vol_back,why); volume=vol_saved>0?vol_saved:vol_back; } muted_by=0; state(st_now); }
static void mute_now(void){
  if(!ncur){ LOG("mute asked, but no alert is showing: nothing done"); return; }
  if(!loud_alerts()){ LOG("mute asked: the alerts are already muted"); return; }
  if(muted_by==2){ LOG("mute asked: the volume is already down"); return; }
  if(mute_mode==2){ volume_down(); return; }
  if(!send_cmd("BTreqMUTE")){ mute_check_at=now()+1.0; LOG("mute asked: sent BTreqMUTE, checking the alerts in 1 s"); } else { mute_mode=2; volume_down(); } }
static void mute_step(void){
  if(mute_req){ mute_req=0; mute_now(); }
  if(mute_check_at&&now()>=mute_check_at){ mute_check_at=0;
    if(!ncur)LOG("BTreqMUTE: the alert ended before it could be checked");
    else if(loud_alerts()){ mute_mode=2; LOG("RESULT: BTreqMUTE did not mute the alert; using the volume from now on"); volume_down(); }
    else { if(!mute_mode)LOG("RESULT: BTreqMUTE muted the alert"); mute_mode=1; muted_by=1; state(st_now); } }
  if(muted_by==1&&!ncur){ muted_by=0; state(st_now); }
  if(muted_by==2&&!ncur&&now()-last_alert_at>5)volume_back("5 s after the last alert"); }
// SIGUSR2's commands (see the top). h_set: the settings characteristic, read back after every write.
static double reread_at, mmem_at;
// the settings notified (changed on the DS1's own buttons, or after a write): log what changed
static void settings_note(const uint8_t*v,int n){ int diff=n!=setn;
  for(int i=0;i<n&&i<setn&&i<(int)sizeof setv;i++)if(setv[i]!=v[i]){ LOG("setting %d: %d -> %d (changed on the DS1)",i,setv[i],v[i]); diff=1; }
  setn=n<(int)sizeof setv?n:(int)sizeof setv; memcpy(setv,v,setn); if(setn>65&&muted_by!=2)volume=setv[65]; if(diff)state(st_now); }
static void read_settings(const char*why){ uint8_t v[600]; if(h_set<0)return; int n=att_read(h_set,v,sizeof v); if(n<=0){ LOG("settings: read failed (%d)",n); return; }
  int diff=n!=setn; for(int i=0;i<n&&i<(int)sizeof setv;i++){ if(i<setn&&setv[i]!=v[i]){ LOG("setting %d: %d -> %d (%s)",i,setv[i],v[i],why); diff=1; } }
  setn=n<(int)sizeof setv?n:(int)sizeof setv; memcpy(setv,v,setn); if(setn>65&&muted_by!=2)volume=setv[65]; if(diff)state(st_now); }
static void cmd_step(void){
  if(reread_at&&now()>=reread_at){ reread_at=0; read_settings("after a write"); }
  if(mmem_at&&now()>=mmem_at){ mmem_at=0; LOG("RESULT: BTreqMMEM got no answer in 2 s"); }
  if(!cmd_req||!statef)return; cmd_req=0; char fn[300]; snprintf(fn,sizeof fn,"%s.cmd",statef); FILE*f=fopen(fn,"r"); if(!f)return;
  char ln[96]; while(fgets(ln,sizeof ln,f)){ int n,v;
    if(sscanf(ln,"set %d %d",&n,&v)==2&&n>=0&&n<128&&v>=0&&v<256){ char c[40]; snprintf(c,sizeof c,"BTreqSETC:%d=%d",n,v);
      if(n==65&&muted_by==2){ vol_saved=v; LOG("volume %d asked while turned down for a mute: kept for afterwards",v); continue; }
      send_cmd(c); reread_at=now()+0.5; }
    else if(!strncmp(ln,"lock",4)){ LOG("lock out asked with %d alert%s showing",ncur,ncur==1?"":"s"); if(!send_cmd("BTreqMMEM"))mmem_at=now()+2; } }
  fclose(f); unlink(fn); }
static void on_response(const char*s){
  if(mmem_at&&(strstr(s,"ACK")||strstr(s,"NAK")||strstr(s,"MMEM"))){ mmem_at=0; LOG("RESULT: BTreqMMEM answered \"%s\"",s); }
  if(strstr(s,"SETC")&&!reread_at)reread_at=now()+0.3;                 // a setting changed on the DS1 itself (BTrptSETC)
  if(mute_check_at&&strstr(s,"NAK")){ mute_check_at=0; mute_mode=2; LOG("RESULT: BTreqMUTE answered NAK; using the volume from now on"); volume_down(); } }

// One connection, from connect to a lost link (or the end). 0: ran until asked to stop; >0: what failed.
static double run_s, etc_s=2, t_end; static const char*cmd,*keyf;
static int session(uint8_t*addr,uint8_t atype){
  char as[20]; addr_str(addr,as); nsvc=nchr=0; mtu=23; key_got=0; ncur=0; h_cmd=-1; h_set=-1; reread_at=mmem_at=0; mute_check_at=0; if(muted_by==1)muted_by=0;
  afd=socket(AF_BT,SOCK_SEQPACKET,BTPROTO_L2CAP); if(afd<0){ LOG("L2CAP socket: %s",strerror(errno)); return 3; }
  struct sockaddr_l2 l={0}; l.family=AF_BT; l.cid=ATT_CID; l.bdaddr_type=BDADDR_LE_PUBLIC;
  if(bind(afd,(struct sockaddr*)&l,sizeof l)<0){ LOG("bind L2CAP: %s",strerror(errno)); return 3; }
  struct sockaddr_l2 r={0}; r.family=AF_BT; r.cid=ATT_CID; memcpy(r.bdaddr,addr,6); r.bdaddr_type=atype?BDADDR_LE_RANDOM:BDADDR_LE_PUBLIC;
  int have_key=keyf&&!key_load(keyf,as); if(keyf)LOG("key file %s: %s",keyf,have_key?"key for this DS1":"none yet; pairing");
  if(!smp_probe&&!have_key){ struct bt_security sec={2,0}; if(setsockopt(afd,SOL_BLUETOOTH,BT_SECURITY,&sec,sizeof sec)<0)LOG("could not ask for an encrypted link: %s",strerror(errno)); }
  if(hfd<0)hci_monitor();
  LOG("connecting to %s (%s address)",as,atype?"random":"public"); double c0=now();
  if(connect(afd,(struct sockaddr*)&r,sizeof r)<0){ LOG("RESULT: connect failed after %.1f s: %s",now()-c0,strerror(errno)); hci_events(); return 4; }
  hci_events();
  LOG("RESULT: connected in %.1f s",now()-c0);
  struct { uint16_t handle; uint8_t cls[3]; } ci; socklen_t cl=sizeof ci; if(getsockopt(afd,6,2,&ci,&cl)<0){ LOG("connection handle: %s",strerror(errno)); return 7; }
  if(have_key&&start_encryption(ci.handle))return 8;
  if(smp_probe){ send_smp(ci.handle,smp_probe); double e=now()+4; uint8_t b[600]; while(now()<e){ if(att_recv(b,sizeof b,200)<0)break; } return 0; }
  { uint8_t q[3]={0x02,247,0}, b[8]; int n=att_req(q,3,0x03,b,sizeof b); if(n>=3){ int m=b[1]|b[2]<<8; mtu=m<247?m:247; } LOG("ATT MTU %d%s",mtu,n>=3?"":" (exchange not answered)"); }
  hci_events(); if(keyf&&!have_key){ if(key_got==3)key_save(keyf,as); else LOG("no key received (was the DS1 in pairing mode?)"); }
  if(discover())return 5;
  LOG("%d services, %d characteristics",nsvc,nchr);
  Chr*ca=find_chr(DS1_ALERTS),*ce=find_chr(DS1_ETC),*cs=find_chr(DS1_SETTINGS),*cc=find_chr(DS1_COMMAND),*cr=find_chr(DS1_RESPONSE),*cf=find_chr(DIS_FIRMWARE);
  if(verbose||!ca){ for(int i=0;i<nchr;i++){ char u[40]; const uint8_t*x=chr[i].u; sprintf(u,"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",x[15],x[14],x[13],x[12],x[11],x[10],x[9],x[8],x[7],x[6],x[5],x[4],x[3],x[2],x[1],x[0]);
      LOG("  char %s value 0x%04x props 0x%02x",u,chr[i].val,chr[i].props); } }
  if(!ca){ LOG("RESULT: no alert characteristic; is this a DS1?"); return 6; }
  h_alert=ca->val; h_etc=ce?ce->val:-1; h_resp=cr?cr->val:-1;
  uint8_t v[600]; int n;
  if(cf&&(n=att_read(cf->val,v,sizeof v-1))>0){ v[n]=0; LOG("firmware \"%s\"",v); }
  if(cs&&(n=att_read(cs->val,v,sizeof v))>0){ printf("%7.1f settings (%d bytes):",now()-t0,n); for(int i=0;i<n;i++)printf(" %02x",v[i]); printf("\n");
    if(n>65){ volume=v[65]; LOG("volume %d, auto mute %s",volume,v[61]?"on":"off"); }
    setn=n<(int)sizeof setv?n:(int)sizeof setv; memcpy(setv,v,setn); }
  h_cmd=cc?cc->val:-1; h_set=cs?cs->val:-1;
  if(cr&&subscribe(cr))LOG("could not turn on response notifications");
  if(cs&&(cs->props&0x10)&&subscribe(cs))LOG("could not turn on settings notifications");
  if(volume==0){ LOG("the DS1's volume reads 0: left so by a mute that a power loss cut short?"); vol_saved=vol_saved>0?vol_saved:vol_back; volume_back("it read 0 at connect"); }
  else if(muted_by==2){ muted_by=0; vol_saved=-1; }                  // the link dropped while turned down, but the DS1 kept its volume
  if(subscribe(ca)){ LOG("could not turn on alert notifications"); return 9; }
  LOG("alert notifications on"); state("connected"); clock_line("connected");
  if((n=att_read(ca->val,v,sizeof v))>0)value(ca->val,v,n);
  if(cmd){ if(!cc){ LOG("no command characteristic"); }
    else { uint8_t q[300]; int l=strlen(cmd); if(l>mtu-3)l=mtu-3; q[0]=0x12; q[1]=cc->val; q[2]=cc->val>>8; memcpy(q+3,cmd,l); uint8_t b[16];
      LOG("writing command \"%.*s\": %s",l,cmd,att_req(q,3+l,0x13,b,sizeof b)>0?"accepted":"refused"); } cmd=0; }
  char last_etc[600]=""; double next_etc=0;
  while(!stop&&(!t_end||now()<t_end)){
    if(ce&&etc_s>0&&now()>=next_etc){ next_etc=now()+etc_s; n=att_read(ce->val,v,sizeof v-1); if(n==-1)return 10;
      if(n>0){ v[n]=0; if(strcmp((char*)v,last_etc)){ strcpy(last_etc,(char*)v); show_etc((char*)v); } } }
    uint8_t b[600]; n=att_recv(b,sizeof b,200); if(n<0)return 10; if(n>0)on_pdu(b,n);
    mute_step(); cmd_step(); }
  if(muted_by==2)volume_back("stopping");
  return 0; }

int main(int argc,char**argv){ double scan_s=20; uint8_t addr[6]; uint8_t atype=0; int have_addr=0, again=0;
  t0=now(); setvbuf(stdout,0,_IOLBF,0); signal(SIGPIPE,SIG_IGN);
  { struct sigaction sa; memset(&sa,0,sizeof sa); sa.sa_handler=onsig; sigaction(SIGINT,&sa,0); sigaction(SIGTERM,&sa,0);
    sa.sa_handler=onusr1; sa.sa_flags=SA_RESTART; sigaction(SIGUSR1,&sa,0); sa.sa_handler=onusr2; sigaction(SIGUSR2,&sa,0); }   // no SA_RESTART: a stop breaks a pending connect
  for(int i=1;i<argc;i++){ if(!strcmp(argv[i],"-a")&&i+1<argc){ if(addr_parse(argv[++i],addr)){ fprintf(stderr,"bad address\n"); return 1; } have_addr=1; }
    else if(!strcmp(argv[i],"-r"))atype=1; else if(!strcmp(argv[i],"-s")&&i+1<argc)scan_s=atof(argv[++i]); else if(!strcmp(argv[i],"-t")&&i+1<argc)run_s=atof(argv[++i]);
    else if(!strcmp(argv[i],"-e")&&i+1<argc)etc_s=atof(argv[++i]); else if(!strcmp(argv[i],"-c")&&i+1<argc)cmd=argv[++i]; else if(!strcmp(argv[i],"-v"))verbose=1; else if(!strcmp(argv[i],"-k")&&i+1<argc)keyf=argv[++i]; else if(!strcmp(argv[i],"-P")&&i+1<argc){ smp_probe=argv[++i]; verbose=1; }
    else if(!strcmp(argv[i],"-R"))again=1; else if(!strcmp(argv[i],"-V")&&i+1<argc)vol_back=atoi(argv[++i]); else if(!strcmp(argv[i],"-S")&&i+1<argc)statef=argv[++i];
    else if(!strcmp(argv[i],"-selftest"))return selftest(); else { fprintf(stderr,"usage: ds1test [-a addr [-r]] [-s scan_s] [-t run_s] [-e etc_s] [-k keyfile] [-R] [-S statefile] [-V volume] [-c command] [-v] [-selftest]\n"); return 1; } }
  clock_line("ds1test started");
  if(!have_addr&&keyf){ FILE*f=fopen(keyf,"r"); char a[32]; if(f){ if(fscanf(f,"%31s",a)==1&&!addr_parse(a,addr)){ have_addr=1; atype=(addr[5]&0xC0)==0xC0; LOG("address from the key file: %s",a); } fclose(f); } }   // static random addresses have the top two bits set
  t_end=run_s>0?now()+run_s:0; le_host(!smp_probe); state("looking");
  int r;
  for(;;){
    r=1; if(have_addr||!scan(scan_s,addr,&atype)){ have_addr=1; r=session(addr,atype); }
    if(afd>=0){ close(afd); afd=-1; }
    if(r)state("looking");
    if(!again||stop||(t_end&&now()>=t_end))break;
    LOG("trying again in 5 s"); for(int k=0;k<50&&!stop;k++)usleep(100000); }
  state("off"); LOG("done"); return r; }
