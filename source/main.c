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
#define NUM_LEVELS 10

static gcmContextData *context = NULL;
static u32 *buffers[2];
static u32 buffer_offset[2];
static videoResolution res;
static int curr_fb = 0;
static volatile int running = 1;
static u32 backbuf[VW * VH];

static void sys_callback(u64 status, u64 param, void *userdata) {
    if (status == SYSUTIL_EXIT_GAME) running = 0;
}

static const u16 font3x5[42] = {
    0x7B6F, 0x2497, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF, /* 0-9 */
    0x2BED, 0x7AEF, 0x7927, 0x6B6E, 0x79E7, 0x79E4, 0x79AF, 0x5BED, 0x7497, 0x249E, /* A-J */
    0x5AED, 0x4927, 0x5FED, 0x5FFD, 0x7B6F, 0x7BE4, 0x7B7B, 0x7BED, 0x79CF, 0x7492, /* K-T */
    0x5B6F, 0x5B6A, 0x5BFF, 0x5AAD, 0x5AEA, 0x72A7, 0x0000, 0x0402,                 /* U-Z, sp, : */
    0x01C0, 0x2482, 0x12A4, 0x05D0                                                  /* -, !, /, + */
};

static int char_idx(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'Z') return 10 + (c - 'A');
    if (c >= 'a' && c <= 'z') return 10 + (c - 'a');
    if (c == ':') return 37;
    if (c == '-') return 38;
    if (c == '!') return 39;
    if (c == '/') return 40;
    if (c == '+') return 41;
    return 36;
}

static void fill_rect(int x, int y, int w, int h, u32 col) {
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w > VW) ? VW : x + w;
    int y1 = (y + h > VH) ? VH : y + h;
    for (int py = y0; py < y1; py++) {
        u32 *row = &backbuf[py * VW];
        for (int px = x0; px < x1; px++) row[px] = col;
    }
}

static void draw_text(int vx, int vy, int scale, const char *txt, u32 col) {
    while (*txt) {
        u16 g = font3x5[char_idx(*txt)];
        for (int r = 0; r < 5; r++) {
            for (int c = 0; c < 3; c++) {
                if ((g >> (14 - (r * 3 + c))) & 1) {
                    fill_rect(vx + c * scale, vy + r * scale, scale, scale, col);
                }
            }
        }
        vx += 4 * scale;
        txt++;
    }
}
/*
 * Tile Legend:
 *  0 = empty            1 = solid wall       2 = falling floor
 *  3 = spike            4 = pop-up spike     5 = real goal door
 *  6 = runaway door     7 = ceiling crusher  8 = moving sawblade
 *  9 = invisible block 10 = reverse orb     11 = fake trap door
 * 12 = super bounce pad
 */
static const u8 levels[NUM_LEVELS][ROWS][COLS] = {
    /* LVL 1: Warm Up? Falling floor + pop-up spike */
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
    /* LVL 2: Dash or Die! Huge 5-tile pit + crusher */
    {
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,7,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,0,1},
        {1,1,1,1,1,1,1,0,0,0,0,0,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,0,0,0,0,0,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,0,0,0,0,0,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,0,0,0,0,0,1,1,1,1,1,1,1,1}
    },
    /* LVL 3: Runaway Door + Crumbling Bridge */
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
    /* LVL 4: Head Bonk! Invisible troll blocks over gap */
    {
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,9,9,0,0,0,9,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,0,5,0,1},
        {1,1,1,1,1,0,0,0,1,1,0,0,0,1,1,1,1,1,1,1},
        {1,1,1,1,1,0,0,0,1,1,0,0,0,1,1,1,1,1,1,1},
        {1,1,1,1,1,0,0,0,1,1,0,0,0,1,1,1,1,1,1,1},
        {1,1,1,1,1,0,0,0,1,1,0,0,0,1,1,1,1,1,1,1}
    },
    /* LVL 5: Sawblade Party */
    {
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,7,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,8,0,0,0,0,0,0,0,0,8,0,5,0,1},
        {1,1,1,1,1,1,1,1,1,0,0,0,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,1,1,0,0,0,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,1,1,0,0,0,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,1,1,0,0,0,1,1,1,1,1,1,1,1}
    },
    /* LVL 6: Fake Exit! Bounce up to the real door */
    {
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,1,1,1,1,1,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,3,0,0,0,0,12,0,0,0,0,11,0,0,1},
        {1,1,1,1,1,1,1,1,1,2,2,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,1,1,0,0,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,1,1,0,0,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,1,1,0,0,1,1,1,1,1,1,1,1,1}
    },
    /* LVL 7: Brain Swap (Reverse controls orb) */
    {
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,10,0,0,3,0,0,0,0,4,0,0,0,5,0,1},
        {1,1,1,1,1,1,1,2,1,1,0,0,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,0,1,1,0,0,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,0,1,1,0,0,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,0,1,1,0,0,1,1,1,1,1,1,1,1}
    },
    /* LVL 8: Crusher Tunnel */
    {
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,7,0,0,7,0,0,7,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,8,0,0,5,0,1},
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1}
    },
    /* LVL 9: The Gauntlet */
    {
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,9,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,6,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,1,1,1,1,1,1,1,1,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,10,0,12,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,1,1,1,1,1,1,0,0,0,3,3,3,3,3,3,3,3,3,1},
        {1,1,1,1,1,1,1,0,0,0,1,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,0,0,0,1,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,1,0,0,0,1,1,1,1,1,1,1,1,1,1}
    },
    /* LVL 10: Final Devil! Everything at once */
    {
        {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,7,0,0,0,7,0,0,0,0,0,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,0,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,0,1},
        {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
        {1,0,0,0,8,0,0,0,0,0,12,0,0,4,0,0,11,0,0,1},
        {1,1,1,1,1,1,2,2,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,0,0,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,0,0,1,1,1,1,1,1,1,1,1,1,1,1},
        {1,1,1,1,1,1,0,0,1,1,1,1,1,1,1,1,1,1,1,1}
    }
};
typedef struct {
    float x, y, vx, vy;
    int w, h;
    int on_ground, coyote;
    int facing, can_dash, dash_timer, dash_cd;
    int reverse_timer;
    int in_door;
    int prev_jump, prev_dash;
    u32 col;
} Player;

typedef struct {
    int type, triggered, timer;
    float ox, oy, vx;
} TileState;

typedef struct {
    float x, y, vx, vy;
    int life;
    u32 col;
} Particle;

static TileState map[ROWS][COLS];
static Player players[2];
static Particle parts[64];
static int part_idx = 0;

static int cur_level = 0;
static int deaths = 0;
static int death_flash = 0;
static int shake_timer = 0;
static int won_game = 0;
static int coop_mode = 1; /* 1 = 2P Coop, 0 = 1P Solo (SELECT toggles) */

static void spawn_particles(float x, float y, u32 col, int count, float spd) {
    for (int i = 0; i < count; i++) {
        Particle *p = &parts[part_idx];
        part_idx = (part_idx + 1) & 63;
        p->x = x;
        p->y = y;
        p->vx = (((rand() % 200) - 100) / 100.0f) * spd;
        p->vy = (((rand() % 200) - 130) / 100.0f) * spd;
        p->life = 22 + (rand() % 14);
        p->col = col;
    }
}

static void init_player(Player *p, float x, u32 col) {
    memset(p, 0, sizeof(*p));
    p->x = x;
    p->y = 6 * TILE - 22.0f;
    p->w = 18;
    p->h = 22;
    p->facing = 1;
    p->can_dash = 1;
    p->col = col;
}

static void load_level(int lvl) {
    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            map[r][c].type = levels[lvl][r][c];
            map[r][c].triggered = 0;
            map[r][c].timer = 0;
            map[r][c].ox = 0.0f;
            map[r][c].oy = 0.0f;
            map[r][c].vx = (map[r][c].type == 8) ? 2.4f : 0.0f;
        }
    }
    init_player(&players[0], 40.0f, 0xFFFFCC33); /* P1 Yellow */
    init_player(&players[1], 66.0f, 0xFF33DDFF); /* P2 Cyan */
}

static int is_solid(int r, int c) {
    if (r < 0 || r >= ROWS || c < 0 || c >= COLS) return 1;
    int t = map[r][c].type;
    if (t == 1) return 1;
    if (t == 2 && map[r][c].oy < 16.0f) return 1;
    if (t == 9 && map[r][c].triggered) return 1;
    return 0;
}

static void kill_all(int who) {
    spawn_particles(players[who].x + 9, players[who].y + 11, players[who].col, 24, 4.5f);
    deaths++;
    death_flash = 12;
    shake_timer = 14;
    load_level(cur_level);
}

static void update_player(int idx, const padData *pad) {
    Player *p = &players[idx];
    if (p->in_door) return;

    if (p->reverse_timer > 0) p->reverse_timer--;
    if (p->dash_cd > 0) p->dash_cd--;

    float move = 0.0f;
    if (pad->BTN_LEFT || pad->ANA_L_H < 90) move = -1.0f;
    if (pad->BTN_RIGHT || pad->ANA_L_H > 165) move = 1.0f;
    if (p->reverse_timer > 0) move = -move;

    if (move > 0.1f) p->facing = 1;
    else if (move < -0.1f) p->facing = -1;

    int jump_now = (pad->BTN_CROSS || pad->BTN_UP);
    int dash_now = (pad->BTN_SQUARE || pad->BTN_CIRCLE || pad->BTN_R1);

    /* Dash activation */
    if (dash_now && !p->prev_dash && p->can_dash && p->dash_cd == 0 && p->dash_timer == 0) {
        p->dash_timer = 9;
        p->dash_cd = 16;
        p->can_dash = 0;
        p->vy = 0.0f;
        spawn_particles(p->x + 9, p->y + 11, 0xFFFFFFFF, 8, 2.2f);
    }
    p->prev_dash = dash_now;

    if (p->dash_timer > 0) {
        p->dash_timer--;
        p->vx = p->facing * 8.4f;
        p->vy = 0.0f;
        if ((p->dash_timer & 1) == 0) spawn_particles(p->x + 9, p->y + 11, p->col, 2, 0.8f);
    } else {
        p->vx = move * 3.3f;
        if (p->on_ground) p->coyote = 6;
        else if (p->coyote > 0) p->coyote--;

        if (jump_now && !p->prev_jump && p->coyote > 0) {
            p->vy = -7.6f;
            p->on_ground = 0;
            p->coyote = 0;
        }
        p->vy += 0.42f;
        if (p->vy > 9.0f) p->vy = 9.0f;
    }
    p->prev_jump = jump_now;

    /* Move X & collide */
    p->x += p->vx;
    int c0 = (int)(p->x) / TILE, c1 = (int)(p->x + p->w - 1) / TILE;
    int r0 = (int)(p->y) / TILE, r1 = (int)(p->y + p->h - 1) / TILE;
    for (int r = r0; r <= r1; r++) {
        for (int c = c0; c <= c1; c++) {
            if (is_solid(r, c)) {
                if (p->vx > 0) p->x = c * TILE - p->w;
                else if (p->vx < 0) p->x = (c + 1) * TILE;
            }
        }
    }

    /* Move Y & collide */
    p->y += p->vy;
    p->on_ground = 0;
    c0 = (int)(p->x) / TILE; c1 = (int)(p->x + p->w - 1) / TILE;
    r0 = (int)(p->y) / TILE; r1 = (int)(p->y + p->h - 1) / TILE;
    for (int r = r0; r <= r1; r++) {
        for (int c = c0; c <= c1; c++) {
            if (r >= 0 && r < ROWS && c >= 0 && c < COLS && map[r][c].type == 9 && !map[r][c].triggered) {
                if (p->vy < 0) {
                    map[r][c].triggered = 1;
                    p->y = (r + 1) * TILE;
                    p->vy = 0;
                    shake_timer = 5;
                    continue;
                }
            }
            if (is_solid(r, c)) {
                if (p->vy > 0) {
                    p->y = r * TILE - p->h;
                    p->vy = 0;
                    p->on_ground = 1;
                    p->can_dash = 1;
                    if (map[r][c].type == 2 && !map[r][c].triggered) {
                        map[r][c].triggered = 1;
                        map[r][c].timer = 7;
                    }
                } else if (p->vy < 0) {
                    p->y = (r + 1) * TILE;
                    p->vy = 0;
                }
            }
        }
    }
}
static void update_game(const padData *p0, const padData *p1, int p2_connected) {
    for (int i = 0; i < 64; i++) {
        if (parts[i].life > 0) {
            parts[i].x += parts[i].vx;
            parts[i].y += parts[i].vy;
            parts[i].vy += 0.18f;
            parts[i].life--;
        }
    }
    if (shake_timer > 0) shake_timer--;
    if (death_flash > 0) { death_flash--; return; }

    if (won_game) {
        if (p0->BTN_CROSS || p0->BTN_START) {
            cur_level = 0;
            deaths = 0;
            won_game = 0;
            load_level(0);
        }
        return;
    }

    static int prev_sel = 0;
    if (p0->BTN_SELECT && !prev_sel) {
        coop_mode = !coop_mode;
        load_level(cur_level);
    }
    prev_sel = p0->BTN_SELECT;

    if (p0->BTN_START || (coop_mode && p2_connected && p1->BTN_START)) {
        load_level(cur_level);
        return;
    }

    int active_count = coop_mode ? 2 : 1;
    update_player(0, p0);
    if (coop_mode) update_player(1, p1);

    /* Co-op Head Bounce! Jump on your bro's head to boost higher + refresh dash */
    if (coop_mode && !players[0].in_door && !players[1].in_door) {
        for (int a = 0; a < 2; a++) {
            int b = 1 - a;
            Player *pa = &players[a], *pb = &players[b];
            if (pa->vy > 0 && pa->x + pa->w > pb->x + 2 && pa->x < pb->x + pb->w - 2 &&
                pa->y + pa->h >= pb->y && pa->y + pa->h <= pb->y + 12) {
                pa->y = pb->y - pa->h;
                pa->vy = -7.8f;
                pa->can_dash = 1;
                spawn_particles(pa->x + 9, pb->y, 0xFFFFFFFF, 6, 1.5f);
            }
        }
    }

    for (int i = 0; i < active_count; i++) {
        if (!players[i].in_door && players[i].y > VH) {
            kill_all(i);
            return;
        }
    }

    /* Update traps & check each active player */
    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            TileState *ts = &map[r][c];
            if (ts->type == 2 && ts->triggered) {
                if (ts->timer > 0) ts->timer--;
                else ts->oy += 6.0f;
            } else if (ts->type == 8) {
                ts->ox += ts->vx;
                if (ts->ox > 48.0f || ts->ox < -48.0f) ts->vx = -ts->vx;
            } else if (ts->type == 6 && ts->triggered && ts->ox < 96.0f) {
                ts->ox += 8.0f;
            } else if (ts->type == 7 && ts->triggered && ts->oy < 96.0f) {
                ts->oy += 8.0f;
                if (ts->oy >= 96.0f) shake_timer = 5;
            }

            float tx = c * TILE + ts->ox;
            float ty = r * TILE + ts->oy;

            for (int i = 0; i < active_count; i++) {
                Player *p = &players[i];
                if (p->in_door) continue;
                float px = p->x + p->w * 0.5f, py = p->y + p->h * 0.5f;

                if (ts->type == 3) {
                    if (p->x + p->w > tx + 6 && p->x < tx + TILE - 6 && p->y + p->h > ty + 14 && p->y < ty + TILE) {
                        kill_all(i); return;
                    }
                } else if (ts->type == 4) {
                    if (!ts->triggered && fabsf(px - (tx + 16)) < 44.0f && fabsf(py - (ty + 16)) < 48.0f) ts->triggered = 1;
                    if (ts->triggered && p->x + p->w > tx + 6 && p->x < tx + TILE - 6 && p->y + p->h > ty + 14 && p->y < ty + TILE) {
                        kill_all(i); return;
                    }
                } else if (ts->type == 7) {
                    if (!ts->triggered && fabsf(px - (tx + 16)) < 26.0f && py > ty) ts->triggered = 1;
                    if (p->x + p->w > tx + 2 && p->x < tx + TILE - 2 && p->y + p->h > ty + 2 && p->y < ty + TILE - 2) {
                        kill_all(i); return;
                    }
                } else if (ts->type == 8) {
                    if (fabsf(px - (tx + 16)) < 16.0f && fabsf(py - (ty + 16)) < 16.0f) {
                        kill_all(i); return;
                    }
                } else if (ts->type == 10 && !ts->triggered) {
                    if (fabsf(px - (tx + 16)) < 18.0f && fabsf(py - (ty + 16)) < 20.0f) {
                        ts->triggered = 1;
                        p->reverse_timer = 180;
                    }
                } else if (ts->type == 11) {
                    if (p->x + p->w > tx + 6 && p->x < tx + TILE - 6 && p->y + p->h > ty + 4 && p->y < ty + TILE) {
                        ts->type = 3;
                        kill_all(i); return;
                    }
                } else if (ts->type == 12) {
                    if (p->x + p->w > tx + 4 && p->x < tx + TILE - 4 && p->y + p->h > ty + 18 && p->y < ty + TILE) {
                        p->vy = -11.4f;
                        p->on_ground = 0;
                        p->can_dash = 1;
                        ts->triggered = 8;
                    }
                } else if (ts->type == 5 || ts->type == 6) {
                    if (ts->type == 6 && !ts->triggered && fabsf(px - (tx + 16)) < 42.0f) ts->triggered = 1;
                    if (p->x + p->w > tx + 6 && p->x < tx + TILE - 6 && p->y + p->h > ty + 4 && p->y < ty + TILE) {
                        p->in_door = 1;
                        spawn_particles(tx + 16, ty + 16, 0xFF33EE77, 10, 2.5f);
                    }
                }
            }
            if (ts->type == 12 && ts->triggered > 0) ts->triggered--;
        }
    }

    int all_in = 1;
    for (int i = 0; i < active_count; i++) if (!players[i].in_door) all_in = 0;
    if (all_in) {
        cur_level++;
        if (cur_level >= NUM_LEVELS) won_game = 1;
        else load_level(cur_level);
    }
}

static void render_game(u32 *fb) {
    static const u32 bgCols[4]   = { 0xFF1A1626, 0xFF261418, 0xFF12241C, 0xFF141E2E };
    static const u32 wallCols[4] = { 0xFF4A3B5C, 0xFF683838, 0xFF345E4A, 0xFF385070 };
    static const u32 hiCols[4]   = { 0xFF685482, 0xFF8C4E4E, 0xFF4E886C, 0xFF5274A0 };
    int theme = (cur_level / 3) & 3;

    u32 bg = (death_flash > 0) ? 0xFFAA1122 : bgCols[theme];
    fill_rect(0, 0, VW, VH, bg);

    if (won_game) {
        draw_text(135, 110, 6, "YOU BEAT ALL 10!", 0xFF33EE77);
        draw_text(135, 165, 5, "LEVEL DEVIL COOP", 0xFFFFCC33);
        char buf[32];
        sprintf(buf, "TOTAL DEATHS: %d", deaths);
        draw_text(185, 225, 4, buf, 0xFFFFFFFF);
        draw_text(165, 280, 3, "PRESS X TO PLAY AGAIN", 0xFFFFFFFF);
    } else {
        int sx = (shake_timer > 0) ? ((rand() % 7) - 3) : 0;
        int sy = (shake_timer > 0) ? ((rand() % 7) - 3) : 0;

        for (int r = 0; r < ROWS; r++) {
            for (int c = 0; c < COLS; c++) {
                TileState *ts = &map[r][c];
                int x = c * TILE + (int)ts->ox + sx;
                int y = r * TILE + (int)ts->oy + sy;

                if (ts->type == 1 || ts->type == 2 || (ts->type == 9 && ts->triggered)) {
                    if (y < VH) {
                        fill_rect(x, y, TILE, TILE, wallCols[theme]);
                        fill_rect(x, y, TILE, 4, hiCols[theme]);
                    }
                } else if (ts->type == 3 || (ts->type == 4 && ts->triggered)) {
                    fill_rect(x + 6, y + 14, 20, 18, 0xFFFF3344);
                    fill_rect(x + 12, y + 8, 8, 6, 0xFFFF3344);
                } else if (ts->type == 7) {
                    fill_rect(x + 2, y, TILE - 4, TILE, 0xFFFF3344);
                } else if (ts->type == 8) {
                    fill_rect(x + 4, y + 4, 24, 24, 0xFFEEEEEE);
                    fill_rect(x + 9, y + 9, 14, 14, 0xFFFF3344);
                } else if (ts->type == 10 && !ts->triggered) {
                    fill_rect(x + 8, y + 8, 16, 16, 0xFFCC44FF);
                    fill_rect(x + 12, y + 12, 8, 8, 0xFFFFFFFF);
                } else if (ts->type == 12) {
                    int lift = (ts->triggered > 0) ? 8 : 0;
                    fill_rect(x + 4, y + 24 - lift, 24, 8, 0xFFFFAA22);
                    fill_rect(x + 8, y + 20 - lift, 16, 4, 0xFFFFFFFF);
                } else if (ts->type == 5 || ts->type == 6 || ts->type == 11) {
                    fill_rect(x + 5, y + 2, 22, 30, 0xFF33EE77);
                    fill_rect(x + 10, y + 8, 12, 18, bg);
                }
            }
        }

        int active_count = coop_mode ? 2 : 1;
        for (int i = 0; i < active_count; i++) {
            Player *p = &players[i];
            if (p->in_door) continue;
            int px = (int)p->x + sx, py = (int)p->y + sy;
            u32 pcol = (p->dash_timer > 0) ? 0xFFFFFFFF : p->col;
            fill_rect(px, py, p->w, p->h, pcol);
            int ex = (p->facing > 0) ? 3 : 0;
            fill_rect(px + 3 + ex, py + 5, 3, 4, 0xFF111111);
            fill_rect(px + 9 + ex, py + 5, 3, 4, 0xFF111111);
            if (!p->can_dash) fill_rect(px + 4, py - 4, 10, 2, 0xFF888888);
        }

        for (int i = 0; i < 64; i++) {
            if (parts[i].life > 0) fill_rect((int)parts[i].x + sx, (int)parts[i].y + sy, 4, 4, parts[i].col);
        }

        char hud[64];
        sprintf(hud, "LVL %d/10  DEATHS:%d  %s", cur_level + 1, deaths, coop_mode ? "2P COOP" : "1P SOLO");
        draw_text(12, 8, 3, hud, 0xFFFFFFFF);
        if (players[0].reverse_timer > 0 || (coop_mode && players[1].reverse_timer > 0)) {
            draw_text(200, 32, 3, "CONTROLS SWAPPED!", 0xFFFF55FF);
        }
        draw_text(12, VH - 16, 2, "X:JUMP  SQUARE/R1:DASH  SELECT:1P/2P  START:RETRY", 0xFFCCCCCC);
    }

    int w = (int)res.width, h = (int)res.height;
    for (int y = 0; y < h; y++) {
        const u32 *src = &backbuf[((y * VH) / h) * VW];
        u32 *dst = fb + y * w;
        for (int x = 0; x < w; x++) dst[x] = src[(x * VW) / w];
    }
}

int main(void) {
    void *host_addr = memalign(1024 * 1024, HOST_SIZE);
    rsxInit(&context, CB_SIZE, HOST_SIZE, host_addr);

    videoState state;
    videoGetState(0, 0, &state);
    u32 targetResId = state.displayMode.resolution;
    if (videoGetResolutionAvailability(VIDEO_PRIMARY, VIDEO_RESOLUTION_720, VIDEO_BUFFER_FORMAT_XRGB, 0)) {
        targetResId = VIDEO_RESOLUTION_720;
    }
    videoGetResolution(targetResId, &res);

    videoConfiguration vconfig;
    memset(&vconfig, 0, sizeof(vconfig));
    vconfig.resolution = targetResId;
    vconfig.format = VIDEO_BUFFER_FORMAT_XRGB;
    vconfig.pitch = res.width * sizeof(u32);
    videoConfigure(0, &vconfig, NULL, 0);

    gcmSetFlipMode(GCM_FLIP_VSYNC);
    for (int i = 0; i < 2; i++) {
        buffers[i] = (u32 *)rsxMemalign(64, res.width * res.height * sizeof(u32));
        rsxAddressToOffset(buffers[i], &buffer_offset[i]);
        gcmSetDisplayBuffer(i, buffer_offset[i], res.width * sizeof(u32), res.width, res.height);
    }

    ioPadInit(7);
    sysUtilRegisterCallback(0, sys_callback, NULL);
    load_level(0);

    padInfo padinfo;
    padData p0, p1;
    memset(&p0, 0, sizeof(p0));
    memset(&p1, 0, sizeof(p1));

    while (running) {
        sysUtilCheckCallback();
        ioPadGetInfo(&padinfo);
        if (padinfo.status[0]) ioPadGetData(0, &p0);
        if (padinfo.status[1]) ioPadGetData(1, &p1);
        else memset(&p1, 0, sizeof(p1));

        update_game(&p0, &p1, padinfo.status[1]);

        while (gcmGetFlipStatus() != 0) usleep(200);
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
