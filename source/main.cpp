#include <stdio.h>
#include <malloc.h>
#include <string.h>
#include <math.h>
#include <ppu-types.h>
#include <sysutil/video.h>
#include <rsx/gcm_sys.h>
#include <rsx/rsx.h>
#include <io/pad.h>

#define PI 3.14159265f
#define GCM_LABEL_INDEX 255

// --- 720p Settings ---
#define WIDTH  1280
#define HEIGHT 720

static gcmContextData* g_context = NULL;
static u32* g_fb[2];
static u32  g_offset[2];
static int  g_cur_fb = 0;

// --- Gameplay ---
struct Entity { float x, z, hp; bool active; };
static Entity g_player = {0, 0, 100.0f, true};
static Entity g_enemies[8];
static int g_level = 1;

// --- Graphics Engine ---

// Draws a rectangle directly into the GPU memory buffer
static void DrawRect(u32* buffer, int x, int y, int w, int h, u32 color) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > WIDTH) w = WIDTH - x;
    if (y + h > HEIGHT) h = HEIGHT - y;
    if (w <= 0 || h <= 0) return;

    for (int i = 0; i < h; i++) {
        u32* row = &buffer[(y + i) * WIDTH + x];
        for (int j = 0; j < w; j++) {
            row[j] = color;
        }
    }
}

static void GpuInit() {
    // 1. Initialize the RSX Context
    void* host_addr = memalign(1024 * 1024, 1024 * 1024);
    rsxInit(&g_context, 0x10000, 1024 * 1024, host_addr);

    // 2. Setup 720p Resolution
    videoConfiguration vconfig;
    memset(&vconfig, 0, sizeof(videoConfiguration));
    vconfig.resolution = VIDEO_RESOLUTION_720;
    vconfig.aspect = VIDEO_ASPECT_16_9;
    vconfig.format = VIDEO_BUFFER_FORMAT_X8R8G8B8;
    videoConfigure(VIDEO_PRIMARY, &vconfig, NULL, 0);

    // 3. Allocate Local GPU Memory for Framebuffers (This fixes the black screen)
    u32 fb_size = WIDTH * HEIGHT * 4;
    g_fb[0] = (u32*)rsxMemalign(64, fb_size);
    g_fb[1] = (u32*)rsxMemalign(64, fb_size);

    rsxAddressToOffset(g_fb[0], &g_offset[0]);
    rsxAddressToOffset(g_fb[1], &g_offset[1]);

    // 4. Register buffers with the Display Controller
    gcmSetDisplayBuffer(0, g_offset[0], WIDTH * 4, WIDTH, HEIGHT);
    gcmSetDisplayBuffer(1, g_offset[1], WIDTH * 4, WIDTH, HEIGHT);

    // Set the first flip
    gcmSetFlip(g_context, 1);
    rsxFlushBuffer(g_context);
    gcmSetWaitFlip(g_context);
}

static void ResetLevel() {
    g_player.x = 0; g_player.z = 0;
    g_player.hp = 100.0f;
    for(int i=0; i<8; i++) {
        g_enemies[i].active = (i < (g_level * 2 + 2));
        g_enemies[i].x = (float)(rand()%40 - 20);
        g_enemies[i].z = (float)(rand()%30 + 10);
        g_enemies[i].hp = 50.0f;
    }
}

int main(int argc, char* argv[]) {
    ioPadInit(7);
    GpuInit();
    ResetLevel();

    while(1) {
        // --- Input (Analog Sticks) ---
        padInfo pinfo; ioPadGetInfo(&pinfo);
        float dx = 0, dz = 0;
        bool attacking = false;

        if(pinfo.status[0]) {
            padData pdata;
            ioPadGetData(0, &pdata);
            if(pdata.ANA_L_H < 50)  dx = -0.5f;
            else if(pdata.ANA_L_H > 200) dx = 0.5f;
            if(pdata.ANA_L_V < 50)  dz = -0.5f;
            else if(pdata.ANA_L_V > 200) dz = 0.5f;
            if(pdata.BTN_CROSS || pdata.BTN_SQUARE) attacking = true;
        }

        g_player.x += dx; g_player.z += dz;

        // --- Logic: Level of Devil ---
        int alive = 0;
        for(int i=0; i<8; i++) {
            if(!g_enemies[i].active) continue;
            alive++;
            // Enemy Chase
            if(g_enemies[i].x < g_player.x) g_enemies[i].x += 0.15f; else g_enemies[i].x -= 0.15f;
            if(g_enemies[i].z < g_player.z) g_enemies[i].z += 0.15f; else g_enemies[i].z -= 0.15f;
            // Hit detection
            float dist = sqrtf(powf(g_enemies[i].x-g_player.x,2)+powf(g_enemies[i].z-g_player.z,2));
            if(attacking && dist < 3.0f) g_enemies[i].hp -= 2.0f;
            if(dist < 1.5f) g_player.hp -= 0.5f;
            if(g_enemies[i].hp <= 0) g_enemies[i].active = false;
        }

        if(alive == 0) { g_level++; ResetLevel(); }
        if(g_player.hp <= 0) { g_level = 1; ResetLevel(); }

        // --- Rendering (60 FPS) ---
        u32* current_buffer = g_fb[g_cur_fb];
        
        // Clear background
        u32 bg_color = (g_level == 1) ? 0xFF330000 : (g_level == 2) ? 0xFF000033 : 0xFF220022;
        memset(current_buffer, bg_color, WIDTH * HEIGHT * 4);

        // Draw Player (Large White Square)
        int px = (int)(g_player.x * 10) + (WIDTH / 2);
        int py = (int)(g_player.z * 10) + (HEIGHT / 2);
        DrawRect(current_buffer, px-15, py-15, 30, 30, 0xFFFFFFFF);

        // Draw Enemies (Red Squares)
        for(int i=0; i<8; i++) {
            if(!g_enemies[i].active) continue;
            int ex = (int)(g_enemies[i].x * 10) + (WIDTH / 2);
            int ey = (int)(g_enemies[i].z * 10) + (HEIGHT / 2);
            DrawRect(current_buffer, ex-12, ey-12, 24, 24, 0xFFFF0000);
        }

        // Draw Health Bar
        DrawRect(current_buffer, 50, 50, (int)g_player.hp * 3, 20, 0xFF00FF00);

        // --- Flip Buffer ---
        gcmSetFlip(g_context, g_cur_fb);
        rsxFlushBuffer(g_context);
        gcmSetWaitFlip(g_context); // V-Sync to prevent screen tearing
        g_cur_fb = !g_cur_fb;
    }

    return 0;
}
