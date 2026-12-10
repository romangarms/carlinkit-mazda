// AirPlay screen-mirroring receiver for the dongle: the phone picks it under Screen Mirroring and we get its
// screen as H.264. This is only the glue; pairing, FairPlay and decryption are UxPlay's lib/ (GPL-3.0,
// https://github.com/FDH2/UxPlay), so the built program is GPL-3.0 as well. No decoding, no rendering:
// each decrypted access unit is written to a file (-o) and/or handed to the pass-through (-S socket,
// uint32 length, uint8 flags (1 key frame, 2 carries SPS/PPS, 0x80 mirroring ended), uint16 width, uint16 height,
// then Annex-B data; see the mirroring section of tools/mitm.c).
//
//   airmirror [-n name] [-s WxH] [-f maxfps] [-o dump.h264] [-S socket] [-k keyfile] [-i iface] [-t seconds] [-d]
//             [-m aa:bb:cc:dd:ee:ff] device id, for running several at once   [-O] claim an overscanned display
//             [-p port] fixed port (else a random one each start)   [-e] library detail until mirrored video flows
// Keep the key file and port the same across boots (desk.sh puts the key on the stick): the phone remembers both.
//
// Build: tools/build_airmirror.sh   (docs/airplay.md)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include "raop.h"
#include "dnssd.h"
#include "logger.h"
#include "stream.h"

static double t0; static double now(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec+t.tv_nsec/1e9; }
#define LOG(...) do{ printf("[%8.3f] ",now()-t0); printf(__VA_ARGS__); printf("\n"); fflush(stdout); }while(0)
static volatile int stop; static void on_sig(int s){ (void)s; stop=1; }

static FILE *dump; static int sock=-1; static const char *sockpath; static pthread_mutex_t sock_mu=PTHREAD_MUTEX_INITIALIZER;
static unsigned long frames, bytes, keys; static int cur_w, cur_h; static double last_stat;
static void send_end(void);
// Mirroring must end for the pass-through however the phone leaves. A TEARDOWN ends it (mirroring stopped). A phone that just
// goes (out of Wi-Fi range, Wi-Fi off, CarPlay taking over) sends nothing: the library's stream thread then waits forever and
// the car kept the frozen picture. The phone posts /feedback every 2 s and sends video while it mirrors, so 15 s of neither
// (UxPlay's own limit) or a connection reset from the library = gone: tell the pass-through and drop the connection.
static volatile int mirroring, want_reset; static volatile double last_alive;
static int verbose, early; static volatile int early_on; static unsigned long early_lines; static raop_t*the_raop;
static void early_off(const char*why){ if(!early_on)return; early_on=0; raop_set_log_level(the_raop,LOGGER_INFO); LOG("library detail off: %s",why); }

// Picture size from an SPS (the phone sends a new one whenever it rotates). Enough of the syntax for the streams a phone makes.
typedef struct { const unsigned char*d; int n, pos; } BR;
static int bit(BR*b){ if(b->pos>=b->n*8)return 0; int v=(b->d[b->pos>>3]>>(7-(b->pos&7)))&1; b->pos++; return v; }
static unsigned bits(BR*b,int k){ unsigned v=0; while(k--)v=v<<1|bit(b); return v; }
static unsigned ue(BR*b){ int z=0; while(!bit(b)&&z<32)z++; return z?((1u<<z)-1+bits(b,z)):0; }
static int se(BR*b){ unsigned v=ue(b); return (v&1)?(int)((v+1)/2):-(int)(v/2); }
static int sps_size(const unsigned char*nal,int n,int*w,int*h){ unsigned char r[256]; int m=0; for(int i=0;i<n&&m<256;i++){ if(i>=2&&nal[i]==3&&nal[i-1]==0&&nal[i-2]==0)continue; r[m++]=nal[i]; }
  BR b={r,m,8}; int prof=bits(&b,8); bits(&b,16); ue(&b); int chroma=1;
  if(prof==100||prof==110||prof==122||prof==244||prof==44||prof==83||prof==86||prof==118||prof==128){ chroma=ue(&b); if(chroma==3)bit(&b); ue(&b); ue(&b); bit(&b);
    if(bit(&b)){ for(int i=0;i<(chroma!=3?8:12);i++) if(bit(&b)){ int sz=i<6?16:64,last=8,next=8; for(int j=0;j<sz;j++){ if(next)next=(last+se(&b)+256)%256; last=next?next:last; } } } }
  ue(&b); int poc=ue(&b); if(poc==0)ue(&b); else if(poc==1){ bit(&b); se(&b); se(&b); int k=ue(&b); for(int i=0;i<k;i++)se(&b); }
  ue(&b); bit(&b); int mbw=ue(&b)+1, mbh=ue(&b)+1; int frame_only=bit(&b); if(!frame_only)bit(&b); bit(&b);
  int cl=0,cr=0,ct=0,cb=0; if(bit(&b)){ cl=ue(&b); cr=ue(&b); ct=ue(&b); cb=ue(&b); }
  int cx=chroma==1||chroma==2?2:1, cy=(chroma==1?2:1)*(2-frame_only);
  *w=mbw*16-(cl+cr)*cx; *h=mbh*16*(2-frame_only)-(ct+cb)*cy; return b.pos<=m*8?0:-1; }
static void log_sps(const unsigned char*d,int n){ for(int i=0;i+5<n;i++) if(d[i]==0&&d[i+1]==0&&d[i+2]==1&&(d[i+3]&0x1f)==7){ int e=i+4; while(e+3<n&&!(d[e]==0&&d[e+1]==0&&(d[e+2]==1||(d[e+2]==0&&d[e+3]==1))))e++; if(e+3>=n)e=n;
    int w,h; if(!sps_size(d+i+3,e-i-3,&w,&h)){ LOG("stream size is now %dx%d (profile %d, level %d)",w,h,d[i+4],d[i+6]); cur_w=w; cur_h=h; } return; } }
static int nal_type_at(const unsigned char*d,int n,int*key,int*ps){ *key=0; *ps=0; int first=-1;
  for(int i=0;i+4<n;i++) if(d[i]==0&&d[i+1]==0&&d[i+2]==1){ int t=d[i+3]&0x1f; if(first<0)first=t; if(t==5)*key=1; if(t==7)*ps=1; i+=3; }
  return first; }
// Connected from start-up on, not only once video flows: the pass-through takes a live connection as "a receiver is up"
// and only then stops CarPlay for the MIRROR screen.
static void sock_try(void){ if(sock>=0||!sockpath)return; pthread_mutex_lock(&sock_mu);
  if(sock<0){ int s=socket(AF_UNIX,SOCK_STREAM,0); struct sockaddr_un a; memset(&a,0,sizeof a); a.sun_family=AF_UNIX; strncpy(a.sun_path,sockpath,sizeof a.sun_path-1);
    if(connect(s,(struct sockaddr*)&a,sizeof a))close(s); else { sock=s; LOG("connected to the pass-through at %s",sockpath); } }
  pthread_mutex_unlock(&sock_mu); }
static void sock_check(void){ pthread_mutex_lock(&sock_mu);     // the pass-through never writes to us: readable means it closed
  if(sock>=0){ struct pollfd p={sock,POLLIN,0}; if(poll(&p,1,0)>0){ LOG("pass-through went away"); close(sock); sock=-1; } }
  pthread_mutex_unlock(&sock_mu); }
static int writen(int fd,const void*b,size_t n){ size_t g=0; while(g<n){ ssize_t r=write(fd,(const char*)b+g,n-g); if(r<=0)return -1; g+=r; } return 0; }

static void send_end(void){ pthread_mutex_lock(&sock_mu); if(sock>=0){ uint8_t h[9]={0,0,0,0,0x80,0,0,0,0}; if(write(sock,h,9)<0){} } pthread_mutex_unlock(&sock_mu); }     // tell the pass-through the phone stopped mirroring
static void video_process(void*cls,raop_ntp_t*ntp,video_decode_struct*v){ (void)cls;(void)ntp; last_alive=now();
  if(v->is_h265||v->data_len<=0)return;
  int key,ps; nal_type_at(v->data,v->data_len,&key,&ps);
  frames++; bytes+=v->data_len; keys+=key;
  if(ps||frames<=3)LOG("video #%lu: %d bytes, %d NALs%s%s",frames,v->data_len,v->nal_count,ps?", carries SPS/PPS":"",key?", key frame":"");
  if(dump){ fwrite(v->data,1,v->data_len,dump); fflush(dump); }
  if(early_on&&frames>=60)early_off("mirrored video is flowing");
  if(ps)log_sps(v->data,v->data_len);
  sock_try();
  pthread_mutex_lock(&sock_mu);
  if(sock>=0){ uint8_t h[9]; uint32_t n=v->data_len; uint16_t w=cur_w,hh=cur_h; memcpy(h,&n,4); h[4]=key|(ps<<1); memcpy(h+5,&w,2); memcpy(h+7,&hh,2); if(writen(sock,h,9)||writen(sock,v->data,n)){ LOG("pass-through went away"); close(sock); sock=-1; } }
  pthread_mutex_unlock(&sock_mu);
  if(now()-last_stat>=10){ LOG("%lu frames, %lu key, %.2f Mbit/s over the last stretch",frames,keys,bytes*8/1e6/(now()-last_stat)); bytes=0; last_stat=now(); } }
static int video_size(void*cls,video_codec_t codec,unsigned short ws,unsigned short hs,unsigned short xo,unsigned short yo,unsigned short w,unsigned short h){ (void)cls;
  LOG("phone says: codec %s, source %ux%u, picture %ux%u at offset %u,%u",codec==VIDEO_CODEC_H264?"H.264":codec==VIDEO_CODEC_H265?"H.265":"?",ws,hs,w,h,xo,yo); cur_w=w; cur_h=h; return 0; }

// The library calls most of these without checking for NULL, so every one exists even if it does nothing.
static void audio_process(void*c,raop_ntp_t*n,audio_decode_struct*d){ (void)c;(void)n;(void)d; }      // audio: not yet
static void v0(void*c){ (void)c; }
static void feedback(void*c){ (void)c; last_alive=now(); }
static void conn_init(void*c){ (void)c; LOG("a client connected"); }
static void conn_destroy(void*c){ (void)c; LOG("a client connection closed"); }
static void conn_reset(void*c,int r){ (void)c; LOG("connection reset (reason %d)",r); want_reset=1; }
static void video_reset(void*c,reset_type_t t){ (void)c; LOG("video reset (type %d)",(int)t); }
static double get_volume(void*c){ (void)c; return 0; }
static void set_volume(void*c,float v){ (void)c;(void)v; }
static void set_blob(void*c,const void*b,int n){ (void)c;(void)b;(void)n; }
static void remote_id(void*c,const char*a,const char*b){ (void)c;(void)a;(void)b; }
static void progress(void*c,uint32_t*a,uint32_t*b,uint32_t*e){ (void)c;(void)a;(void)b;(void)e; }
static void get_format(void*c,unsigned char*ct,unsigned short*spf,bool*scr,bool*media,uint64_t*fmt){ (void)c;(void)ct;(void)spf;(void)scr;(void)media;(void)fmt; }
static void mirror_running(void*c,bool r){ (void)c; LOG("mirroring %s",r?"started":"stopped"); last_alive=now(); if(r)mirroring=1; else if(mirroring){ mirroring=0; send_end(); } }
static void client_request(void*c,char*id,char*model,char*name,bool*admit){ (void)c; LOG("request from \"%s\" (%s, %s): admitted",name?name:"?",model?model:"?",id?id:"?"); if(admit)*admit=true; }
static void display_pin(void*c,char*pin){ (void)c; LOG("PIN %s",pin); }
static void register_client(void*c,const char*id,const char*pk,const char*name){ (void)c;(void)pk; LOG("registered %s (%s)",name?name:"?",id?id:"?"); }
static bool check_register(void*c,const char*pk){ (void)c;(void)pk; return true; }
static const char*passwd(void*c,int*len){ (void)c; if(len)*len=0; return NULL; }
static void export_dacp(void*c,const char*a,const char*b){ (void)c;(void)a;(void)b; }
static void on_play(void*c,const char*l,const float p){ (void)c;(void)l;(void)p; }
static void on_float(void*c,const float p){ (void)c;(void)p; }
static void on_info(void*c,playback_info_t*i){ (void)c;(void)i; }
static float on_remove(void*c){ (void)c; return 0; }
static void custom_profile(void*c,const char**p){ (void)c; if(p)*p=NULL; }
// -e: everything the library says, until mirrored video has flowed for a while or 4000 lines have been written. It shows
// which streams the phone asks for (logs/car46: only audio, no video, while CarPlay ran) without a log line per packet later.
static void log_cb(void*c,int level,const char*msg){ (void)c; if(level<=LOGGER_INFO||verbose||(early_on&&early_lines++<4000))LOG("lib[%d] %s",level,msg);
  if(early_on&&early_lines>=4000)early_off("line limit"); }      // safe here: the library calls us without its level lock held

int main(int argc,char**argv){ t0=now(); last_stat=now();
  const char*name="Mazda", *out=0, *key="/tmp/airmirror.pem", *iface="wlan0", *mac=0; int w=1280,h=480,fps=30,secs=0,over=0,fixport=0;
  for(int i=1;i<argc;i++){ if(!strcmp(argv[i],"-n")&&i+1<argc)name=argv[++i]; else if(!strcmp(argv[i],"-s")&&i+1<argc)sscanf(argv[++i],"%dx%d",&w,&h); else if(!strcmp(argv[i],"-f")&&i+1<argc)fps=atoi(argv[++i]);
    else if(!strcmp(argv[i],"-o")&&i+1<argc)out=argv[++i]; else if(!strcmp(argv[i],"-S")&&i+1<argc)sockpath=argv[++i]; else if(!strcmp(argv[i],"-k")&&i+1<argc)key=argv[++i];
    else if(!strcmp(argv[i],"-i")&&i+1<argc)iface=argv[++i]; else if(!strcmp(argv[i],"-t")&&i+1<argc)secs=atoi(argv[++i]); else if(!strcmp(argv[i],"-d"))verbose=1; else if(!strcmp(argv[i],"-O"))over=1; else if(!strcmp(argv[i],"-m")&&i+1<argc)mac=argv[++i];
    else if(!strcmp(argv[i],"-p")&&i+1<argc)fixport=atoi(argv[++i]); else if(!strcmp(argv[i],"-e"))early=1;
    else { fprintf(stderr,"usage: airmirror [-n name] [-s WxH] [-f maxfps] [-o dump.h264] [-S socket] [-k keyfile] [-i iface] [-t seconds] [-d] [-m device-id-mac] [-O (say the display is overscanned)] [-p port] [-e (library detail until video flows)]\n"); return 2; } }
  signal(SIGINT,on_sig); signal(SIGTERM,on_sig); signal(SIGPIPE,SIG_IGN);
  if(out&&!(dump=fopen(out,"wb"))){ LOG("cannot write %s",out); return 1; }

  // the device id AirPlay shows is a MAC address; use the Wi-Fi interface's own
  char hw[6]={0x02,0x4d,0x5a,0x44,0x41,0x01}, macs[18], p[80]; snprintf(p,sizeof p,"/sys/class/net/%s/address",iface);
  FILE*f=mac?0:fopen(p,"r"); unsigned m[6]; if(mac&&sscanf(mac,"%x:%x:%x:%x:%x:%x",&m[0],&m[1],&m[2],&m[3],&m[4],&m[5])==6)for(int i=0;i<6;i++)hw[i]=m[i];
  if(f){ if(fscanf(f,"%x:%x:%x:%x:%x:%x",&m[0],&m[1],&m[2],&m[3],&m[4],&m[5])==6)for(int i=0;i<6;i++)hw[i]=m[i]; fclose(f); }
  snprintf(macs,sizeof macs,"%02x:%02x:%02x:%02x:%02x:%02x",(uint8_t)hw[0],(uint8_t)hw[1],(uint8_t)hw[2],(uint8_t)hw[3],(uint8_t)hw[4],(uint8_t)hw[5]);
  LOG("airmirror \"%s\", asking the phone for %dx%d at up to %d frames/s, device id %s",name,w,h,fps,macs);

  int err=0; dnssd_t*dnssd=dnssd_init(name,strlen(name),hw,6,0,&err);
  if(err||!dnssd){ LOG("cannot reach the Bonjour service (error %d): is mdnsd running?",err); return 1; }

  raop_callbacks_t cb; memset(&cb,0,sizeof cb);
  cb.audio_process=audio_process; cb.video_process=video_process; cb.video_pause=v0; cb.video_resume=v0; cb.conn_feedback=feedback; cb.conn_reset=conn_reset; cb.video_reset=video_reset;
  cb.video_set_codec_and_size=video_size; cb.conn_init=conn_init; cb.conn_destroy=conn_destroy; cb.audio_flush=v0; cb.video_flush=v0; cb.audio_set_client_volume=get_volume; cb.audio_set_volume=set_volume;
  cb.audio_set_metadata=set_blob; cb.audio_set_coverart=set_blob; cb.audio_stop_coverart_rendering=v0; cb.audio_remote_control_id=remote_id; cb.audio_set_progress=progress; cb.audio_get_format=get_format;
  cb.mirror_video_running=mirror_running; cb.report_client_request=client_request; cb.display_pin=display_pin; cb.register_client=register_client; cb.check_register=check_register; cb.passwd=passwd; cb.export_dacp=export_dacp;
  cb.on_video_play=on_play; cb.on_video_scrub=on_float; cb.on_video_rate=on_float; cb.on_video_stop=v0; cb.on_video_acquire_playback_info=on_info; cb.on_video_playlist_remove=on_remove; cb.get_custom_profile=custom_profile;
  raop_t*raop=raop_init(&cb); if(!raop){ LOG("raop_init failed"); return 1; }
  the_raop=raop; early_on=early&&!verbose;
  raop_set_log_callback(raop,log_cb,NULL); raop_set_log_level(raop,verbose||early_on?LOGGER_DEBUG:LOGGER_INFO);
  if(raop_init2(raop,1,macs,key)){ LOG("raop_init2 failed (key file %s)",key); return 1; }
  raop_set_plist(raop,"width",w); raop_set_plist(raop,"height",h); raop_set_plist(raop,"refreshRate",fps); raop_set_plist(raop,"maxFPS",fps); if(over)raop_set_plist(raop,"overscanned",1);
  // tcp[0] = mirrored video, tcp[1] = the AirPlay port the phone connects to
  unsigned short tcp[3]={fixport?fixport+100:0,fixport,0}, udp[3]={0,0,0}; raop_set_tcp_ports(raop,tcp); raop_set_udp_ports(raop,udp);
  unsigned short port=raop_get_port(raop);
  if(raop_start_httpd(raop,&port)<0&&fixport){ LOG("port %d is taken; using a random one",fixport); tcp[0]=tcp[1]=0; raop_set_tcp_ports(raop,tcp); port=0; raop_start_httpd(raop,&port); }
  raop_set_port(raop,port); raop_set_dnssd(raop,dnssd);
  if((err=dnssd_register_raop(dnssd,port))){ LOG("could not advertise the audio service (error %d)",err); return 1; }
  if((err=dnssd_register_airplay(dnssd,port))){ LOG("could not advertise the AirPlay service (error %d)",err); return 1; }
  LOG("listening on port %u and advertised: it should now appear under Screen Mirroring on a phone on this network",port);

  double end=secs?now()+secs:0;
  if(sockpath){ sock_try(); if(sock<0)LOG("pass-through %s not there yet; trying every 2 s",sockpath); }
  double next_try=now()+2;
  while(!stop&&raop_is_running(raop)&&(!end||now()<end)){ usleep(200000); if(now()>=next_try){ next_try=now()+2; sock_check(); sock_try(); }
    int lost=mirroring&&now()-last_alive>15;
    if(lost||want_reset){ LOG("%s: dropping the connection%s",lost?"nothing from the phone for 15 s while mirroring":"the library reset the connection",mirroring?" and telling the pass-through mirroring ended":"");
      want_reset=0; if(mirroring){ mirroring=0; send_end(); } raop_remove_known_connections(raop); } }
  LOG("stopping after %lu frames",frames);
  dnssd_unregister_raop(dnssd); dnssd_unregister_airplay(dnssd); raop_destroy(raop);
  if(dump)fclose(dump);
  return 0; }
