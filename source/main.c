#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <malloc.h>
#include <math.h>

#include <sysutil/video.h>
#include <sysutil/sysutil.h>
#include <rsx/rsx.h>
#include <io/pad.h>

#define CB_SIZE   (0x100000)
#define HOST_SIZE (32 * 1024 * 1024)

#define VW 640
#define VH 360
#define TILE 32
#define COLS 20
#define ROWS 11

#define COL_BG      0xFF1A1626
#define COL_WALL    0xFF4A3B5C
#define COL_WALL_HI 0xFF685482
#define COL_PLAYER  0xFFFFCC33
#define COL_SPIKE   0xFFFF3344
#define COL_GOAL    0xFF33EE77
#define COL_HUD     0xFFFFFFFF
#define COL_DEATH   0xFFAA1122

static gcmContextData *context = NULL;
static u32 *buffers[2];
static u32 buffer_offset[2];
static videoResolution res;
static int curr_fb = 0;
static volatile int running = 1;

static void sys_callback(u64 status, u64 param, void *userdata) {
    if (status == SYSUTIL_EXIT_GAME) {
        running = 0;
    }
}

/* Tiny 3x5 bitmap font for digits and basic uppercase */
static const u16 font3x5[38] = {
    0x7B6F, 0x2497, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF, /* 0-9 */
    0x2BED, 0x7AEF, 0x7927, 0x6B6E, 0x79E7, 0x79E4, 0x79AF, 0x5BED, 0x7497, 0x249E, /* A-J */
    0x5AED, 0x4927, 0x5FED, 0x5FFD, 0x7B6F, 0x7BE4, 0x7B7B, 0x7BED, 0x79CF, 0x7492, /* K-T */
    0x5B6F, 0x5B6A, 0x5BFF, 0x5AAD, 0x5AEA, 0x72A7, 0x0000, 0x0402                  /* U-Z, space, : */
};

static int char_idx(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'Z') return 10 + (c - 'A');
    if (c >= 'a' && c <= 'z') return 10 + (c - 'a');
    if (c == ':') return 37;
    return 36;
}

static void fill_rect_v(u32 *fb, int vx, int vy, int vw, int vh, u32 color) {
    int x0 = (vx * (int)res.width) / VW;
    int y0 = (vy * (int)res.height) / VH;
    int x1 = ((vx + vw) * (int)res.width) / VW;
    int y1 = ((vy + vh) * (int)res.height) / VH;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)res.width) x1 = res.width;
    if (y1 > (int)res.height) y1 = res.height;

    for (int y = y0; y < y1; y++) {
        u32 *row = fb + y * res.width;
        for (int x = x0; x < x1; x++) {
            row[x] = color;
        }
    }
}

static void draw_text(u32 *fb, int vx, int vy, int scale, const char *txt, u32 color) {
    while (*txt) {
        u16 g = font3x5[char_idx(*txt)];
        for (int r = 0; r < 5; r++) {
            for (int c = 0; c < 3; c++) {
                int bit = 14 - (r * 3 + c);
                if ((g >> bit) & 1) {
                    fill_rect_v(fb, vx + c * scale, vy + r * scale, scale, scale, color);
                }
            }
        }
        vx += 4 * scale;
        txt++;
    }
}

/*
 * Tile Legend:
 * 0 = empty
 * 1 = solid wall
 * 2 = fake falling floor (falls when touched)
 * 3 = normal spike
 * 4 = hidden pop-up spike (appears when player gets close)
 * 5 = normal goal door
 * 6 = troll goal door (slides away once when you get close)
 * 7 = ceiling crusher (drops fast when you walk under it)
 */
static const u8 levels[3][ROWS][COLS] = {
    /* LEVEL 1: Simple jump? Wait for the pop-up spike & floor trap */
    {
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,5,0,1},
        {1,1,1,1,1,1,0,0,1,1,2,2,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,0,0,1,1,0,0,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,0,0,1,1,0,0,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,0,0,1,1,0,0,1,1,1,1,1,1,1,1}
    },
    /* LEVEL 2: Trust Issues - crumbling bridge & runaway door */
    {
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,6,0,0,0,0,1},
        {1,1,1,1,2,2,2,2,2,1,1,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,0,0,0,0,0,1,1,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,0,0,0,0,0,1,1,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,0,0,0,0,0,1,1,1,1,1,1,1,1,1,1,1}
    },
    /* LEVEL 3: Ceiling Crushers + Spike Bait */
    {
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,7,0,0,0,0,7,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,3,0,0,0,0,4,0,0,0,0,4,0,0,5,0,1},
        {1,1,1,1,1,1,1,2,2,1,1,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,0,0,1,1,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,0,0,1,1,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,0,0,1,1,1,1,1,1,1,1,1,1,1}
    }
};

typedef struct {
    float x, y, vx, vy;
    int w, h;
    int on_ground;
    int coyote;
} Player;

typedef struct {
    int type;
    int triggered;
    int timer;
    float ox, oy; /* offset for moving traps/doors */
} TileState;

static TileState map[ROWS][COLS];
static Player player;
static int cur_level = 0;
static int deaths = 0;
static int death_flash = 0;
static int won_game = 0;

static void load_level(int lvl) {
    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            map[r][c].type = levels[lvl][r][c];
            map[r][c].triggered = 0;
            map[r][c].timer = 0;
            map[r][c].ox = 0.0f;
            map[r][c].oy = 0.0f;
        }
    }
    player.x = 48.0f;
    player.y = 6 * TILE - 22.0f;
    player.vx = 0.0f;
    player.vy = 0.0f;
    player.w = 18;
    player.h = 22;
    player.on_ground = 0;
    player.coyote = 0;
}

static int is_solid(int r, int c) {
    if (r < 0 || r >= ROWS || c < 0 || c >= COLS) return 1;
    int t = map[r][c].type;
    if (t == 1) return 1;
    if (t == 2 && map[r][c].oy < 16.0f) return 1;
    return 0;
}

static void kill_player(void) {
    deaths++;
    death_flash = 12;
    load_level(cur_level);
}

static void update_game(padData *pad) {
    if (death_flash > 0) {
        death_flash--;
        return;
    }

    if (won_game) {
        if (pad->BTN_CROSS || pad->BTN_START) {
            cur_level = 0;
            deaths = 0;
            won_game = 0;
            load_level(0);
        }
        return;
    }

    if (pad->BTN_START) {
        load_level(cur_level);
    }

    /* Movement input (D-pad or Left Stick) */
    float move = 0.0f;
    if (pad->BTN_LEFT || pad->ANA_L_H < 90) move = -1.0f;
    if (pad->BTN_RIGHT || pad->ANA_L_H > 165) move = 1.0f;

    player.vx = move * 3.4f;

    if (player.on_ground) player.coyote = 6;
    else if (player.coyote > 0) player.coyote--;

    static int prev_jump = 0;
    int jump_now = pad->BTN_CROSS || pad->BTN_UP;
    if (jump_now && !prev_jump && player.coyote > 0) {
        player.vy = -7.6f;
        player.on_ground = 0;
        player.coyote = 0;
    }
    prev_jump = jump_now;

    player.vy += 0.42f;
    if (player.vy > 9.0f) player.vy = 9.0f;

    /* Move X & collide */
    player.x += player.vx;
    int c0 = (int)(player.x) / TILE;
    int c1 = (int)(player.x + player.w - 1) / TILE;
    int r0 = (int)(player.y) / TILE;
    int r1 = (int)(player.y + player.h - 1) / TILE;

    for (int r = r0; r <= r1; r++) {
        for (int c = c0; c <= c1; c++) {
            if (is_solid(r, c)) {
                if (player.vx > 0) player.x = c * TILE - player.w;
                else if (player.vx < 0) player.x = (c + 1) * TILE;
            }
        }
    }

    /* Move Y & collide */
    player.y += player.vy;
    player.on_ground = 0;
    c0 = (int)(player.x) / TILE;
    c1 = (int)(player.x + player.w - 1) / TILE;
    r0 = (int)(player.y) / TILE;
    r1 = (int)(player.y + player.h - 1) / TILE;

    for (int r = r0; r <= r1; r++) {
        for (int c = c0; c <= c1; c++) {
            if (is_solid(r, c)) {
                if (player.vy > 0) {
                    player.y = r * TILE - player.h;
                    player.vy = 0;
                    player.on_ground = 1;
                    if (map[r][c].type == 2 && !map[r][c].triggered) {
                        map[r][c].triggered = 1;
                        map[r][c].timer = 8;
                    }
                } else if (player.vy < 0) {
                    player.y = (r + 1) * TILE;
                    player.vy = 0;
                }
            }
        }
    }

    /* Fall off bottom */
    if (player.y > VH) {
        kill_player();
        return;
    }

    /* Update traps & check hazards / goals */
    float px = player.x + player.w * 0.5f;
    float py = player.y + player.h * 0.5f;

    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            TileState *ts = &map[r][c];
            float tx = c * TILE + ts->ox;
            float ty = r * TILE + ts->oy;

            if (ts->type == 2 && ts->triggered) {
                if (ts->timer > 0) ts->timer--;
                else ts->oy += 6.0f;
            }
            else if (ts->type == 3) {
                if (player.x + player.w > tx + 6 && player.x < tx + TILE - 6 &&
                    player.y + player.h > ty + 14 && player.y < ty + TILE) {
                    kill_player();
                    return;
                }
            }
            else if (ts->type == 4) {
                if (!ts->triggered && fabsf(px - (tx + 16)) < 44.0f && fabsf(py - (ty + 16)) < 48.0f) {
                    ts->triggered = 1;
                }
                if (ts->triggered) {
                    if (player.x + player.w > tx + 6 && player.x < tx + TILE - 6 &&
                        player.y + player.h > ty + 14 && player.y < ty + TILE) {
                        kill_player();
                        return;
                    }
                }
            }
            else if (ts->type == 7) {
                if (!ts->triggered && fabsf(px - (tx + 16)) < 26.0f && py > ty) {
                    ts->triggered = 1;
                }
                if (ts->triggered && ts->oy < 96.0f) {
                    ts->oy += 7.5f;
                }
                if (player.x + player.w > tx + 2 && player.x < tx + TILE - 2 &&
                    player.y + player.h > ty + 2 && player.y < ty + TILE - 2) {
                    kill_player();
                    return;
                }
            }
            else if (ts->type == 5 || ts->type == 6) {
                if (ts->type == 6 && !ts->triggered && fabsf(px - (tx + 16)) < 42.0f) {
                    ts->triggered = 1;
                }
                if (ts->type == 6 && ts->triggered && ts->ox < 96.0f) {
                    ts->ox += 8.0f;
                }
                if (player.x + player.w > tx + 6 && player.x < tx + TILE - 6 &&
                    player.y + player.h > ty + 4 && player.y < ty + TILE) {
                    cur_level++;
                    if (cur_level >= 3) {
                        won_game = 1;
                    } else {
                        load_level(cur_level);
                    }
                    return;
                }
            }
        }
    }
}

static void render_game(u32 *fb) {
    u32 bg = (death_flash > 0) ? COL_DEATH : COL_BG;
    fill_rect_v(fb, 0, 0, VW, VH, bg);

    if (won_game) {
        draw_text(fb, 180, 130, 6, "YOU BEAT", COL_GOAL);
        draw_text(fb, 150, 180, 6, "LEVEL DEVIL", COL_PLAYER);
        char buf[32];
        snprintf(buf, sizeof(buf), "DEATHS: %d", deaths);
        draw_text(fb, 210, 240, 4, buf, COL_HUD);
        draw_text(fb, 160, 290, 3, "PRESS X TO REPLAY", COL_HUD);
        return;
    }

    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            TileState *ts = &map[r][c];
            int x = c * TILE + (int)ts->ox;
            int y = r * TILE + (int)ts->oy;

            if (ts->type == 1 || ts->type == 2) {
                if (y < VH) {
                    fill_rect_v(fb, x, y, TILE, TILE, COL_WALL);
                    fill_rect_v(fb, x, y, TILE, 4, COL_WALL_HI);
                }
            } else if (ts->type == 3 || (ts->type == 4 && ts->triggered)) {
                fill_rect_v(fb, x + 6, y + 14, 20, 18, COL_SPIKE);
                fill_rect_v(fb, x + 12, y + 8, 8, 6, COL_SPIKE);
            } else if (ts->type == 7) {
                fill_rect_v(fb, x + 2, y, TILE - 4, TILE, COL_SPIKE);
            } else if (ts->type == 5 || ts->type == 6) {
                fill_rect_v(fb, x + 5, y + 2, 22, 30, COL_GOAL);
                fill_rect_v(fb, x + 10, y + 8, 12, 18, COL_BG);
            }
        }
    }

    /* Player */
    fill_rect_v(fb, (int)player.x, (int)player.y, player.w, player.h, COL_PLAYER);
    fill_rect_v(fb, (int)player.x + 4, (int)player.y + 5, 3, 4, 0xFF111111);
    fill_rect_v(fb, (int)player.x + 11, (int)player.y + 5, 3, 4, 0xFF111111);

    /* Top HUD */
    char hud[48];
    snprintf(hud, sizeof(hud), "LVL %d   DEATHS: %d", cur_level + 1, deaths);
    draw_text(fb, 14, 10, 3, hud, COL_HUD);
}

int main(void) {
    void *host_addr = memalign(1024 * 1024, HOST_SIZE);
        rsxInit(&context, CB_SIZE, HOST_SIZE, host_addr);

    videoState state;
    videoGetState(0, 0, &state);
    videoGetResolution(state.displayMode.resolution, &res);

    videoConfiguration vconfig;
    memset(&vconfig, 0, sizeof(vconfig));
    vconfig.resolution = state.displayMode.resolution;
    vconfig.format = VIDEO_BUFFER_FORMAT_XRGB;
    vconfig.pitch = res.width * sizeof(u32);
    videoConfigure(0, &vconfig, NULL, 0);

    gcmSetFlipMode(GCM_FLIP_VSYNC);

    for (int i = 0; i < 2; i++) {
        buffers[i] = rsxMemalign(64, res.width * res.height * sizeof(u32));
        rsxAddressToOffset(buffers[i], &buffer_offset[i]);
        gcmSetDisplayBuffer(i, buffer_offset[i], res.width * sizeof(u32), res.width, res.height);
    }

    ioPadInit(7);
    sysUtilRegisterCallback(0, sys_callback, NULL);
    load_level(0);

    padInfo padinfo;
    padData paddata;
    memset(&paddata, 0, sizeof(paddata));

    while (running) {
        sysUtilCheckCallback();

        ioPadGetInfo(&padinfo);
        if (padinfo.status[0]) {
            ioPadGetData(0, &paddata);
        }

        update_game(&paddata);

        while (gcmGetFlipStatus() != 0) {
            usleep(200);
        }
        gcmResetFlipStatus();

        render_game(buffers[curr_fb]);

        gcmSetFlip(context, curr_fb);
        rsxFlushBuffer(context);
        gcmSetWaitFlip(context);

        curr_fb = !curr_fb;
    }

    ioPadEnd();
    return 0;
}
