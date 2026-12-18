/*
 * DEADBLOCK CO-OP — first-person split-screen PS3 prototype
 *
 * Real 3D geometry is drawn through Tiny3D/RSX. The art direction is
 * faceless, chunky low-poly/voxel-like shapes: no 2D character sprites.
 * This is a gameplay foundation intended for iterative testing on PS3/RPCS3.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <sys/time.h>

#include <io/pad.h>
#include <sysutil/sysutil.h>
#include <rsx/commands.h>
#include <tiny3d.h>

#define PI_F                 3.14159265358979323846f
#define MAX_ZOMBIES          24
#define MAX_ALIVE_ZOMBIES    10
#define ARENA_EDGE           19.0f
#define PLAYER_RADIUS        0.34f
#define RIFLE_MAG_SIZE       30
#define MAX_TEXT             64

/* Tiny3D uses a 848x512 virtual 2D canvas for HUD drawing. */
#define UI_W 848.0f
#define UI_H 512.0f

typedef struct {
    float r, g, b;
} Color;

typedef struct {
    float x, z;
    float half_x, half_z;
    float height;
    Color color;
} Prop;

typedef struct {
    float x, z;
    float yaw, pitch;
    float feet_y, vertical_speed;
    float move_amount;
    float slide_x, slide_z;
    float slide_timer, slide_cooldown;
    float fire_cooldown, flash_timer;
    float reload_timer, revive_progress;
    float camera_bob, recoil, damage_flash;
    int health, ammo, reserve, kills;
    int active, alive, on_ground, aiming, sliding, sprinting;
    int reloading, prev_slide, prev_reload, prev_jump;
} Player;

typedef struct {
    float x, z, yaw, walk_phase;
    float attack_timer, hit_flash;
    int health, alive, runner;
} Zombie;

typedef struct {
    int started, game_over;
    int wave, kills, remaining_to_spawn;
    float spawn_timer, intermission, elapsed;
} Game;

static const Color C_FLOOR_A = {0.105f, 0.145f, 0.155f};
static const Color C_FLOOR_B = {0.125f, 0.165f, 0.175f};
static const Color C_WALL    = {0.24f, 0.29f, 0.30f};
static const Color C_RUST    = {0.43f, 0.22f, 0.13f};
static const Color C_CRATE   = {0.34f, 0.25f, 0.15f};
static const Color C_BARRIER = {0.31f, 0.35f, 0.33f};
static const Color C_ZOMBIE  = {0.29f, 0.43f, 0.29f};
static const Color C_SKIN    = {0.40f, 0.48f, 0.34f};
static const Color C_SURVIVOR_1 = {0.20f, 0.43f, 0.62f};
static const Color C_SURVIVOR_2 = {0.75f, 0.43f, 0.16f};
static const Color C_METAL   = {0.23f, 0.28f, 0.30f};
static const Color C_DARK    = {0.075f, 0.085f, 0.09f};
static const Color C_GREEN   = {0.29f, 0.92f, 0.53f};
static const Color C_WHITE   = {0.96f, 0.97f, 0.94f};
static const Color C_RED     = {0.92f, 0.16f, 0.12f};
static const Color C_YELLOW  = {1.00f, 0.72f, 0.20f};

static const Prop props[] = {
    {-7.0f, -5.0f, 2.2f, 1.0f, 1.7f, {0.37f, 0.20f, 0.14f}},
    { 6.5f, -6.0f, 1.2f, 2.1f, 1.2f, {0.34f, 0.27f, 0.17f}},
    {-9.0f,  4.0f, 1.5f, 1.2f, 1.0f, {0.26f, 0.31f, 0.30f}},
    { 8.0f,  4.5f, 2.0f, 0.9f, 1.4f, {0.34f, 0.19f, 0.13f}},
    {-3.0f,  9.0f, 1.4f, 1.4f, 1.1f, {0.33f, 0.25f, 0.16f}},
    { 3.5f, -0.5f, 1.7f, 0.55f, 1.0f, {0.30f, 0.34f, 0.32f}},
    {-4.0f, -9.0f, 0.9f, 1.8f, 1.0f, {0.31f, 0.33f, 0.30f}},
    {10.5f, -1.0f, 0.8f, 1.6f, 1.8f, {0.38f, 0.21f, 0.14f}},
    {-11.0f, -4.0f, 0.7f, 1.0f, 2.4f, {0.23f, 0.29f, 0.28f}},
    { 0.0f,  5.0f, 0.75f, 0.75f, 0.8f, {0.38f, 0.29f, 0.17f}},
    {12.0f,  8.0f, 1.1f, 0.7f, 1.0f, {0.31f, 0.34f, 0.32f}},
    {-12.5f, 8.0f, 0.8f, 1.1f, 1.6f, {0.36f, 0.20f, 0.13f}}
};
#define PROP_COUNT ((int)(sizeof(props) / sizeof(props[0])))

static Player players[2];
static Zombie zombies[MAX_ZOMBIES];
static Game game;
static volatile int running = 1;
static float game_time = 0.0f;

/* Compact 3x5 font retained from the supplied game, with A-Z and 0-9. */
static const unsigned short font3x5[42] = {
    0x7B6F, 0x2497, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF,
    0x2BED, 0x7AEF, 0x7927, 0x6B6E, 0x79E7, 0x79E4, 0x79AF, 0x5BED, 0x7497, 0x249E,
    0x5AED, 0x4927, 0x5FED, 0x5FFD, 0x7B6F, 0x7BE4, 0x7B7B, 0x7BED, 0x79CF, 0x7492,
    0x5B6F, 0x5B6A, 0x5BFF, 0x5AAD, 0x5AEA, 0x72A7, 0x0000, 0x0402,
    0x01C0, 0x2482, 0x12A4, 0x05D0
};

static void sys_callback(u64 status, u64 param, void *userdata)
{
    (void)param;
    (void)userdata;
    if (status == SYSUTIL_EXIT_GAME) running = 0;
}

static float clampf(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float deadzone_axis(int v, float deadzone)
{
    float a = ((float)v - 127.5f) / 127.5f;
    if (fabsf(a) < deadzone) return 0.0f;
    if (a > 0.0f) return (a - deadzone) / (1.0f - deadzone);
    return (a + deadzone) / (1.0f - deadzone);
}

static u64 clock_us(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (u64)tv.tv_sec * 1000000ULL + (u64)tv.tv_usec;
}

static Color color_scale(Color c, float k)
{
    Color out;
    out.r = clampf(c.r * k, 0.0f, 1.0f);
    out.g = clampf(c.g * k, 0.0f, 1.0f);
    out.b = clampf(c.b * k, 0.0f, 1.0f);
    return out;
}

static void vertex_color(float x, float y, float z, Color c)
{
    tiny3d_VertexPos(x, y, z);
    tiny3d_VertexFcolor(c.r, c.g, c.b, 1.0f);
}

static void ui_vertex(float x, float y, Color c, float alpha)
{
    tiny3d_VertexPos(x, y, 65535.0f);
    tiny3d_VertexFcolor(c.r, c.g, c.b, alpha);
}

static void ui_quad(float x, float y, float w, float h, Color c, float alpha)
{
    ui_vertex(x,     y,     c, alpha);
    ui_vertex(x + w, y,     c, alpha);
    ui_vertex(x + w, y + h, c, alpha);
    ui_vertex(x,     y + h, c, alpha);
}

static void draw_ui_rect(float x, float y, float w, float h, Color c, float alpha)
{
    tiny3d_SetPolygon(TINY3D_QUADS);
    ui_quad(x, y, w, h, c, alpha);
    tiny3d_End();
}

static int char_index(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'A' && ch <= 'Z') return 10 + ch - 'A';
    if (ch >= 'a' && ch <= 'z') return 10 + ch - 'a';
    if (ch == ':') return 37;
    if (ch == '-') return 38;
    if (ch == '!') return 39;
    if (ch == '/') return 40;
    if (ch == '+') return 41;
    return 36;
}

static void draw_text(float x, float y, float scale, const char *text, Color c)
{
    tiny3d_SetPolygon(TINY3D_QUADS);
    while (*text) {
        unsigned short glyph = font3x5[char_index(*text)];
        int row, col;
        for (row = 0; row < 5; row++) {
            for (col = 0; col < 3; col++) {
                if ((glyph >> (14 - (row * 3 + col))) & 1) {
                    ui_quad(x + col * scale, y + row * scale, scale, scale, c, 1.0f);
                }
            }
        }
        x += 4.0f * scale;
        text++;
    }
    tiny3d_End();
}

static void neutral_pad(padData *pad)
{
    memset(pad, 0, sizeof(*pad));
    pad->ANA_L_H = 127;
    pad->ANA_L_V = 127;
    pad->ANA_R_H = 127;
    pad->ANA_R_V = 127;
}

static void init_player(Player *p, int index)
{
    memset(p, 0, sizeof(*p));
    p->x = (index == 0) ? -1.35f : 1.35f;
    p->z = -1.0f;
    p->yaw = 0.0f;
    p->pitch = 0.0f;
    p->health = 100;
    p->ammo = RIFLE_MAG_SIZE;
    p->reserve = 120;
    p->active = 1;
    p->alive = 1;
    p->on_ground = 1;
}

static int collides_prop(float x, float z, float radius)
{
    int i;
    if (x < -ARENA_EDGE + radius || x > ARENA_EDGE - radius ||
        z < -ARENA_EDGE + radius || z > ARENA_EDGE - radius) return 1;
    for (i = 0; i < PROP_COUNT; i++) {
        if (x > props[i].x - props[i].half_x - radius &&
            x < props[i].x + props[i].half_x + radius &&
            z > props[i].z - props[i].half_z - radius &&
            z < props[i].z + props[i].half_z + radius) return 1;
    }
    return 0;
}

static int active_zombie_count(void)
{
    int i, n = 0;
    for (i = 0; i < MAX_ZOMBIES; i++) if (zombies[i].alive) n++;
    return n;
}

static int active_player_count(void)
{
    int i, n = 0;
    for (i = 0; i < 2; i++) if (players[i].active) n++;
    return n;
}

static int living_player_count(void)
{
    int i, n = 0;
    for (i = 0; i < 2; i++) if (players[i].active && players[i].alive) n++;
    return n;
}

static void reset_match(void)
{
    int i;
    memset(&game, 0, sizeof(game));
    memset(zombies, 0, sizeof(zombies));
    game.started = 0;
    game.game_over = 0;
    game.wave = 0;
    game.kills = 0;
    for (i = 0; i < 2; i++) {
        int was_active = players[i].active;
        init_player(&players[i], i);
        players[i].active = was_active;
        players[i].alive = was_active;
    }
}

static void start_match(void)
{
    int i;
    memset(zombies, 0, sizeof(zombies));
    game.started = 1;
    game.game_over = 0;
    game.wave = 1;
    game.kills = 0;
    game.remaining_to_spawn = 6;
    game.spawn_timer = 0.9f;
    game.intermission = 0.0f;
    game.elapsed = 0.0f;
    for (i = 0; i < 2; i++) {
        if (players[i].active) init_player(&players[i], i);
    }
}

static void start_reload(Player *p)
{
    if (!p->reloading && p->ammo < RIFLE_MAG_SIZE && p->reserve > 0 && p->alive) {
        p->reloading = 1;
        p->reload_timer = 1.35f;
    }
}

static void apply_damage(Player *p, int damage)
{
    if (!p->active || !p->alive) return;
    p->health -= damage;
    p->damage_flash = 0.25f;
    if (p->health <= 0) {
        p->health = 0;
        p->alive = 0;
        p->revive_progress = 0.0f;
    }
}

static void fire_rifle(Player *p)
{
    float fx, fz, pitch_tan, eye_y;
    float best_along = 100000.0f;
    int best = -1;
    int i;

    if (p->reloading || p->fire_cooldown > 0.0f || !p->alive) return;
    if (p->ammo <= 0) {
        start_reload(p);
        return;
    }

    p->ammo--;
    p->fire_cooldown = 0.105f;
    p->flash_timer = 0.075f;
    p->recoil = clampf(p->recoil + 0.055f, 0.0f, 0.13f);

    fx = sinf(p->yaw) * cosf(p->pitch);
    fz = cosf(p->yaw) * cosf(p->pitch);
    pitch_tan = tanf(p->pitch);
    eye_y = p->feet_y + (p->sliding ? 0.95f : 1.58f);

    for (i = 0; i < MAX_ZOMBIES; i++) {
        float dx, dz, along, side, target_y, vertical_error;
        if (!zombies[i].alive) continue;
        dx = zombies[i].x - p->x;
        dz = zombies[i].z - p->z;
        along = dx * fx + dz * fz;
        if (along <= 0.0f || along > 28.0f) continue;
        side = dx * cosf(p->yaw) - dz * sinf(p->yaw);
        target_y = 1.05f + (zombies[i].runner ? 0.05f : 0.0f);
        vertical_error = target_y - (eye_y + pitch_tan * along);
        if (fabsf(side) < 0.55f && fabsf(vertical_error) < 0.78f && along < best_along) {
            best_along = along;
            best = i;
        }
    }

    if (best >= 0) {
        int damage = 48;
        if (p->aiming) damage += 8;
        zombies[best].health -= damage;
        zombies[best].hit_flash = 0.10f;
        if (zombies[best].health <= 0) {
            zombies[best].alive = 0;
            p->kills++;
            game.kills++;
        }
    }
}

static void update_player(Player *p, const padData *pad, float dt)
{
    float move_x, move_z, forward, strafe, length;
    float dx, dz, speed;
    float look_x, look_y;
    int jump_now, slide_now, reload_now;

    if (!p->active || !p->alive) return;

    look_x = deadzone_axis((int)pad->ANA_R_H, 0.13f);
    look_y = deadzone_axis((int)pad->ANA_R_V, 0.13f);
    p->yaw += look_x * 2.25f * dt;
    p->pitch += -look_y * 1.75f * dt;
    p->pitch = clampf(p->pitch, -0.92f, 0.92f);
    p->aiming = pad->BTN_L2 ? 1 : 0;
    p->sprinting = pad->BTN_L3 ? 1 : 0;

    strafe = deadzone_axis((int)pad->ANA_L_H, 0.16f);
    forward = -deadzone_axis((int)pad->ANA_L_V, 0.16f);
    if (pad->BTN_LEFT) strafe = -1.0f;
    if (pad->BTN_RIGHT) strafe = 1.0f;
    if (pad->BTN_UP) forward = 1.0f;
    if (pad->BTN_DOWN) forward = -1.0f;

    length = sqrtf(strafe * strafe + forward * forward);
    if (length > 1.0f) { strafe /= length; forward /= length; length = 1.0f; }
    p->move_amount = length;

    slide_now = pad->BTN_CIRCLE ? 1 : 0;
    if (slide_now && !p->prev_slide && p->slide_cooldown <= 0.0f && p->on_ground) {
        if (length < 0.12f) {
            forward = 1.0f;
            length = 1.0f;
        }
        move_x = strafe * cosf(p->yaw) + forward * sinf(p->yaw);
        move_z = -strafe * sinf(p->yaw) + forward * cosf(p->yaw);
        p->slide_x = move_x;
        p->slide_z = move_z;
        p->slide_timer = 0.52f;
        p->slide_cooldown = 1.05f;
    }
    p->prev_slide = slide_now;

    if (p->slide_timer > 0.0f) {
        p->sliding = 1;
        p->slide_timer -= dt;
        speed = 7.4f * (0.68f + 0.32f * clampf(p->slide_timer / 0.52f, 0.0f, 1.0f));
        move_x = p->slide_x;
        move_z = p->slide_z;
    } else {
        p->sliding = 0;
        move_x = strafe * cosf(p->yaw) + forward * sinf(p->yaw);
        move_z = -strafe * sinf(p->yaw) + forward * cosf(p->yaw);
        speed = p->sprinting ? 5.7f : 4.35f;
    }
    if (p->aiming) speed *= 0.78f;

    dx = move_x * speed * dt;
    dz = move_z * speed * dt;
    if (!collides_prop(p->x + dx, p->z, PLAYER_RADIUS)) p->x += dx;
    if (!collides_prop(p->x, p->z + dz, PLAYER_RADIUS)) p->z += dz;

    jump_now = pad->BTN_CROSS ? 1 : 0;
    if (jump_now && !p->prev_jump && p->on_ground && !p->sliding) {
        p->vertical_speed = 4.8f;
        p->on_ground = 0;
    }
    p->prev_jump = jump_now;
    if (!p->on_ground) {
        p->feet_y += p->vertical_speed * dt;
        p->vertical_speed -= 11.5f * dt;
        if (p->feet_y <= 0.0f) {
            p->feet_y = 0.0f;
            p->vertical_speed = 0.0f;
            p->on_ground = 1;
        }
    }

    reload_now = pad->BTN_SQUARE ? 1 : 0;
    if (reload_now && !p->prev_reload) start_reload(p);
    p->prev_reload = reload_now;

    if (p->fire_cooldown > 0.0f) p->fire_cooldown -= dt;
    if (p->flash_timer > 0.0f) p->flash_timer -= dt;
    if (p->slide_cooldown > 0.0f) p->slide_cooldown -= dt;
    if (p->damage_flash > 0.0f) p->damage_flash -= dt;
    if (p->recoil > 0.0f) p->recoil = clampf(p->recoil - 0.42f * dt, 0.0f, 0.2f);

    if (p->reloading) {
        p->reload_timer -= dt;
        if (p->reload_timer <= 0.0f) {
            int needed = RIFLE_MAG_SIZE - p->ammo;
            if (needed > p->reserve) needed = p->reserve;
            p->ammo += needed;
            p->reserve -= needed;
            p->reloading = 0;
            p->reload_timer = 0.0f;
        }
    }
    if (pad->BTN_R2 && !p->reloading) fire_rifle(p);

    if (length > 0.05f && p->on_ground && !p->sliding) {
        float bob_target = sinf(game_time * (p->sprinting ? 15.0f : 11.0f)) * 0.025f * length;
        p->camera_bob += (bob_target - p->camera_bob) * 0.16f;
    } else {
        p->camera_bob *= 0.84f;
    }
}

static void spawn_zombie(void)
{
    int i, slot = -1, edge, tries;
    float x = 0.0f, z = 0.0f;
    for (i = 0; i < MAX_ZOMBIES; i++) {
        if (!zombies[i].alive) { slot = i; break; }
    }
    if (slot < 0) return;

    for (tries = 0; tries < 12; tries++) {
        edge = rand() & 3;
        if (edge == 0) { x = -16.0f + (float)(rand() % 3200) / 100.0f; z = -17.0f; }
        else if (edge == 1) { x = -16.0f + (float)(rand() % 3200) / 100.0f; z = 17.0f; }
        else if (edge == 2) { x = -17.0f; z = -16.0f + (float)(rand() % 3200) / 100.0f; }
        else { x = 17.0f; z = -16.0f + (float)(rand() % 3200) / 100.0f; }
        if (!collides_prop(x, z, 0.34f)) break;
    }

    zombies[slot].x = x;
    zombies[slot].z = z;
    zombies[slot].yaw = 0.0f;
    zombies[slot].walk_phase = (float)(rand() % 628) / 100.0f;
    zombies[slot].attack_timer = 0.3f;
    zombies[slot].hit_flash = 0.0f;
    zombies[slot].runner = (game.wave >= 3 && (rand() % 4 == 0)) ? 1 : 0;
    zombies[slot].health = 100 + (game.wave - 1) * 18;
    if (zombies[slot].runner) zombies[slot].health -= 15;
    zombies[slot].alive = 1;
}

static int nearest_living_player(float x, float z)
{
    int i, best = -1;
    float best_d = 100000.0f;
    for (i = 0; i < 2; i++) {
        float dx, dz, d;
        if (!players[i].active || !players[i].alive) continue;
        dx = players[i].x - x;
        dz = players[i].z - z;
        d = dx * dx + dz * dz;
        if (d < best_d) { best_d = d; best = i; }
    }
    return best;
}

static void update_zombies(float dt)
{
    int i;
    for (i = 0; i < MAX_ZOMBIES; i++) {
        Zombie *z = &zombies[i];
        int target;
        float dx, dz, distance, speed;
        if (!z->alive) continue;
        if (z->hit_flash > 0.0f) z->hit_flash -= dt;
        if (z->attack_timer > 0.0f) z->attack_timer -= dt;
        target = nearest_living_player(z->x, z->z);
        if (target < 0) continue;

        dx = players[target].x - z->x;
        dz = players[target].z - z->z;
        distance = sqrtf(dx * dx + dz * dz);
        z->yaw = atan2f(dx, dz);
        z->walk_phase += dt * (z->runner ? 9.5f : 6.3f);

        if (distance > 1.08f) {
            int moved = 0;
            float step_x, step_z;
            speed = 1.05f + (float)(game.wave - 1) * 0.10f;
            if (z->runner) speed *= 1.42f;
            if (speed > 3.3f) speed = 3.3f;
            step_x = (dx / (distance > 0.001f ? distance : 1.0f)) * speed * dt;
            step_z = (dz / (distance > 0.001f ? distance : 1.0f)) * speed * dt;
            if (fabsf(step_x) > 0.0001f && !collides_prop(z->x + step_x, z->z, 0.25f)) {
                z->x += step_x;
                moved = 1;
            }
            if (fabsf(step_z) > 0.0001f && !collides_prop(z->x, z->z + step_z, 0.25f)) {
                z->z += step_z;
                moved = 1;
            }
            if (!moved) {
                float side_x = -dz / distance;
                float side_z = dx / distance;
                float sign = (i & 1) ? 1.0f : -1.0f;
                float detour = speed * dt;
                if (collides_prop(z->x + side_x * detour * sign,
                                  z->z + side_z * detour * sign, 0.25f)) sign = -sign;
                if (!collides_prop(z->x + side_x * detour * sign,
                                   z->z + side_z * detour * sign, 0.25f)) {
                    z->x += side_x * detour * sign;
                    z->z += side_z * detour * sign;
                }
            }
        } else if (z->attack_timer <= 0.0f) {
            int damage = 12 + game.wave / 3;
            apply_damage(&players[target], damage);
            z->attack_timer = z->runner ? 0.65f : 0.90f;
        }
    }
}

static void try_revives(const padData pads[2], float dt)
{
    int i;
    for (i = 0; i < 2; i++) {
        int helper = 1 - i;
        float dx, dz, d;
        if (!players[i].active || players[i].alive || !players[helper].active || !players[helper].alive) {
            players[i].revive_progress = 0.0f;
            continue;
        }
        dx = players[i].x - players[helper].x;
        dz = players[i].z - players[helper].z;
        d = sqrtf(dx * dx + dz * dz);
        if (d < 2.1f && pads[helper].BTN_TRIANGLE) {
            players[i].revive_progress += dt;
            if (players[i].revive_progress >= 2.6f) {
                players[i].alive = 1;
                players[i].health = 45;
                players[i].ammo = RIFLE_MAG_SIZE;
                players[i].feet_y = 0.0f;
                players[i].vertical_speed = 0.0f;
                players[i].revive_progress = 0.0f;
            }
        } else {
            players[i].revive_progress = 0.0f;
        }
    }
}

static void update_game(const padData pads[2], const int connected[2], float dt)
{
    int i;
    if (!game.started) {
        if ((connected[0] && pads[0].BTN_START) || (connected[1] && pads[1].BTN_START)) start_match();
        return;
    }
    if (game.game_over) {
        if ((connected[0] && pads[0].BTN_START) || (connected[1] && pads[1].BTN_START)) {
            reset_match();
            start_match();
        }
        return;
    }

    game.elapsed += dt;
    for (i = 0; i < 2; i++) {
        if (players[i].active && connected[i]) update_player(&players[i], &pads[i], dt);
    }
    try_revives(pads, dt);
    update_zombies(dt);

    if (living_player_count() == 0) {
        game.game_over = 1;
        return;
    }

    if (game.remaining_to_spawn > 0) {
        game.spawn_timer -= dt;
        if (game.spawn_timer <= 0.0f && active_zombie_count() < MAX_ALIVE_ZOMBIES) {
            spawn_zombie();
            game.remaining_to_spawn--;
            game.spawn_timer = 1.05f - clampf((float)game.wave * 0.025f, 0.0f, 0.42f);
        }
    } else if (active_zombie_count() == 0) {
        game.intermission += dt;
        if (game.intermission >= 3.0f) {
            game.wave++;
            game.remaining_to_spawn = 4 + game.wave * 2;
            if (game.remaining_to_spawn > 26) game.remaining_to_spawn = 26;
            game.spawn_timer = 1.1f;
            game.intermission = 0.0f;
            for (i = 0; i < 2; i++) {
                if (players[i].active && players[i].alive) {
                    players[i].reserve += 45;
                    if (players[i].reserve > 300) players[i].reserve = 300;
                    players[i].health += 10;
                    if (players[i].health > 100) players[i].health = 100;
                }
            }
        }
    }
}

/* A cube is 24 real 3D vertices, shaded per face for a clean low-poly style. */
static const float cube_faces[6][4][3] = {
    {{ 1,-1,-1},{ 1, 1,-1},{ 1, 1, 1},{ 1,-1, 1}},
    {{-1,-1, 1},{-1, 1, 1},{-1, 1,-1},{-1,-1,-1}},
    {{-1, 1,-1},{-1, 1, 1},{ 1, 1, 1},{ 1, 1,-1}},
    {{-1,-1, 1},{-1,-1,-1},{ 1,-1,-1},{ 1,-1, 1}},
    {{-1,-1, 1},{ 1,-1, 1},{ 1, 1, 1},{-1, 1, 1}},
    {{ 1,-1,-1},{-1,-1,-1},{-1, 1,-1},{ 1, 1,-1}}
};
static const float face_shade[6] = {0.82f, 0.65f, 1.22f, 0.48f, 1.00f, 0.72f};

static void draw_box_local(const MATRIX *base, float root_x, float root_y, float root_z,
                           float root_yaw, float local_x, float local_y, float local_z,
                           float half_x, float half_y, float half_z, float local_rot_x,
                           Color color)
{
    MATRIX m = MatrixScale(half_x, half_y, half_z);
    int f, v;
    if (local_rot_x != 0.0f) m = MatrixMultiply(m, MatrixRotationX(local_rot_x));
    m = MatrixMultiply(m, MatrixTranslation(local_x, local_y, local_z));
    if (root_yaw != 0.0f) m = MatrixMultiply(m, MatrixRotationY(root_yaw));
    m = MatrixMultiply(m, MatrixTranslation(root_x, root_y, root_z));
    m = MatrixMultiply(m, *base);
    tiny3d_SetMatrixModelView(&m);
    tiny3d_SetPolygon(TINY3D_QUADS);
    for (f = 0; f < 6; f++) {
        Color fc = color_scale(color, face_shade[f]);
        for (v = 0; v < 4; v++) {
            vertex_color(cube_faces[f][v][0], cube_faces[f][v][1], cube_faces[f][v][2], fc);
        }
    }
    tiny3d_End();
}

static void draw_box(const MATRIX *base, float x, float y, float z,
                     float half_x, float half_y, float half_z,
                     float yaw, Color color)
{
    draw_box_local(base, x, y, z, yaw, 0.0f, 0.0f, 0.0f,
                   half_x, half_y, half_z, 0.0f, color);
}

static void draw_floor(const MATRIX *view)
{
    int x, z;
    tiny3d_SetMatrixModelView((MATRIX *)view);
    tiny3d_SetPolygon(TINY3D_QUADS);
    for (z = -20; z < 20; z += 2) {
        for (x = -20; x < 20; x += 2) {
            Color c = (((x + z) / 2) & 1) ? C_FLOOR_A : C_FLOOR_B;
            vertex_color((float)x,     0.0f, (float)z,     c);
            vertex_color((float)x+2.0f,0.0f, (float)z,     c);
            vertex_color((float)x+2.0f,0.0f, (float)z+2.0f,c);
            vertex_color((float)x,     0.0f, (float)z+2.0f,c);
        }
    }
    tiny3d_End();
}

static void draw_arena(const MATRIX *view)
{
    int i;
    draw_floor(view);
    /* Broken perimeter walls give the arena a contained, 3D silhouette. */
    draw_box(view, 0.0f, 1.25f, -19.5f, 19.5f, 1.25f, 0.45f, 0.0f, C_WALL);
    draw_box(view, 0.0f, 1.25f,  19.5f, 19.5f, 1.25f, 0.45f, 0.0f, C_WALL);
    draw_box(view,-19.5f, 1.25f, 0.0f, 0.45f, 1.25f, 19.5f, 0.0f, C_WALL);
    draw_box(view, 19.5f, 1.25f, 0.0f, 0.45f, 1.25f, 19.5f, 0.0f, C_WALL);

    for (i = 0; i < PROP_COUNT; i++) {
        const Prop *p = &props[i];
        draw_box(view, p->x, p->height * 0.5f, p->z,
                 p->half_x, p->height * 0.5f, p->half_z, 0.0f, p->color);
        /* Small colored bands break up the container silhouettes. */
        if (p->height > 1.4f) {
            Color stripe = color_scale(C_RUST, 0.85f);
            draw_box(view, p->x, p->height * 0.72f, p->z,
                     p->half_x * 1.015f, 0.055f, p->half_z * 1.015f, 0.0f, stripe);
        }
    }

    /* Chunky lamp posts and amber light blocks, all built from geometry. */
    draw_box(view, -15.5f, 2.5f, -15.5f, 0.12f, 2.5f, 0.12f, 0.0f, C_DARK);
    draw_box(view, -15.5f, 5.0f, -15.5f, 0.46f, 0.16f, 0.46f, 0.0f, C_YELLOW);
    draw_box(view,  15.5f, 2.5f,  15.5f, 0.12f, 2.5f, 0.12f, 0.0f, C_DARK);
    draw_box(view,  15.5f, 5.0f,  15.5f, 0.46f, 0.16f, 0.46f, 0.0f, C_YELLOW);
}

static void draw_zombie(const MATRIX *view, const Zombie *z)
{
    float swing, scale, torso_y;
    Color body, skin, pants;
    if (!z->alive) return;
    swing = sinf(z->walk_phase) * 0.32f;
    scale = z->runner ? 0.94f : 1.0f;
    torso_y = 0.91f * scale;
    body = z->hit_flash > 0.0f ? (Color){0.86f,0.24f,0.16f} : C_ZOMBIE;
    if (z->runner) body = z->hit_flash > 0.0f ? (Color){0.90f,0.25f,0.12f} : (Color){0.35f,0.39f,0.20f};
    skin = z->hit_flash > 0.0f ? (Color){0.90f,0.33f,0.24f} : C_SKIN;
    pants = z->runner ? (Color){0.18f,0.21f,0.18f} : (Color){0.16f,0.19f,0.17f};

    draw_box_local(view,z->x,0.0f,z->z,z->yaw,0.0f,torso_y,0.0f,0.36f*scale,0.48f*scale,0.27f*scale,0.0f,body);
    /* Blank, featureless cube head by design. */
    draw_box_local(view,z->x,0.0f,z->z,z->yaw,0.0f,1.63f*scale,0.0f,0.27f*scale,0.27f*scale,0.27f*scale,0.0f,skin);
    draw_box_local(view,z->x,0.0f,z->z,z->yaw,-0.52f*scale,1.03f*scale,0.0f,0.16f*scale,0.42f*scale,0.17f*scale,swing,body);
    draw_box_local(view,z->x,0.0f,z->z,z->yaw, 0.52f*scale,1.03f*scale,0.0f,0.16f*scale,0.42f*scale,0.17f*scale,-swing,body);
    draw_box_local(view,z->x,0.0f,z->z,z->yaw,-0.20f*scale,0.34f*scale,0.0f,0.17f*scale,0.35f*scale,0.18f*scale,-swing,pants);
    draw_box_local(view,z->x,0.0f,z->z,z->yaw, 0.20f*scale,0.34f*scale,0.0f,0.17f*scale,0.35f*scale,0.18f*scale,swing,pants);
}

static void draw_survivor(const MATRIX *view, const Player *p, int index)
{
    float swing;
    Color suit = index == 0 ? C_SURVIVOR_1 : C_SURVIVOR_2;
    Color trousers = index == 0 ? (Color){0.13f,0.22f,0.32f} : (Color){0.27f,0.20f,0.13f};
    if (!p->active || !p->alive) return;
    swing = sinf(game_time * 8.0f + (float)index) * 0.25f * p->move_amount;
    draw_box_local(view,p->x,p->feet_y,p->z,p->yaw,0.0f,0.95f,0.0f,0.34f,0.48f,0.26f,0.0f,suit);
    draw_box_local(view,p->x,p->feet_y,p->z,p->yaw,0.0f,1.64f,0.0f,0.25f,0.27f,0.25f,0.0f,(Color){0.55f,0.51f,0.40f});
    draw_box_local(view,p->x,p->feet_y,p->z,p->yaw,-0.48f,1.02f,0.0f,0.15f,0.40f,0.16f,swing,suit);
    draw_box_local(view,p->x,p->feet_y,p->z,p->yaw, 0.48f,1.02f,0.0f,0.15f,0.40f,0.16f,-swing,suit);
    draw_box_local(view,p->x,p->feet_y,p->z,p->yaw,-0.18f,0.34f,0.0f,0.16f,0.35f,0.18f,-swing,trousers);
    draw_box_local(view,p->x,p->feet_y,p->z,p->yaw, 0.18f,0.34f,0.0f,0.16f,0.35f,0.18f,swing,trousers);
}

static MATRIX camera_matrix(const Player *p)
{
    /* Tiny3D's perspective setup is left-handed (+Z is forward), so build
       the view basis explicitly rather than using a -Z-forward look-at. */
    float eye_x = p->x;
    float eye_y = p->feet_y + (p->alive ? (p->sliding ? 0.98f : 1.58f) : 0.42f) + p->camera_bob;
    float eye_z = p->z;
    float yaw = p->yaw;
    float pitch = p->pitch + p->recoil;
    float sy = sinf(yaw), cy = cosf(yaw);
    float sp = sinf(pitch), cp = cosf(pitch);
    float rx = cy, ry = 0.0f, rz = -sy;
    float ux = -sy * sp, uy = cp, uz = -cy * sp;
    float fx = sy * cp, fy = sp, fz = cy * cp;
    MATRIX m = MatrixIdentity();

    /* Row-vector transforms: each view axis is stored as a matrix column. */
    m.data[0][0] = rx; m.data[1][0] = ry; m.data[2][0] = rz;
    m.data[3][0] = -(rx * eye_x + ry * eye_y + rz * eye_z);
    m.data[0][1] = ux; m.data[1][1] = uy; m.data[2][1] = uz;
    m.data[3][1] = -(ux * eye_x + uy * eye_y + uz * eye_z);
    m.data[0][2] = fx; m.data[1][2] = fy; m.data[2][2] = fz;
    m.data[3][2] = -(fx * eye_x + fy * eye_y + fz * eye_z);
    return m;
}

static void draw_weapon(const Player *p)
{
    MATRIX identity = MatrixIdentity();
    float sway = p->camera_bob * 1.5f;
    float gun_x = p->aiming ? 0.06f : 0.34f;
    float gun_y = p->aiming ? -0.24f : -0.34f;
    float recoil = p->flash_timer > 0.0f ? -0.10f : 0.0f;
    float reload_tilt = p->reloading ? sinf((1.0f - p->reload_timer / 1.35f) * PI_F) * 0.12f : 0.0f;
    Color receiver = C_METAL;
    if (!p->alive) return;
    draw_box(&identity, gun_x + sway, gun_y + reload_tilt, 1.30f + recoil,
             0.15f, 0.11f, 0.36f, 0.0f, receiver);
    draw_box(&identity, gun_x + sway, gun_y + 0.015f, 1.72f + recoil,
             0.055f, 0.055f, 0.31f, 0.0f, (Color){0.16f,0.19f,0.20f});
    draw_box(&identity, gun_x + sway, gun_y - 0.18f, 1.27f,
             0.085f, 0.16f, 0.13f, 0.0f, (Color){0.12f,0.14f,0.15f});
    draw_box(&identity, gun_x - 0.02f + sway, gun_y - 0.01f, 0.98f,
             0.10f, 0.09f, 0.22f, 0.0f, (Color){0.34f,0.25f,0.16f});
    draw_box(&identity, gun_x + sway, gun_y + 0.14f, 1.30f,
             0.07f, 0.06f, 0.10f, 0.0f, C_DARK);
    if (p->flash_timer > 0.0f) {
        draw_box(&identity, gun_x + sway, gun_y + 0.015f, 2.05f,
                 0.09f, 0.08f, 0.12f, 0.0f, C_YELLOW);
    }
}

static void render_player_view(int screen_index, const Player *camera_player)
{
    int sw = (int)Video_Resolution.width;
    int sh = (int)Video_Resolution.height;
    int half = sw / 2;
    int vx = screen_index == 0 ? 0 : half;
    int vw = screen_index == 0 ? half : sw - half;
    float correction = screen_index == 0 ? -(float)vw * 0.5f : (float)vw * 0.5f;
    float fov = camera_player->aiming ? 58.0f : 82.0f;
    MATRIX view, projection;
    int i;

    tiny3d_UserViewport2(1, 0.0f, 0.0f, 1.0f, 1.0f,
                         correction, 0.0f,
                         (float)vw / 1920.0f, (float)sh / 1080.0f);
    rsxSetScissor((gcmContextData *)tiny3d_Get_GCM_Context(), (u16)vx, 0, (u16)vw, (u16)sh);
    tiny3d_Project3D();
    projection = MatrixProjPerspective(fov, (float)vw / (float)sh, 0.10f, 80.0f);
    tiny3d_SetProjectionMatrix(&projection);
    view = camera_matrix(camera_player);

    draw_arena(&view);
    for (i = 0; i < MAX_ZOMBIES; i++) draw_zombie(&view, &zombies[i]);
    for (i = 0; i < 2; i++) {
        if (camera_player != &players[i]) draw_survivor(&view, &players[i], i);
    }
    draw_weapon(camera_player);
}

static void draw_crosshair(float cx, float cy, int aiming, int moving)
{
    float gap = aiming ? 2.0f : (moving ? 6.0f : 4.0f);
    Color col = C_WHITE;
    draw_ui_rect(cx - 1.0f, cy - gap - 5.0f, 2.0f, 4.0f, col, 1.0f);
    draw_ui_rect(cx - 1.0f, cy + gap + 1.0f, 2.0f, 4.0f, col, 1.0f);
    draw_ui_rect(cx - gap - 5.0f, cy - 1.0f, 4.0f, 2.0f, col, 1.0f);
    draw_ui_rect(cx + gap + 1.0f, cy - 1.0f, 4.0f, 2.0f, col, 1.0f);
    draw_ui_rect(cx - 1.0f, cy - 1.0f, 2.0f, 2.0f, C_YELLOW, 1.0f);
}

static void draw_hud_player(int index, const Player *p, int connected)
{
    float x = index == 0 ? 10.0f : 434.0f;
    float center = index == 0 ? 212.0f : 636.0f;
    char line[MAX_TEXT];
    Color text = C_WHITE;
    Color panel = {0.025f,0.035f,0.040f};

    draw_ui_rect(x, 9.0f, 404.0f, 39.0f, panel, 0.86f);
    if (!connected) {
        draw_text(x + 9.0f, 19.0f, 3.0f, "CONNECT PAD 2", C_YELLOW);
        draw_crosshair(center, 256.0f, 0, 0);
        return;
    }

    sprintf(line, "WAVE %d  KILLS %d", game.wave, game.kills);
    draw_text(x + 9.0f, 18.0f, 3.0f, line, C_GREEN);
    draw_crosshair(center, 256.0f, p->aiming, p->move_amount > 0.1f);
    if (p->damage_flash > 0.0f) {
        float a = clampf(p->damage_flash * 2.2f, 0.0f, 0.7f);
        draw_ui_rect(x + 2.0f, 54.0f, 400.0f, 3.0f, C_RED, a);
        draw_ui_rect(x + 2.0f, 449.0f, 400.0f, 3.0f, C_RED, a);
        draw_ui_rect(x + 2.0f, 57.0f, 3.0f, 392.0f, C_RED, a);
        draw_ui_rect(x + 399.0f, 57.0f, 3.0f, 392.0f, C_RED, a);
    }

    draw_ui_rect(x, 468.0f, 404.0f, 35.0f, panel, 0.88f);
    if (p->alive) {
        sprintf(line, "P%d HP %d  RIFLE %d/%d", index + 1, p->health, p->ammo, p->reserve);
        text = p->health <= 30 ? C_RED : C_WHITE;
        draw_text(x + 8.0f, 474.0f, 2.4f, line, text);
        if (p->reloading) draw_text(x + 8.0f, 489.0f, 1.7f, "RELOADING", C_YELLOW);
        else if (p->sliding) draw_text(x + 8.0f, 489.0f, 1.7f, "SLIDING", C_GREEN);
    } else {
        draw_text(x + 8.0f, 474.0f, 2.4f, "DOWN HOLD TRIANGLE NEAR BRO", C_RED);
        if (p->revive_progress > 0.0f) {
            int bars = (int)(p->revive_progress * 8.0f / 2.6f);
            int b;
            for (b = 0; b < 8; b++) draw_ui_rect(x + 8.0f + b * 15.0f, 491.0f, 11.0f, 4.0f,
                b < bars ? C_GREEN : C_DARK, 1.0f);
        }
    }
}

static void draw_title_or_end_overlay(void)
{
    draw_ui_rect(95.0f, 102.0f, 658.0f, 300.0f, (Color){0.018f,0.028f,0.035f}, 0.92f);
    if (!game.started) {
        draw_text(238.0f, 142.0f, 6.0f, "DEADBLOCK COOP", C_GREEN);
        draw_text(214.0f, 196.0f, 3.0f, "FACELESS ZOMBIE SURVIVAL", C_WHITE);
        draw_text(272.0f, 250.0f, 3.0f, "PRESS START TO BEGIN", C_YELLOW);
        draw_text(268.0f, 300.0f, 2.0f, "LEFT STICK MOVE L3 RUN RIGHT STICK LOOK", C_WHITE);
        draw_text(260.0f, 324.0f, 2.0f, "R2 FIRE L2 AIM CIRCLE SLIDE SQUARE RELOAD", C_WHITE);
        draw_text(336.0f, 348.0f, 2.0f, "X JUMP TRIANGLE REVIVE", C_WHITE);
        draw_text(298.0f, 358.0f, 2.0f, "WAVES GET HARDER", C_GREEN);
    } else {
        draw_text(290.0f, 154.0f, 6.0f, "SQUAD DOWN", C_RED);
        {
            char summary[MAX_TEXT];
            sprintf(summary, "REACHED WAVE %d", game.wave);
            draw_text(314.0f, 235.0f, 3.0f, summary, C_WHITE);
            sprintf(summary, "TOTAL KILLS %d", game.kills);
            draw_text(320.0f, 270.0f, 3.0f, summary, C_YELLOW);
        }
        draw_text(272.0f, 332.0f, 3.0f, "PRESS START TO RETRY", C_GREEN);
    }
}

static void render_frame(const int connected[2])
{
    int view_player_0 = players[0].active ? 0 : (players[1].active ? 1 : 0);
    int view_player_1 = players[1].active ? 1 : (players[0].active ? 0 : 1);
    gcmContextData *ctx = (gcmContextData *)tiny3d_Get_GCM_Context();
    int sw = (int)Video_Resolution.width;
    int sh = (int)Video_Resolution.height;

    tiny3d_UserViewport(0, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    tiny3d_Clear(0xff101820, TINY3D_CLEAR_ALL);
    tiny3d_AlphaTest(0, 0x00, TINY3D_ALPHA_FUNC_ALWAYS);
    tiny3d_BlendFunc(1,
        TINY3D_BLEND_FUNC_SRC_RGB_SRC_ALPHA | TINY3D_BLEND_FUNC_SRC_ALPHA_SRC_ALPHA,
        TINY3D_BLEND_FUNC_DST_RGB_ONE_MINUS_SRC_ALPHA | TINY3D_BLEND_FUNC_DST_ALPHA_ZERO,
        TINY3D_BLEND_RGB_FUNC_ADD | TINY3D_BLEND_ALPHA_FUNC_ADD);
    tiny3d_SetLightsOff();

    render_player_view(0, &players[view_player_0]);

    /* Each split-screen camera gets a fresh depth buffer, but keeps the color. */
    rsxSetScissor(ctx, 0, 0, (u16)sw, (u16)sh);
    tiny3d_Clear(0x00000000, TINY3D_CLEAR_ZBUFFER);
    render_player_view(1, &players[view_player_1]);

    rsxSetScissor(ctx, 0, 0, (u16)sw, (u16)sh);
    tiny3d_Clear(0x00000000, TINY3D_CLEAR_ZBUFFER);
    tiny3d_UserViewport(0, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    tiny3d_Project2D();
    tiny3d_SetMatrixModelView(NULL);

    /* Split divider and per-player HUD are real 2D UI over the 3D views. */
    draw_ui_rect(423.0f, 0.0f, 2.0f, UI_H, (Color){0.13f,0.17f,0.18f}, 1.0f);
    draw_hud_player(0, &players[0], connected[0]);
    draw_hud_player(1, &players[1], connected[1]);

    if (game.intermission > 0.0f && game.started && !game.game_over) {
        char wave_text[MAX_TEXT];
        sprintf(wave_text, "WAVE %d", game.wave + 1);
        draw_ui_rect(342.0f, 218.0f, 164.0f, 54.0f, (Color){0.02f,0.03f,0.04f}, 0.9f);
        draw_text(365.0f, 237.0f, 4.0f, wave_text, C_YELLOW);
    }

    if (!game.started || game.game_over) draw_title_or_end_overlay();
    else if (active_player_count() == 1 && game.wave == 1 && game.elapsed < 8.0f) {
        draw_text(284.0f, 72.0f, 2.0f, "CONNECT PAD 2 FOR COOP", C_YELLOW);
    }

    tiny3d_Flip();
}

static void update_connections(const int connected[2])
{
    int i;
    for (i = 0; i < 2; i++) {
        if (connected[i] && !players[i].active) init_player(&players[i], i);
        else if (!connected[i] && players[i].active) {
            players[i].active = 0;
            players[i].alive = 0;
        }
    }
}

int main(void)
{
    padInfo pad_info;
    padData pads[2];
    int connected[2] = {0, 0};
    u64 previous_us;
    int i;

    srand((unsigned int)time(NULL));
    neutral_pad(&pads[0]);
    neutral_pad(&pads[1]);
    init_player(&players[0], 0);
    init_player(&players[1], 1);
    players[1].active = 0;
    players[1].alive = 0;

    if (tiny3d_Init(16 * 1024 * 1024) != TINY3D_OK) return 1;
    ioPadInit(7);
    sysUtilRegisterCallback(0, sys_callback, NULL);

    previous_us = clock_us();
    while (running) {
        u64 now_us;
        float dt;
        sysUtilCheckCallback();
        memset(&pad_info, 0, sizeof(pad_info));
        ioPadGetInfo(&pad_info);
        for (i = 0; i < 2; i++) {
            neutral_pad(&pads[i]);
            connected[i] = pad_info.status[i] ? 1 : 0;
            if (connected[i]) ioPadGetData(i, &pads[i]);
        }

        now_us = clock_us();
        dt = (float)(now_us - previous_us) / 1000000.0f;
        previous_us = now_us;
        if (dt < 0.001f || dt > 0.05f) dt = 1.0f / 60.0f;
        game_time += dt;

        update_connections(connected);
        update_game(pads, connected, dt);
        render_frame(connected);
    }

    ioPadEnd();
    tiny3d_Exit();
    return 0;
}
