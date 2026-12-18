#include <stdio.h>
#include <malloc.h>
#include <string.h>
#include <math.h>
#include <sys/time.h>
#include <ppu-types.h>
#include <sysutil/video.h>
#include <rsx/gcm_sys.h>
#include <rsx/rsx.h>
#include <io/pad.h>

// --- Fix Button Definitions ---
#define PB_TRIANGLE 0x0008
#define PB_SQUARE   0x0080
#define PB_CROSS    0x4000
#define PB_CIRCLE   0x2000
#define PB_START    0x0008 // In some SDKs Start/Triangle overlap, check PadData
#define PI 3.14159265f

// --- RSX / Graphics Engine ---
static gcmContextData* g_context = NULL;
static u32* g_fb[2];
static u32* g_pixbuf;
static u32 g_offset[2];
static int g_cur_fb = 0;
#define FB_W 640
#define FB_H 360

static void GpuInit() {
    void* host_addr = memalign(1024 * 1024, 1024 * 1024);
    rsxInit(&g_context, 0x10000, 1024 * 1024, host_addr);
    videoState state;
    videoGetState(VIDEO_PRIMARY, 0, &state);
    videoConfiguration vconfig = {VIDEO_RESOLUTION_720P, VIDEO_ASPECT_16_9, 0};
    videoConfigure(VIDEO_PRIMARY, &vconfig, NULL, 0);
    videoFlip(VIDEO_PRIMARY, 0);
    g_fb[0] = (u32*)memalign(64, 1280 * 720 * 4);
    g_fb[1] = (u32*)memalign(64, 1280 * 720 * 4);
    rsxAddressToOffset(g_fb[0], &g_offset[0]);
    rsxAddressToOffset(g_fb[1], &g_offset[1]);
    gcmSetDisplayBuffer(0, g_offset[0], 1280 * 4, 1280, 720);
    gcmSetDisplayBuffer(1, g_offset[1], 1280 * 4, 1280, 720);
    g_pixbuf = (u32*)malloc(FB_W * FB_H * 4);
}

static void GpuFlip() {
    u32* dest = g_fb[g_cur_fb];
    for(int y=0; y<720; y++) {
        for(int x=0; x<1280; x++) {
            dest[y*1280+x] = g_pixbuf[(y/2)*FB_W + (x/2)];
        }
    }
    gcmSetFlip(g_context, g_cur_fb);
    rsxFlushBuffer(g_context);
    g_cur_fb = !g_cur_fb;
    videoFlip(VIDEO_PRIMARY, g_cur_fb);
}

// --- Game Logic ---
struct Entity { float x, z, hp; bool active; int type; };
static Entity g_player = {0, 0, 100.0f, true, 0};
static Entity g_enemies[10];
static int g_level = 1; // 1: Fire, 2: Ice, 3: Devil Throne
static bool g_won = false;

static void ResetLevel() {
    g_player.x = 0; g_player.z = -5;
    for(int i=0; i<10; i++) {
        g_enemies[i].active = (i < (g_level * 3));
        g_enemies[i].x = (float)(rand()%20 - 10);
        g_enemies[i].z = (float)(rand()%10 + 5);
        g_enemies[i].hp = 30.0f + (g_level * 20);
    }
}

int main(int argc, char* argv[]) {
    ioPadInit(7);
    GpuInit();
    ResetLevel();

    while(1) {
        // Input
        padInfo pinfo; ioPadGetInfo(&pinfo);
        padData pdata;
        float dx = 0, dz = 0;
        bool attacking = false;

        if(pinfo.status[0]) {
            ioPadGetData(0, &pdata);
            if(pdata.ANA_L_H < 50) dx = -0.2f;
            if(pdata.ANA_L_H > 200) dx = 0.2f;
            if(pdata.ANA_L_V < 50) dz = -0.2f;
            if(pdata.ANA_L_V > 200) dz = 0.2f;
            if(pdata.BTN_CROSS || pdata.BTN_SQUARE) attacking = true;
        }

        g_player.x += dx; g_player.z += dz;

        // Enemy AI & Combat
        int alive = 0;
        for(int i=0; i<10; i++) {
            if(!g_enemies[i].active) continue;
            alive++;
            // Move toward player
            if(g_enemies[i].x < g_player.x) g_enemies[i].x += 0.05f;
            else g_enemies[i].x -= 0.05f;
            if(g_enemies[i].z < g_player.z) g_enemies[i].z += 0.05f;
            else g_enemies[i].z -= 0.05f;

            // Combat
            float dist = sqrtf(powf(g_enemies[i].x-g_player.x,2)+powf(g_enemies[i].z-g_player.z,2));
            if(attacking && dist < 1.5f) g_enemies[i].hp -= 2.0f;
            if(dist < 0.8f) g_player.hp -= 0.1f;
            if(g_enemies[i].hp <= 0) g_enemies[i].active = false;
        }

        if(alive == 0 && !g_won) {
            g_level++;
            if(g_level > 3) g_won = true;
            else ResetLevel();
        }

        // Draw Screen
        u32 bg = (g_level==1)?0x440000:(g_level==2)?0x000044:0x220022;
        for(int i=0; i<FB_W*FB_H; i++) g_pixbuf[i] = bg;

        // Draw Player (White box)
        int px = (int)(g_player.x * 20) + FB_W/2;
        int pz = (int)(g_player.z * 20) + FB_H/2;
        for(int yy=-5; yy<5; yy++)
            for(int xx=-5; xx<5; xx++)
                if(px+xx>=0 && px+xx<FB_W && pz+yy>=0 && pz+yy<FB_H)
                    g_pixbuf[(pz+yy)*FB_W+(px+xx)] = 0xFFFFFF;

        // Draw Enemies (Red boxes)
        for(int i=0; i<10; i++) {
            if(!g_enemies[i].active) continue;
            int ex = (int)(g_enemies[i].x * 20) + FB_W/2;
            int ez = (int)(g_enemies[i].z * 20) + FB_H/2;
            for(int yy=-4; yy<4; yy++)
                for(int xx=-4; xx<4; xx++)
                    if(ex+xx>=0 && ex+xx<FB_W && ez+yy>=0 && ez+yy<FB_H)
                        g_pixbuf[(ez+yy)*FB_W+(ex+xx)] = 0xFF0000;
        }

        // Simple HUD: Draw Level Bar
        for(int i=0; i<g_level*20; i++) g_pixbuf[10*FB_W + (10+i)] = 0x00FF00;

        GpuFlip();
        if(g_player.hp <= 0) { g_player.hp = 100; g_level = 1; ResetLevel(); }
    }
    return 0;
}
