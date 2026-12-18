//=====================================================================
// DARK LEGACY: BROTHERS OF THE FALLEN (PSL1GHT PS3)
// CHUNK 1/5: Native Headers, RSX Initialization, Math & Pad Input
//=====================================================================
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <malloc.h>
#include <sys/time.h>
#include <ppu-types.h>
#include <io/pad.h>
#include <sysutil/video.h>
#include <rsx/gcm_sys.h>
#include <rsx/rsx.h>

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
  if(host_addr){
    rsxInit(&g_context, 0x10000, 1024*1024, host_addr);
  }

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
    gcmSetFlip(g_context, (u8)g_cur_fb);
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
  f32 d=b-a;
  while(d > PI) { d -= 2.0f*PI; }
  while(d < -PI) { d += 2.0f*PI; }
  return a+d*t;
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
#define PB_CROSS    0x0001
#define PB_CIRCLE   0x0002
#define PB_SQUARE   0x0004
#define PB_TRI      0x0008
#define PB_TRIANGLE 0x0008
#define PB_L1       0x0010
#define PB_R1       0x0020
#define PB_L2       0x0040
#define PB_R2       0x0080
#define PB_START    0x0100
#define PB_SELECT   0x0200
#define PB_UP       0x1000
#define PB_DOWN     0x2000
#define PB_LEFT     0x4000
#define PB_RIGHT    0x8000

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
        if(d.BTN_TRIANGLE) P[i].btn|=PB_TRIANGLE;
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
  for(int i=0;i<REN_W*REN_H;i++){
    g_pixbuf[i]=0x14141E;
    g_zbuf[i]=1e9f;
  }
}
void EndFrame(void){ GpuFlip(); }
// ============================================================================
// PARTICLE ENGINE (Snow, Rain, Embers, Blood, Magic, Sparks)
// ============================================================================
#define MAX_PARTICLES 384

enum ParticleType {
    PART_SPARK = 0,
    PART_BLOOD,
    PART_EMBER,
    PART_SNOW,
    PART_RAIN,
    PART_MAGIC,
    PART_SHOCKWAVE
};

struct Particle {
    Vec3  pos;
    Vec3  vel;
    u32   color;
    float life;
    float max_life;
    float size;
    u8    type;
    u8    active;
};

static Particle g_particles[MAX_PARTICLES];

void Particles_Init() {
    memset(g_particles, 0, sizeof(g_particles));
}

void SpawnParticle(Vec3 pos, Vec3 vel, u32 color, float life, float size, u8 type) {
    for (int i = 0; i < MAX_PARTICLES; i++) {
        if (!g_particles[i].active) {
            g_particles[i].pos = pos;
            g_particles[i].vel = vel;
            g_particles[i].color = color;
            g_particles[i].life = life;
            g_particles[i].max_life = life;
            g_particles[i].size = size;
            g_particles[i].type = type;
            g_particles[i].active = 1;
            return;
        }
    }
}

void Particles_Burst(Vec3 pos, u32 color, int count, float speed, u8 type) {
    for (int i = 0; i < count; i++) {
        float theta = ((float)(rand() % 360)) * (PI / 180.0f);
        float phi   = ((float)(rand() % 180) - 90.0f) * (PI / 180.0f);
        float spd   = speed * (0.4f + 0.6f * ((float)(rand() % 100) / 100.0f));
        Vec3 vel = {
            cosf(phi) * cosf(theta) * spd,
            sinf(phi) * spd + 1.5f,
            cosf(phi) * sinf(theta) * spd
        };
        SpawnParticle(pos, vel, color, 0.4f + 0.5f * ((float)(rand() % 100) / 100.0f), 0.15f, type);
    }
}

void Particles_Update(float dt, int weather_type) {
    // Ambient weather spawning
    if (rand() % 3 == 0) {
        Vec3 wpos = {
            ((float)(rand() % 100) - 50.0f),
            18.0f,
            ((float)(rand() % 100) - 50.0f)
        };
        if (weather_type == 1) { // Snow (World 2: Frozen Kingdom)
            SpawnParticle(wpos, (Vec3){0.5f, -2.5f, 0.2f}, 0xFFFFFFFF, 6.0f, 0.18f, PART_SNOW);
        } else if (weather_type == 2) { // Embers (World 3 & 6: Burning / Devil)
            Vec3 epos = { wpos.x, 0.2f, wpos.z };
            SpawnParticle(epos, (Vec3){0.2f, 1.8f + (float)(rand()%100)*0.01f, 0.1f}, 0xFFFF5500, 4.0f, 0.15f, PART_EMBER);
        } else if (weather_type == 3) { // Rain / Blood rain (Haunted Forest / Devil)
            SpawnParticle(wpos, (Vec3){-0.5f, -14.0f, -0.5f}, 0xFF5588CC, 1.5f, 0.12f, PART_RAIN);
        }
    }

    for (int i = 0; i < MAX_PARTICLES; i++) {
        if (!g_particles[i].active) continue;
        
        g_particles[i].pos.x += g_particles[i].vel.x * dt;
        g_particles[i].pos.y += g_particles[i].vel.y * dt;
        g_particles[i].pos.z += g_particles[i].vel.z * dt;
        
        if (g_particles[i].type == PART_SPARK || g_particles[i].type == PART_BLOOD) {
            g_particles[i].vel.y -= 9.8f * dt; // Gravity
            if (g_particles[i].pos.y < 0.0f) {
                g_particles[i].pos.y = 0.0f;
                g_particles[i].vel.x *= 0.6f;
                g_particles[i].vel.z *= 0.6f;
            }
        }
        
        g_particles[i].life -= dt;
        if (g_particles[i].life <= 0.0f) {
            g_particles[i].active = 0;
        }
    }
}

void Particles_Draw(const Mat4* vp) {
    for (int i = 0; i < MAX_PARTICLES; i++) {
        if (!g_particles[i].active) continue;
        DrawBox3D(vp, g_particles[i].pos, 
                  (Vec3){g_particles[i].size, g_particles[i].size, g_particles[i].size}, 
                  g_particles[i].color);
    }
}

// ============================================================================
// PLAYER DATA & PROGRESSION SYSTEM
// ============================================================================
#define ABILITY_DASH   0
#define ABILITY_SPIN   1
#define ABILITY_QUAKE  2
#define ABILITY_HEAL   3

struct Player {
    int   id;            // 0 = Brother 1 (Solaris), 1 = Brother 2 (Ignis)
    Vec3  pos;
    Vec3  vel;
    float rot_y;
    
    float hp;
    float max_hp;
    float energy;
    float max_energy;
    
    int   level;
    int   xp;
    int   xp_next;
    int   gold;
    
    // Stats
    float attack_power;
    float defense;
    float speed;
    
    // Combat state
    int   is_attacking;
    float attack_timer;
    int   combo_step;
    float combo_window;
    
    // Ability Cooldowns (in seconds)
    float cd_dash;
    float cd_spin;
    float cd_quake;
    float cd_heal;
    
    // Status
    int   is_downed;
    float bleedout_timer;
    int   is_dead;
    float invuln_timer;
    float revive_progress; // Used when brother is reviving them
    int   is_reviving_other;
    
    // Visual armor evolution tier (0 = Novice, 1 = Knight, 2 = Champion, 3 = Demigod)
    int   armor_tier;
};

static Player g_players[2];
static int    g_num_players = 1; // 1 = Single Player, 2 = Split-Screen Co-Op

void Player_Init(Player* p, int id) {
    memset(p, 0, sizeof(Player));
    p->id         = id;
    p->pos        = (Vec3){ (id == 0) ? -2.0f : 2.0f, 0.0f, 0.0f };
    p->rot_y      = 0.0f;
    
    p->level      = 1;
    p->xp         = 0;
    p->xp_next    = 100;
    p->gold       = 0;
    
    p->max_hp     = 100.0f;
    p->hp         = p->max_hp;
    p->max_energy = 100.0f;
    p->energy     = p->max_energy;
    
    p->attack_power = 25.0f;
    p->defense      = 5.0f;
    p->speed        = 7.0f;
    p->armor_tier   = 0;
}

void Player_AddXP(Player* p, int amount) {
    p->xp += amount;
    while (p->xp >= p->xp_next) {
        p->xp -= p->xp_next;
        p->level++;
        p->xp_next = (int)((float)p->xp_next * 1.45f);
        
        // Stat upgrades upon level up
        p->max_hp       += 20.0f;
        p->hp            = p->max_hp;
        p->max_energy   += 10.0f;
        p->energy        = p->max_energy;
        p->attack_power += 6.0f;
        p->defense      += 2.0f;
        p->speed        += 0.2f;
        
        // Armor tier unlocks
        if (p->level >= 15)      p->armor_tier = 3;
        else if (p->level >= 10) p->armor_tier = 2;
        else if (p->level >= 5)  p->armor_tier = 1;
        
        // Level-up burst VFX
        Particles_Burst(p->pos, 0xFFFFFF00, 30, 4.0f, PART_MAGIC);
    }
}

void Player_TakeDamage(Player* p, float damage) {
    if (p->invuln_timer > 0.0f || p->is_downed || p->is_dead) return;
    
    float actual_dmg = damage * (100.0f / (100.0f + p->defense));
    if (actual_dmg < 1.0f) actual_dmg = 1.0f;
    
    p->hp -= actual_dmg;
    p->invuln_timer = 0.5f;
    
    Particles_Burst(p->pos, 0xFFFF2222, 12, 3.0f, PART_BLOOD);
    
    if (p->hp <= 0.0f) {
        p->hp = 0.0f;
        p->is_downed = 1;
        p->bleedout_timer = 20.0f; // 20 seconds to revive brother
        p->revive_progress = 0.0f;
        if (g_num_players == 1) {
            p->is_dead = 1; // Instant death in single player
        }
    }
}

// ============================================================================
// PLAYER CONTROLLER & ABILITIES
// ============================================================================
void Player_Update(Player* p, const PadState* pad, float dt) {
    // Cooldown decrements
    if (p->cd_dash > 0.0f)  p->cd_dash -= dt;
    if (p->cd_spin > 0.0f)  p->cd_spin -= dt;
    if (p->cd_quake > 0.0f) p->cd_quake -= dt;
    if (p->cd_heal > 0.0f)  p->cd_heal -= dt;
    if (p->invuln_timer > 0.0f) p->invuln_timer -= dt;
    
    // Natural energy regeneration
    if (p->energy < p->max_energy) {
        p->energy += 12.0f * dt;
        if (p->energy > p->max_energy) p->energy = p->max_energy;
    }
    
    // Handle Downed state
    if (p->is_downed) {
        p->bleedout_timer -= dt;
        if (p->bleedout_timer <= 0.0f) {
            p->is_downed = 0;
            p->is_dead = 1;
        }
        return;
    }
    if (p->is_dead) return;

    // Movement calculation
    float move_x = pad->stick_lx;
    float move_z = pad->stick_ly;
    float mag = sqrtf(move_x * move_x + move_z * move_z);
    
    if (mag > 0.15f) {
        float norm_x = move_x / mag;
        float norm_z = move_z / mag;
        p->pos.x += norm_x * p->speed * dt;
        p->pos.z += norm_z * p->speed * dt;
        p->rot_y = atan2f(norm_x, norm_z);
    }
    
    // ------------------------------------------------------------------------
    // Basic Attack Combo (Square)
    // ------------------------------------------------------------------------
    if (p->combo_window > 0.0f) p->combo_window -= dt;
    else p->combo_step = 0;
    
    if (p->attack_timer > 0.0f) {
        p->attack_timer -= dt;
    } else if (pad->btn_pressed & PB_SQUARE) {
        p->combo_step = (p->combo_step % 3) + 1;
        p->attack_timer = 0.28f;
        p->combo_window = 0.6f;
        p->energy = (p->energy >= 5.0f) ? (p->energy - 5.0f) : 0.0f;
        
        // Attack Swing VFX
        Vec3 swing_pos = {
            p->pos.x + sinf(p->rot_y) * 1.2f,
            p->pos.y + 0.8f,
            p->pos.z + cosf(p->rot_y) * 1.2f
        };
        u32 swing_col = (p->id == 0) ? 0xFF00AAFF : 0xFFFF4400;
        Particles_Burst(swing_pos, swing_col, 8, 2.5f, PART_SPARK);
    }
    
    // ------------------------------------------------------------------------
    // Ability 1: Dash (Cross / X)
    // ------------------------------------------------------------------------
    if ((pad->btn_pressed & PB_CROSS) && p->cd_dash <= 0.0f && p->energy >= 15.0f) {
        p->energy -= 15.0f;
        p->cd_dash = 1.2f;
        p->invuln_timer = 0.35f;
        p->pos.x += sinf(p->rot_y) * 4.5f;
        p->pos.z += cosf(p->rot_y) * 4.5f;
        Particles_Burst(p->pos, 0xFF88FFFF, 16, 2.0f, PART_MAGIC);
    }
    
    // ------------------------------------------------------------------------
    // Ability 2: Whirlwind Spin Slash (Circle)
    // ------------------------------------------------------------------------
    if ((pad->btn_pressed & PB_CIRCLE) && p->cd_spin <= 0.0f && p->energy >= 30.0f) {
        p->energy -= 30.0f;
        p->cd_spin = 3.5f;
        p->attack_timer = 0.5f;
        Particles_Burst(p->pos, (p->id == 0) ? 0xFF3399FF : 0xFFFF5500, 28, 4.0f, PART_SPARK);
    }
    
    // ------------------------------------------------------------------------
    // Ability 3: Earth Quake / Ground Slam (Triangle)
    // ------------------------------------------------------------------------
    if ((pad->btn_pressed & PB_TRIANGLE) && p->cd_quake <= 0.0f && p->energy >= 40.0f) {
        p->energy -= 40.0f;
        p->cd_quake = 6.0f;
        p->attack_timer = 0.6f;
        Vec3 ground_pos = { p->pos.x, 0.1f, p->pos.z };
        Particles_Burst(ground_pos, 0xFFDD8822, 35, 5.0f, PART_SHOCKWAVE);
    }
    
    // ------------------------------------------------------------------------
    // Ability 4: Heal Pulse / Blessing (R1)
    // ------------------------------------------------------------------------
    if ((pad->btn_pressed & PB_R1) && p->cd_heal <= 0.0f && p->energy >= 50.0f) {
        p->energy -= 50.0f;
        p->cd_heal = 12.0f;
        p->hp += p->max_hp * 0.40f;
        if (p->hp > p->max_hp) p->hp = p->max_hp;
        Particles_Burst(p->pos, 0xFF33FF55, 24, 3.5f, PART_MAGIC);
        
        // Co-op shared healing if partner is nearby
        if (g_num_players > 1) {
            int other_id = 1 - p->id;
            Player* other = &g_players[other_id];
            if (!other->is_dead && !other->is_downed) {
                float dist = Vec3_Distance(p->pos, other->pos);
                if (dist < 10.0f) {
                    other->hp += other->max_hp * 0.25f;
                    if (other->hp > other->max_hp) other->hp = other->max_hp;
                    Particles_Burst(other->pos, 0xFF33FF55, 16, 2.5f, PART_MAGIC);
                }
            }
        }
    }
}

// ----------------------------------------------------------------------------
// Co-Op Revive System (Hold L2 near fallen brother)
// ----------------------------------------------------------------------------
void HandleCoopRevive(float dt, const PadState* pad0, const PadState* pad1) {
    if (g_num_players < 2) return;
    
    Player* p1 = &g_players[0];
    Player* p2 = &g_players[1];
    
    // P1 reviving P2
    if (!p1->is_downed && !p1->is_dead && p2->is_downed) {
        if ((pad0->btn_held & PB_L2) && Vec3_Distance(p1->pos, p2->pos) < 2.5f) {
            p1->is_reviving_other = 1;
            p2->revive_progress += dt * 0.65f; // ~1.5s to revive
            SpawnParticle(p2->pos, (Vec3){0, 1.5f, 0}, 0xFF00FF88, 0.4f, 0.15f, PART_MAGIC);
            if (p2->revive_progress >= 1.0f) {
                p2->is_downed = 0;
                p2->hp = p2->max_hp * 0.45f;
                p2->revive_progress = 0.0f;
                p2->invuln_timer = 2.0f;
                Particles_Burst(p2->pos, 0xFF00FFCC, 30, 4.0f, PART_MAGIC);
            }
        } else {
            p1->is_reviving_other = 0;
        }
    } else {
        p1->is_reviving_other = 0;
    }
    
    // P2 reviving P1
    if (!p2->is_downed && !p2->is_dead && p1->is_downed) {
        if ((pad1->btn_held & PB_L2) && Vec3_Distance(p2->pos, p1->pos) < 2.5f) {
            p2->is_reviving_other = 1;
            p1->revive_progress += dt * 0.65f;
            SpawnParticle(p1->pos, (Vec3){0, 1.5f, 0}, 0xFF00FF88, 0.4f, 0.15f, PART_MAGIC);
            if (p1->revive_progress >= 1.0f) {
                p1->is_downed = 0;
                p1->hp = p1->max_hp * 0.45f;
                p1->revive_progress = 0.0f;
                p1->invuln_timer = 2.0f;
                Particles_Burst(p1->pos, 0xFF00FFCC, 30, 4.0f, PART_MAGIC);
            }
        } else {
            p2->is_reviving_other = 0;
        }
    } else {
        p2->is_reviving_other = 0;
    }
}

// ============================================================================
// PROCEDURAL 3D CHARACTER RENDERING
// ============================================================================
void DrawPlayer(const Mat4* vp, const Player* p) {
    if (p->is_dead) return;
    
    // Visual flash during invulnerability
    if (p->invuln_timer > 0.0f && (((int)(p->invuln_timer * 20.0f)) % 2 == 0)) {
        return;
    }
    
    // Downed crawling appearance
    if (p->is_downed) {
        DrawBox3D(vp, (Vec3){p->pos.x, 0.3f, p->pos.z}, (Vec3){0.8f, 0.35f, 1.2f}, 0xFF882222);
        return;
    }
    
    // Base colors according to Brother identity (P1 = Azure Champion, P2 = Crimson Vanguard)
    u32 armor_col = (p->id == 0) ? 0xFF2255AA : 0xFFAA2222;
    u32 trim_col  = (p->id == 0) ? 0xFF55CCFF : 0xFFFF8822;
    
    // Armor tier visual evolution upgrades
    if (p->armor_tier >= 1) armor_col = (p->id == 0) ? 0xFF3377DD : 0xFFCC3333;
    if (p->armor_tier >= 2) trim_col  = 0xFFFFD700; // Gold trim
    if (p->armor_tier >= 3) armor_col = 0xFF222222; // Demigod Obsidian Armor
    
    // Torso & Body
    DrawBox3D(vp, (Vec3){p->pos.x, p->pos.y + 0.9f, p->pos.z}, (Vec3){0.55f, 0.7f, 0.35f}, armor_col);
    
    // Head / Helm
    DrawBox3D(vp, (Vec3){p->pos.x, p->pos.y + 1.55f, p->pos.z}, (Vec3){0.35f, 0.35f, 0.35f}, trim_col);
    
    // Pauldrons (Shoulders)
    DrawBox3D(vp, (Vec3){p->pos.x - 0.42f, p->pos.y + 1.2f, p->pos.z}, (Vec3){0.25f, 0.25f, 0.3f}, trim_col);
    DrawBox3D(vp, (Vec3){p->pos.x + 0.42f, p->pos.y + 1.2f, p->pos.z}, (Vec3){0.25f, 0.25f, 0.3f}, trim_col);
    
    // Legs
    DrawBox3D(vp, (Vec3){p->pos.x - 0.18f, p->pos.y + 0.35f, p->pos.z}, (Vec3){0.2f, 0.65f, 0.22f}, 0xFF333333);
    DrawBox3D(vp, (Vec3){p->pos.x + 0.18f, p->pos.y + 0.35f, p->pos.z}, (Vec3){0.2f, 0.65f, 0.22f}, 0xFF333333);
    
    // Glowing Broadsword / Halberd
    float weapon_angle = (p->attack_timer > 0.0f) ? (p->rot_y + 1.2f) : (p->rot_y + 0.3f);
    Vec3 sword_pos = {
        p->pos.x + sinf(weapon_angle) * 0.65f,
        p->pos.y + 0.9f,
        p->pos.z + cosf(weapon_angle) * 0.65f
    };
    u32 blade_col = (p->armor_tier >= 2) ? 0xFF00FFFF : 0xFFE0E0E0;
    DrawBox3D(vp, sword_pos, (Vec3){0.12f, 0.95f, 0.12f}, blade_col);
    
    // Level 15+ Demigod Wings / Aura
    if (p->armor_tier >= 3) {
        DrawBox3D(vp, (Vec3){p->pos.x - 0.55f, p->pos.y + 1.3f, p->pos.z - 0.2f}, (Vec3){0.6f, 0.2f, 0.05f}, 0xFFFFCC00);
        DrawBox3D(vp, (Vec3){p->pos.x + 0.55f, p->pos.y + 1.3f, p->pos.z - 0.2f}, (Vec3){0.6f, 0.2f, 0.05f}, 0xFFFFCC00);
    }
}
// ============================================================================
// ENEMY ARCHETYPES & BOSS SYSTEM
// ============================================================================
#define MAX_ENEMIES     32
#define MAX_PROJECTILES 32

enum EnemyType {
    ENEMY_NORMAL = 0,   // Undead Legionnaire (balanced)
    ENEMY_FAST,         // Shadow Hound (high speed, lower HP)
    ENEMY_HEAVY,        // Stone Golem (slow, heavy damage, high armor)
    ENEMY_RANGED,       // Nether Cultist (shoots blood fireballs)
    ENEMY_ELITE,        // Death Knight (spins, dashes, high resistance)
    ENEMY_MINIBOSS,     // Abomination (crushing slams, huge HP pool)
    
    // World Bosses
    BOSS_FORGOTTEN_KING,// World 1 Boss: The Cursed Monarch
    BOSS_FROST_COLOSSUS,// World 2 Boss: Glacial Behemoth
    BOSS_PYRE_LEVIATHAN,// World 3 Boss: Magma Serpent
    BOSS_SHADOW_LORD,   // World 4 Boss: Phantom Nightmare
    BOSS_ANCIENT_PHARAOH,// World 5 Boss: Crypt Sovereign
    BOSS_ARCHDEMON,     // World 6 Boss: Balor of the Pit
    BOSS_FINAL_MALAKOR  // Final Campaign Boss: Malakor the Usurper (2 Phases)
};

struct Projectile {
    Vec3  pos;
    Vec3  vel;
    float damage;
    float life;
    u32   color;
    u8    from_enemy;
    u8    active;
};

struct Enemy {
    int       id;
    EnemyType type;
    Vec3      pos;
    Vec3      vel;
    float     rot_y;
    
    float     hp;
    float     max_hp;
    float     damage;
    float     speed;
    float     size;
    u32       color;
    
    float     attack_cd;
    float     special_cd;
    int       phase;           // Used for multi-phase Boss encounters
    int       target_player;   // Nearest brother index (0 or 1)
    u8        active;
};

static Enemy      g_enemies[MAX_ENEMIES];
static Projectile g_projectiles[MAX_PROJECTILES];

// ----------------------------------------------------------------------------
// PROJECTILE PIPELINE
// ----------------------------------------------------------------------------
void Projectiles_Init() {
    memset(g_projectiles, 0, sizeof(g_projectiles));
}

void SpawnProjectile(Vec3 pos, Vec3 vel, float damage, float life, u32 color, u8 from_enemy) {
    for (int i = 0; i < MAX_PROJECTILES; i++) {
        if (!g_projectiles[i].active) {
            g_projectiles[i].pos = pos;
            g_projectiles[i].vel = vel;
            g_projectiles[i].damage = damage;
            g_projectiles[i].life = life;
            g_projectiles[i].color = color;
            g_projectiles[i].from_enemy = from_enemy;
            g_projectiles[i].active = 1;
            return;
        }
    }
}

void Projectiles_Update(float dt) {
    for (int i = 0; i < MAX_PROJECTILES; i++) {
        if (!g_projectiles[i].active) continue;
        
        g_projectiles[i].pos.x += g_projectiles[i].vel.x * dt;
        g_projectiles[i].pos.y += g_projectiles[i].vel.y * dt;
        g_projectiles[i].pos.z += g_projectiles[i].vel.z * dt;
        g_projectiles[i].life -= dt;
        
        if (g_projectiles[i].life <= 0.0f) {
            g_projectiles[i].active = 0;
            continue;
        }
        
        // Damage players if hostile
        if (g_projectiles[i].from_enemy) {
            for (int p = 0; p < g_num_players; p++) {
                Player* plyr = &g_players[p];
                if (!plyr->is_dead && !plyr->is_downed) {
                    if (Vec3_Distance(g_projectiles[i].pos, plyr->pos) < 1.0f) {
                        Player_TakeDamage(plyr, g_projectiles[i].damage);
                        g_projectiles[i].active = 0;
                        break;
                    }
                }
            }
        }
    }
}

void Projectiles_Draw(const Mat4* vp) {
    for (int i = 0; i < MAX_PROJECTILES; i++) {
        if (!g_projectiles[i].active) continue;
        DrawBox3D(vp, g_projectiles[i].pos, (Vec3){0.25f, 0.25f, 0.25f}, g_projectiles[i].color);
    }
}

// ----------------------------------------------------------------------------
// ENEMY SPAWNER & FACTORY
// ----------------------------------------------------------------------------
void Enemies_Init() {
    memset(g_enemies, 0, sizeof(g_enemies));
    Projectiles_Init();
}

void SpawnEnemy(EnemyType type, Vec3 pos, float stat_mult) {
    for (int i = 0; i < MAX_ENEMIES; i++) {
        if (!g_enemies[i].active) {
            Enemy* e = &g_enemies[i];
            e->id = i;
            e->type = type;
            e->pos = pos;
            e->vel = (Vec3){0,0,0};
            e->active = 1;
            e->phase = 1;
            e->attack_cd = 0.5f;
            e->special_cd = 2.0f;
            
            switch (type) {
                case ENEMY_NORMAL:
                    e->max_hp = 50.0f * stat_mult;
                    e->damage = 12.0f * stat_mult;
                    e->speed = 4.2f;
                    e->size = 0.6f;
                    e->color = 0xFFAAAAAA;
                    break;
                case ENEMY_FAST:
                    e->max_hp = 30.0f * stat_mult;
                    e->damage = 8.0f * stat_mult;
                    e->speed = 6.8f;
                    e->size = 0.45f;
                    e->color = 0xFFFF4444;
                    break;
                case ENEMY_HEAVY:
                    e->max_hp = 140.0f * stat_mult;
                    e->damage = 25.0f * stat_mult;
                    e->speed = 2.5f;
                    e->size = 1.0f;
                    e->color = 0xFF555555;
                    break;
                case ENEMY_RANGED:
                    e->max_hp = 40.0f * stat_mult;
                    e->damage = 14.0f * stat_mult;
                    e->speed = 3.5f;
                    e->size = 0.5f;
                    e->color = 0xFF8822CC;
                    break;
                case ENEMY_ELITE:
                    e->max_hp = 220.0f * stat_mult;
                    e->damage = 30.0f * stat_mult;
                    e->speed = 4.5f;
                    e->size = 0.85f;
                    e->color = 0xFFFF8800;
                    break;
                case ENEMY_MINIBOSS:
                    e->max_hp = 500.0f * stat_mult;
                    e->damage = 40.0f * stat_mult;
                    e->speed = 3.2f;
                    e->size = 1.35f;
                    e->color = 0xFFCC1144;
                    break;
                // Boss Configurations
                default:
                    e->max_hp = (type == BOSS_FINAL_MALAKOR) ? (2400.0f * stat_mult) : (1200.0f * stat_mult);
                    e->damage = 35.0f * stat_mult;
                    e->speed = 3.8f;
                    e->size = 1.75f;
                    e->color = 0xFFFFD700;
                    break;
            }
            e->hp = e->max_hp;
            return;
        }
    }
}

// ----------------------------------------------------------------------------
// ENEMY COMBAT & AI LOGIC
// ----------------------------------------------------------------------------
void Enemies_Update(float dt) {
    for (int i = 0; i < MAX_ENEMIES; i++) {
        Enemy* e = &g_enemies[i];
        if (!e->active) continue;
        
        // Find closest target brother
        int best_p = -1;
        float best_dist = 999999.0f;
        for (int p = 0; p < g_num_players; p++) {
            if (!g_players[p].is_dead && !g_players[p].is_downed) {
                float d = Vec3_Distance(e->pos, g_players[p].pos);
                if (d < best_dist) {
                    best_dist = d;
                    best_p = p;
                }
            }
        }
        
        if (best_p == -1) continue; // All brothers down
        e->target_player = best_p;
        Player* target = &g_players[best_p];
        
        // Rotate towards target
        float dx = target->pos.x - e->pos.x;
        float dz = target->pos.z - e->pos.z;
        e->rot_y = atan2f(dx, dz);
        
        if (e->attack_cd > 0.0f) e->attack_cd -= dt;
        if (e->special_cd > 0.0f) e->special_cd -= dt;
        
        // AI Type Behaviors
        if (e->type == ENEMY_RANGED) {
            // Keep distance and cast fireballs
            if (best_dist > 8.0f) {
                e->pos.x += sinf(e->rot_y) * e->speed * dt;
                e->pos.z += cosf(e->rot_y) * e->speed * dt;
            } else if (best_dist < 5.0f) {
                e->pos.x -= sinf(e->rot_y) * e->speed * dt;
                e->pos.z -= cosf(e->rot_y) * e->speed * dt;
            }
            
            if (e->attack_cd <= 0.0f) {
                e->attack_cd = 2.2f;
                Vec3 pvel = { sinf(e->rot_y) * 12.0f, 0.0f, cosf(e->rot_y) * 12.0f };
                SpawnProjectile((Vec3){e->pos.x, 1.0f, e->pos.z}, pvel, e->damage, 3.0f, 0xFFFF3333, 1);
            }
        } else if (e->type >= BOSS_FORGOTTEN_KING) {
            // ----------------------------------------------------------------
            // BOSS ADVANCED PATTERNS & MULTI-PHASE SCRIPTING
            // ----------------------------------------------------------------
            if (e->hp < (e->max_hp * 0.5f) && e->phase == 1) {
                e->phase = 2; // Phase 2 Rage Mode
                e->speed *= 1.35f;
                Particles_Burst(e->pos, 0xFFFF0055, 45, 6.0f, PART_SHOCKWAVE);
            }
            
            // Advance towards player
            if (best_dist > 2.2f) {
                e->pos.x += sinf(e->rot_y) * e->speed * dt;
                e->pos.z += cosf(e->rot_y) * e->speed * dt;
            }
            
            // Regular Melee Slam
            if (best_dist <= 2.8f && e->attack_cd <= 0.0f) {
                e->attack_cd = 1.4f;
                Player_TakeDamage(target, e->damage);
                Particles_Burst(target->pos, 0xFFFF8800, 16, 3.0f, PART_SPARK);
            }
            
            // Special Boss AOE / Projectile Nova
            if (e->special_cd <= 0.0f) {
                e->special_cd = (e->phase == 2) ? 3.0f : 5.0f;
                int bolts = (e->phase == 2) ? 12 : 8;
                for (int b = 0; b < bolts; b++) {
                    float ang = ((float)b / (float)bolts) * (2.0f * PI);
                    Vec3 pvel = { cosf(ang) * 9.0f, 0.0f, sinf(ang) * 9.0f };
                    SpawnProjectile(e->pos, pvel, e->damage * 0.8f, 3.5f, 0xFFFF00FF, 1);
                }
                Particles_Burst(e->pos, 0xFFFFCC00, 25, 4.5f, PART_SHOCKWAVE);
            }
        } else {
            // Standard Melee Tracking
            if (best_dist > 1.2f) {
                e->pos.x += sinf(e->rot_y) * e->speed * dt;
                e->pos.z += cosf(e->rot_y) * e->speed * dt;
            } else if (e->attack_cd <= 0.0f) {
                e->attack_cd = 1.1f;
                Player_TakeDamage(target, e->damage);
            }
        }
        
        // Check Player attacks hitting this Enemy
        for (int p = 0; p < g_num_players; p++) {
            Player* plyr = &g_players[p];
            if (plyr->attack_timer > 0.15f) {
                float hit_range = (plyr->cd_spin > 3.0f) ? 3.5f : 1.9f;
                if (Vec3_Distance(plyr->pos, e->pos) < hit_range) {
                    float player_dmg = plyr->attack_power * (1.0f + 0.35f * plyr->combo_step);
                    e->hp -= player_dmg;
                    
                    // Knockback
                    e->pos.x += sinf(plyr->rot_y) * 0.4f;
                    e->pos.z += cosf(plyr->rot_y) * 0.4f;
                    
                    Particles_Burst(e->pos, 0xFFFF3333, 8, 2.5f, PART_BLOOD);
                    
                    if (e->hp <= 0.0f) {
                        e->active = 0;
                        int xp_gain = (e->type >= BOSS_FORGOTTEN_KING) ? 500 : (20 + (int)e->type * 15);
                        Player_AddXP(plyr, xp_gain);
                        plyr->gold += 5 + (int)e->type * 5;
                        Particles_Burst(e->pos, 0xFFFFD700, 20, 4.0f, PART_MAGIC);
                        break;
                    }
                }
            }
        }
    }
}

void Enemies_Draw(const Mat4* vp) {
    for (int i = 0; i < MAX_ENEMIES; i++) {
        Enemy* e = &g_enemies[i];
        if (!e->active) continue;
        
        // Render 3D Body
        Vec3 b_size = { e->size, e->size * 1.5f, e->size };
        DrawBox3D(vp, (Vec3){e->pos.x, e->pos.y + b_size.y * 0.5f, e->pos.z}, b_size, e->color);
        
        // Head / Crown for Bosses
        if (e->type >= BOSS_FORGOTTEN_KING) {
            Vec3 crown_pos = { e->pos.x, e->pos.y + b_size.y + 0.3f, e->pos.z };
            DrawBox3D(vp, crown_pos, (Vec3){0.5f, 0.4f, 0.5f}, 0xFFFF2222);
        }
    }
}
// ============================================================================
// 30-LEVEL CAMPAIGN DIRECTOR & WORLD GENERATOR
// ============================================================================
static int   g_world_id    = 0;   // 0 to 5 (6 Worlds)
static int   g_level_id    = 0;   // 0 to 4 (5 Levels per world = 30 Levels)
static int   g_current_wave = 1;
static int   g_max_waves    = 3;
static float g_wave_timer   = 2.0f;
static int   g_game_over    = 0;
static int   g_victory      = 0;

void LoadLevel(int world, int level) {
    g_world_id     = world;
    g_level_id     = level;
    g_current_wave = 1;
    g_wave_timer   = 1.5f;
    
    // Clear entities and projectiles
    Enemies_Init();
    Particles_Init();
    
    // Reset player positions to arena entrance
    for (int i = 0; i < 2; i++) {
        g_players[i].pos = (Vec3){ (i == 0) ? -2.5f : 2.5f, 0.0f, -8.0f };
        g_players[i].rot_y = 0.0f;
        g_players[i].is_downed = 0;
        g_players[i].is_dead = 0;
        g_players[i].hp = g_players[i].max_hp;
        g_players[i].energy = g_players[i].max_energy;
    }
}

void WaveDirector_Update(float dt) {
    if (g_game_over || g_victory) return;
    
    // Count active enemies
    int active_enemies = 0;
    for (int i = 0; i < MAX_ENEMIES; i++) {
        if (g_enemies[i].active) active_enemies++;
    }
    
    // Check if wave cleared
    if (active_enemies == 0) {
        g_wave_timer -= dt;
        if (g_wave_timer <= 0.0f) {
            float diff_mult = 1.0f + (g_world_id * 0.45f) + (g_level_id * 0.12f);
            
            // Level 5 of each world is a BOSS arena
            if (g_level_id == 4) {
                if (g_current_wave == 1) {
                    // Spawn World Boss
                    EnemyType btype = (EnemyType)(BOSS_FORGOTTEN_KING + g_world_id);
                    if (g_world_id == 5 && g_current_wave == 1) {
                        btype = BOSS_FINAL_MALAKOR;
                    }
                    SpawnEnemy(btype, (Vec3){0.0f, 0.0f, 8.0f}, diff_mult);
                    g_current_wave++;
                } else {
                    // Boss Defeated! Progress to next world or trigger victory
                    if (g_world_id == 5) {
                        g_victory = 1;
                    } else {
                        LoadLevel(g_world_id + 1, 0);
                    }
                }
            } else {
                // Regular levels (3 Waves)
                if (g_current_wave <= g_max_waves) {
                    int spawn_count = 3 + g_current_wave * 2 + g_world_id;
                    for (int s = 0; s < spawn_count; s++) {
                        float angle = ((float)s / (float)spawn_count) * (2.0f * PI);
                        Vec3 epos = { sinf(angle) * 12.0f, 0.0f, cosf(angle) * 12.0f };
                        
                        EnemyType etype = ENEMY_NORMAL;
                        int roll = rand() % 100;
                        if (roll > 80 && g_world_id >= 2)     etype = ENEMY_ELITE;
                        else if (roll > 60 && g_world_id >= 1) etype = ENEMY_RANGED;
                        else if (roll > 40)                    etype = ENEMY_FAST;
                        else if (roll > 25)                    etype = ENEMY_HEAVY;
                        
                        SpawnEnemy(etype, epos, diff_mult);
                    }
                    g_current_wave++;
                    g_wave_timer = 3.0f;
                } else {
                    // Level Completed -> Advance to next level
                    LoadLevel(g_world_id, g_level_id + 1);
                }
            }
        }
    }
}

// ============================================================================
// HUD & SPLIT-SCREEN USER INTERFACE
// ============================================================================
void DrawHUD(int p_idx, int vx, int vy, int vw, int vh) {
    Player* p = &g_players[p_idx];
    
    // Position offsets relative to player viewport
    int ox = vx + 15;
    int oy = vy + 12;
    
    // HP Bar (Red)
    DrawRect(ox, oy, 124, 10, 0xFF222222);
    int hp_w = (int)((p->hp / p->max_hp) * 120.0f);
    if (hp_w < 0) hp_w = 0;
    DrawRect(ox + 2, oy + 2, hp_w, 6, 0xFFFF2222);
    
    // Energy Bar (Blue/Cyan)
    DrawRect(ox, oy + 12, 94, 7, 0xFF222222);
    int en_w = (int)((p->energy / p->max_energy) * 90.0f);
    if (en_w < 0) en_w = 0;
    DrawRect(ox + 2, oy + 13, en_w, 4, 0xFF00DDFF);
    
    // XP Bar (Gold)
    DrawRect(ox, oy + 21, 94, 5, 0xFF222222);
    int xp_w = (int)(((float)p->xp / (float)p->xp_next) * 90.0f);
    if (xp_w < 0) xp_w = 0;
    DrawRect(ox + 2, oy + 22, xp_w, 3, 0xFFFFCC00);
    
    // Downed / Bleedout Warning
    if (p->is_downed) {
        DrawRect(vx + vw / 2 - 50, vy + vh / 2 - 12, 100, 24, 0xCCAA0000);
        int revive_w = (int)(p->revive_progress * 96.0f);
        DrawRect(vx + vw / 2 - 48, vy + vh / 2 + 4, revive_w, 5, 0xFF00FF66);
    }
    
    // Boss Health Bar (Top screen center)
    for (int i = 0; i < MAX_ENEMIES; i++) {
        if (g_enemies[i].active && g_enemies[i].type >= BOSS_FORGOTTEN_KING) {
            int bx = vx + vw / 2 - 100;
            int by = vy + 12;
            DrawRect(bx, by, 204, 12, 0xFF111111);
            int bhp_w = (int)((g_enemies[i].hp / g_enemies[i].max_hp) * 200.0f);
            if (bhp_w < 0) bhp_w = 0;
            DrawRect(bx + 2, by + 2, bhp_w, 8, 0xFFFF8800);
            break;
        }
    }
}

// ============================================================================
// SCENE RENDERING PIPELINE
// ============================================================================
void RenderPlayerView(int p_idx, int vx, int vy, int vw, int vh) {
    Player* p = &g_players[p_idx];
    
    // Camera Tracking
    Vec3 cam_target = { p->pos.x, p->pos.y + 0.8f, p->pos.z };
    Vec3 cam_pos    = { p->pos.x, p->pos.y + 9.5f, p->pos.z - 11.5f };
    
    Mat4 view = Mat4_LookAt(cam_pos, cam_target, (Vec3){0.0f, 1.0f, 0.0f});
    Mat4 proj = Mat4_Perspective(60.0f * (PI / 180.0f), (float)vw / (float)vh, 0.5f, 75.0f);
    Mat4 vp   = Mat4_Mul(&proj, &view);
    
    // World visual themes
    u32 ground_col = 0xFF2A2A2A;
    u32 grid_col   = 0xFF3D3D3D;
    if (g_world_id == 1) { ground_col = 0xFF99B4C8; grid_col = 0xFFC0D8E8; } // Frozen
    if (g_world_id == 2) { ground_col = 0xFF441810; grid_col = 0xFF882810; } // Burning
    if (g_world_id == 3) { ground_col = 0xFF142414; grid_col = 0xFF244824; } // Haunted
    if (g_world_id == 4) { ground_col = 0xFF5C5438; grid_col = 0xFF8A7E54; } // Lost City
    if (g_world_id == 5) { ground_col = 0xFF2A0808; grid_col = 0xFF661010; } // Devil's Realm
    
    DrawFloorGrid(&vp, grid_col, ground_col);
    
    // World Props / Pillars
    for (int i = -2; i <= 2; i += 2) {
        DrawBox3D(&vp, (Vec3){(float)i * 6.0f, 2.5f, 10.0f}, (Vec3){0.8f, 5.0f, 0.8f}, 0xFF444448);
        DrawBox3D(&vp, (Vec3){(float)i * 6.0f, 2.5f, -10.0f}, (Vec3){0.8f, 5.0f, 0.8f}, 0xFF444448);
    }
    
    // Entities
    for (int i = 0; i < g_num_players; i++) {
        DrawPlayer(&vp, &g_players[i]);
    }
    Enemies_Draw(&vp);
    Projectiles_Draw(&vp);
    Particles_Draw(&vp);
    
    // Overlay HUD
    DrawHUD(p_idx, vx, vy, vw, vh);
}

// ============================================================================
// MAIN GAME ENTRY POINT
// ============================================================================
int main(int argc, char* argv[]) {
    // 1. Initialize PS3 Hardware Controllers & Video
    ioPadInit(7);
    GpuInit();
    
    // 2. Initialize Game Engine
    Player_Init(&g_players[0], 0);
    Player_Init(&g_players[1], 1);
    LoadLevel(0, 0);
    
    struct timeval last_time, cur_time;
    gettimeofday(&last_time, NULL);
    
    // 3. Main Game Loop
    while (1) {
        // Delta time calculation
        gettimeofday(&cur_time, NULL);
        float dt = (float)(cur_time.tv_sec - last_time.tv_sec) + 
                   (float)(cur_time.tv_usec - last_time.tv_usec) * 1e-6f;
        last_time = cur_time;
        if (dt > 0.05f) dt = 0.05f; // Clamp to avoid physics explosion
        
        // Input Handling
        PadState pad0, pad1;
        ReadPad(0, &pad0);
        ReadPad(1, &pad1);
        
        // Start button toggles Split-Screen Co-Op mode
        if (pad1.btn_pressed & PB_START) {
            g_num_players = (g_num_players == 1) ? 2 : 1;
        }
        
        // Game Over / Victory Reset
        if ((g_game_over || g_victory) && ((pad0.btn_pressed & PB_CROSS) || (pad1.btn_pressed & PB_CROSS))) {
            g_game_over = 0;
            g_victory = 0;
            Player_Init(&g_players[0], 0);
            Player_Init(&g_players[1], 1);
            LoadLevel(0, 0);
        }
        
        // Weather type derived from active world
        int weather = 0;
        if (g_world_id == 1) weather = 1; // Snow
        if (g_world_id == 2 || g_world_id == 5) weather = 2; // Embers
        if (g_world_id == 3) weather = 3; // Rain
        
        // Engine Updates
        Player_Update(&g_players[0], &pad0, dt);
        if (g_num_players > 1) {
            Player_Update(&g_players[1], &pad1, dt);
            HandleCoopRevive(dt, &pad0, &pad1);
        }
        
        // Check Defeat condition
        if (g_num_players == 1 && g_players[0].is_dead) {
            g_game_over = 1;
        } else if (g_num_players == 2 && g_players[0].is_dead && g_players[1].is_dead) {
            g_game_over = 1;
        }
        
        Enemies_Update(dt);
        Projectiles_Update(dt);
        Particles_Update(dt, weather);
        WaveDirector_Update(dt);
        
        // 4. Render Frame
        u32 sky_color = (g_world_id == 5) ? 0xFF180404 : 0xFF10141C;
        ClearBuffer(sky_color);
        
        if (g_num_players == 1) {
            // Fullscreen Viewport for Player 1
            RenderPlayerView(0, 0, 0, FB_WIDTH, FB_HEIGHT);
        } else {
            // Split-Screen Viewports (Top: Player 1, Bottom: Player 2)
            RenderPlayerView(0, 0, 0, FB_WIDTH, FB_HEIGHT / 2);
            DrawRect(0, (FB_HEIGHT / 2) - 1, FB_WIDTH, 2, 0xFF000000); // Divider line
            RenderPlayerView(1, 0, FB_HEIGHT / 2, FB_WIDTH, FB_HEIGHT / 2);
        }
        
        // Game Over Banner
        if (g_game_over) {
            DrawRect(FB_WIDTH / 2 - 80, FB_HEIGHT / 2 - 18, 160, 36, 0xCC111111);
            DrawRect(FB_WIDTH / 2 - 76, FB_HEIGHT / 2 - 14, 152, 28, 0xCC881111);
        } else if (g_victory) {
            DrawRect(FB_WIDTH / 2 - 90, FB_HEIGHT / 2 - 18, 180, 36, 0xCC111111);
            DrawRect(FB_WIDTH / 2 - 86, FB_HEIGHT / 2 - 14, 172, 28, 0xCC118833);
        }
        
        // 5. Flip RSX Framebuffer
        GpuFlip();
    }
    
    return 0;
}
