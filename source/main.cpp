#include <stdio.h>
#include <malloc.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include <ppu-types.h>
#include <sysutil/video.h>
#include <rsx/gcm_sys.h>
#include <rsx/rsx.h>
#include <io/pad.h>

// --- Hardcoded 720p Specs (To fix the "Broken Screen") ---
#define WIDTH  1280
#define HEIGHT 720
#define PITCH  5120 // 1280 * 4 bytes (CRITICAL FIX)

static gcmContextData* g_context = NULL;
static u32* g_fb[2];
static u32  g_offset[2];
static int  g_cur_fb = 0;

// --- Simple Devil Survival Game ---
struct Entity { float x, y, hp; int active; };
static Entity g_player = {640.0f, 360.0f, 100.0f, 1};
static Entity g_enemies[5];
static int g_level = 1;

// Direct VRAM Drawing (Fast & Fixed Pitch)
static void DrawBox(u32* vram, int x, int y, int w, int h, u32 color) {
    if (x < 0) x = 0; if (y < 0) y = 0;
    if (x + w > WIDTH) w = WIDTH - x;
    if (y + h > HEIGHT) h = HEIGHT - y;

    for (int i = 0; i < h; i++) {
        // We use PITCH/4 to calculate the exact row start in 32-bit units
        u32* row = vram + ((y + i) * (PITCH / 4)) + x;
        for (int j = 0; j < w; j++) {
            row[j] = color;
        }
    }
}

static void GpuInit() {
    // 1. Setup RSX
    void* host_addr = memalign(1024 * 1024, 1024 * 1024);
    rsxInit(&g_context, 0x10000, 1024 * 1024, host_addr);

    // 2. Setup 720p Video (Match exactly what the TV expects)
    videoConfiguration vconfig;
    memset(&vconfig, 0, sizeof(videoConfiguration));
    vconfig.resolution = VIDEO_RESOLUTION_720;
    vconfig.aspect     = VIDEO_ASPECT_16_9;
    vconfig.format     = VIDEO_BUFFER_FORMAT_XRGB;
    videoConfigure(VIDEO_PRIMARY, &vconfig, NULL, 0);

    // 3. Allocate in VRAM with high alignment (1024) to stop scrambling
    u32 fb_size = HEIGHT * PITCH;
    g_fb[0] = (u32*)rsxMemalign(1024, fb_size);
    g_fb[1] = (u32*)rsxMemalign(1024, fb_size);

    rsxAddressToOffset(g_fb[0], &g_offset[0]);
    rsxAddressToOffset(g_fb[1], &g_offset[1]);

    // 4. Force Linear Display (Stops the "Static" look)
    gcmSetDisplayBuffer(0, g_offset[0], PITCH, WIDTH, HEIGHT);
    gcmSetDisplayBuffer(1, g_offset[1], PITCH, WIDTH, HEIGHT);
}

static void ResetLevel() {
    g_player.x = 640; g_player.y = 360; g_player.hp = 100;
    for(int i=0; i<5; i++) {
        g_enemies[i].active = 1;
        g_enemies[i].x = (float)(rand() % 1000 + 100);
        g_enemies[i].y = (float)(rand() % 500 + 100);
        g_enemies[i].hp = 30.0f;
    }
}

int main(int argc, char* argv[]) {
    ioPadInit(7);
    GpuInit();
    ResetLevel();

    while(1) {
        // --- 1. Control (Locked for 30 FPS feel) ---
        padInfo pinfo; ioPadGetInfo(&pinfo);
        int attack = 0;
        if(pinfo.status[0]) {
            padData pdata;
            ioPadGetData(0, &pdata);
            if(pdata.ANA_L_H < 50)  g_player.x -= 4.0f;
            if(pdata.ANA_L_H > 200) g_player.x += 4.0f;
            if(pdata.ANA_L_V < 50)  g_player.y -= 4.0f;
            if(pdata.ANA_L_V > 200) g_player.y += 4.0f;
            if(pdata.BTN_CROSS) attack = 1;
        }

        // --- 2. Game Logic ---
        int alive = 0;
        for(int i=0; i<5; i++) {
            if(!g_enemies[i].active) continue;
            alive++;
            // Chase Player
            if(g_enemies[i].x < g_player.x) g_enemies[i].x += 1.5f; else g_enemies[i].x -= 1.5f;
            if(g_enemies[i].y < g_player.y) g_enemies[i].y += 1.5f; else g_enemies[i].y -= 1.5f;

            float dx = g_enemies[i].x - g_player.x;
            float dy = g_enemies[i].y - g_player.y;
            float dist = sqrtf(dx*dx + dy*dy);

            if(attack && dist < 60.0f) g_enemies[i].hp -= 5.0f;
            if(dist < 30.0f) g_player.hp -= 1.0f;
            if(g_enemies[i].hp <= 0) g_enemies[i].active = 0;
        }

        if(alive == 0 || g_player.hp <= 0) ResetLevel();

        // --- 3. Rendering ---
        u32* vram = g_fb[g_cur_fb];
        
        // Background Clear
        memset(vram, 0x11, HEIGHT * PITCH); 

        // Draw World Boundaries
        DrawBox(vram, 100, 100, 1080, 520, 0x222222);

        // Draw Player (Blue Hero)
        DrawBox(vram, (int)g_player.x - 20, (int)g_player.y - 20, 40, 40, 0x00AAFF);

        // Draw Enemies (Red Devils)
        for(int i=0; i<5; i++) {
            if(g_enemies[i].active)
                DrawBox(vram, (int)g_enemies[i].x - 15, (int)g_enemies[i].y - 15, 30, 30, 0xFF3300);
        }

        // HUD Health Bar
        DrawBox(vram, 50, 50, (int)g_player.hp * 2, 20, 0x00FF00);

        // --- 4. Sync & 30 FPS Cap ---
        gcmSetFlip(g_context, g_cur_fb);
        rsxFlushBuffer(g_context);
        gcmSetWaitFlip(g_context); 
        
        g_cur_fb = !g_cur_fb;
        
        // Add a 33ms delay to maintain ~30 FPS and keep the system cool
        usleep(33000); 
    }

    return 0;
}
