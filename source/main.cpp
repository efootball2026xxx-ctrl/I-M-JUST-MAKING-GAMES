#include <stdio.h>
#include <malloc.h>
#include <string.h>
#include <math.h>
#include <ppu-types.h>
#include <sysutil/video.h>
#include <rsx/gcm_sys.h>
#include <rsx/rsx.h>
#include <io/pad.h>

// --- PS3 Hardware Constants ---
#define WIDTH  1280
#define HEIGHT 720
#define VRAM_SIZE (256 * 1024 * 1024)

static gcmContextData* g_context = NULL;
static u32* g_fb[2];      // The two screens in VRAM
static u32  g_offset[2];  // Their offsets for the GPU
static int  g_cur_fb = 0;

// --- Gameplay Archetypes ---
struct Entity { float x, z, hp; int active; };
static Entity g_player = {0, 0, 100.0f, 1};
static Entity g_enemies[6];
static int g_level = 1;

// Optimized Draw: Writes directly to the GDDR3 VRAM
static void DrawBox(u32* vram_buffer, int x, int y, int w, int h, u32 color) {
    if (x < 0) x = 0; if (y < 0) y = 0;
    if (x + w > WIDTH) w = WIDTH - x;
    if (y + h > HEIGHT) h = HEIGHT - y;
    
    for (int i = 0; i < h; i++) {
        u32* line = &vram_buffer[(y + i) * WIDTH + x];
        for (int j = 0; j < w; j++) {
            line[j] = color;
        }
    }
}

static void GpuInit() {
    // 1. Initialize RSX context in System RAM (XDR)
    void* host_addr = memalign(1024 * 1024, 1024 * 1024);
    rsxInit(&g_context, 0x10000, 1024 * 1024, host_addr);

    // 2. Configure Video for 720p (Using your SDK names)
    videoConfiguration vconfig;
    memset(&vconfig, 0, sizeof(videoConfiguration));
    vconfig.resolution = VIDEO_RESOLUTION_720;
    vconfig.aspect     = VIDEO_ASPECT_16_9;
    vconfig.format     = VIDEO_BUFFER_FORMAT_XRGB;
    videoConfigure(VIDEO_PRIMARY, &vconfig, NULL, 0);

    // 3. ALLOCATE IN VRAM: This puts the screens in the 256MB GDDR3 VRAM
    u32 fb_size = WIDTH * HEIGHT * 4;
    g_fb[0] = (u32*)rsxMemalign(64, fb_size); // Allocated in GPU Local Memory
    g_fb[1] = (u32*)rsxMemalign(64, fb_size);

    rsxAddressToOffset(g_fb[0], &g_offset[0]);
    rsxAddressToOffset(g_fb[1], &g_offset[1]);

    // 4. Setup Display buffers
    gcmSetDisplayBuffer(0, g_offset[0], WIDTH * 4, WIDTH, HEIGHT);
    gcmSetDisplayBuffer(1, g_offset[1], WIDTH * 4, WIDTH, HEIGHT);
}

static void ResetLevel() {
    g_player.x = 0; g_player.z = 0; g_player.hp = 100.0f;
    for(int i = 0; i < 6; i++) {
        g_enemies[i].active = (i < (g_level + 2));
        g_enemies[i].x = (float)(rand() % 60 - 30);
        g_enemies[i].z = (float)(rand() % 40 + 5);
        g_enemies[i].hp = 40.0f;
    }
}

int main(int argc, char* argv[]) {
    ioPadInit(7);
    GpuInit();
    ResetLevel();

    while(1) {
        // --- High-Speed Input Polling ---
        padInfo pinfo; ioPadGetInfo(&pinfo);
        float dx = 0, dz = 0;
        int attack = 0;
        if(pinfo.status[0]) {
            padData pdata;
            ioPadGetData(0, &pdata);
            if(pdata.ANA_L_H < 50)  dx = -0.7f;
            if(pdata.ANA_L_H > 200) dx = 0.7f;
            if(pdata.ANA_L_V < 50)  dz = -0.7f;
            if(pdata.ANA_L_V > 200) dz = 0.7f;
            if(pdata.BTN_CROSS || pdata.BTN_SQUARE) attack = 1;
        }

        g_player.x += dx; g_player.z += dz;

        // --- Logic: Devil's Realm ---
        int enemies_alive = 0;
        for(int i = 0; i < 6; i++) {
            if(!g_enemies[i].active) continue;
            enemies_alive++;
            
            // AI Movement
            if(g_enemies[i].x < g_player.x) g_enemies[i].x += 0.2f; else g_enemies[i].x -= 0.2f;
            if(g_enemies[i].z < g_player.z) g_enemies[i].z += 0.2f; else g_enemies[i].z -= 0.2f;

            float d = sqrtf(powf(g_enemies[i].x-g_player.x,2)+powf(g_enemies[i].z-g_player.z,2));
            if(attack && d < 5.0f) g_enemies[i].hp -= 2.5f;
            if(d < 2.5f) g_player.hp -= 0.4f;
            if(g_enemies[i].hp <= 0) g_enemies[i].active = 0;
        }

        if(enemies_alive == 0) { g_level++; if(g_level > 3) g_level = 1; ResetLevel(); }
        if(g_player.hp <= 0) { g_level = 1; ResetLevel(); }

        // --- SMOOTH RENDERING (60 FPS / No Tearing) ---
        u32* vram = g_fb[g_cur_fb]; // Pointing to GDDR3 memory

        // 1. Clear Screen (Background)
        u32 bg = (g_level == 1) ? 0xFF200000 : (g_level == 2) ? 0xFF000020 : 0xFF150015;
        // Using a fast clear (memset works on VRAM mapping)
        memset(vram, bg, WIDTH * HEIGHT * 4);

        // 2. Draw Hero (White)
        int px = (int)(g_player.x * 12) + (WIDTH / 2);
        int py = (int)(g_player.z * 12) + (HEIGHT / 2);
        DrawBox(vram, px-20, py-20, 40, 40, 0xFFFFFFFF);

        // 3. Draw Devil Minions (Red)
        for(int i = 0; i < 6; i++) {
            if(!g_enemies[i].active) continue;
            int ex = (int)(g_enemies[i].x * 12) + (WIDTH / 2);
            int ey = (int)(g_enemies[i].z * 12) + (HEIGHT / 2);
            DrawBox(vram, ex-15, ey-15, 30, 30, 0xFFFF3333);
        }

        // 4. Draw Health (Green)
        DrawBox(vram, 50, 50, (int)g_player.hp * 4, 20, 0xFF00FF00);

        // --- FLIP AND SYNC ---
        // 1. Tell GPU to switch screens
        gcmSetFlip(g_context, g_cur_fb);
        rsxFlushBuffer(g_context);
        
        // 2. V-SYNC: Wait for the TV to be ready (Stops the broken screen)
        gcmSetWaitFlip(g_context); 
        
        g_cur_fb = !g_cur_fb;
    }

    return 0;
}
