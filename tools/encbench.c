// Encoder benchmark for the dongle: how many 1280x480 H.264 frames per second can it encode in
// software, with the settings the car needs (docs/video-injection.md)?
//   encbench [-s seconds per test] [-o file.h264 (stream of the first test)] [-q (short run)]
// Draws a gauge-like screen into a YUV buffer and encodes it with x264. Three kinds of picture:
//   gauges  bars, a needle and numbers that change every frame on a fixed background (the real use)
//   still   nothing changes (the cheapest possible case)
//   busy    the whole picture moves every frame (worst case)
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <time.h>
#include <x264.h>
uint32_t x264_cpu_detect(void);   // exported by libx264, not in the public header
#define W 1280
#define H 480
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static uint8_t *Y,*U,*V;
static void rect(int x,int y,int w,int h,int yy,int uu,int vv){
  if(x<0){w+=x;x=0;} if(y<0){h+=y;y=0;} if(x+w>W)w=W-x; if(y+h>H)h=H-y; if(w<=0||h<=0)return;
  for(int j=y;j<y+h;j++)memset(Y+j*W+x,yy,w);
  for(int j=y/2;j<(y+h+1)/2;j++){memset(U+j*(W/2)+x/2,uu,(w+1)/2);memset(V+j*(W/2)+x/2,vv,(w+1)/2);}
}
// seven-segment digit, sw = stroke width
static void digit(int d,int x,int y,int w,int h,int sw,int yy,int uu,int vv){
  static const uint8_t seg[10]={0x3f,0x06,0x5b,0x4f,0x66,0x6d,0x7d,0x07,0x7f,0x6f}; int s=seg[d%10],hh=h/2;
  if(s&1)rect(x,y,w,sw,yy,uu,vv); if(s&2)rect(x+w-sw,y,sw,hh,yy,uu,vv); if(s&4)rect(x+w-sw,y+hh,sw,hh,yy,uu,vv);
  if(s&8)rect(x,y+h-sw,w,sw,yy,uu,vv); if(s&16)rect(x,y+hh,sw,hh,yy,uu,vv); if(s&32)rect(x,y,sw,hh,yy,uu,vv); if(s&64)rect(x,y+hh-sw/2,w,sw,yy,uu,vv);
}
static void number(int v,int digits,int x,int y,int w,int h,int sw,int yy,int uu,int vv){ for(int i=digits-1;i>=0;i--){digit(v%10,x+i*(w+sw*2),y,w,h,sw,yy,uu,vv);v/=10;} }
static void line(int x0,int y0,int x1,int y1,int t,int yy,int uu,int vv){ int n=abs(x1-x0)>abs(y1-y0)?abs(x1-x0):abs(y1-y0); if(n<1)n=1; for(int i=0;i<=n;i+=2)rect(x0+(x1-x0)*i/n-t/2,y0+(y1-y0)*i/n-t/2,t,t,yy,uu,vv); }
static void background(void){
  for(int j=0;j<H;j++)memset(Y+j*W,24+j/40,W); memset(U,128,W*H/4); memset(V,128,W*H/4);
  rect(40,40,520,400,40,128,128); rect(600,40,640,180,40,128,128); rect(600,260,640,180,40,128,128);      // panels
  for(int i=0;i<=8;i++){ double a=M_PI*(1.0-i/8.0); line(300+(int)(190*cos(a)),400-(int)(190*sin(a)),300+(int)(220*cos(a)),400-(int)(220*sin(a)),6,200,128,128);} // dial ticks
  for(int i=0;i<4;i++)rect(640,290+i*36,560,24,60,128,128);                                               // bar tracks
}
static void gauges(int f){
  double t=f/30.0, rpm=0.5+0.45*sin(t*1.3), spd=60+50*sin(t*0.4);
  rect(125,222,350,190,40,128,128);                                  // clear dial interior (ticks sit outside this box)
  double a=M_PI*(1.0-rpm); line(300,400,300+(int)(170*cos(a)),400-(int)(170*sin(a)),8,81,90,240);         // red needle
  rect(620,60,600,140,40,128,128); number((int)spd,3,700,70,90,120,14,235,128,128);                        // speed
  for(int i=0;i<4;i++){ int w=(int)(560*(0.5+0.4*sin(t*(0.5+0.3*i)+i))); rect(640,290+i*36,560,24,60,128,128); rect(640,290+i*36,w,24,145,54,34); number(w,3,1080,292+i*36,10,20,3,235,128,128);} // bars
}
static void busy(int f){ for(int j=0;j<H;j++)for(int i=0;i<W;i++)Y[j*W+i]=(uint8_t)(((i+f*7)>>3^(j+f*3)>>3)*29+(i*j>>7)); for(int k=0;k<W*H/4;k++){U[k]=(uint8_t)(k+f*5);V[k]=(uint8_t)(k/3+f*2);} }

typedef struct { const char*name,*preset; int deblock, scene; } Test;   // scene 0 gauges, 1 still, 2 busy
int main(int argc,char**argv){
  double secs=8; const char*out=0; int quick=0;
  for(int i=1;i<argc;i++){ if(!strcmp(argv[i],"-s")&&i+1<argc)secs=atof(argv[++i]); else if(!strcmp(argv[i],"-o")&&i+1<argc)out=argv[++i]; else if(!strcmp(argv[i],"-q"))quick=1; }
  Test tests[]={ {"gauges, fastest settings","ultrafast",0,0}, {"gauges, fastest + smoothing filter","ultrafast",1,0}, {"gauges, one step better quality","superfast",1,0},
                 {"gauges, two steps better quality","veryfast",1,0}, {"still picture, fastest","ultrafast",0,1}, {"busy picture (worst case), fastest","ultrafast",0,2} };
  int nt=sizeof tests/sizeof*tests; if(quick)nt=2;
  uint32_t cpu=x264_cpu_detect(); printf("encbench: %dx%d, x264 build %d, NEON %s, %g s per test\n",W,H,X264_BUILD,(cpu&X264_CPU_NEON)?"yes":"NO",secs);
  { FILE*f=fopen("/proc/loadavg","r"); char b[100]; if(f){ if(fgets(b,sizeof b,f))printf("load before: %s",b); fclose(f);} }
  // drawing cost alone
  { x264_picture_t p; x264_picture_alloc(&p,X264_CSP_I420,W,H); Y=p.img.plane[0];U=p.img.plane[1];V=p.img.plane[2]; background(); double a=now(); for(int f=0;f<100;f++)gauges(f); printf("drawing the gauges alone: %.2f ms per frame\n",(now()-a)*10); x264_picture_clean(&p); }
  for(int ti=0;ti<nt;ti++){ Test*t=&tests[ti];
    x264_param_t P; x264_param_default_preset(&P,t->preset,"zerolatency");
    P.i_width=W;P.i_height=H;P.i_csp=X264_CSP_I420;P.i_fps_num=30;P.i_fps_den=1;P.i_threads=1;P.b_sliced_threads=0;
    P.i_bframe=0;P.i_frame_reference=1;P.analyse.i_weighted_pred=0;P.b_cabac=1;P.analyse.b_transform_8x8=1;      // must match the phone's PPS
    P.analyse.b_psy=0;P.analyse.i_chroma_qp_offset=0;P.i_slice_count=1;P.b_aud=0;P.b_repeat_headers=1;P.b_annexb=1;
    P.i_keyint_max=300;P.i_keyint_min=300;P.i_scenecut_threshold=0;P.b_deblocking_filter=t->deblock;
    P.rc.i_rc_method=X264_RC_CRF;P.rc.f_rf_constant=26;P.i_level_idc=31;P.i_log_level=X264_LOG_ERROR;
    x264_param_apply_profile(&P,"high");
    x264_t*e=x264_encoder_open(&P); if(!e){printf("%s: encoder open failed\n",t->name);continue;}
    x264_picture_t pic,po; x264_picture_alloc(&pic,X264_CSP_I420,W,H); Y=pic.img.plane[0];U=pic.img.plane[1];V=pic.img.plane[2]; background(); gauges(0);
    FILE*fo=(out&&ti==0)?fopen(out,"wb"):0; double start=now(),tk=0,tp=0,worst=0; long bytes=0,kbytes=0; int n=0,np=0;
    while(now()-start<secs&&n<600){
      if(t->scene==0)gauges(n); else if(t->scene==2)busy(n);
      pic.i_pts=n; x264_nal_t*nal;int nn; double a=now(); int sz=x264_encoder_encode(e,&nal,&nn,&pic,&po); double d=now()-a;
      if(sz<0){printf("encode error\n");break;}
      if(sz>0&&fo)fwrite(nal[0].p_payload,1,sz,fo);
      if(n==0){tk=d;kbytes=sz;} else {tp+=d;np++;bytes+=sz;if(d>worst)worst=d;}
      n++; }
    if(fo)fclose(fo);
    if(np)printf("%-40s %5.1f frames/s  (%.0f ms each, slowest %.0f ms; first full frame %.0f ms)  %ld bytes/frame, full frame %ld bytes\n",t->name,np/tp,tp/np*1000,worst*1000,tk*1000,bytes/np,kbytes);
    else printf("%-40s only the first frame finished: %.0f ms\n",t->name,tk*1000);
    fflush(stdout); x264_picture_clean(&pic); x264_encoder_close(e);
  }
  { FILE*f=fopen("/proc/loadavg","r"); char b[100]; if(f){ if(fgets(b,sizeof b,f))printf("load after: %s",b); fclose(f);} }
  return 0;
}
