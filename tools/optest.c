// Talk to a Tactrix OpenPort 2.0 from the dongle with no kernel serial driver, straight through usbfs,
// and time how fast one OBD-II value (manifold pressure -> boost) can be polled.
//   optest [-t seconds of polling, default 15] [-w seconds to keep waiting for the engine computer, default 600] [-v (dump every packet)]
// Read-only: it sends only standard OBD-II mode 01 requests (the same ones a scan gauge sends).
#include "openport.h"
// Diagnostic when the engine computer stays silent: open a raw CAN channel, report what is on the bus,
// then send the plain OBD "who is there" frame to the broadcast address and print whatever comes back.
static void raw_probe(void){ char r[200]; Rx x;
  send_txt("ato5 0 500000 0\r\n"); if(expect("aro",0,1500)){ LOG("raw CAN: could not open the channel"); return; }
  { const char*h="atf5 1 0 4\r\n"; uint8_t m[40]; int hl=strlen(h); memcpy(m,h,hl); memset(m+hl,0,8); send_bytes(m,hl+8); LOG("raw CAN: pass-everything filter: %s",expect("arf",r,1500)?"no acknowledgement":r); }
  int n=0,ids=0; uint32_t seen[24]; double end=now()+1.5;
  while(now()<end){ while(next(&x)){ if(x.kind==2&&x.ch=='5'&&x.type==0x00){ n++; int k; for(k=0;k<ids;k++)if(seen[k]==x.id)break; if(k==ids&&ids<24)seen[ids++]=x.id; } } fill(100); }
  { char l[300]=""; for(int k=0;k<ids;k++)sprintf(l+strlen(l),"%03x ",seen[k]); LOG("raw CAN: %d frames heard in 1.5 s before asking anything; ids: %s",n,ids?l:"(none)"); }
  { const char*h="att5 12 0\r\n"; uint8_t m[40]; int hl=strlen(h); memcpy(m,h,hl); const uint8_t f[12]={0,0,7,0xDF, 2,1,0,0,0,0,0,0}; memcpy(m+hl,f,12); send_bytes(m,hl+12); }
  n=0; end=now()+1.5;
  while(now()<end){ while(next(&x)){ if(x.kind==2&&x.ch=='5'){ char l[200]=""; for(int k=0;k<x.dn&&k<12;k++)sprintf(l+strlen(l),"%02x ",x.d[k]); if(n++<12)LOG("raw CAN: packet type %02x id %03x data %s",x.type,x.id,l); } else if(x.kind==1)LOG("raw CAN: adapter says \"%s\"",x.txt); } fill(100); }
  if(!n)LOG("raw CAN: nothing came back after the broadcast request either");
  send_txt("atc5\r\n"); expect("aro",0,1000); }
static int selftest(void){ // parser check with made-up bytes: text, a tx-done packet, an answer packet split across reads
  const uint8_t a[]={'a','r','o','\r','\n','a','r','6',9,0x10,0,0,0,1,0,0,7,0xE0,'a','r','6',12,0x00,0,0,0,2,0,0,7}; const uint8_t b[]={0xE8,0x41,0x0B,0x65,'a','r','i',' ','1','.','1','7','\r','\n'};
  memcpy(rb,a,sizeof a); rn=sizeof a; Rx x; int ok=1; ok&=next(&x)&&x.kind==1&&!strcmp(x.txt,"aro"); ok&=next(&x)&&x.kind==2&&x.type==0x10&&x.id==0x7E0&&x.dn==0; ok&=!next(&x);
  memcpy(rb+rn,b,sizeof b); rn+=sizeof b; ok&=next(&x)&&x.kind==2&&x.type==0&&x.id==0x7E8&&x.dn==3&&x.d[2]==0x65; ok&=next(&x)&&x.kind==1&&!strcmp(x.txt,"ari 1.17"); ok&=!next(&x)&&rn==0;
  printf("selftest %s\n",ok?"passed":"FAILED"); return !ok; }
int main(int argc,char**argv){ double secs=15, waitmax=600; t0=now(); setvbuf(stdout,0,_IOLBF,0);
  for(int i=1;i<argc;i++){ if(!strcmp(argv[i],"-t")&&i+1<argc)secs=atof(argv[++i]); else if(!strcmp(argv[i],"-v"))verbose=1; else if(!strcmp(argv[i],"-w")&&i+1<argc)waitmax=atof(argv[++i]); else if(!strcmp(argv[i],"-selftest"))return selftest(); }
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
    // keep asking until the engine computer answers (it is asleep until the ignition is fully on), up to -w seconds
    int tries=0; double w0=now();
    for(;;){ if(tries<2)verbose=1; n=obd(q0,2,a,1500); verbose=0; tries++; if(n>=0)break;
      if(tries==1){ LOG("no answer from the engine computer yet; looking at the bus directly"); send_txt("atc6\r\n"); expect("aro",0,1000); raw_probe();
        send_txt("ato6 0 500000 0\r\n"); expect("aro",0,2000); { const char*h="atf6 3 64 4\r\n"; uint8_t m[40]; int hl=strlen(h); memcpy(m,h,hl); const uint8_t f[12]={0xff,0xff,0xff,0xff, 0,0,7,0xE8, 0,0,7,0xE0}; memcpy(m+hl,f,12); send_bytes(m,hl+12); expect("arf",0,2000); } }
      if(now()-w0>waitmax){ LOG("RESULT: no answer from the engine computer in %.0f s (%d tries)",now()-w0,tries); goto close; }
      { char r2[200]; send_txt("atr 16\r\n"); if(!expect("arr",r2,1000)&&tries%6==0)LOG("still waiting (%d tries); pin 16: %s",tries,r2); }
      sleep(8); }
    LOG("engine computer answered on try %d, %.0f s after the first request",tries,now()-w0);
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
