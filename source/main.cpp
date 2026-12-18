//=====================================================================
// DARK LEGACY: BROTHERS OF THE FALLEN (PSL1GHT PS3)
// CHUNK 1/5: Platform headers, Native RSX Video Buffers, Math & Input
//=====================================================================
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <malloc.h>
#include <sys/time.h>
#include <io/pad.h>
#include <sysutil/video.h>
#include <rsx/gcm_sys.h>
#include <rsx/rsx.h>

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
typedef unsigned long long u64;
typedef int            s32;
typedef float          f32;

#define SCR_W 1280
#define SCR_H 720
#define REN_W 640
#define REN_H 360
#define PI 3.14159265358979323846f
#define RGBA(r,g,b,a) ((((u32)(r))<<24)|(((u32)(g))<<16)|(((u32)(b))<<8)|((u32)(a)))

//---------------- POSIX high-precision timer ----------------
static u64 NowUs(void){
  struct timeval tv;
  gettimeofday(&tv, NULL);
  return (u64)tv.tv_sec * 1000000ULL + (u64)tv.tv_usec;
}

//---------------- native RSX video framebuffer ----------------
static gcmContextData* g_context = NULL;
static u32* g_framebuffers[2] = {NULL, NULL};
static u32 g_fb_offset[2] = {0, 0};
static int g_cur_fb = 0;
static u32 g_real_w = SCR_W, g_real_h = SCR_H;

static u32 g_pixbuf[REN_W * REN_H];
static f32 g_zbuf[REN_W * REN_H];

static void GpuInit(void){
  videoState state;
  if(videoGetState(0, 0, &state) == 0){
    videoResolution res;
    if(videoGetResolution(state.displayMode.resolution, &res) == 0){
      g_real_w = res.width;
      g_real_h = res.height;
    }
    videoConfiguration config;
    memset(&config, 0, sizeof(videoConfiguration));
    config.resolution = state.displayMode.resolution;
    config.format = VIDEO_BUFFER_FORMAT_XRGB;
    config.pitch = g_real_w * 4;
    config.aspect = state.displayMode.aspect;
    videoConfigure(0, &config, NULL, 0);
  }

  void* host_addr = memalign(1024*1024, 1024*1024);
  if(host_addr) g_context = rsxInit(0x10000, 1024*1024, host_addr);

  u32 fb_size = g_real_w * g_real_h * 4;
  for(int i = 0; i < 2; i++){
    g_framebuffers[i] = (u32*)rsxMemalign(64, fb_size);
    if(g_framebuffers[i]){
      rsxAddressToOffset(g_framebuffers[i], &g_fb_offset[i]);
      gcmSetDisplayBuffer(i, g_fb_offset[i], g_real_w * 4, g_real_w, g_real_h);
    }
  }
  gcmResetFlipStatus();
}

static void GpuFlip(void){
  if(g_framebuffers[g_cur_fb]){
    u32* dst = g_framebuffers[g_cur_fb];
    // 2x upscale render buffer to native 720p display buffer
    for(int y = 0; y < REN_H; y++){
      const u32* src_row = &g_pixbuf[y * REN_W];
      u32* dst_row0 = &dst[(y * 2) * g_real_w];
      u32* dst_row1 = &dst[(y * 2 + 1) * g_real_w];
      for(int x = 0; x < REN_W; x++){
        u32 c = src_row[x];
        int dx = x * 2;
        dst_row0[dx] = c;   dst_row0[dx+1] = c;
        dst_row1[dx] = c;   dst_row1[dx+1] = c;
      }
    }
  }
  if(g_context){
    while(gcmGetFlipStatus() != 0){}
    gcmResetFlipStatus();
    gcmSetFlip(g_context, g_cur_fb);
    rsxFlushBuffer(g_context);
    gcmSetWaitFlip(g_context);
    g_cur_fb ^= 1;
  }
}

//---------------- 3D math ----------------
struct V3{ f32 x,y,z; };
static inline V3 v3(f32 x,f32 y,f32 z){ V3 r={x,y,z}; return r; }
static inline V3 v3add(V3 a,V3 b){ return v3(a.x+b.x,a.y+b.y,a.z+b.z); }
static inline V3 v3sub(V3 a,V3 b){ return v3(a.x-b.x,a.y-b.y,a.z-b.z); }
static inline V3 v3scale(V3 a,f32 s){ return v3(a.x*s,a.y*s,a.z*s); }
static inline f32 v3dot(V3 a,V3 b){ return a.x*b.x+a.y*b.y+a.z*b.z; }
static inline f32 v3len(V3 a){ return sqrtf(v3dot(a,a)); }
static inline V3 v3norm(V3 a){ f32 l=v3len(a); return l>1e-4f? v3scale(a,1.0f/l):v3(0,0,0); }
static inline f32 v3dist(V3 a,V3 b){ return v3len(v3sub(a,b)); }
static inline f32 v3distXZ(V3 a,V3 b){ f32 dx=a.x-b.x,dz=a.z-b.z; return sqrtf(dx*dx+dz*dz); }
static inline f32 clampf(f32 v,f32 lo,f32 hi){ return v<lo?lo:(v>hi?hi:v); }
static inline f32 lerpf(f32 a,f32 b,f32 t){ return a+(b-a)*t; }
static inline f32 angleLerp(f32 a,f32 b,f32 t){
  f32 d=b-a; while(d>PI) d-=2.0f*PI; while(d<-PI) d+=2.0f*PI; return a+d*t;
}
static inline V3 fwdFromYaw(f32 yaw){ return v3(sinf(yaw),0,cosf(yaw)); }

struct M4{ f32 m[16]; };
static M4 m4ident(void){
  M4 r; memset(&r,0,sizeof(r)); r.m[0]=r.m[5]=r.m[10]=r.m[15]=1.0f; return r;
}
static M4 m4mul(M4 a,M4 b){
  M4 r;
  for(int c=0;c<4;c++) for(int w=0;w<4;w++){
    f32 s=0; for(int k=0;k<4;k++) s+=a.m[k*4+w]*b.m[c*4+k];
    r.m[c*4+w]=s;
  }
  return r;
}
static M4 m4persp(f32 fovy,f32 aspect,f32 zn,f32 zf){
  M4 r; memset(&r,0,sizeof(r));
  f32 f=1.0f/tanf(fovy*0.5f);
  r.m[0]=f/aspect; r.m[5]=f;
  r.m[10]=(zf+zn)/(zn-zf); r.m[11]=-1.0f; r.m[14]=(2.0f*zf*zn)/(zn-zf);
  return r;
}
static M4 m4ndcRemap(f32 sx,f32 sy,f32 ox,f32 oy){
  M4 r=m4ident(); r.m[0]=sx; r.m[5]=sy; r.m[12]=ox; r.m[13]=oy; return r;
}
static M4 m4lookAt(V3 eye,V3 at,V3 up){
  V3 f=v3norm(v3sub(at,eye));
  V3 s=v3norm(v3(f.y*up.z-f.z*up.y, f.z*up.x-f.x*up.z, f.x*up.y-f.y*up.x));
  V3 u=v3(s.y*f.z-s.z*f.y, s.z*f.x-s.x*f.z, s.x*f.y-s.y*f.x);
  M4 r=m4ident();
  r.m[0]=s.x;  r.m[4]=s.y;  r.m[8]=s.z;
  r.m[1]=u.x;  r.m[5]=u.y;  r.m[9]=u.z;
  r.m[2]=-f.x; r.m[6]=-f.y; r.m[10]=-f.z;
  r.m[12]=-v3dot(s,eye); r.m[13]=-v3dot(u,eye); r.m[14]=v3dot(f,eye);
  return r;
}

//---------------- RNG ----------------
static u32 g_rng=12345;
static void rngSeed(u32 s){ g_rng = s? s:1; }
static u32 rngU(void){ g_rng^=g_rng<<13; g_rng^=g_rng>>17; g_rng^=g_rng<<5; return g_rng; }
static f32 rngF(void){ return (rngU()&0xFFFFFF)/16777216.0f; }
static f32 rngRange(f32 a,f32 b){ return a+(b-a)*rngF(); }
static int  rngInt(int a,int b){ return a+(int)(rngU()%(u32)(b-a+1)); }

//---------------- input ----------------
#define PB_CROSS  0x0001
#define PB_CIRCLE 0x0002
#define PB_SQUARE 0x0004
#define PB_TRI    0x0008
#define PB_L1     0x0010
#define PB_R1     0x0020
#define PB_L2     0x0040
#define PB_R2     0x0080
#define PB_START  0x0100
#define PB_SELECT 0x0200
#define PB_UP     0x1000
#define PB_DOWN   0x2000
#define PB_LEFT   0x4000
#define PB_RIGHT  0x8000

struct PadState{ bool connected; u16 btn, prev; f32 lx,ly,rx,ry; };
static PadState P[2];

static f32 anaNorm(int v){
  f32 f=((f32)v-128.0f)/128.0f;
  if(fabsf(f)<0.18f) f=0;
  return clampf(f,-1.0f,1.0f);
}
static void PadInit(void){ ioPadInit(7); }
static void PadPoll(void){
  padInfo info; ioPadGetInfo(&info);
  for(int i=0;i<2;i++){
    P[i].prev=P[i].btn; P[i].btn=0; P[i].connected=false;
    if(info.status[i]){
      padData d;
      if(ioPadGetData(i,&d)==0 && d.len>0){
        P[i].connected=true;
        if(d.BTN_CROSS)    P[i].btn|=PB_CROSS;
        if(d.BTN_CIRCLE)   P[i].btn|=PB_CIRCLE;
        if(d.BTN_SQUARE)   P[i].btn|=PB_SQUARE;
        if(d.BTN_TRIANGLE) P[i].btn|=PB_TRI;
        if(d.BTN_L1)       P[i].btn|=PB_L1;
        if(d.BTN_R1)       P[i].btn|=PB_R1;
        if(d.BTN_L2)       P[i].btn|=PB_L2;
        if(d.BTN_R2)       P[i].btn|=PB_R2;
        if(d.BTN_START)    P[i].btn|=PB_START;
        if(d.BTN_SELECT)   P[i].btn|=PB_SELECT;
        if(d.BTN_UP)       P[i].btn|=PB_UP;
        if(d.BTN_DOWN)     P[i].btn|=PB_DOWN;
        if(d.BTN_LEFT)     P[i].btn|=PB_LEFT;
        if(d.BTN_RIGHT)    P[i].btn|=PB_RIGHT;
        P[i].lx= anaNorm(d.ANA_L_H);
        P[i].ly=-anaNorm(d.ANA_L_V);
        P[i].rx= anaNorm(d.ANA_R_H);
        P[i].ry=-anaNorm(d.ANA_R_V);
      }
    }
  }
}
static bool padDown(int i,u16 b){ return (P[i].btn&b)!=0; }
static bool padHit (int i,u16 b){ return (P[i].btn&b)&&!(P[i].prev&b); }
static bool padAnyHit(u16 b){ return padHit(0,b)||padHit(1,b); }

//---------------- shared config & game state ----------------
enum GameState{ GS_TITLE, GS_PLAY, GS_DEAD, GS_PAUSE, GS_VICTORY };
enum WorldID{ W_FORGOTTEN=0, W_FROZEN, W_BURNING, W_HAUNTED, W_LOSTCITY, W_DEVIL, W_COUNT };
enum EnemyClass{ EC_NORMAL=0, EC_FAST, EC_HEAVY, EC_RANGED, EC_ELITE, EC_MINIBOSS, EC_BOSS };
enum Ability{ AB_DASH=0, AB_SPIN, AB_QUAKE, AB_HEALPULSE, AB_COUNT };

#define LEVELS_PER_WORLD 5
#define MAX_ENEMIES     48
#define MAX_PARTICLES   512
#define MAX_PROPS       320
#define MAX_PICKUPS     64
#define MAX_PROJECTILES 64
#define MAX_COLS        256
#define MAX_WAYPOINTS   24

struct Config{
  int players;
  int lowDetail;
  int splitVertical;
  f32 camDist, camHeight;
};
static Config CFG = { 1, 0, 0, 12.0f, 7.0f };

struct GameShared{
  int state;
  int world, level;
  int round, roundsTotal;
  int bossActive;
  f32 timeOfDay;
  f32 fpsAvg; int fpsLowStreak;
};
static GameShared G = { GS_TITLE, 0,0, 0,0, 0, 0.35f, 60.0f,0 };

static f32 DiffScale(void){
  return 1.0f + G.world*0.35f + G.level*0.12f + (CFG.players-1)*0.45f;
}
static u32 LevelSeed(int w,int l){
  return 0x9E3779B9u ^ (u32)(w*7919 + l*104729 + 13);
}

void Burst(V3 p,u32 col,int n,f32 spd);
void SpawnPickup(int type,V3 pos);
bool SolidAt(V3 p,f32 r);
V3   LevelSpawnPoint(int player);
//=====================================================================
// CHUNK 2/5: Software 3D Rasterizer, Primitives, HUD & Font Engine
//=====================================================================
static M4 g_proj[2], g_viewM[2];
static int g_curView = 0;

static u32 Shade(u32 c,f32 f){
  u32 a=c&0xFF, r=(c>>24)&0xFF, g=(c>>16)&0xFF, b=(c>>8)&0xFF;
  r=(u32)clampf(r*f,0,255); g=(u32)clampf(g*f,0,255); b=(u32)clampf(b*f,0,255);
  return (r<<24)|(g<<16)|(b<<8)|a;
}
static u32 MixCol(u32 a,u32 b,f32 t){
  f32 ia=1.0f-t;
  u32 r =(u32)(((a>>24)&0xFF)*ia + ((b>>24)&0xFF)*t);
  u32 g =(u32)(((a>>16)&0xFF)*ia + ((b>>16)&0xFF)*t);
  u32 bl=(u32)(((a>>8 )&0xFF)*ia + ((b>>8 )&0xFF)*t);
  u32 al=(u32)(( a     &0xFF)*ia + ( b     &0xFF)*t);
  return (r<<24)|(g<<16)|(bl<<8)|al;
}

static void RasterTriangle(V3 v0, V3 v1, V3 v2, u32 col, bool alpha){
  f32 minX=fminf(v0.x, fminf(v1.x, v2.x));
  f32 maxX=fmaxf(v0.x, fmaxf(v1.x, v2.x));
  f32 minY=fminf(v0.y, fminf(v1.y, v2.y));
  f32 maxY=fmaxf(v0.y, fmaxf(v1.y, v2.y));

  int x0=(int)clampf(minX, 0, REN_W-1);
  int x1=(int)clampf(maxX+1.0f, 0, REN_W-1);
  int y0=(int)clampf(minY, 0, REN_H-1);
  int y1=(int)clampf(maxY+1.0f, 0, REN_H-1);

  f32 denom=(v1.y - v2.y)*(v0.x - v2.x) + (v2.x - v1.x)*(v0.y - v2.y);
  if(fabsf(denom) < 1e-5f) return;
  f32 invDenom=1.0f/denom;

  for(int y=y0; y<=y1; y++){
    f32 py=(f32)y + 0.5f;
    int rowIdx=y*REN_W;
    for(int x=x0; x<=x1; x++){
      f32 px=(f32)x + 0.5f;
      f32 w0=((v1.y - v2.y)*(px - v2.x) + (v2.x - v1.x)*(py - v2.y)) * invDenom;
      f32 w1=((v2.y - v0.y)*(px - v2.x) + (v0.x - v2.x)*(py - v2.y)) * invDenom;
      f32 w2=1.0f - w0 - w1;
      if(w0>=0 && w1>=0 && w2>=0){
        f32 z=w0*v0.z + w1*v1.z + w2*v2.z;
        int idx=rowIdx+x;
        if(z < g_zbuf[idx]){
          if(!alpha) g_zbuf[idx]=z;
          g_pixbuf[idx] = alpha? MixCol(g_pixbuf[idx], col, (col&0xFF)/255.0f) : col;
        }
      }
    }
  }
}

static void DrawTriangle3D(V3 a, V3 b, V3 c, u32 col, bool alpha){
  M4 mat = m4mul(g_proj[g_curView], g_viewM[g_curView]);
  V3 pts[3]={a,b,c};
  V3 scr[3];
  for(int i=0;i<3;i++){
    f32 x=pts[i].x*mat.m[0] + pts[i].y*mat.m[4] + pts[i].z*mat.m[8] + mat.m[12];
    f32 y=pts[i].x*mat.m[1] + pts[i].y*mat.m[5] + pts[i].z*mat.m[9] + mat.m[13];
    f32 z=pts[i].x*mat.m[2] + pts[i].y*mat.m[6] + pts[i].z*mat.m[10] + mat.m[14];
    f32 w=pts[i].x*mat.m[3] + pts[i].y*mat.m[7] + pts[i].z*mat.m[11] + mat.m[15];
    if(w<=0.1f) return;
    f32 invW=1.0f/w;
    scr[i]=v3((x*invW*0.5f + 0.5f)*REN_W, (1.0f - (y*invW*0.5f + 0.5f))*REN_H, z*invW);
  }
  RasterTriangle(scr[0], scr[1], scr[2], col, alpha);
}

static const int BOXTRI[12][3]={ {0,1,2},{0,2,3},{4,6,5},{4,5,7},{0,4,5},{0,5,1},
  {2,6,7},{2,7,3},{0,3,7},{0,7,4},{1,5,6},{1,6,2} };
static const f32 BOXSIDE[12]={0.9f,0.9f, 0.75f,0.75f, 0.85f,0.85f, 0.7f,0.7f, 1.0f,1.0f, 0.55f,0.55f};

void DrawBox(V3 c,V3 sz,u32 col){
  V3 v[8]; f32 hx=sz.x*0.5f,hy=sz.y*0.5f,hz=sz.z*0.5f;
  for(int i=0;i<8;i++) v[i]=v3(c.x+((i&1)?hx:-hx), c.y+((i&2)?hy:-hy), c.z+((i&4)?hz:-hz));
  for(int t=0;t<12;t++) DrawTriangle3D(v[BOXTRI[t][0]],v[BOXTRI[t][1]],v[BOXTRI[t][2]],Shade(col,BOXSIDE[t]),false);
}
void DrawBoxRot(V3 c,V3 sz,f32 yaw,u32 col){
  V3 v[8]; f32 hx=sz.x*0.5f,hy=sz.y*0.5f,hz=sz.z*0.5f, cs=cosf(yaw),sn=sinf(yaw);
  for(int i=0;i<8;i++){
    f32 x=((i&1)?hx:-hx), z=((i&4)?hz:-hz);
    v[i]=v3(c.x+x*cs-z*sn, c.y+((i&2)?hy:-hy), c.z+x*sn+z*cs);
  }
  for(int t=0;t<12;t++) DrawTriangle3D(v[BOXTRI[t][0]],v[BOXTRI[t][1]],v[BOXTRI[t][2]],Shade(col,BOXSIDE[t]),false);
}
void DrawCylinder(V3 c,f32 r,f32 h,u32 col){
  int seg=CFG.lowDetail? 6:8;
  f32 y0=c.y, y1=c.y+h;
  for(int i=0;i<seg;i++){
    f32 a0=(f32)i/seg*2*PI, a1=(f32)(i+1)/seg*2*PI;
    V3 p0=v3(c.x+cosf(a0)*r,y0,c.z+sinf(a0)*r), p1=v3(c.x+cosf(a1)*r,y0,c.z+sinf(a1)*r);
    V3 p2=v3(c.x+cosf(a1)*r,y1,c.z+sinf(a1)*r), p3=v3(c.x+cosf(a0)*r,y1,c.z+sinf(a0)*r);
    u32 sc=Shade(col,0.7f+0.3f*sinf((a0+a1)*0.5f));
    DrawTriangle3D(p0,p1,p2,sc,false); DrawTriangle3D(p0,p2,p3,sc,false);
    DrawTriangle3D(v3(c.x,y1,c.z),p3,p2,col,false);
  }
}
void DrawGroundQuad(V3 c,f32 w,f32 d,u32 col){
  V3 a=v3(c.x-w*0.5f,c.y,c.z-d*0.5f), b=v3(c.x+w*0.5f,c.y,c.z-d*0.5f);
  V3 e=v3(c.x+w*0.5f,c.y,c.z+d*0.5f), f=v3(c.x-w*0.5f,c.y,c.z+d*0.5f);
  DrawTriangle3D(a,b,e,col,false); DrawTriangle3D(a,e,f,col,false);
}
void DrawGroundQuadA(V3 c,f32 w,f32 d,u32 col){
  V3 a=v3(c.x-w*0.5f,c.y,c.z-d*0.5f), b=v3(c.x+w*0.5f,c.y,c.z-d*0.5f);
  V3 e=v3(c.x+w*0.5f,c.y,c.z+d*0.5f), f=v3(c.x-w*0.5f,c.y,c.z+d*0.5f);
  DrawTriangle3D(a,b,e,col,true); DrawTriangle3D(a,e,f,col,true);
}

static void FillRect2D(f32 x, f32 y, f32 w, f32 h, u32 col){
  int x0=(int)clampf(x*0.5f, 0, REN_W-1);
  int x1=(int)clampf((x+w)*0.5f, 0, REN_W-1);
  int y0=(int)clampf(y*0.5f, 0, REN_H-1);
  int y1=(int)clampf((y+h)*0.5f, 0, REN_H-1);
  for(int r=y0; r<=y1; r++){
    int row=r*REN_W;
    for(int c=x0; c<=x1; c++){
      g_pixbuf[row+c]=col;
    }
  }
}

static const u8 FONT[48][7]={
 {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},{0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
 {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},{0x1E,0x11,0x11,0x11,0x11,0x11,0x1E},
 {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},{0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
 {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F},{0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
 {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E},{0x07,0x02,0x02,0x02,0x02,0x12,0x0C},
 {0x11,0x12,0x14,0x18,0x14,0x12,0x11},{0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
 {0x11,0x1B,0x15,0x15,0x11,0x11,0x11},{0x11,0x19,0x15,0x13,0x11,0x11,0x11},
 {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},{0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
 {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D},{0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
 {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},{0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
 {0x11,0x11,0x11,0x11,0x11,0x11,0x0E},{0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
 {0x11,0x11,0x11,0x15,0x15,0x1B,0x11},{0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
 {0x11,0x11,0x0A,0x04,0x04,0x04,0x04},{0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},
 {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E},{0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
 {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F},{0x0E,0x11,0x01,0x06,0x01,0x11,0x0E},
 {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},{0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
 {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E},{0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
 {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},{0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
 {0,0,0,0,0,0,0},{0,0,0,0x1F,0,0,0},{0,0,0,0,0,0x0C,0x0C},{0,0x0C,0x0C,0,0x0C,0x0C,0},
 {0x04,0x04,0x04,0x04,0x04,0,0x04},{0x01,0x02,0x02,0x04,0x08,0x08,0x10},
 {0x19,0x1A,0x02,0x04,0x08,0x0B,0x13},{0,0x04,0x04,0x0E,0x04,0x04,0},
 {0x04,0x04,0x08,0,0,0,0},{0x02,0x04,0x08,0x08,0x08,0x04,0x02},{0x08,0x04,0x02,0x02,0x02,0x04,0x08},
 {0x0E,0x11,0x01,0x02,0x04,0,0x04}
};
static int glyphIdx(char c){
  if(c>='a'&&c<='z') c-=32;
  if(c>='A'&&c<='Z') return c-'A';
  if(c>='0'&&c<='9') return 26+c-'0';
  switch(c){ case ' ':return 36; case '-':return 37; case '.':return 38; case ':':return 39;
    case '!':return 40; case '/':return 41; case '%':return 42; case '+':return 43;
    case '\'':return 44; case '(':return 45; case ')':return 46; case '?':return 47; }
  return 36;
}

static void ViewRect(int view,f32* x,f32* y,f32* w,f32* h){
  if(view<0||CFG.players<2){ *x=0;*y=0;*w=SCR_W;*h=SCR_H; return; }
  if(CFG.splitVertical){ *x=view?SCR_W/2:0; *y=0; *w=SCR_W/2; *h=SCR_H; }
  else                 { *x=0; *y=view?SCR_H/2:0; *w=SCR_W; *h=SCR_H/2; }
}

void DrawText2D(int view,f32 x,f32 y,f32 s,u32 col,const char* txt){
  f32 rx,ry,rw,rh; ViewRect(view,&rx,&ry,&rw,&rh);
  f32 cx=rx+x, cy=ry+y;
  for(const char* p=txt;*p;p++){
    if(*p=='\n'){ cy+=10.0f*s; cx=rx+x; continue; }
    const u8* g=FONT[glyphIdx(*p)];
    for(int r=0;r<7;r++) for(int c=0;c<5;c++)
      if((g[r]>>(4-c))&1) FillRect2D(cx+c*s,cy+r*s,s,s,col);
    cx+=6*s;
  }
}

void DrawBar2D(int view,f32 x,f32 y,f32 w,f32 h,f32 t,u32 bg,u32 fg){
  f32 rx,ry,rw,rh; ViewRect(view,&rx,&ry,&rw,&rh);
  FillRect2D(rx+x-1,ry+y-1,w+2,h+2,RGBA(0,0,0,200));
  FillRect2D(rx+x,ry+y,w,h,bg);
  FillRect2D(rx+x,ry+y,w*clampf(t,0,1),h,fg);
}

void SetViewCamera(int view,V3 eye,V3 at){
  g_curView=view;
  f32 aspect,fov; M4 remap=m4ident();
  if(CFG.players<2){ aspect=(f32)SCR_W/SCR_H; fov=60.0f; }
  else if(CFG.splitVertical){
    aspect=(SCR_W*0.5f)/SCR_H; fov=68.0f;
    remap=m4ndcRemap(0.5f,1.0f, view?0.5f:-0.5f, 0.0f);
  } else {
    aspect=(f32)SCR_W/(SCR_H*0.5f); fov=45.0f;
    remap=m4ndcRemap(1.0f,0.5f, 0.0f, view?-0.5f:0.5f);
  }
  M4 p=m4persp(fov*PI/180.0f,aspect,0.3f,900.0f);
  g_proj[view]=m4mul(remap,p);
  g_viewM[view]=m4lookAt(eye,at,v3(0,1,0));
}

void RendererInit(void){ GpuInit(); }
void BeginFrame(void){
  // Clear depth & color
  for(int i=0;i<REN_W*REN_H;i++){
    g_pixbuf[i]=0x14141E;
    g_zbuf[i]=1e9f;
  }
}
void EndFrame(void){ GpuFlip(); }
//=====================================================================
// CHUNK 3/5: Player Mechanics, Combat Engine, Co-op Revive & Look
//=====================================================================
enum{ SFX_SWING=0,SFX_HIT,SFX_HURT,SFX_DODGE,SFX_LEVELUP,SFX_REVIVE,SFX_ABILITY,SFX_PICKUP };
void SFX_Play(int id);

int  EnemyNearest(V3 p,f32 maxd);
V3   EnemyPos(int idx);
int  EnemyValid(int idx);
int  EnemiesDamageInArc(V3 from,f32 yaw,f32 range,f32 cosArc,f32 dmg,int pl,f32 knock);

enum PAtk{ ATK_NONE=0, ATK_LIGHT, ATK_HEAVY, ATK_SPIN };
struct Player{
  bool active;
  V3 pos,vel; f32 yaw; bool onGround;
  f32 hp,maxHp,energy;
  f32 animT,moving;
  int atkType; f32 atkT,atkDur,atkCD; int combo; bool atkHitDone;
  f32 dodgeT,dodgeCD; V3 dodgeDir; bool dashDmg;
  bool guarding; int lockIdx;
  bool dead,downed; f32 bleedout,reviveProg;
  int xp,level; u32 abilities; int curAbility;
  u32 colBody,colTrim,colSkin,colPlume; f32 scale; int helmet;
  f32 camYaw,camPitch; f32 hurtFlash;
};
static struct Player PL[2];

static const u32 BODY_COLS[6]={0x5A5A6EFF,0x6E4A2FFF,0x2F4A6EFF,0x3F6E3AFF,0x6E2F3FFF,0x4A4A4AFF};
static const u32 TRIM_COLS[6]={0xC8A832FF,0xC0C0C8FF,0x8A2F2FFF,0x2F8A8AFF,0x7A4AC8FF,0xC87A2FFF};

static void GenAppearance(int i){
  rngSeed(0xBADC0DEu + (u32)i*7777u + (u32)(PL[i].level*131u));
  PL[i].colBody=BODY_COLS[rngInt(0,5)];
  PL[i].colTrim=TRIM_COLS[rngInt(0,5)];
  PL[i].colSkin=RGBA(200+rngInt(-30,30),160+rngInt(-25,25),120+rngInt(-20,20),255);
  PL[i].colPlume=TRIM_COLS[rngInt(0,5)];
  PL[i].helmet=rngInt(0,3);
  PL[i].scale=rngRange(0.95f,1.06f);
}
static void SetBaseStats(int i,int level){
  PL[i].level=level;
  PL[i].maxHp=100.0f+20.0f*(level-1);
  PL[i].hp=PL[i].maxHp;
  PL[i].energy=50;
  PL[i].abilities=0;
  if(level>=2) PL[i].abilities|=(1<<AB_DASH);
  if(level>=3) PL[i].abilities|=(1<<AB_SPIN);
  if(level>=5) PL[i].abilities|=(1<<AB_QUAKE);
  if(level>=7) PL[i].abilities|=(1<<AB_HEALPULSE);
}
void ResetPlayers(void){
  for(int i=0;i<2;i++){
    memset(&PL[i],0,sizeof(struct Player));
    PL[i].active=(i==0||CFG.players==2);
    PL[i].lockIdx=-1;
    SetBaseStats(i,1);
    GenAppearance(i);
    PL[i].pos=LevelSpawnPoint(i);
    PL[i].camYaw=PI;
    PL[i].yaw=PI;
  }
}
void PlayersRespawn(void){
  for(int i=0;i<2;i++){
    if(!PL[i].active) continue;
    PL[i].pos=LevelSpawnPoint(i);
    PL[i].vel=v3(0,0,0);
    PL[i].hp=PL[i].maxHp;
    PL[i].dead=false;
    PL[i].downed=false;
    PL[i].bleedout=0;
    PL[i].reviveProg=0;
    PL[i].atkType=ATK_NONE;
    PL[i].dodgeT=0;
    PL[i].lockIdx=-1;
  }
}
void PlayerJoin(int i){
  if(PL[i].active) return;
  int other=i^1;
  int lvl=PL[other].active? PL[other].level:1;
  memset(&PL[i],0,sizeof(struct Player));
  PL[i].active=true;
  PL[i].lockIdx=-1;
  SetBaseStats(i,lvl);
  GenAppearance(i);
  PL[i].pos=v3add(PL[other].active? PL[other].pos : LevelSpawnPoint(i), v3(2,0,0));
  PL[i].camYaw=PI;
  CFG.players=2;
}
V3   PlayerPos(int i){ return PL[i].pos; }
bool PlayerAlive(int i){ return PL[i].active && !PL[i].dead && !PL[i].downed; }
int  PlayerDowned(int i){ return PL[i].downed?1:0; }
int  PlayerLevel(int i){ return PL[i].level; }
f32  PlayerHpRatio(int i){ return PL[i].maxHp>0? PL[i].hp/PL[i].maxHp:0; }
f32  PlayerEnergyRatio(int i){ return PL[i].energy/100.0f; }
f32  PlayerXpRatio(int i){ int n=60*PL[i].level+40*PL[i].level*PL[i].level; return (f32)PL[i].xp/n; }
f32  PlayerBleedout(int i){ return PL[i].bleedout/25.0f; }
int  PlayerCurAbility(int i){ return PL[i].curAbility; }
void PlayerHeal(int i,f32 amt){ if(!PL[i].dead){ PL[i].hp=clampf(PL[i].hp+amt,0,PL[i].maxHp); } }

void PlayerAddXP(int i,int xp){
  if(!PL[i].active||PL[i].dead) return;
  PL[i].xp+=xp;
  for(;;){
    int next=60*PL[i].level+40*PL[i].level*PL[i].level;
    if(PL[i].xp<next) break;
    PL[i].xp-=next; PL[i].level++;
    PL[i].maxHp+=20; PL[i].hp=PL[i].maxHp;
    if(PL[i].level==2) PL[i].abilities|=(1<<AB_DASH);
    if(PL[i].level==3) PL[i].abilities|=(1<<AB_SPIN);
    if(PL[i].level==5) PL[i].abilities|=(1<<AB_QUAKE);
    if(PL[i].level==7) PL[i].abilities|=(1<<AB_HEALPULSE);
    GenAppearance(i);
    Burst(PL[i].pos,RGBA(255,215,0,255),24,6);
    SFX_Play(SFX_LEVELUP);
  }
}
void PlayerDamage(int i,f32 dmg,V3 from){
  struct Player* p=&PL[i];
  if(!p->active||p->dead||p->downed) return;
  if(p->dodgeT>0) return;
  if(p->guarding){
    f32 ay=atan2f(from.x-p->pos.x,from.z-p->pos.z);
    f32 d=ay-p->yaw;
    while(d>PI) d-=2*PI; while(d<-PI) d+=2*PI;
    if(fabsf(d)<1.05f){ dmg*=0.25f; p->energy=clampf(p->energy+6,0,100); }
  }
  p->hp-=dmg; p->hurtFlash=0.25f;
  SFX_Play(SFX_HURT);
  Burst(p->pos,RGBA(200,30,30,255),10,4);
  if(p->hp<=0){
    p->hp=0;
    int o=i^1;
    if(PL[o].active && !PL[o].dead && !PL[o].downed){
      p->downed=true; p->bleedout=25.0f; p->reviveProg=0;
    } else p->dead=true;
  }
}
static f32 PlayerDmg(int i,f32 base){ return base*(1.0f+0.08f*(PL[i].level-1)); }

static void UseAbility(int i){
  struct Player* p=&PL[i];
  if(!(p->abilities&(1<<p->curAbility))) return;
  static const f32 COST[AB_COUNT]={20,30,45,40};
  if(p->energy<COST[p->curAbility]) return;
  p->energy-=COST[p->curAbility];
  SFX_Play(SFX_ABILITY);
  switch(p->curAbility){
    case AB_DASH: p->dodgeT=0.28f; p->dodgeDir=fwdFromYaw(p->yaw); p->dashDmg=true; break;
    case AB_SPIN: p->atkType=ATK_SPIN; p->atkT=p->atkDur=0.45f; p->atkHitDone=false; break;
    case AB_QUAKE:
      if(p->onGround){
        EnemiesDamageInArc(p->pos,0,6.5f,-2.0f,PlayerDmg(i,40),i,8.0f);
        Burst(p->pos,RGBA(160,110,60,255),40,9);
      }
      break;
    case AB_HEALPULSE:
      PlayerHeal(i,p->maxHp*0.35f);
      PlayerHeal(i^1,PL[i^1].maxHp*0.35f);
      Burst(p->pos,RGBA(80,255,120,255),30,5);
      break;
  }
}

void UpdatePlayers(f32 dt){
  for(int i=0;i<2;i++){
    struct Player* p=&PL[i];
    if(!p->active||p->dead) continue;
    if(p->hurtFlash>0) p->hurtFlash-=dt;

    if(p->downed){
      p->bleedout-=dt;
      int o=i^1;
      if(p->bleedout<=0){ p->downed=false; p->dead=true; continue; }
      if(PL[o].active&&!PL[o].dead&&!PL[o].downed && v3distXZ(PL[o].pos,p->pos)<2.5f && padDown(o,PB_L2)){
        p->reviveProg+=dt/3.0f;
        if(p->reviveProg>=1.0f){
          p->downed=false; p->hp=p->maxHp*0.5f; p->reviveProg=0;
          Burst(p->pos,RGBA(120,255,160,255),30,5);
          SFX_Play(SFX_REVIVE);
        }
      } else p->reviveProg=clampf(p->reviveProg-dt*0.5f,0,1);
      continue;
    }

    p->camYaw-=P[i].rx*2.6f*dt;
    p->camPitch=clampf(p->camPitch+P[i].ry*1.6f*dt,-0.45f,0.55f);

    if(padHit(i,PB_R1)){
      if(p->lockIdx>=0) p->lockIdx=-1;
      else p->lockIdx=EnemyNearest(p->pos,26.0f);
    }
    if(p->lockIdx>=0 && !EnemyValid(p->lockIdx)) p->lockIdx=-1;

    if(padHit(i,PB_UP)||padHit(i,PB_DOWN)){
      int dir=padHit(i,PB_DOWN)?1:-1;
      for(int k=0;k<AB_COUNT;k++){
        p->curAbility=(p->curAbility+dir+AB_COUNT)%AB_COUNT;
        if(p->abilities&(1<<p->curAbility)) break;
      }
    }
    if(padHit(i,PB_R2)) UseAbility(i);

    f32 ix=P[i].lx, iz=P[i].ly;
    f32 cs=cosf(p->camYaw), sn=sinf(p->camYaw);
    V3 wish=v3(ix*cs-iz*sn,0,ix*sn+iz*cs);
    f32 wl=v3len(wish);
    if(wl>1){ wish=v3scale(wish,1.0f/wl); wl=1; }
    p->moving=wl;
    p->guarding=padDown(i,PB_L1)&&p->onGround&&p->atkType==ATK_NONE&&p->dodgeT<=0;
    f32 spd=6.5f; if(p->guarding) spd=2.4f; if(p->atkType!=ATK_NONE) spd*=0.35f;

    p->dodgeCD-=dt;
    if(padHit(i,PB_CIRCLE)&&p->dodgeCD<=0&&p->dodgeT<=0){
      p->dodgeT=0.32f; p->dodgeCD=0.55f; p->dashDmg=false;
      p->dodgeDir=wl>0.1f? v3norm(wish): fwdFromYaw(p->yaw);
      SFX_Play(SFX_DODGE);
    }
    if(p->dodgeT>0){
      p->dodgeT-=dt; wish=v3scale(p->dodgeDir,11.0f/6.5f); wl=1;
      if(p->dashDmg && p->dodgeT<0.12f){
        p->dashDmg=false;
        EnemiesDamageInArc(p->pos,p->yaw,2.6f,-2.0f,PlayerDmg(i,18),i,6.0f);
      }
    }

    p->atkCD-=dt;
    if(p->atkType==ATK_NONE && p->atkCD<=0 && !p->guarding && p->dodgeT<=0){
      if(padHit(i,PB_SQUARE)){
        p->atkType=ATK_LIGHT; p->combo=(p->combo+1)%3;
        p->atkDur=0.30f+(p->combo==2?0.08f:0); p->atkT=p->atkDur; p->atkHitDone=false;
        SFX_Play(SFX_SWING);
      } else if(padHit(i,PB_TRIANGLE)){
        p->atkType=ATK_HEAVY; p->atkT=p->atkDur=0.55f; p->atkHitDone=false;
        SFX_Play(SFX_SWING);
      }
    }
    if(p->atkType!=ATK_NONE){
      p->atkT-=dt; f32 prog=1.0f-p->atkT/p->atkDur;
      if(!p->atkHitDone && prog>0.5f){
        p->atkHitDone=true;
        f32 dmg=0,range=2.3f,cosA=0.3f,knock=3.0f;
        if(p->atkType==ATK_LIGHT){ dmg=PlayerDmg(i,12)*(1.0f+0.15f*p->combo); }
        else if(p->atkType==ATK_HEAVY){ dmg=PlayerDmg(i,30); range=2.7f; cosA=0.5f; knock=7.0f; }
        else { dmg=PlayerDmg(i,25); range=3.0f; cosA=-2.0f; knock=6.0f; }
        int hits=EnemiesDamageInArc(p->pos,p->yaw,range,cosA,dmg,i,knock);
        p->energy=clampf(p->energy+hits*4.0f,0,100);
      }
      if(p->atkT<=0){ p->atkType=ATK_NONE; p->atkCD=(p->atkType==ATK_HEAVY)?0.25f:0.08f; }
    }

    if(p->lockIdx>=0){
      V3 tp=EnemyPos(p->lockIdx);
      f32 ty=atan2f(tp.x-p->pos.x,tp.z-p->pos.z);
      p->yaw=angleLerp(p->yaw,ty,1.0f-expf(-14*dt));
      p->camYaw=angleLerp(p->camYaw,ty+PI,1.0f-expf(-3*dt));
    } else if(wl>0.1f) p->yaw=angleLerp(p->yaw,atan2f(wish.x,wish.z),1.0f-expf(-12*dt));

    p->vel.x=lerpf(p->vel.x,wish.x*spd,1.0f-expf(-10*dt));
    p->vel.z=lerpf(p->vel.z,wish.z*spd,1.0f-expf(-10*dt));
    p->vel.y-=22.0f*dt;
    if(padHit(i,PB_CROSS)&&p->onGround){ p->vel.y=9.5f; p->onGround=false; }
    V3 np=v3add(p->pos,v3scale(p->vel,dt));
    if(!SolidAt(v3(np.x,p->pos.y+0.5f,p->pos.z),0.45f)) p->pos.x=np.x; else p->vel.x=0;
    if(!SolidAt(v3(p->pos.x,p->pos.y+0.5f,np.z),0.45f)) p->pos.z=np.z; else p->vel.z=0;
    p->pos.y=np.y;
    if(p->pos.y<=0){ p->pos.y=0; p->vel.y=0; p->onGround=true; } else p->onGround=false;
    if(p->pos.y<-15){ p->pos=LevelSpawnPoint(i); p->vel=v3(0,0,0); PlayerDamage(i,10,p->pos); }
    p->animT+=dt*(1.0f+p->moving*7.0f);
    p->energy=clampf(p->energy+2.0f*dt,0,100);
  }
}

void PlayerCamera(int i,V3* eye,V3* at){
  struct Player* p=&PL[i];
  f32 cp=cosf(p->camPitch), sp=sinf(p->camPitch);
  f32 d=CFG.camDist*(CFG.lowDetail?0.9f:1.0f);
  *eye=v3(p->pos.x - sinf(p->camYaw)*d*cp, p->pos.y + CFG.camHeight + sp*d*0.6f,
          p->pos.z - cosf(p->camYaw)*d*cp);
  if(eye->y<0.6f) eye->y=0.6f;
  *at=v3(p->pos.x,p->pos.y+1.6f,p->pos.z);
}

static void DrawLimbBox(V3 c,V3 sz,f32 yaw,u32 col,f32 hurt){
  DrawBoxRot(c,sz,yaw, hurt>0? MixCol(col,0xFFFFFFFF,0.6f):col);
}
void DrawPlayers(void){
  for(int i=0;i<2;i++){
    struct Player* p=&PL[i];
    if(!p->active||p->dead) continue;
    f32 s=p->scale, hurt=p->hurtFlash;
    DrawGroundQuadA(v3(p->pos.x,0.02f,p->pos.z),1.6f*s,1.6f*s,RGBA(0,0,0,90));
    if(p->downed){
      DrawBoxRot(v3(p->pos.x,0.35f,p->pos.z),v3(0.9f*s,0.5f,1.8f*s),p->yaw,p->colBody);
      DrawBoxRot(v3add(p->pos,v3scale(fwdFromYaw(p->yaw),1.1f*s)),v3(0.6f,0.5f,0.6f),p->yaw,p->colSkin);
      continue;
    }
    f32 sw=sinf(p->animT)*0.45f*p->moving;
    f32 lean=p->dodgeT>0?0.35f:0.0f;
    V3 base=p->pos;
    DrawLimbBox(v3add(base,v3(-0.22f*s,0.55f*s,sw*0.4f)),v3(0.28f*s,1.1f*s,0.3f*s),p->yaw,p->colBody,hurt);
    DrawLimbBox(v3add(base,v3( 0.22f*s,0.55f*s,-sw*0.4f)),v3(0.28f*s,1.1f*s,0.3f*s),p->yaw,p->colBody,hurt);
    V3 torso=v3add(base,v3(0,1.55f*s,lean));
    DrawLimbBox(torso,v3(0.85f*s,0.95f*s,0.5f*s),p->yaw,p->colBody,hurt);
    DrawLimbBox(v3add(torso,v3(0,-0.1f,0)),v3(0.9f*s,0.18f,0.55f*s),p->yaw,p->colTrim,hurt);
    V3 head=v3add(base,v3(0,2.35f*s,lean*1.4f));
    DrawLimbBox(head,v3(0.5f,0.5f,0.5f),p->yaw,p->colSkin,hurt);
    if(p->helmet==1) DrawLimbBox(v3add(head,v3(0,0.18f,0)),v3(0.56f,0.3f,0.56f),p->yaw,p->colTrim,hurt);
    if(p->helmet==2){
      DrawLimbBox(v3add(head,v3(-0.3f,0.35f,0)),v3(0.12f,0.4f,0.12f),p->yaw+0.4f,p->colTrim,hurt);
      DrawLimbBox(v3add(head,v3( 0.3f,0.35f,0)),v3(0.12f,0.4f,0.12f),p->yaw-0.4f,p->colTrim,hurt);
    }
    if(p->helmet==3) DrawLimbBox(v3add(head,v3(0,0.42f,-0.1f)),v3(0.14f,0.35f,0.4f),p->yaw,p->colPlume,hurt);

    f32 armA=sw*0.6f;
    if(p->atkType!=ATK_NONE){
      f32 prog=1.0f-p->atkT/p->atkDur;
      armA=(p->atkType==ATK_SPIN)? prog*6.0f : lerpf(1.8f,-1.4f,prog);
    }
    if(p->guarding) armA=1.2f;
    V3 sh=v3add(base,v3(0.55f*s,1.9f*s,0));
    V3 hand=v3add(sh,v3(sinf(p->yaw)*0.3f,-0.4f+sinf(armA)*0.2f,cosf(p->yaw)*0.3f));
    DrawLimbBox(hand,v3(0.24f*s,0.85f*s,0.24f*s),p->yaw,p->colBody,hurt);
    V3 tip=v3add(hand,v3(sinf(p->yaw+armA*0.3f)*0.2f,0.9f+sinf(armA)*0.6f,cosf(p->yaw+armA*0.3f)*0.2f));
    DrawLimbBox(v3scale(v3add(hand,tip),0.5f),v3(0.1f,1.7f,0.22f),p->yaw,p->colTrim,hurt);
    V3 shL=v3add(base,v3(-0.55f*s,1.9f*s,-sw*0.3f));
    DrawLimbBox(shL,v3(0.24f*s,0.85f*s,0.24f*s),p->yaw,p->colBody,hurt);
    if(p->guarding) DrawLimbBox(v3add(base,v3scale(fwdFromYaw(p->yaw),0.7f)),v3(0.9f*s,1.2f*s,0.15f),p->yaw,p->colTrim,hurt);
    if(p->lockIdx>=0){
      V3 tp=EnemyPos(p->lockIdx);
      DrawBoxRot(v3(tp.x,tp.y+2.6f,tp.z),v3(0.3f,0.3f,0.3f),G.timeOfDay*40.0f,RGBA(255,60,60,255));
    }
  }
}
//=====================================================================
// CHUNK 4/5: Projectiles, Enemy AI, Wave Director & 6 World Bosses
//=====================================================================
struct Projectile{
  bool active; V3 pos,vel; f32 radius,dmg; int owner; u32 col; f32 life;
};
static struct Projectile PROJS[MAX_PROJECTILES];

void SpawnProj(V3 p,V3 v,f32 r,f32 dmg,int owner,u32 col,f32 life){
  for(int i=0;i<MAX_PROJECTILES;i++){
    if(!PROJS[i].active){
      PROJS[i]=(struct Projectile){true,p,v,r,dmg,owner,col,life};
      return;
    }
  }
}

enum EState{ ES_IDLE=0, ES_CHASE, ES_WINDUP, ES_ATTACK, ES_STUN, ES_DEAD };
struct Enemy{
  bool active; int cls,variant;
  V3 pos,vel; f32 yaw; f32 hp,maxHp;
  int state; f32 stateT,attackCD,hurtFlash;
  int targetPlayer; f32 animT,scale; u32 colBody,colTrim;
};
static struct Enemy ENS[MAX_ENEMIES];

static struct {
  int totalRounds,curRound;
  f32 spawnTimer;
  int enemiesToSpawn,enemiesSpawned;
  bool roundActive,levelCleared;
  V3 spawnPoints[MAX_WAYPOINTS];
  int spawnPointCount;
} WAVE;

void ClearEnemies(void){
  memset(ENS,0,sizeof(ENS));
  memset(PROJS,0,sizeof(PROJS));
}
int EnemiesAlive(void){
  int c=0;
  for(int i=0;i<MAX_ENEMIES;i++) if(ENS[i].active && ENS[i].hp>0) c++;
  return c;
}

enum BossState{ BS_SPAWN=0, BS_IDLE, BS_MELEE, BS_CHARGE, BS_SLAM, BS_SPECIAL, BS_DEAD };
struct Boss{
  bool active; int bossId;
  V3 pos,vel; f32 yaw; f32 hp,maxHp;
  int state; f32 stateT,cooldown; int phase; f32 hurtFlash;
  f32 attackSubTimer; int attackStep;
  f32 scale; u32 colPrimary,colSecondary; const char* name;
};
static struct Boss BOSS;

static const char* BOSS_NAMES[7]={
  "RUIN GOLEM OF THE FORGOTTEN", "FROST WYRM CHILLCLAW",
  "PYROCLAST THE MAGMA LORD",    "MORBIDA THE HOLLOW WITCH",
  "COLOSSUS OF LOST EMPIRES",   "MALIKOR THE INFERNAL EMPEROR",
  "THE PRIMEVAL SHADOW"
};

V3 BossGetPos(void){ return BOSS.active? BOSS.pos : v3(0,-999,0); }
bool BossIsAlive(void){ return BOSS.active && BOSS.hp>0; }
f32 BossHpRatio(void){ return (BOSS.active && BOSS.maxHp>0)? (BOSS.hp/BOSS.maxHp):0; }
const char* BossGetName(void){ return BOSS.name? BOSS.name:"BOSS"; }

int EnemyNearest(V3 p,f32 maxd){
  int best=-1; f32 bd=maxd;
  for(int i=0;i<MAX_ENEMIES;i++){
    if(!ENS[i].active || ENS[i].hp<=0) continue;
    f32 d=v3distXZ(p,ENS[i].pos);
    if(d<bd){ bd=d; best=i; }
  }
  if(G.bossActive>0 && BossIsAlive()){
    f32 d=v3distXZ(p,BOSS.pos);
    if(d<bd) best=1000;
  }
  return best;
}
V3 EnemyPos(int idx){
  if(idx==1000) return BossGetPos();
  if(idx>=0 && idx<MAX_ENEMIES && ENS[idx].active) return ENS[idx].pos;
  return v3(0,-999,0);
}
int EnemyValid(int idx){
  if(idx==1000) return BossIsAlive()?1:0;
  if(idx>=0 && idx<MAX_ENEMIES && ENS[idx].active && ENS[idx].hp>0) return 1;
  return 0;
}

void SpawnEnemy(int cls,int variant,V3 pos){
  for(int i=0;i<MAX_ENEMIES;i++){
    if(ENS[i].active) continue;
    struct Enemy* e=&ENS[i];
    memset(e,0,sizeof(struct Enemy));
    e->active=true; e->cls=cls; e->variant=variant;
    e->pos=pos; e->yaw=rngRange(0,2*PI);
    e->targetPlayer=rngInt(0,1);
    f32 d=DiffScale();
    switch(cls){
      case EC_NORMAL:   e->maxHp=40.0f*d;  e->scale=1.00f; e->colBody=0x6E645AFF; e->colTrim=0xA03228FF; break;
      case EC_FAST:     e->maxHp=25.0f*d;  e->scale=0.85f; e->colBody=0x823232FF; e->colTrim=0xDCB43CFF; break;
      case EC_HEAVY:    e->maxHp=110.0f*d; e->scale=1.45f; e->colBody=0x3C414BFF; e->colTrim=0xB48C28FF; break;
      case EC_RANGED:   e->maxHp=30.0f*d;  e->scale=0.92f; e->colBody=0x465A4BFF; e->colTrim=0x8CC85AFF; break;
      case EC_ELITE:    e->maxHp=180.0f*d; e->scale=1.30f; e->colBody=0x282837FF; e->colTrim=0xDC3C3CFF; break;
      case EC_MINIBOSS: e->maxHp=350.0f*d; e->scale=1.80f; e->colBody=0x5A1E1EFF; e->colTrim=0xFFB41EFF; break;
    }
    e->hp=e->maxHp;
    Burst(pos,RGBA(150,150,150,200),12,3.0f);
    return;
  }
}

bool BossTakeDamage(V3 from,f32 range,f32 dmg,int pl){
  if(!BOSS.active||BOSS.hp<=0) return false;
  if(v3distXZ(from,BOSS.pos) > range+BOSS.scale*1.2f) return false;
  BOSS.hp-=dmg; BOSS.hurtFlash=0.18f;
  Burst(BOSS.pos,BOSS.colSecondary,16,6.0f);
  f32 r=BOSS.hp/BOSS.maxHp;
  if(BOSS.phase==1 && r<=0.66f){ BOSS.phase=2; Burst(BOSS.pos,0xFFFFFFFF,50,12.0f); SFX_Play(SFX_LEVELUP); }
  else if(BOSS.phase==2 && r<=0.33f){ BOSS.phase=3; Burst(BOSS.pos,0xFF3232FF,80,15.0f); SFX_Play(SFX_LEVELUP); }
  if(BOSS.hp<=0){
    BOSS.hp=0; BOSS.state=BS_DEAD; BOSS.stateT=3.0f;
    PlayerAddXP(pl,1200*(BOSS.bossId+1));
    if(CFG.players==2) PlayerAddXP(pl^1,600*(BOSS.bossId+1));
    Burst(BOSS.pos,0xFFDC32FF,120,18.0f);
  }
  return true;
}

int EnemiesDamageInArc(V3 from,f32 yaw,f32 range,f32 cosArc,f32 dmg,int pl,f32 knock){
  int hits=0; V3 fwd=fwdFromYaw(yaw);
  for(int i=0;i<MAX_ENEMIES;i++){
    struct Enemy* e=&ENS[i];
    if(!e->active||e->hp<=0) continue;
    f32 d=v3distXZ(from,e->pos);
    if(d>range+e->scale*0.5f) continue;
    V3 toE=v3norm(v3sub(e->pos,from));
    if(cosArc>-1.5f && v3dot(fwd,toE)<cosArc) continue;
    e->hp-=dmg; e->hurtFlash=0.22f; e->state=ES_STUN; e->stateT=0.18f;
    V3 kd=v3scale(toE,knock); e->vel.x=kd.x; e->vel.z=kd.z;
    Burst(e->pos,0xDC2828FF,12,5.0f); SFX_Play(SFX_HIT); hits++;
    if(e->hp<=0){
      e->hp=0; e->state=ES_DEAD; e->active=false;
      int xp=(e->cls+1)*35;
      PlayerAddXP(pl,xp);
      if(CFG.players==2) PlayerAddXP(pl^1,xp/2);
      if(rngF()<0.35f) SpawnPickup(rngInt(0,3),e->pos);
      Burst(e->pos,0xB41414FF,24,6.0f);
    }
  }
  if(G.bossActive>0 && BossTakeDamage(from,range,dmg,pl)) hits++;
  return hits;
}

static int PickTarget(V3 pos){
  int p0=PlayerAlive(0)?0:-1;
  int p1=(CFG.players==2 && PlayerAlive(1))?1:-1;
  if(p0>=0 && p1>=0) return (v3distXZ(pos,PlayerPos(0)) < v3distXZ(pos,PlayerPos(1)))? 0 : 1;
  return (p0>=0)? p0 : ((p1>=0)? p1 : 0);
}

void UpdateEnemies(f32 dt){
  for(int i=0;i<MAX_PROJECTILES;i++){
    struct Projectile* pj=&PROJS[i];
    if(!pj->active) continue;
    pj->pos=v3add(pj->pos,v3scale(pj->vel,dt));
    pj->life-=dt;
    if(pj->life<=0 || SolidAt(pj->pos,pj->radius)){
      Burst(pj->pos,pj->col,8,3.0f); pj->active=false; continue;
    }
    if(pj->owner>=2){
      for(int p=0;p<2;p++){
        if(PlayerAlive(p) && v3dist(pj->pos,PlayerPos(p)) < pj->radius+0.6f){
          PlayerDamage(p,pj->dmg,pj->pos);
          Burst(pj->pos,pj->col,14,4.0f); pj->active=false; break;
        }
      }
    }
  }

  for(int i=0;i<MAX_ENEMIES;i++){
    struct Enemy* e=&ENS[i];
    if(!e->active||e->hp<=0) continue;
    if(e->hurtFlash>0) e->hurtFlash-=dt;
    e->attackCD-=dt;
    e->targetPlayer=PickTarget(e->pos);
    V3 tpos=PlayerPos(e->targetPlayer);
    f32 dist=v3distXZ(e->pos,tpos);
    V3 dir=v3norm(v3sub(tpos,e->pos));
    e->yaw=angleLerp(e->yaw,atan2f(dir.x,dir.z),1.0f-expf(-8*dt));
    f32 spd=3.8f;
    if(e->cls==EC_FAST) spd=6.8f; else if(e->cls==EC_HEAVY) spd=2.4f;
    else if(e->cls==EC_ELITE) spd=4.5f; else if(e->cls==EC_MINIBOSS) spd=3.2f;
    f32 atkRange=(e->cls==EC_RANGED)? 14.0f : (e->scale*1.4f);

    if(e->state==ES_IDLE || e->state==ES_CHASE){
      if(dist > atkRange*0.85f){
        e->vel.x=lerpf(e->vel.x,dir.x*spd,1.0f-expf(-6*dt));
        e->vel.z=lerpf(e->vel.z,dir.z*spd,1.0f-expf(-6*dt));
        e->animT+=dt*spd*2.0f;
      } else {
        e->vel.x*=0.5f; e->vel.z*=0.5f;
        if(e->attackCD<=0){
          e->state=ES_WINDUP;
          e->stateT=(e->cls==EC_FAST)? 0.22f : ((e->cls==EC_HEAVY)? 0.65f : 0.4f);
        }
      }
    } else if(e->state==ES_WINDUP){
      e->stateT-=dt;
      if(e->stateT<=0){
        e->state=ES_ATTACK; e->stateT=0.25f;
        if(e->cls==EC_RANGED){
          V3 sp=v3add(e->pos,v3(0,1.2f,0));
          V3 pv=v3scale(v3norm(v3sub(v3add(tpos,v3(0,1.0f,0)),sp)),16.0f);
          SpawnProj(sp,pv,0.3f,14.0f*DiffScale(),2,0x78F03CFF,3.0f);
        } else {
          f32 dmg=(e->cls==EC_HEAVY)? 28.0f : ((e->cls==EC_MINIBOSS)? 35.0f : 12.0f);
          if(dist<atkRange+0.8f && PlayerAlive(e->targetPlayer)) PlayerDamage(e->targetPlayer,dmg*DiffScale(),e->pos);
        }
        e->attackCD=(e->cls==EC_FAST)? 0.8f : ((e->cls==EC_HEAVY)? 1.8f : 1.2f);
      }
    } else if(e->state==ES_ATTACK || e->state==ES_STUN){
      e->stateT-=dt; if(e->stateT<=0) e->state=ES_CHASE;
    }

    e->vel.y-=20.0f*dt;
    V3 np=v3add(e->pos,v3scale(e->vel,dt));
    if(!SolidAt(v3(np.x,e->pos.y+0.5f,e->pos.z),e->scale*0.4f)) e->pos.x=np.x; else e->vel.x=0;
    if(!SolidAt(v3(e->pos.x,e->pos.y+0.5f,np.z),e->scale*0.4f)) e->pos.z=np.z; else e->vel.z=0;
    e->pos.y=np.y;
    if(e->pos.y<=0){ e->pos.y=0; e->vel.y=0; }
  }

  if(!WAVE.levelCleared && G.bossActive==0){
    if(WAVE.enemiesSpawned < WAVE.enemiesToSpawn){
      WAVE.spawnTimer-=dt;
      if(WAVE.spawnTimer<=0 && EnemiesAlive()<12){
        WAVE.spawnTimer=rngRange(1.0f,2.2f)/(1.0f+G.world*0.2f);
        V3 sp=WAVE.spawnPoints[rngInt(0,WAVE.spawnPointCount-1)];
        int cls=EC_NORMAL; f32 r=rngF();
        if(r<0.25f) cls=EC_FAST; else if(r<0.45f) cls=EC_RANGED;
        else if(r<0.70f) cls=EC_HEAVY; else if(r<0.88f) cls=EC_ELITE;
        if(WAVE.curRound==WAVE.totalRounds && WAVE.enemiesSpawned==WAVE.enemiesToSpawn-1) cls=EC_MINIBOSS;
        SpawnEnemy(cls,G.world,sp);
        WAVE.enemiesSpawned++;
      }
    } else if(EnemiesAlive()==0){
      if(WAVE.curRound < WAVE.totalRounds){
        WAVE.curRound++; G.round=WAVE.curRound;
        WAVE.enemiesSpawned=0;
        WAVE.enemiesToSpawn=6 + WAVE.curRound*4 + G.world*3 + (CFG.players-1)*4;
        WAVE.spawnTimer=1.5f; SFX_Play(SFX_LEVELUP);
      } else WAVE.levelCleared=true;
    }
  }
}

void SpawnBoss(int bossId,V3 pos){
  memset(&BOSS,0,sizeof(BOSS));
  BOSS.active=true; BOSS.bossId=bossId; BOSS.pos=pos;
  BOSS.state=BS_SPAWN; BOSS.stateT=2.0f; BOSS.phase=1;
  BOSS.name=BOSS_NAMES[bossId<7?bossId:0];
  f32 d=DiffScale()*1.3f;
  BOSS.maxHp=(800.0f + bossId*350.0f)*d; BOSS.hp=BOSS.maxHp;
  BOSS.scale=2.2f + bossId*0.25f;
  switch(bossId){
    case 0: BOSS.colPrimary=0x5A5F69FF; BOSS.colSecondary=0xD2A032FF; break;
    case 1: BOSS.colPrimary=0x82C8F0FF; BOSS.colSecondary=0xF0FAFFFF; break;
    case 2: BOSS.colPrimary=0xA02814FF; BOSS.colSecondary=0xFF8C14FF; break;
    case 3: BOSS.colPrimary=0x2D462DFF; BOSS.colSecondary=0xA050F0FF; break;
    case 4: BOSS.colPrimary=0xB4A06EFF; BOSS.colSecondary=0x50DCF0FF; break;
    default:BOSS.colPrimary=0x280F14FF; BOSS.colSecondary=0xFF1E1EFF; break;
  }
  G.bossActive=bossId+1;
  Burst(pos,BOSS.colSecondary,60,10.0f);
}

void UpdateBoss(f32 dt){
  if(!BOSS.active) return;
  if(BOSS.hurtFlash>0) BOSS.hurtFlash-=dt;
  if(BOSS.state==BS_DEAD){
    BOSS.stateT-=dt;
    if(BOSS.stateT<=0){ BOSS.active=false; G.bossActive=0; WAVE.levelCleared=true; }
    return;
  }
  int target=PickTarget(BOSS.pos);
  V3 tpos=PlayerPos(target);
  f32 dist=v3distXZ(BOSS.pos,tpos);
  V3 toP=v3norm(v3sub(tpos,BOSS.pos));
  BOSS.yaw=angleLerp(BOSS.yaw,atan2f(toP.x,toP.z),1.0f-expf(-5*dt));
  BOSS.cooldown-=dt;

  if(BOSS.state==BS_SPAWN){
    BOSS.stateT-=dt; if(BOSS.stateT<=0) BOSS.state=BS_IDLE;
  } else if(BOSS.state==BS_IDLE){
    if(dist>8.0f){
      BOSS.vel.x=lerpf(BOSS.vel.x,toP.x*4.5f*BOSS.phase,1.0f-expf(-4*dt));
      BOSS.vel.z=lerpf(BOSS.vel.z,toP.z*4.5f*BOSS.phase,1.0f-expf(-4*dt));
    } else { BOSS.vel.x*=0.8f; BOSS.vel.z*=0.8f; }
    if(BOSS.cooldown<=0){
      f32 roll=rngF();
      if(dist<6.0f && roll<0.4f){ BOSS.state=BS_MELEE; BOSS.stateT=0.8f; }
      else if(roll<0.75f){ BOSS.state=BS_SLAM; BOSS.stateT=1.1f; BOSS.vel.y=12.0f; }
      else { BOSS.state=BS_SPECIAL; BOSS.stateT=2.2f; BOSS.attackStep=0; BOSS.attackSubTimer=0; }
    }
  } else if(BOSS.state==BS_MELEE){
    BOSS.stateT-=dt;
    if(BOSS.stateT<0.3f && BOSS.stateT+dt>=0.3f && dist<6.5f && PlayerAlive(target))
      PlayerDamage(target,35.0f*DiffScale(),BOSS.pos);
    if(BOSS.stateT<=0){ BOSS.state=BS_IDLE; BOSS.cooldown=1.2f/BOSS.phase; }
  } else if(BOSS.state==BS_SLAM){
    BOSS.stateT-=dt;
    if(BOSS.pos.y<=0 && BOSS.vel.y<=0){
      for(int p=0;p<2;p++) if(PlayerAlive(p)){
        f32 pd=v3distXZ(BOSS.pos,PlayerPos(p));
        if(pd<14.0f) PlayerDamage(p,(1.0f-pd/14.0f)*45.0f*DiffScale(),BOSS.pos);
      }
      Burst(BOSS.pos,BOSS.colSecondary,50,14.0f);
      BOSS.state=BS_IDLE; BOSS.cooldown=1.5f;
    }
  } else if(BOSS.state==BS_SPECIAL){
    BOSS.stateT-=dt; BOSS.attackSubTimer-=dt;
    if(BOSS.attackSubTimer<=0){
      BOSS.attackSubTimer=0.25f; BOSS.attackStep++;
      for(int a=0;a<8;a++){
        f32 ang=(f32)a/8.0f*2*PI + BOSS.attackStep*0.15f;
        SpawnProj(v3add(BOSS.pos,v3(0,1.5f,0)),v3(sinf(ang)*16.0f,0,cosf(ang)*16.0f),0.45f,22.0f*DiffScale(),3,BOSS.colSecondary,2.5f);
      }
    }
    if(BOSS.stateT<=0){ BOSS.state=BS_IDLE; BOSS.cooldown=2.0f/BOSS.phase; }
  }

  BOSS.vel.y-=22.0f*dt;
  BOSS.pos=v3add(BOSS.pos,v3scale(BOSS.vel,dt));
  if(BOSS.pos.y<=0){ BOSS.pos.y=0; BOSS.vel.y=0; }
}

void DrawEnemies(void){
  for(int i=0;i<MAX_PROJECTILES;i++) if(PROJS[i].active)
    DrawBox(PROJS[i].pos,v3(PROJS[i].radius*2,PROJS[i].radius*2,PROJS[i].radius*2),PROJS[i].col);
  for(int i=0;i<MAX_ENEMIES;i++){
    struct Enemy* e=&ENS[i];
    if(!e->active||e->hp<=0) continue;
    f32 s=e->scale;
    u32 col=e->hurtFlash>0? MixCol(e->colBody,0xFFFFFFFF,0.7f):e->colBody;
    DrawGroundQuadA(v3(e->pos.x,0.02f,e->pos.z),1.4f*s,1.4f*s,RGBA(0,0,0,100));
    f32 ls=sinf(e->animT)*0.35f;
    DrawBoxRot(v3add(e->pos,v3(-0.2f*s,0.5f*s,ls*0.3f)),v3(0.24f*s,0.9f*s,0.24f*s),e->yaw,col);
    DrawBoxRot(v3add(e->pos,v3( 0.2f*s,0.5f*s,-ls*0.3f)),v3(0.24f*s,0.9f*s,0.24f*s),e->yaw,col);
    DrawBoxRot(v3add(e->pos,v3(0,1.35f*s,0)),v3(0.75f*s,0.85f*s,0.45f*s),e->yaw,col);
    DrawBoxRot(v3add(e->pos,v3(0,2.05f*s,0)),v3(0.45f*s,0.45f*s,0.45f*s),e->yaw,e->colTrim);
  }
}
void DrawBoss(void){
  if(!BOSS.active||BOSS.hp<=0) return;
  f32 s=BOSS.scale;
  u32 col=BOSS.hurtFlash>0? MixCol(BOSS.colPrimary,0xFFFFFFFF,0.7f):BOSS.colPrimary;
  DrawGroundQuadA(v3(BOSS.pos.x,0.03f,BOSS.pos.z),3.5f*s,3.5f*s,RGBA(0,0,0,140));
  DrawBoxRot(v3add(BOSS.pos,v3(-0.6f*s,1.1f*s,0)),v3(0.6f*s,2.2f*s,0.6f*s),BOSS.yaw,col);
  DrawBoxRot(v3add(BOSS.pos,v3( 0.6f*s,1.1f*s,0)),v3(0.6f*s,2.2f*s,0.6f*s),BOSS.yaw,col);
  DrawBoxRot(v3add(BOSS.pos,v3(0,2.8f*s,0)),v3(1.8f*s,1.8f*s,1.2f*s),BOSS.yaw,col);
  DrawBoxRot(v3add(BOSS.pos,v3(0,4.0f*s,0)),v3(0.9f*s,0.9f*s,0.9f*s),BOSS.yaw,BOSS.colSecondary);
  DrawBoxRot(v3add(BOSS.pos,v3(-0.5f*s,4.6f*s,0)),v3(0.2f*s,0.8f*s,0.2f*s),BOSS.yaw+0.3f,BOSS.colSecondary);
  DrawBoxRot(v3add(BOSS.pos,v3( 0.5f*s,4.6f*s,0)),v3(0.2f*s,0.8f*s,0.2f*s),BOSS.yaw-0.3f,BOSS.colSecondary);
}
//=====================================================================
// CHUNK 5/5: 30-Level World Engine, Weather, Pickups, HUD & Main Loop
//=====================================================================
struct BoxCol{ V3 min,max; };
static struct BoxCol COLS[MAX_COLS]; static int nCols=0;
struct LevelProp{ V3 pos,sz; f32 yaw; u32 col; int kind; };
static struct LevelProp PROPS[MAX_PROPS]; static int nProps=0;

void AddCollider(V3 c,V3 half){
  if(nCols>=MAX_COLS) return;
  COLS[nCols].min=v3(c.x-half.x,c.y-half.y,c.z-half.z);
  COLS[nCols].max=v3(c.x+half.x,c.y+half.y,c.z+half.z);
  nCols++;
}
bool SolidAt(V3 p,f32 r){
  for(int i=0;i<nCols;i++){
    if(p.x+r>=COLS[i].min.x && p.x-r<=COLS[i].max.x &&
       p.y+r>=COLS[i].min.y && p.y-r<=COLS[i].max.y &&
       p.z+r>=COLS[i].min.z && p.z-r<=COLS[i].max.z) return true;
  }
  return false;
}

struct WorldTheme{ u32 groundCol,wallCol,pillarCol,accentCol; };
static const struct WorldTheme THEMES[6]={
  { 0x3C3C41FF, 0x5A5550FF, 0x6E6964FF, 0xB48C32FF },
  { 0xD2E1F0FF, 0x8CA0B4FF, 0xAAC3DCFF, 0x64C8FFFF },
  { 0x231919FF, 0x461E19FF, 0x5A281EFF, 0xFF5014FF },
  { 0x283223FF, 0x2D2828FF, 0x1E2319FF, 0x78C850FF },
  { 0x8C8269FF, 0xA09173FF, 0xB4A582FF, 0x3CC8DCFF },
  { 0x190F14FF, 0x32141EFF, 0x461928FF, 0xDC1E32FF }
};

V3 LevelSpawnPoint(int player){ return v3(player==0? -2.0f: 2.0f, 0.0f, -48.0f); }
bool LevelExitReached(void){
  if(!WAVE.levelCleared) return false;
  for(int p=0;p<2;p++) if(PlayerAlive(p) && PlayerPos(p).z>48.0f) return true;
  return false;
}

void LoadLevel(int w,int l){
  G.world=w; G.level=l; nCols=0; nProps=0;
  ClearEnemies(); memset(&WAVE,0,sizeof(WAVE));
  rngSeed(LevelSeed(w,l));
  const struct WorldTheme* thm=&THEMES[w<6?w:0];

  AddCollider(v3(0,5,-60),v3(40,6,2)); AddCollider(v3(0,5, 60),v3(40,6,2));
  AddCollider(v3(-36,5,0),v3(2,6,60)); AddCollider(v3( 36,5,0),v3(2,6,60));

  WAVE.curRound=1; WAVE.totalRounds=3 + (l%3);
  G.roundsTotal=WAVE.totalRounds; G.round=1;
  WAVE.enemiesSpawned=0;
  WAVE.enemiesToSpawn=6 + l*3 + w*4 + (CFG.players-1)*4;
  WAVE.spawnTimer=1.0f; WAVE.roundActive=true; WAVE.levelCleared=false;
  WAVE.spawnPointCount=8;
  for(int i=0;i<8;i++){
    f32 a=(f32)i/8.0f*2*PI;
    WAVE.spawnPoints[i]=v3(sinf(a)*22.0f,0.0f,cosf(a)*22.0f);
  }

  int numB=12 + rngInt(0,6);
  for(int i=0;i<numB && nProps<MAX_PROPS-8;i++){
    f32 px=rngRange(-26,26), pz=rngRange(-38,38);
    if((fabsf(px)<6.0f && fabsf(pz)<8.0f) || pz<-42.0f || pz>42.0f) continue;
    f32 sx=rngRange(3.5f,7.0f), sz=rngRange(3.5f,7.0f), sy=rngRange(4.0f,10.0f);
    PROPS[nProps++]=(struct LevelProp){ v3(px,sy*0.5f,pz), v3(sx,sy,sz), 0, thm->wallCol, 0 };
    AddCollider(v3(px,sy*0.5f,pz),v3(sx*0.5f+0.4f,sy*0.5f,sz*0.5f+0.4f));
    if(nProps<MAX_PROPS-4){
      PROPS[nProps++]=(struct LevelProp){ v3(px-sx*0.5f-1,3,pz-sz*0.5f-1), v3(1.2f,6,1.2f), 0, thm->pillarCol, 1 };
      PROPS[nProps++]=(struct LevelProp){ v3(px+sx*0.5f+1,3,pz+sz*0.5f+1), v3(1.2f,6,1.2f), 0, thm->pillarCol, 1 };
    }
  }
  if(l==LEVELS_PER_WORLD-1) SpawnBoss(w,v3(0,0,18)); else G.bossActive=0;
  PlayersRespawn();
}

void DrawWorld(void){
  const struct WorldTheme* thm=&THEMES[G.world<6?G.world:0];
  for(int x=-2;x<=2;x++) for(int z=-3;z<=3;z++){
    u32 c=((x+z)&1)? thm->groundCol : Shade(thm->groundCol,0.88f);
    DrawGroundQuad(v3(x*24.0f,0.0f,z*24.0f),24.0f,24.0f,c);
  }
  DrawBox(v3(0,4,-59),v3(76,8,2),thm->wallCol); DrawBox(v3(0,4, 59),v3(76,8,2),thm->wallCol);
  DrawBox(v3(-35,4,0),v3(2,8,118),thm->wallCol); DrawBox(v3( 35,4,0),v3(2,8,118),thm->wallCol);
  u32 gc=WAVE.levelCleared? 0x50FF8CFF:0xFF3C3CFF;
  DrawBox(v3(-5,5,48),v3(1.5f,10,1.5f),thm->pillarCol);
  DrawBox(v3( 5,5,48),v3(1.5f,10,1.5f),thm->pillarCol);
  DrawBox(v3( 0,9.5f,48),v3(11.5f,1.5f,1.5f),gc);
  for(int i=0;i<nProps;i++){
    struct LevelProp* p=&PROPS[i];
    if(p->kind==1) DrawCylinder(v3(p->pos.x,0,p->pos.z),p->sz.x*0.5f,p->sz.y,p->col);
    else DrawBoxRot(p->pos,p->sz,p->yaw,p->col);
  }
}

struct Particle{ bool active; V3 pos,vel; f32 life,maxLife; u32 col; f32 sz; };
static struct Particle PARTS[MAX_PARTICLES];
struct Pickup{ bool active; int type; V3 pos; f32 animT; };
static struct Pickup PUPS[MAX_PICKUPS];

void Burst(V3 p,u32 col,int n,f32 spd){
  if(CFG.lowDetail) n/=2;
  for(int i=0;i<MAX_PARTICLES && n>0;i++) if(!PARTS[i].active){
    PARTS[i].active=true; PARTS[i].pos=p;
    f32 a=rngRange(0,2*PI), el=rngRange(-0.5f,1.2f);
    PARTS[i].vel=v3(cosf(a)*spd*rngRange(0.4f,1.0f), el*spd, sinf(a)*spd*rngRange(0.4f,1.0f));
    PARTS[i].maxLife=PARTS[i].life=rngRange(0.35f,0.75f);
    PARTS[i].col=col; PARTS[i].sz=rngRange(0.12f,0.30f);
    n--;
  }
}
void UpdateParticles(f32 dt){
  for(int i=0;i<MAX_PARTICLES;i++) if(PARTS[i].active){
    PARTS[i].life-=dt;
    if(PARTS[i].life<=0){ PARTS[i].active=false; continue; }
    PARTS[i].vel.y-=14.0f*dt;
    PARTS[i].pos=v3add(PARTS[i].pos,v3scale(PARTS[i].vel,dt));
    if(PARTS[i].pos.y<=0){ PARTS[i].pos.y=0; PARTS[i].vel=v3(0,0,0); }
  }
}
void DrawParticles(void){
  for(int i=0;i<MAX_PARTICLES;i++) if(PARTS[i].active){
    f32 t=PARTS[i].life/PARTS[i].maxLife;
    DrawBox(PARTS[i].pos,v3(PARTS[i].sz,PARTS[i].sz,PARTS[i].sz),MixCol(PARTS[i].col,0,1.0f-t));
  }
}

void SpawnPickup(int type,V3 pos){
  for(int i=0;i<MAX_PICKUPS;i++) if(!PUPS[i].active){
    PUPS[i]=(struct Pickup){true,type,pos,rngRange(0,6.0f)}; return;
  }
}
void UpdatePickups(f32 dt){
  for(int i=0;i<MAX_PICKUPS;i++){
    struct Pickup* p=&PUPS[i]; if(!p->active) continue;
    p->animT+=dt*3.0f;
    for(int pl=0;pl<2;pl++) if(PlayerAlive(pl) && v3dist(PlayerPos(pl),p->pos)<1.8f){
      if(p->type==0) PlayerHeal(pl,35.0f);
      else if(p->type==1) PL[pl].energy=clampf(PL[pl].energy+40.0f,0,100);
      else if(p->type==2) PlayerAddXP(pl,150);
      else { PL[pl].energy=100.0f; PlayerHeal(pl,20.0f); }
      Burst(p->pos,0xFFFF64FF,16,5.0f); SFX_Play(SFX_PICKUP);
      p->active=false; break;
    }
  }
}
void DrawPickups(void){
  for(int i=0;i<MAX_PICKUPS;i++){
    struct Pickup* p=&PUPS[i]; if(!p->active) continue;
    f32 bob=sinf(p->animT)*0.25f + 0.6f;
    u32 c=p->type==0? 0x3CFF5AFF : (p->type==1? 0x3CB4FFFF : (p->type==2? 0xFFD700FF:0xFF50DCFF));
    DrawBoxRot(v3(p->pos.x,p->pos.y+bob,p->pos.z),v3(0.5f,0.5f,0.5f),p->animT,c);
  }
}

static V3 WTHR[256]; static int WTHR_N=0;
void UpdateWeather(f32 dt){
  G.timeOfDay+=dt*0.01f; if(G.timeOfDay>1.0f) G.timeOfDay-=1.0f;
  WTHR_N=CFG.lowDetail? 64 : (G.world==W_FROZEN||G.world==W_BURNING? 200:100);
  for(int i=0;i<WTHR_N;i++){
    WTHR[i].y-= (G.world==W_FROZEN? 8.0f : 24.0f)*dt;
    if(WTHR[i].y<0) WTHR[i]=v3(rngRange(-35,35),rngRange(12,25),rngRange(-50,50));
  }
}
void DrawWeather(int view){
  u32 wc=G.world==W_BURNING? 0xFF641EE0 : (G.world==W_HAUNTED? 0x8CFFA080 : 0xC8DCFFB0);
  for(int i=0;i<WTHR_N;i++) DrawBox(WTHR[i],v3(0.08f,G.world==W_FROZEN?0.15f:0.6f,0.08f),wc);
}
void UpdateHazards(f32 dt){
  if(G.world==W_BURNING) for(int p=0;p<2;p++)
    if(PlayerAlive(p) && fabsf(PlayerPos(p).x)>22.0f) PlayerDamage(p,12.0f*dt,PlayerPos(p));
}

void SFX_Play(int id){ (void)id; }

void HUD_Draw(int view,int pl){
  f32 rx,ry,rw,rh; ViewRect(view,&rx,&ry,&rw,&rh);
  char buf[64];
  snprintf(buf,sizeof(buf),"P%d LV.%d",pl+1,PlayerLevel(pl));
  DrawText2D(view,24,20,3.0f,0xFFFFFFFF,buf);
  DrawBar2D(view,24,50,180,14,PlayerHpRatio(pl),0x501414C8,0xE62828FF);
  DrawBar2D(view,24,68,140,10,PlayerEnergyRatio(pl),0x143250C8,0x28B4FFFF);
  DrawBar2D(view,24,82,140,6,PlayerXpRatio(pl),0x323214C8,0xFFD700FF);
  static const char* AN[AB_COUNT]={"DASH","SPIN","QUAKE","HEAL"};
  snprintf(buf,sizeof(buf),"ABILITY: %s",AN[PlayerCurAbility(pl)]);
  DrawText2D(view,24,96,2.0f,0xC8E6FFFF,buf);
  if(PlayerDowned(pl)){
    DrawText2D(view,rw*0.5f-140,rh*0.5f-20,3.5f,0xFF2828FF,"DOWNED! HOLD L2 TO REVIVE");
    DrawBar2D(view,rw*0.5f-100,rh*0.5f+20,200,12,PlayerBleedout(pl),0x280000C8,0xFFC81EFF);
  }
  if(G.bossActive==0){
    snprintf(buf,sizeof(buf),"ROUND %d / %d",G.round,G.roundsTotal);
    DrawText2D(view,rw*0.5f-60,24,2.5f,0xF0F0F0FF,buf);
  } else if(BossIsAlive()){
    DrawText2D(view,rw*0.5f-120,rh-64,2.5f,0xFFC850FF,BossGetName());
    DrawBar2D(view,rw*0.5f-180,rh-40,360,16,BossHpRatio(),0x3C0A0ADC,0xFF1E1EFF);
  }
}

int main(int argc,char* argv[]){
  (void)argc; (void)argv;
  PadInit(); RendererInit(); ResetPlayers();
  u64 lastUs=NowUs(); f32 dt=1.0f/60.0f;
  while(1){
    u64 curUs=NowUs();
    f32 ft=(f32)(curUs-lastUs)/1000000.0f; lastUs=curUs;
    if(ft<=0||ft>0.2f) ft=1.0f/60.0f;
    dt=ft;
    G.fpsAvg=lerpf(G.fpsAvg,1.0f/dt,0.05f);
    if(G.fpsAvg<50.0f && !CFG.lowDetail && ++G.fpsLowStreak>180) CFG.lowDetail=1;

    PadPoll();
    if(padHit(1,PB_START)) PlayerJoin(1);
    if(padAnyHit(PB_SELECT)) CFG.splitVertical^=1;

    if(G.state==GS_TITLE){
      if(padHit(0,PB_SQUARE)) CFG.lowDetail^=1;
      if(padAnyHit(PB_CROSS)){ ResetPlayers(); LoadLevel(0,0); G.state=GS_PLAY; }
    } else if(G.state==GS_PLAY){
      if(padAnyHit(PB_START)) G.state=GS_PAUSE;
      UpdatePlayers(dt); UpdateEnemies(dt); UpdateBoss(dt);
      UpdatePickups(dt); UpdateParticles(dt); UpdateWeather(dt); UpdateHazards(dt);
      if(LevelExitReached()){
        int nl=G.level+1, nw=G.world;
        if(nl>=LEVELS_PER_WORLD){ nl=0; nw++; }
        if(nw>=W_COUNT) G.state=GS_VICTORY; else LoadLevel(nw,nl);
      }
      if(!PlayerAlive(0) && (CFG.players==1 || !PlayerAlive(1))) G.state=GS_DEAD;
    } else if(G.state==GS_PAUSE){
      if(padAnyHit(PB_START)) G.state=GS_PLAY;
    } else if(G.state==GS_DEAD){
      if(padAnyHit(PB_CROSS)){ PlayersRespawn(); LoadLevel(G.world,G.level); G.state=GS_PLAY; }
    } else if(G.state==GS_VICTORY){
      if(padAnyHit(PB_CROSS)) G.state=GS_TITLE;
    }

    BeginFrame();
    if(G.state==GS_PLAY || G.state==GS_PAUSE || G.state==GS_DEAD){
      int views=(CFG.players==2)?2:1;
      for(int v=0;v<views;v++){
        V3 eye,at;
        PlayerCamera(v,&eye,&at);
        SetViewCamera(v,eye,at);
        DrawWorld(); DrawPickups(); DrawPlayers();
        DrawEnemies(); DrawBoss(); DrawParticles(); DrawWeather(v);
        HUD_Draw(v,v);
      }
      if(G.state==GS_PAUSE) DrawText2D(-1,560,340,4.0f,0xFFFFFFFF,"PAUSED");
      if(G.state==GS_DEAD)  DrawText2D(-1,520,340,4.0f,0xFF2828FF,"YOU DIED\nCROSS: RETRY");
    } else if(G.state==GS_TITLE){
      DrawText2D(-1,380,180,6.0f,0xF02828FF,"DARK LEGACY");
      DrawText2D(-1,410,240,3.5f,0xC8B478FF,"BROTHERS OF THE FALLEN");
      DrawText2D(-1,450,420,2.5f,0xFFFFFFFF,"PRESS CROSS (X) TO START");
      DrawText2D(-1,420,460,2.5f,0xB4DCFFFF,"PRESS START ON PAD 2 FOR CO-OP");
    } else if(G.state==GS_VICTORY){
      DrawText2D(-1,400,260,5.0f,0xFFD700FF,"CAMPAIGN COMPLETE!");
      DrawText2D(-1,430,340,3.0f,0xC8F0C8FF,"THE REALM IS PURIFIED");
      DrawText2D(-1,450,450,2.5f,0xFFFFFFFF,"PRESS CROSS (X) TO CONTINUE");
    }
    EndFrame();
  }
  return 0;
}
