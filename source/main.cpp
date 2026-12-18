// LevelDevil - PS3 homebrew (PSL1GHT)
// Drop-in for source/main.cpp

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <malloc.h>
#include <ppu-types.h>
#include <sysutil/sysutil.h>
#include <io/pad.h>
#include <rsx/rsx.h>
#include <rsx/gcm_sys.h>

// ===================== GAME LOGIC =====================
static const int   MAP_W = 32;
static const int   MAP_H = 18;
static const float TILE  = 32.0f;    // world units
static const float DT    = 1.0f / 60.0f;

enum Tile : unsigned char {
    T_EMPTY = 0,
    T_SOLID,
    T_FAKE,
    T_SPIKE_OFF,
    T_SPIKE_ON,
    T_GOAL
};

struct Input {
    bool left  = false;
    bool right = false;
    bool jump  = false;
};

struct Game {
    Tile  map[MAP_H][MAP_W];
    float px = 64.0f, py = 64.0f;
    float vx = 0.0f,  vy = 0.0f;
    bool  onGround = false;
    bool  win = false;
    bool  dead = false;
};

static bool isSolid(const Game &g, int tx, int ty) {
    if (tx < 0 || tx >= MAP_W || ty < 0 || ty >= MAP_H) return true;
    Tile t = g.map[ty][tx];
    return t == T_SOLID || t == T_FAKE;
}

static bool overlaps(float x, float y, float w, float h, int tx, int ty) {
    float rx = tx * TILE, ry = ty * TILE;
    return x < rx + TILE && x + w > rx &&
           y < ry + TILE && y + h > ry;
}

static void respawn(Game &g) {
    g.px = 64.0f; g.py = 64.0f;
    g.vx = g.vy = 0.0f;
    g.dead = false;
    g.win  = false;
}

static void loadLevel(Game &g) {
    memset(g.map, 0, sizeof(g.map));

    // Solid floor
    for (int x = 0; x < MAP_W; x++)
        g.map[MAP_H - 1][x] = T_SOLID;

    // Platforms
    g.map[14][8]  = T_SOLID;
    g.map[14][9]  = T_SOLID;
    g.map[14][10] = T_SOLID;
    g.map[12][16] = T_SOLID;
    g.map[12][17] = T_SOLID;

    // Fake floor (disappears when player gets near)
    g.map[16][12] = T_FAKE;
    g.map[16][13] = T_FAKE;

    // Spikes (pop up when player passes trigger)
    g.map[16][14] = T_SPIKE_OFF;
    g.map[16][15] = T_SPIKE_OFF;

    // Goal
    g.map[13][29] = T_GOAL;

    respawn(g);
}

static void traps(Game &g) {
    for (int ty = 0; ty < MAP_H; ty++) {
        for (int tx = 0; tx < MAP_W; tx++) {
            Tile &t = g.map[ty][tx];
            float cx = tx * TILE;
            float cy = ty * TILE;

            if (t == T_FAKE) {
                if (fabsf(g.px - cx) < TILE * 2.0f &&
                    fabsf(g.py - cy) < TILE * 3.0f) {
                    t = T_EMPTY;
                }
            } else if (t == T_SPIKE_OFF) {
                if (g.px > cx - TILE * 1.5f) {
                    t = T_SPIKE_ON;
                }
            }
        }
    }
}

static void stepX(Game &g, float dx) {
    g.px += dx;
    const float w = 24.0f, h = 24.0f;

    int tx0 = (int)floorf(g.px / TILE);
    int tx1 = (int)floorf((g.px + w - 0.01f) / TILE);
    int ty0 = (int)floorf(g.py / TILE);
    int ty1 = (int)floorf((g.py + h - 0.01f) / TILE);

    for (int ty = ty0; ty <= ty1; ty++) {
        for (int tx = tx0; tx <= tx1; tx++) {
            if (!isSolid(g, tx, ty)) continue;
            if (dx > 0.0f)      g.px = tx * TILE - w;
            else if (dx < 0.0f) g.px = (tx + 1) * TILE;
            g.vx = 0.0f;
            return;
        }
    }
}

static void stepY(Game &g, float dy) {
    g.py += dy;
    const float w = 24.0f, h = 24.0f;
    g.onGround = false;

    int tx0 = (int)floorf(g.px / TILE);
    int tx1 = (int)floorf((g.px + w - 0.01f) / TILE);
    int ty0 = (int)floorf(g.py / TILE);
    int ty1 = (int)floorf((g.py + h - 0.01f) / TILE);

    for (int ty = ty0; ty <= ty1; ty++) {
        for (int tx = tx0; tx <= tx1; tx++) {
            if (!isSolid(g, tx, ty)) continue;
            if (dy > 0.0f) {
                g.py = ty * TILE - h;
                g.onGround = true;
            } else if (dy < 0.0f) {
                g.py = (ty + 1) * TILE;
            }
            g.vy = 0.0f;
            return;
        }
    }
}

static void update(Game &g, const Input &in) {
    if (g.win)  return;
    if (g.dead) { respawn(g); return; }

    const float speed   = 180.0f;
    const float gravity = 900.0f;
    const float jumpV   = -360.0f;

    if (in.left)  g.vx = -speed;
    if (in.right) g.vx =  speed;
    if (!in.left && !in.right) g.vx = 0.0f;

    if (in.jump && g.onGround) {
        g.vy = jumpV;
        g.onGround = false;
    }

    g.vy += gravity * DT;
    if (g.vy > 600.0f) g.vy = 600.0f;

    stepX(g, g.vx * DT);
    stepY(g, g.vy * DT);
    traps(g);

    const float w = 24.0f, h = 24.0f;
    for (int ty = 0; ty < MAP_H; ty++) {
        for (int tx = 0; tx < MAP_W; tx++) {
            Tile t = g.map[ty][tx];
            if (t == T_SPIKE_ON && overlaps(g.px, g.py, w, h, tx, ty))
                g.dead = true;
            else if (t == T_GOAL && overlaps(g.px, g.py, w, h, tx, ty))
                g.win = true;
        }
    }
}

// ===================== GCM / VIDEO =====================
#define FB_W 1280
#define FB_H 720

static gcmContextData *gcm_ctx = NULL;
static u32 *fb[2] = { NULL, NULL };
static u32  fb_off[2] = { 0, 0 };
static u32  cur_fb = 0;
static volatile int running = 1;

static void flip_handler(u32 head) { (void)head; }
static void vblank_handler(u32 head) { (void)head; }

static void sysutil_cb(u64 status, u64 param, void *userdata) {
    (void)param; (void)userdata;
    if (status == SYSUTIL_EXIT_GAME) running = 0;
}

static void init_gcm(void) {
    gcmInit(1, 0x100000, 0x100000);

    void *host = memalign(1024 * 1024, 1024 * 1024);
    rsxInit(&gcm_ctx, 0x10000, 0x10000, host);

    gcmSetFlipHandler(flip_handler);
    gcmSetVBlankHandler(vblank_handler);

    for (int i = 0; i < 2; i++) {
        fb[i] = (u32 *)rsxMemalign(64, FB_W * FB_H * 4);
        rsxAddressToOffset(fb[i], &fb_off[i]);
        gcmSetDisplayBuffer(i, fb_off[i], FB_W * 4, FB_W, FB_H);
        for (int p = 0; p < FB_W * FB_H; p++)
            fb[i][p] = 0xFF000000;
    }

    gcmSetFlipMode(GCM_FLIP_VSYNC);
    cur_fb = 0;
}

static inline void fill_rect(u32 *dst, int x, int y, int w, int h, u32 color) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > FB_W) w = FB_W - x;
    if (y + h > FB_H) h = FB_H - y;
    if (w <= 0 || h <= 0) return;

    for (int j = 0; j < h; j++) {
        u32 *row = dst + (y + j) * FB_W + x;
        for (int i = 0; i < w; i++) row[i] = color;
    }
}

static void render(const Game &g) {
    u32 *dst = fb[cur_fb];
    const int total = FB_W * FB_H;

    // Background
    for (int i = 0; i < total; i++) dst[i] = 0xFF101820;

    // 32 tiles * 40 px = 1280, 18 tiles * 40 px = 720  → fills screen exactly
    const float S  = 40.0f;
    const float WS = S / TILE;   // 1.25

    // Tiles
    for (int ty = 0; ty < MAP_H; ty++) {
        for (int tx = 0; tx < MAP_W; tx++) {
            Tile t = g.map[ty][tx];
            if (t == T_EMPTY) continue;

            u32 col = 0;
            switch (t) {
                case T_SOLID:     col = 0xFF808080; break;
                case T_FAKE:      col = 0xFF806040; break;
                case T_SPIKE_OFF: col = 0xFF404040; break;
                case T_SPIKE_ON:  col = 0xFFFF0000; break;
                case T_GOAL:      col = 0xFF00FFFF; break;
                default: continue;
            }
            fill_rect(dst, (int)(tx * S), (int)(ty * S),
                      (int)S, (int)S, col);
        }
    }

    // Player (24x24 world units → scaled by WS)
    int px = (int)(g.px * WS);
    int py = (int)(g.py * WS);
    int pw = (int)(24.0f * WS);
    int ph = (int)(24.0f * WS);
    u32 pcol = g.dead ? 0xFFFF0000
             : (g.win ? 0xFF00FF00 : 0xFF00FF80);
    fill_rect(dst, px, py, pw, ph, pcol);
}

static void present(void) {
    gcmSetFlip(gcm_ctx, cur_fb);
    rsxFlushBuffer(gcm_ctx);
    gcmSetWaitFlip(gcm_ctx);
    cur_fb ^= 1;
}

// ===================== INPUT =====================
static void read_pad(Input &in) {
    padData pd;
    memset(&pd, 0, sizeof(pd));
    ioPadGetData(0, &pd);

    u32 b = pd.BTN;
    in.left  = (b & PAD_BTN_LEFT)  != 0;
    in.right = (b & PAD_BTN_RIGHT) != 0;
    in.jump  = (b & (PAD_BTN_CROSS | PAD_BTN_UP)) != 0;
}

// ===================== MAIN =====================
int main(int argc, char **argv) {
    (void)argc; (void)argv;

    init_gcm();
    ioPadInit(7);
    sysUtilRegisterCallback(0, sysutil_cb, NULL);

    Game g;
    loadLevel(g);

    while (running) {
        sysUtilCheckCallback();

        Input in;
        read_pad(in);
        update(g, in);
        render(g);
        present();
    }

    ioPadEnd();
    return 0;
}
