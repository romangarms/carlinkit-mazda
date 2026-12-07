// Live gauge screen for the Mazda, made on the dongle: read the engine computer through a Tactrix
// OpenPort 2.0, draw a 1280x480 picture, encode it with x264 and hand each frame to the injector (mitm -L).
//
//   gauge [-s socket, default /tmp/gauge.sock] [-f frames per second, default 10]
//         [-demo  made-up values instead of OBD]  [-o file.h264 -n frames  write a stream to a file and exit]
//
// Talks to mitm over a Unix socket. mitm -> gauge, one byte each:
//   'R' <frame_num bits> <poc bits>   run, starting with a key frame, with slice headers laid out for the phone's SPS
//   'P'                               pause (nothing is polled or encoded while CarPlay is on screen)
//   'K'                               next frame must be a key frame
// gauge -> mitm: <uint32 length> <uint8 1 if key frame> <Annex-B access unit>
//
// The car decodes what we send with the PHONE's SPS/PPS (docs/video-injection.md). The x264 settings below
// reproduce the phone's PPS exactly, and the patched x264 (tools/x264-phone-headers.patch.py) takes the two
// SPS field widths from the environment, so the slices need no rewriting.
#include "openport.h"
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <x264.h>
#include "font.h"
#define W 1280
#define H 480

// ---------------------------------------------------------------- drawing
typedef struct { uint8_t y,u,v; } Col;
static Col rgb(int r,int g,int b){ Col c; c.y=(uint8_t)(16+0.257*r+0.504*g+0.098*b); c.u=(uint8_t)(128-0.148*r-0.291*g+0.439*b); c.v=(uint8_t)(128+0.439*r-0.368*g-0.071*b); return c; }
static uint8_t *Y,*U,*V;
static void rect(int x,int y,int w,int h,Col c){
  if(x<0){w+=x;x=0;} if(y<0){h+=y;y=0;} if(x+w>W)w=W-x; if(y+h>H)h=H-y; if(w<=0||h<=0)return;
  for(int j=y;j<y+h;j++)memset(Y+j*W+x,c.y,w);
  for(int j=y/2;j<(y+h+1)/2;j++){ memset(U+j*(W/2)+x/2,c.u,(w+1)/2); memset(V+j*(W/2)+x/2,c.v,(w+1)/2); }
}
static int text_w(const Font*f,const char*s){ int w=0; for(;*s;s++)w+=f->g[*s&127].adv; return w; }
// draw text with its baseline at y; only the luma plane is touched, so text is white/grey
static int text(const Font*f,int x,int y,const char*s,int luma){
  for(;*s;s++){ const Glyph*g=&f->g[*s&127]; const unsigned char*a=f->a+g->off;
    for(int j=0;j<g->h;j++){ int py=y+g->yo+j; if(py<0||py>=H)continue;
      for(int i=0;i<g->w;i++){ int px=x+g->xo+i; if(px<0||px>=W)continue; int al=a[j*g->w+i]; if(!al)continue; uint8_t*p=Y+py*W+px; *p=(uint8_t)(*p+((luma-*p)*al)/255); } }
    x+=g->adv; }
  return x;
}
static void text_r(const Font*f,int xr,int y,const char*s,int luma){ text(f,xr-text_w(f,s),y,s,luma); }

// what the screen shows
// tile values are degrees F; NOVAL = nothing usable from the car (shown as --)
#define NOVAL (-9999)
typedef struct { int have; double boost_psi, peak_psi; int tile[4]; char status[48]; } View;
static Col BG,PANEL,OFF,VAC,GRN,AMB,RED,WHT;
#define BAR_X 60
#define BAR_Y 255
#define BAR_H 70
#define PSI_MIN (-10.0)        /* bar range; half a psi per segment */
#define PSI_MAX 25.0
#define SEGS 70
#define PX_PER_PSI (1160/(PSI_MAX-PSI_MIN))
enum { T_COOLANT, T_OIL, T_TRANS, T_IAT2 };
static const char*TILE[4]={"COOLANT","OIL","TRANS","IAT2"};
static void colors(void){ BG=rgb(8,10,14); PANEL=rgb(22,26,34); OFF=rgb(44,50,60); VAC=rgb(70,140,255); GRN=rgb(50,215,105); AMB=rgb(255,180,40); RED=rgb(255,60,50); WHT=rgb(255,255,255); }
static void background(void){
  rect(0,0,W,H,BG);
  text(&FONT_SML,60,42,"BOOST",150);
  text(&FONT_MED,612,215,"PSI",150);
  for(int p=-10;p<=25;p+=5){ char b[8]; snprintf(b,sizeof b,"%d",p); int x=BAR_X+(int)((p-PSI_MIN)*PX_PER_PSI); rect(x-1,BAR_Y+BAR_H+4,2,8,OFF); text(&FONT_SML,x-text_w(&FONT_SML,b)/2,BAR_Y+BAR_H+36,b,150); }
  for(int i=0;i<4;i++){ int x=60+i*295; rect(x,378,275,88,PANEL); text(&FONT_SML,x+14,404,TILE[i],150); }
}
static void draw(const View*v){ char b[48];
  // big number
  rect(40,92,560,132,BG);
  if(v->have)snprintf(b,sizeof b,"%.1f",v->boost_psi); else strcpy(b,"--.-");
  text_r(&FONT_BIG,596,215,b,235);
  // peak
  rect(606,92,460,50,BG);
  if(v->have){ snprintf(b,sizeof b,"PEAK %.1f",v->peak_psi); text(&FONT_MED,612,135,b,180); } else text(&FONT_MED,612,135,"PEAK --",110);
  // bar
  int vi=v->have?(int)floor((v->boost_psi-PSI_MIN)/0.5):-1000;
  for(int i=0;i<SEGS;i++){ double p=PSI_MIN+0.5*i; int lit=v->have&&((p>=0&&i<=vi&&v->boost_psi>0)||(p<0&&i>=vi&&v->boost_psi<0));
    Col c=!lit?OFF:p<0?VAC:p<18?GRN:p<22?AMB:RED; rect(BAR_X+(int)(i*1160/(double)SEGS),BAR_Y,13,BAR_H,c); }
  rect(BAR_X+(int)((0-PSI_MIN)*PX_PER_PSI)-3,BAR_Y-6,3,BAR_H+12,WHT);                       // zero line
  rect(BAR_X-6,BAR_Y-18,1176,10,BG);                                                      // peak marker strip
  if(v->have&&v->peak_psi>0.2){ int x=BAR_X+(int)((v->peak_psi-PSI_MIN)*PX_PER_PSI); if(x>BAR_X+1160)x=BAR_X+1160; rect(x-4,BAR_Y-18,8,10,WHT); }
  // tiles
  for(int i=0;i<4;i++){ int x=60+i*295; rect(x+10,414,255,48,PANEL);
    if(v->tile[i]==NOVAL)strcpy(b,"--"); else snprintf(b,sizeof b,"%d~F",v->tile[i]);
    text(&FONT_MED,x+14,456,b,v->tile[i]==NOVAL?110:235); }
  // clock, top centre. The dongle's clock is set by the phone when CarPlay connects (until then it reads 2020).
  { time_t t=time(0); struct tm*m=gmtime(&t); rect(470,8,340,50,BG);
    if(m&&m->tm_year+1900>=2024){ int h=m->tm_hour%12; if(!h)h=12; snprintf(b,sizeof b,"%d:%02d %s",h,m->tm_min,m->tm_hour<12?"AM":"PM"); text(&FONT_MED,640-text_w(&FONT_MED,b)/2,50,b,200); } }
  // status, top right
  rect(820,14,420,36,BG); text_r(&FONT_SML,1220,42,v->status,150);
}

// ---------------------------------------------------------------- engine data
// Standard OBD-II (mode 01) where the engine computer offers it, Mazda-specific (mode 22) where it does not.
// The Mazda ones come from community lists and are NOT verified for this car; each is only shown while its
// value is plausible, and the first raw answers are logged so the choice can be checked and fixed.
//
//   boost     01 0B manifold pressure (1 byte, clips at 255 kPa = ~22 psi), or wide: 01 87 / 01 70 (1/32 kPa)
//   coolant   01 05
//   oil       01 5C, else 22 1310 = (16 bit)/100 - 40 C
//   IAT2      charge air after the intercooler: 01 77 (charge air cooler temp) sensor 2 or 1, else 01 68 sensor 2
//   trans     22 1E1C from the transmission module (7E1 -> 7E9), else from the engine computer. Two scalings are
//             in circulation, (16 bit)/16 and (16 bit)/80 C; the one nearer to coolant temperature is used.
static View view; static int demo;
static int ext_pid, ext_bad, surveyed; static double map_ext=-1;
static int op_ok, ecu_ok, misses, baro=101, map_kpa=101; static double next_try, rate_t0; static long samples, rate_n; static double obd_rate;
static uint8_t sup[5][4]; static int sup_n;                                   // supported-value bitmaps for 01-20, 21-40, ...
static int has(int pid){ int r=(pid-1)/0x20, k=(pid-1)%0x20; return r<sup_n&&((sup[r][k/8]>>(7-k%8))&1); }
static int oil_src, iat2_src, trans_src, trans_div; static double coolant_c=-100; static double tile_t[4];
static void hexs(char*o,const uint8_t*b,int n){ o[0]=0; for(int i=0;i<n&&i<16;i++)sprintf(o+3*i,"%02x ",b[i]); }
static void obd_connect(void){ char ver[200];
  if(op_ok||demo||now()<next_try)return; next_try=now()+3;
  int r=op_connect(ver); if(r==0){ op_ok=1; misses=0; LOG("adapter ready: %s",ver); } else if(r!=-1)LOG("adapter found but not usable (step %d)",r);
}
static int f_from_c(double c){ return (int)lround(c*9.0/5.0+32); }
static void set_tile(int k,double c){ if(c<-40||c>215)return; view.tile[k]=f_from_c(c); tile_t[k]=now(); }
// ask once, log the raw answer; used by the survey below
static int ask(const char*what,uint32_t tx,uint32_t rx,const uint8_t*q,int qn,uint8_t*a){ char hx[60]; int n=obd_to(tx,rx,q,qn,a,200);
  if(n>0){ hexs(hx,a,n); LOG("  %-34s %03x: %s",what,tx,hx); } else if(n==-3)LOG("  %-34s %03x: refused (code %02x)",what,tx,a[0]); else LOG("  %-34s %03x: no answer",what,tx);
  return n; }
// One-time look at what this car offers. Decides where oil, IAT2, trans and wide pressure come from.
static void survey(void){ uint8_t a[64]; int n; surveyed=1; sup_n=0;
  LOG("survey of what the car offers:");
  for(int base=0;base<=0x80&&sup_n<5;base+=0x20){ const uint8_t q[]={0x01,(uint8_t)base}; n=obd(q,2,a,200); if(n<6)break; memcpy(sup[sup_n++],a+2,4); LOG("  supported values %02x-%02x: %02x %02x %02x %02x",base+1,base+0x20,a[2],a[3],a[4],a[5]); if(!(a[5]&1))break; }
  ext_pid=has(0x87)?0x87:has(0x70)?0x70:0;
  { const uint8_t q1[]={0x01,0x5C},q2[]={0x22,0x13,0x10};
    if(has(0x5C)&&ask("oil temp, standard (01 5C)",0x7E0,0x7E8,q1,2,a)>=3)oil_src=1;
    n=ask("oil temp, Mazda (22 1310)",0x7E0,0x7E8,q2,3,a); if(!oil_src&&n>=5)oil_src=2; }
  { const uint8_t q1[]={0x01,0x77},q2[]={0x01,0x68},q3[]={0x22,0xF4,0x77},q4[]={0x22,0xF4,0x46},q5[]={0x01,0x0F};
    ask("intake air temp (01 0F)",0x7E0,0x7E8,q5,2,a);
    if(has(0x77)&&(n=ask("charge air cooler temp (01 77)",0x7E0,0x7E8,q1,2,a))>=4)iat2_src=(n>=5&&(a[2]&2))?2:1;
    if(has(0x68)&&(n=ask("intake air temp sensors (01 68)",0x7E0,0x7E8,q2,2,a))>=5&&!iat2_src&&(a[2]&2))iat2_src=3;
    ask("charge air cooler temp, Mazda (22 F477)",0x7E0,0x7E8,q3,3,a); ask("boosted air temp, Mazda (22 F446)",0x7E0,0x7E8,q4,3,a); }
  { const uint8_t q[]={0x22,0x1E,0x1C};
    if(ask("trans fluid temp (22 1E1C), trans module",0x7E1,0x7E9,q,3,a)>=5)trans_src=1;
    n=ask("trans fluid temp (22 1E1C), engine computer",0x7E0,0x7E8,q,3,a); if(!trans_src&&n>=5)trans_src=2; }
  { const uint8_t q1[]={0x01,0x70},q2[]={0x01,0x87},q3[]={0x22,0xF4,0x70},q4[]={0x01,0x33};
    if(has(0x70))ask("boost pressure control (01 70)",0x7E0,0x7E8,q1,2,a); if(has(0x87))ask("manifold pressure, wide (01 87)",0x7E0,0x7E8,q2,2,a);
    ask("manifold pressure, Mazda (22 F470)",0x7E0,0x7E8,q3,3,a); ask("barometer (01 33)",0x7E0,0x7E8,q4,2,a); }
  LOG("using: wide pressure %s; oil %s; IAT2 %s; trans %s",ext_pid==0x87?"PID 87":ext_pid==0x70?"PID 70":"none (clips at 255 kPa)",
      oil_src==1?"01 5C":oil_src==2?"22 1310":"none", iat2_src==1?"01 77 sensor 1":iat2_src==2?"01 77 sensor 2":iat2_src==3?"01 68 sensor 2":"none", trans_src==1?"22 1E1C at 7E1":trans_src==2?"22 1E1C at 7E0":"none");
}
static void lost(void){ LOG("lost the adapter (USB); will look for it again"); close(fd); fd=-1; op_ok=ecu_ok=0; view.have=0; }
static void obd_step(int frame){ uint8_t a[64]; int n;
  for(int k=0;k<4;k++)if(view.tile[k]!=NOVAL&&!demo&&now()-tile_t[k]>6)view.tile[k]=NOVAL;          // stale -> "--"
  if(demo){ double t=frame/10.0; map_kpa=(int)(101+(95*sin(t*0.7)+30*sin(t*2.1))*(sin(t*0.13)>-0.3)); if(map_kpa<25)map_kpa=25; if(map_kpa>250)map_kpa=250;
    view.have=1; view.tile[T_COOLANT]=192; view.tile[T_OIL]=205; view.tile[T_TRANS]=188; view.tile[T_IAT2]=(int)(96+14*sin(t*0.3)); strcpy(view.status,"DEMO VALUES"); goto calc; }
  obd_connect();
  if(!op_ok){ view.have=0; strcpy(view.status,"NO OBD ADAPTER"); return; }
  { const uint8_t q[]={0x01,0x0B}; n=obd(q,2,a,80); }
  if(n==-9){ lost(); return; }
  if(n>=3){ map_kpa=a[2]; if(!ecu_ok)LOG("engine computer is answering"); ecu_ok=1; misses=0; samples++; rate_n++; }
  else if(++misses>12){ if(ecu_ok)LOG("engine computer stopped answering"); ecu_ok=0; }
  if(!ecu_ok){ view.have=0; strcpy(view.status,"ENGINE COMPUTER SILENT"); return; }
  if(!surveyed)survey();
  if(ext_pid&&!ext_bad){ const uint8_t q[]={0x01,(uint8_t)ext_pid}; int m=obd(q,2,a,60); double v=-1;
    if(m==-9){ lost(); return; }
    if(ext_pid==0x87&&m>=5)v=(a[3]*256+a[4])/32.0; else if(ext_pid==0x70&&m>=7)v=(a[5]*256+a[6])/32.0;
    if(v>=0){ static int disagree; if(map_kpa<245&&fabs(v-map_kpa)>12){ if(++disagree>5){ ext_bad=1; map_ext=-1; LOG("PID %02x disagrees with PID 0B (%.1f vs %d kPa); ignoring it",ext_pid,v,map_kpa); } } else { disagree=0; map_ext=v; } } }
  { static int turn; int k=turn++%5;                     // one slow value per frame: coolant, oil, trans, IAT2, barometer
    if(k==0){ const uint8_t q[]={0x01,0x05}; n=obd(q,2,a,60); if(n>=3){ coolant_c=a[2]-40; set_tile(T_COOLANT,coolant_c); } }
    else if(k==1&&oil_src){ if(oil_src==1){ const uint8_t q[]={0x01,0x5C}; n=obd(q,2,a,60); if(n>=3)set_tile(T_OIL,a[2]-40); }
                            else { const uint8_t q[]={0x22,0x13,0x10}; n=obd(q,3,a,60); if(n>=5)set_tile(T_OIL,(a[3]*256+a[4])/100.0-40); } }
    else if(k==2&&trans_src){ const uint8_t q[]={0x22,0x1E,0x1C}; n=trans_src==1?obd_to(0x7E1,0x7E9,q,3,a,60):obd(q,3,a,60);
      if(n>=5){ int raw=(int16_t)(a[3]<<8|a[4]); double c16=raw/16.0,c80=raw/80.0;
        if(!trans_div&&coolant_c>-50){ trans_div=fabs(c16-coolant_c)<=fabs(c80-coolant_c)?16:80; LOG("trans temp raw %d: /16 = %.0f C, /80 = %.0f C, coolant %.0f C -> using /%d",raw,c16,c80,coolant_c,trans_div); }
        if(trans_div)set_tile(T_TRANS,trans_div==16?c16:c80); } }
    else if(k==3&&iat2_src){ const uint8_t q[]={0x01,(uint8_t)(iat2_src==3?0x68:0x77)}; n=obd(q,2,a,60); if(n>=5&&iat2_src!=1)set_tile(T_IAT2,a[4]-40); else if(n>=4&&iat2_src==1)set_tile(T_IAT2,a[3]-40); }
    else if(k==4&&(turn/5)%20==1){ const uint8_t q[]={0x01,0x33}; n=obd(q,2,a,60); if(n>=3&&a[2]>60&&a[2]<110)baro=a[2]; }
    else n=0;
    if(n==-9){ lost(); return; } }
  view.have=1;
  if(now()-rate_t0>=2){ obd_rate=rate_n/(now()-rate_t0); rate_t0=now(); rate_n=0; }
  snprintf(view.status,sizeof view.status,"OBD %.0f/s%s",obd_rate,map_ext<0&&map_kpa>=254?"  SENSOR AT LIMIT":"");
calc:
  view.boost_psi=((map_ext>=0&&!demo?map_ext:map_kpa)-baro)*0.145038; if(view.boost_psi>view.peak_psi)view.peak_psi=view.boost_psi;
}

// ---------------------------------------------------------------- encoder
static x264_t*enc; static x264_picture_t pic; static int have_pic, fn_bits=12, poc_bits=13;
static int enc_open(int fnb,int pocb){ char b[8];
  if(enc){ x264_encoder_close(enc); enc=0; }
  snprintf(b,sizeof b,"%d",fnb); setenv("X264_FRAME_NUM_BITS",b,1); snprintf(b,sizeof b,"%d",pocb); setenv("X264_POC_LSB_BITS",b,1);
  x264_param_t P; x264_param_default_preset(&P,"ultrafast","zerolatency");
  P.i_width=W;P.i_height=H;P.i_csp=X264_CSP_I420;P.i_fps_num=30;P.i_fps_den=1;P.i_threads=1;P.b_sliced_threads=0;
  P.i_bframe=0;P.i_frame_reference=1;P.analyse.i_weighted_pred=0;P.b_cabac=1;P.analyse.b_transform_8x8=1;      // these five decide the PPS
  P.analyse.b_psy=0;P.analyse.i_chroma_qp_offset=0;P.i_slice_count=1;P.b_aud=0;P.b_repeat_headers=1;P.b_annexb=1;
  P.i_keyint_max=X264_KEYINT_MAX_INFINITE;P.i_scenecut_threshold=0;P.b_deblocking_filter=0;
  P.b_stitchable=1;                                   // fixes pic_init_qp at 26 (the phone's value) whatever the quality setting
  P.rc.i_rc_method=X264_RC_CRF;P.rc.f_rf_constant=24;P.i_level_idc=31;P.i_log_level=X264_LOG_ERROR;
  x264_param_apply_profile(&P,"high");
  enc=x264_encoder_open(&P); if(!enc){ LOG("x264 would not open"); return -1; }
  if(!have_pic){ x264_picture_alloc(&pic,X264_CSP_I420,W,H); have_pic=1; Y=pic.img.plane[0];U=pic.img.plane[1];V=pic.img.plane[2]; colors(); background(); }
  fn_bits=fnb; poc_bits=pocb; LOG("encoder open: frame_num %d bits, picture order count %d bits",fnb,pocb); return 0;
}
static int wr(int s,const void*b,size_t n){ const char*p=b; while(n){ ssize_t r=write(s,p,n); if(r<0){ if(errno==EINTR)continue; return -1; } p+=r; n-=r; } return 0; }

int main(int argc,char**argv){ const char*sp="/tmp/gauge.sock",*out=0; double fps=10; int nframes=100;
  t0=now(); setvbuf(stdout,0,_IOLBF,0); signal(SIGPIPE,SIG_IGN);
  for(int i=1;i<argc;i++){ if(!strcmp(argv[i],"-s")&&i+1<argc)sp=argv[++i]; else if(!strcmp(argv[i],"-f")&&i+1<argc)fps=atof(argv[++i]); else if(!strcmp(argv[i],"-demo"))demo=1;
    else if(!strcmp(argv[i],"-o")&&i+1<argc)out=argv[++i]; else if(!strcmp(argv[i],"-n")&&i+1<argc)nframes=atoi(argv[++i]); }
  if(fps<1)fps=1; if(fps>30)fps=30;
  for(int k=0;k<4;k++)view.tile[k]=NOVAL;
  LOG("gauge starting: %g frames/s%s",fps,demo?", demo values":"");
  int sock=-1, running=0, need_key=1, frame=0; FILE*fo=0;
  if(out){ fo=fopen(out,"wb"); if(!fo||enc_open(fn_bits,poc_bits))return 1; running=1; }
  double st_t=now(), st_enc=0; int st_n=0; rate_t0=now();
  for(;;){
    if(!fo){
      if(sock<0){ sock=socket(AF_UNIX,SOCK_STREAM,0); struct sockaddr_un a; memset(&a,0,sizeof a); a.sun_family=AF_UNIX; strncpy(a.sun_path,sp,sizeof a.sun_path-1);
        if(connect(sock,(struct sockaddr*)&a,sizeof a)){ close(sock); sock=-1; obd_connect(); sleep(1); continue; }
        LOG("connected to the injector at %s; waiting to be shown",sp); running=0; }
      struct pollfd p={sock,POLLIN,0}; int pr=poll(&p,1,running?0:1000);
      if(pr>0){ uint8_t c; if(read(sock,&c,1)!=1){ LOG("injector went away"); close(sock); sock=-1; running=0; continue; }
        if(c=='R'){ uint8_t b[2]; if(read(sock,b,2)!=2){ close(sock); sock=-1; running=0; continue; }
          if(!enc||b[0]!=fn_bits||b[1]!=poc_bits){ if(enc_open(b[0],b[1])){ sleep(1); continue; } }
          running=1; need_key=1; st_t=now(); st_enc=0; st_n=0; rate_t0=now(); rate_n=0; LOG("shown"); }
        else if(c=='P'){ if(running)LOG("hidden"); running=0; }
        else if(c=='K')need_key=1; }
      if(!running){ obd_connect(); continue; }
    }
    double fs=now();
    obd_step(frame); draw(&view);
    pic.i_pts=frame; pic.i_type=need_key?X264_TYPE_IDR:X264_TYPE_AUTO;
    x264_nal_t*nal; int nn; x264_picture_t po; double e0=now(); int sz=x264_encoder_encode(enc,&nal,&nn,&pic,&po); st_enc+=now()-e0; st_n++;
    if(sz<0){ LOG("encode error"); sleep(1); continue; }
    if(sz>0){ int key=po.b_keyframe; if(key)need_key=0;
      if(fo)fwrite(nal[0].p_payload,1,sz,fo);
      else { uint8_t h[5]; uint32_t l=sz; memcpy(h,&l,4); h[4]=key; if(wr(sock,h,5)||wr(sock,nal[0].p_payload,sz)){ LOG("injector went away"); close(sock); sock=-1; running=0; continue; } } }
    frame++;
    if(fo&&frame>=nframes){ fclose(fo); LOG("wrote %d frames to %s, %.0f ms per frame to encode",frame,out,st_enc/st_n*1000); return 0; }
    if(now()-st_t>=10){ LOG("%.1f frames/s, encode %.0f ms each; boost %+.1f psi (manifold %d kPa, wide %.1f, barometer %d); F: coolant %d oil %d trans %d iat2 %d; %ld OBD readings, %s",st_n/(now()-st_t),st_enc/st_n*1000,view.boost_psi,map_kpa,map_ext,baro,view.tile[0],view.tile[1],view.tile[2],view.tile[3],samples,view.status); st_t=now(); st_enc=0; st_n=0; }
    double left=fs+1.0/fps-now(); if(left>0&&!fo)usleep((useconds_t)(left*1e6));
  }
}
