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
    // Fixed rsxInit for PSL1GHT
    rsxInit(&g_context, 0x10000, 1024 * 1024, host_addr);
    
    videoState state;
    videoGetState(VIDEO_PRIMARY, 0, &state);
    
    // Fixed: Changed VIDEO_RESOLUTION_720P to VIDEO_RESOLUTION_720 per your error log
    videoConfiguration vconfig = {VIDEO_RESOLUTION_720, VIDEO_ASPECT_16_9, 0};
    videoConfigure(VIDEO_PRIMARY, &vconfig, NULL, 0);
    
    // Fixed: Changed videoFlip to videoSetFlip per your error log
    videoSetFlip(VIDEO_PRIMARY, 0);
    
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
    // Simple 2x Software Upscale to 720p
    for(int y=0; y<720; y++) {
        for(int x=0; x<1280; x++) {
            dest[y*1280+x] = g_pixbuf[(y/2)*FB_W + (x/2)];
        }
    }
    
    gcmSetFlip(g_context, g_cur_fb);
    rsxFlushBuffer(g_context);
    
    // Fixed: Changed videoFlip to videoSetFlip per your error log
    videoSetFlip(VIDEO_PRIMARY, g_cur_fb);
    
    g_cur_fb = !g_cur_fb;
}

// --- Level of Devil: Gameplay Logic ---
struct Entity { float x, z, hp; bool active; };
static Entity g_player = {0, 0, 100.0f, true};
static Entity g_enemies[10];
static int g_level = 1; 
static bool g_won = false;

static void ResetLevel() {
    g_player.x = 0; g_player.z = -5;
    g_player.hp = 100.0f;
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
        // Input Handling
        padInfo pinfo; 
        ioPadGetInfo(&pinfo);
        padData pdata;
        float dx = 0, dz = 0;
        bool attacking = false;

        if(pinfo.status[0]) {
            ioPadGetData(0, &pdata);
            if(pdata.ANA_L_H < 50)  dx = -0.25f;
            if(pdata.ANA_L_H > 200) dx = 0.25f;
            if(pdata.ANA_L_V < 50)  dz = -0.25f;
            if(pdata.ANA_L_V > 200) dz = 0.25f;
            if(pdata.BTN_CROSS || pdata.BTN_SQUARE) attacking = true;
        }

        g_player.x += dx; 
        g_player.z += dz;

        // Enemy AI & Combat (3 Levels of Difficulty)
        int alive = 0;
        for(int i=0; i<10; i++) {
            if(!g_enemies[i].active) continue;
            alive++;
            
            // Move toward player
            float ex = g_enemies[i].x;
            float ez = g_enemies[i].z;
            if(ex < g_player.x) g_enemies[i].x += 0.06f; else g_enemies[i].x -= 0.06f;
            if(ez < g_player.z) g_enemies[i].z += 0.06f; else g_enemies[i].z -= 0.06f;

            // Combat logic
            float dist = sqrtf(((ex-g_player.x)*(ex-g_player.x)) + ((ez-g_player.z)*(ez-g_player.z)));
            if(attacking && dist < 1.6f) g_enemies[i].hp -= 3.0f;
            if(dist < 0.9f) g_player.hp -= 0.2f;
            
            if(g_enemies[i].hp <= 0) g_enemies[i].active = false;
        }

        // Progression
        if(alive == 0 && !g_won) {
            g_level++;
            if(g_level > 3) g_won = true;
            else ResetLevel();
        }

        // Draw Background
        u32 bg = (g_level==1)?0x550000:(g_level==2)?0x000055:0x220022;
        if(g_won) bg = 0x004400; // Green for win
        for(int i=0; i<FB_W*FB_H; i++) g_pixbuf[i] = bg;

        // Draw Player (White)
        int px = (int)(g_player.x * 15) + FB_W/2;
        int pz = (int)(g_player.z * 15) + FB_H/2;
        for(int yy=-6; yy<6; yy++)
            for(int xx=-6; xx<6; xx++)
                if(px+xx>=0 && px+xx<FB_W && pz+yy>=0 && pz+yy<FB_H)
                    g_pixbuf[(pz+yy)*FB_W+(px+xx)] = 0xFFFFFF;

        // Draw Enemies (Red)
        for(int i=0; i<10; i++) {
            if(!g_enemies[i].active) continue;
            int ex = (int)(g_enemies[i].x * 15) + FB_W/2;
            int ez = (int)(g_enemies[i].z * 15) + FB_H/2;
            for(int yy=-5; yy<5; yy++)
                for(int xx=-5; xx<5; xx++)
                    if(ex+xx>=0 && ex+xx<FB_W && ez+yy>=0 && ez+yy<FB_H)
                        g_pixbuf[(ez+yy)*FB_W+(ex+xx)] = 0xFF3333;
        }

        // Draw Simple Health Bar (Green)
        for(int i=0; i<(int)g_player.hp; i++) {
            if(i < FB_W) g_pixbuf[20*FB_W + (20+i)] = 0x00FF00;
        }

        GpuFlip();
        
        // Death Reset
        if(g_player.hp <= 0) { 
            g_level = 1; 
            ResetLevel(); 
        }
    }
    return 0;
}
