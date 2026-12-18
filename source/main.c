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

/* ===================== CONFIG ===================== */
#define CB_SIZE   (0x100000)
#define HOST_SIZE (32 * 1024 * 1024)

#define VW 640
#define VH 360
#define VHW 320          /* half width = one viewport */

#define TRACK_MAX    32
#define TRACK_HALF_W 6.0f
#define TRACK_EDGE_W 0.8f

/* ===================== GLOBALS ===================== */
static gcmContextData *context = NULL;
static u32 *buffers[2];
static u32 buffer_offset[2];
static videoResolution res;
static int  curr_fb = 0;
static volatile int running = 1;

static u32   backbuf[VW * VH];
static float zbuf[VW * VH];

static void sys_callback(u64 status, u64 param, void *userdata) {
    if (status == SYSUTIL_EXIT_GAME) running = 0;
}

/* ===================== MATH ===================== */
typedef struct { float x, y, z; } Vec3;

static inline Vec3 V3(float x, float y, float z) { Vec3 r = {x,y,z}; return r; }
static inline Vec3 vadd(Vec3 a, Vec3 b) { return V3(a.x+b.x, a.y+b.y, a.z+b.z); }
static inline Vec3 vsub(Vec3 a, Vec3 b) { return V3(a.x-b.x, a.y-b.y, a.z-b.z); }
static inline Vec3 vmul(Vec3 a, float s) { return V3(a.x*s, a.y*s, a.z*s); }
static inline float vdot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
static inline Vec3 vcross(Vec3 a, Vec3 b) {
    return V3(a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x);
}
static inline float vlen(Vec3 a) { return sqrtf(vdot(a,a)); }
static inline Vec3 vnorm(Vec3 a) {
    float l = vlen(a);
    return l > 1e-6f ? vmul(a, 1.0f/l) : V3(0,0,0);
}

static inline u32 rgb(int r, int g, int b) {
    return 0xFF000000u | ((u32)r << 16) | ((u32)g << 8) | (u32)b;
}
static inline u32 scale_color(u32 c, float f) {
    int r = (int)((c >> 16) & 0xFF) * f;
    int g = (int)((c >>  8) & 0xFF) * f;
    int b = (int)( c        & 0xFF) * f;
    if (r > 255) r = 255; if (r < 0) r = 0;
    if (g > 255) g = 255; if (g < 0) g = 0;
    if (b > 255) b = 255; if (b < 0) b = 0;
    return 0xFF000000u | ((u32)r << 16) | ((u32)g << 8) | (u32)b;
}

/* ===================== CAMERA ===================== */
typedef struct {
    Vec3 pos, right, up, dir;
    float fov;
    float cx, cy;
    int vpx, vpy, vpw, vph;
} Camera;

static void camera_build(Camera *cam, Vec3 pos, Vec3 target,
                         int vpx, int vpy, int vpw, int vph) {
    cam->pos = pos;
    cam->dir = vnorm(vsub(target, pos));
    Vec3 up_world = V3(0, 1, 0);
    /* right = up x dir (fixes mirroring bug present in original chase cam) */
    cam->right = vnorm(vcross(up_world, cam->dir));
    cam->up    = vcross(cam->dir, cam->right);
    cam->vpx = vpx; cam->vpy = vpy; cam->vpw = vpw; cam->vph = vph;
    cam->cx = vpw * 0.5f;
    cam->cy = vph * 0.5f;
    cam->fov = (vpw * 0.5f) / tanf(60.0f * 0.5f * 3.14159265f / 180.0f);
}

static Vec3 world_to_cam(Camera *cam, Vec3 w) {
    Vec3 d = vsub(w, cam->pos);
    return V3(vdot(d, cam->right), vdot(d, cam->up), vdot(d, cam->dir));
}

/* ===================== RASTERIZER ===================== */
static void raster_cam_tri(Camera *cam, Vec3 c0, Vec3 c1, Vec3 c2, u32 color) {
    float iz0 = 1.0f / c0.z;
    float iz1 = 1.0f / c1.z;
    float iz2 = 1.0f / c2.z;

    int x0 = (int)(cam->cx + c0.x * cam->fov * iz0) + cam->vpx;
    int y0 = (int)(cam->cy - c0.y * cam->fov * iz0) + cam->vpy;
    int x1 = (int)(cam->cx + c1.x * cam->fov * iz1) + cam->vpx;
    int y1 = (int)(cam->cy - c1.y * cam->fov * iz1) + cam->vpy;
    int x2 = (int)(cam->cx + c2.x * cam->fov * iz2) + cam->vpx;
    int y2 = (int)(cam->cy - c2.y * cam->fov * iz2) + cam->vpy;

    int minx = x0; if (x1 < minx) minx = x1; if (x2 < minx) minx = x2;
    int maxx = x0; if (x1 > maxx) maxx = x1; if (x2 > maxx) maxx = x2;
    int miny = y0; if (y1 < miny) miny = y1; if (y2 < miny) miny = y2;
    int maxy = y0; if (y1 > maxy) maxy = y1; if (y2 > maxy) maxy = y2;

    if (minx < cam->vpx)                minx = cam->vpx;
    if (maxx >= cam->vpx + cam->vpw)    maxx = cam->vpx + cam->vpw - 1;
    if (miny < cam->vpy)                miny = cam->vpy;
    if (maxy >= cam->vpy + cam->vph)    maxy = cam->vpy + cam->vph - 1;
    if (minx > maxx || miny > maxy) return;

    int area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (area == 0) return;
    float inv_area = 1.0f / (float)area;

    for (int y = miny; y <= maxy; y++) {
        u32   *brow = &backbuf[y * VW];
        float *zrow = &zbuf[y * VW];
        for (int x = minx; x <= maxx; x++) {
            int w0 = (x1 - x) * (y2 - y) - (x2 - x) * (y1 - y);
            int w1 = (x2 - x) * (y0 - y) - (x0 - x) * (y2 - y);
            int w2 = (x0 - x) * (y1 - y) - (x1 - x) * (y0 - y);

            int inside = ((w0 >= 0 && w1 >= 0 && w2 >= 0) ||
                          (w0 <= 0 && w1 <= 0 && w2 <= 0));
            if (!inside) continue;

            float invz = (w0 * iz0 + w1 * iz1 + w2 * iz2) * inv_area;
            if (invz > zrow[x]) {
                zrow[x] = invz;
                brow[x] = color;
            }
        }
    }
}

static void draw_tri(Camera *cam, Vec3 a, Vec3 b, Vec3 c, u32 color) {
    Vec3 ca = world_to_cam(cam, a);
    Vec3 cb = world_to_cam(cam, b);
    Vec3 cc = world_to_cam(cam, c);
    const float NEAR = 0.5f;

    if (ca.z < NEAR && cb.z < NEAR && cc.z < NEAR) return;
    if (ca.z >= NEAR && cb.z >= NEAR && cc.z >= NEAR) {
        raster_cam_tri(cam, ca, cb, cc, color);
        return;
    }

    /* clip polygon against z = NEAR */
    Vec3 poly[4];
    int  np = 0;
    Vec3 vs[3] = { ca, cb, cc };
    for (int i = 0; i < 3; i++) {
        Vec3 v0 = vs[i], v1 = vs[(i+1)%3];
        int in0 = v0.z >= NEAR;
        int in1 = v1.z >= NEAR;
        if (in0) poly[np++] = v0;
        if (in0 != in1) {
            float t = (NEAR - v0.z) / (v1.z - v0.z);
            poly[np++] = vadd(v0, vmul(vsub(v1, v0), t));
        }
    }
    for (int i = 1; i < np - 1; i++)
        raster_cam_tri(cam, poly[0], poly[i], poly[i+1], color);
}

/* ===================== 2D HELPERS (HUD) ===================== */
static void fill_rect(int x, int y, int w, int h, u32 col) {
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > VW ? VW : x + w;
    int y1 = y + h > VH ? VH : y + h;
    for (int py = y0; py < y1; py++) {
        u32 *row = &backbuf[py * VW];
        for (int px = x0; px < x1; px++) row[px] = col;
    }
}

static const u16 font3x5[42] = {
    0x7B6F,0x2497,0x73E7,0x73CF,0x5BC9,0x79CF,0x79EF,0x7249,0x7BEF,0x7BCF,
    0x2BED,0x7AEF,0x7927,0x6B6E,0x79E7,0x79E4,0x79AF,0x5BED,0x7497,0x249E,
    0x5AED,0x4927,0x5FED,0x5FFD,0x7B6F,0x7BE4,0x7B7B,0x7BED,0x79CF,0x7492,
    0x5B6F,0x5B6A,0x5BFF,0x5AAD,0x5AEA,0x72A7,0x0000,0x0402,
    0x01C0,0x2482,0x12A4,0x05D0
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

static void draw_text(int vx, int vy, int scale, const char *txt, u32 col) {
    while (*txt) {
        u16 g = font3x5[char_idx(*txt)];
        for (int r = 0; r < 5; r++)
            for (int c = 0; c < 3; c++)
                if ((g >> (14 - (r * 3 + c))) & 1)
                    fill_rect(vx + c*scale, vy + r*scale, scale, scale, col);
        vx += 4 * scale;
        txt++;
    }
}

/* ===================== TRACK ===================== */
typedef struct {
    int   n;
    Vec3  pts[TRACK_MAX];
    Vec3  left_out[TRACK_MAX];
    Vec3  left_in[TRACK_MAX];
    Vec3  right_in[TRACK_MAX];
    Vec3  right_out[TRACK_MAX];
} Track;

static Track tracks[3];
static int   current_track = 0;
static Track *T = NULL;

static void build_track_edges(Track *t) {
    for (int i = 0; i < t->n; i++) {
        int prev = (i - 1 + t->n) % t->n;
        int next = (i + 1) % t->n;
        Vec3 tangent = vnorm(vsub(t->pts[next], t->pts[prev]));
        Vec3 side    = vnorm(vcross(tangent, V3(0,1,0)));
        t->left_out[i]  = vadd(t->pts[i], vmul(side, -TRACK_HALF_W));
        t->left_in[i]   = vadd(t->pts[i], vmul(side, -(TRACK_HALF_W - TRACK_EDGE_W)));
        t->right_in[i]  = vadd(t->pts[i], vmul(side,  (TRACK_HALF_W - TRACK_EDGE_W)));
        t->right_out[i] = vadd(t->pts[i], vmul(side,  TRACK_HALF_W));
    }
}

static void init_tracks(void) {
    /* Track 0: Oval - easy */
    {
        Track *t = &tracks[0];
        t->n = 12;
        t->pts[0]  = V3(-50, 0,   0);  t->pts[1]  = V3(-40, 0, -30);
        t->pts[2]  = V3(-20, 0, -45);  t->pts[3]  = V3(  0, 0, -50);
        t->pts[4]  = V3( 20, 0, -45);  t->pts[5]  = V3( 40, 0, -30);
        t->pts[6]  = V3( 50, 0,   0);  t->pts[7]  = V3( 40, 0,  30);
        t->pts[8]  = V3( 20, 0,  45);  t->pts[9]  = V3(  0, 0,  50);
        t->pts[10] = V3(-20, 0,  45);  t->pts[11] = V3(-40, 0,  30);
    }
    /* Track 1: Winding S - medium */
    {
        Track *t = &tracks[1];
        t->n = 12;
        t->pts[0]  = V3(-60, 0,   0);  t->pts[1]  = V3(-50, 0, -30);
        t->pts[2]  = V3(-25, 0, -40);  t->pts[3]  = V3(  0, 0, -30);
        t->pts[4]  = V3( 15, 0, -10);  t->pts[5]  = V3( 10, 0,  15);
        t->pts[6]  = V3( -5, 0,  30);  t->pts[7]  = V3(-25, 0,  35);
        t->pts[8]  = V3(-45, 0,  25);  t->pts[9]  = V3(-55, 0,   5);
        t->pts[10] = V3(-45, 0, -15);  t->pts[11] = V3(-30, 0, -20);
    }
    /* Track 2: Big loop - hard */
    {
        Track *t = &tracks[2];
        t->n = 12;
        t->pts[0]  = V3(-70, 0,   0);  t->pts[1]  = V3(-60, 0, -35);
        t->pts[2]  = V3(-30, 0, -55);  t->pts[3]  = V3(  0, 0, -60);
        t->pts[4]  = V3( 30, 0, -55);  t->pts[5]  = V3( 60, 0, -35);
        t->pts[6]  = V3( 70, 0,   0);  t->pts[7]  = V3( 60, 0,  35);
        t->pts[8]  = V3( 30, 0,  55);  t->pts[9]  = V3(  0, 0,  60);
        t->pts[10] = V3(-30, 0,  55);  t->pts[11] = V3(-60, 0,  35);
    }
    for (int i = 0; i < 3; i++) build_track_edges(&tracks[i]);
}

/* ===================== CAR ===================== */
typedef struct {
    Vec3  pos;
    float yaw;
    float speed;
    int   color;
    int   lap;
    int   last_nearest;
} Car;

static Car cars[2];

static int nearest_track_point(Vec3 pos, Track *t) {
    int best = 0;
    float best_d = 1e9f;
    for (int i = 0; i < t->n; i++) {
        float dx = pos.x - t->pts[i].x;
        float dz = pos.z - t->pts[i].z;
        float dd = dx*dx + dz*dz;
        if (dd < best_d) { best_d = dd; best = i; }
    }
    return best;
}

static void car_reset(Car *c, Vec3 pos, float yaw, int color) {
    c->pos = pos; c->yaw = yaw; c->speed = 0;
    c->color = color; c->lap = 0; c->last_nearest = 0;
}

static void reset_cars(void) {
    Vec3 dir  = vnorm(vsub(T->pts[1], T->pts[0]));
    Vec3 side = vnorm(vcross(dir, V3(0,1,0)));
    float yaw = atan2f(dir.x, dir.z);

    Vec3 p0 = vadd(T->pts[0], vmul(side, -3.0f));
    Vec3 p1 = vadd(T->pts[0], vmul(side,  3.0f));

    car_reset(&cars[0], p0, yaw, rgb(255, 200, 50));  /* P1 yellow */
    car_reset(&cars[1], p1, yaw, rgb( 50, 200, 255)); /* P2 cyan   */
}

static void car_update(Car *c, const padData *pad, float dt) {
    float throttle = 0, brake = 0, steer = 0;
    if (pad->BTN_CROSS  || pad->BTN_R2) throttle = 1;
    if (pad->BTN_CIRCLE || pad->BTN_L2) brake    = 1;
    if (pad->BTN_LEFT   || pad->ANA_L_H < 90)  steer = -1;
    if (pad->BTN_RIGHT  || pad->ANA_L_H > 165) steer =  1;

    /* off-track drag */
    int np = nearest_track_point(c->pos, T);
    float dx = c->pos.x - T->pts[np].x;
    float dz = c->pos.z - T->pts[np].z;
    int on_track = (dx*dx + dz*dz) < (TRACK_HALF_W + 2.0f) * (TRACK_HALF_W + 2.0f);

    c->speed += throttle * (on_track ? 22.0f : 10.0f) * dt;
    c->speed -= brake * 35.0f * dt;
    c->speed *= (1.0f - 0.5f * dt);
    if (!on_track) c->speed *= (1.0f - 1.5f * dt);

    if (c->speed >  40.0f) c->speed =  40.0f;
    if (c->speed < -10.0f) c->speed = -10.0f;

    if (fabsf(c->speed) > 1.0f) {
        float sf = fabsf(c->speed) / 15.0f;
        if (sf > 1.0f) sf = 1.0f;
        float turn = steer * 2.2f * sf * dt;
        if (c->speed < 0) turn = -turn;
        c->yaw += turn;
    }

    Vec3 fwd = V3(sinf(c->yaw), 0, cosf(c->yaw));
    c->pos = vadd(c->pos, vmul(fwd, c->speed * dt));
    c->pos.y = 0;

    /* lap counting */
    if (c->speed > 0 && np == 0 && c->last_nearest == T->n - 1)
        c->lap++;
    c->last_nearest = np;
}

/* ===================== RENDER: SKY / GROUND / TRACK / CAR ===================== */
static void render_viewport_bg(Camera *cam) {
    for (int y = 0; y < cam->vph; y++) {
        u32 col;
        if (y < cam->vph / 2) {
            float t = (float)y / (cam->vph / 2);
            int r = (int)( 20 + 120 * t);
            int g = (int)( 40 + 130 * t);
            int b = (int)( 80 + 120 * t);
            col = rgb(r, g, b);
        } else {
            col = rgb(140, 170, 200);
        }
        u32   *brow = &backbuf[(cam->vpy + y) * VW];
        float *zrow = &zbuf[(cam->vpy + y) * VW];
        for (int x = 0; x < cam->vpw; x++) {
            brow[cam->vpx + x] = col;
            zrow[cam->vpx + x] = 0.0f;
        }
    }
}

static void render_ground(Camera *cam) {
    u32 c = rgb(38, 62, 38);
    draw_tri(cam, V3(-1000, 0, -1000), V3( 1000, 0, -1000), V3( 1000, 0,  1000), c);
    draw_tri(cam, V3(-1000, 0, -1000), V3( 1000, 0,  1000), V3(-1000, 0,  1000), c);
}

static void render_track(Camera *cam) {
    u32 road_col = rgb( 70,  70,  80);
    u32 edge_col = rgb(220, 220, 220);
    u32 start_col = rgb(255, 220,  0);

    for (int i = 0; i < T->n; i++) {
        int j = (i + 1) % T->n;
        u32 road = (i == 0) ? start_col : road_col;

        draw_tri(cam, T->left_in[i],  T->right_in[i],  T->right_in[j],  road);
        draw_tri(cam, T->left_in[i],  T->right_in[j],  T->left_in[j],   road);

        draw_tri(cam, T->left_out[i], T->left_in[i],   T->left_in[j],   edge_col);
        draw_tri(cam, T->left_out[i], T->left_in[j],   T->left_out[j],  edge_col);

        draw_tri(cam, T->right_in[i], T->right_out[i], T->right_out[j], edge_col);
        draw_tri(cam, T->right_in[i], T->right_out[j], T->right_in[j],  edge_col);
    }
}

static void render_box(Camera *cam, Vec3 corners[8], u32 base_color) {
    static const int faces[6][4] = {
        {0,1,2,3}, {7,6,5,4}, {0,4,5,1}, {3,2,6,7}, {0,3,7,4}, {1,5,6,2}
    };
    static const float shade[6] = { 0.70f, 1.00f, 0.50f, 1.15f, 0.65f, 0.85f };
    for (int f = 0; f < 6; f++) {
        Vec3 a = corners[faces[f][0]];
        Vec3 b = corners[faces[f][1]];
        Vec3 c = corners[faces[f][2]];
        Vec3 d = corners[faces[f][3]];
        u32 col = scale_color(base_color, shade[f]);
        draw_tri(cam, a, b, c, col);
        draw_tri(cam, a, c, d, col);
    }
}

static Vec3 car_local_to_world(Vec3 local, float yaw) {
    float c = cosf(yaw), s = sinf(yaw);
    return V3(local.x * c + local.z * s, local.y, -local.x * s + local.z * c);
}

static void render_car(Camera *cam, Car *car) {
    /* body: 1.6 wide (X), 0.7 high (Y), 3.6 long (Z) */
    Vec3 body_l[8] = {
        V3(-0.8f, 0.0f, -1.8f), V3( 0.8f, 0.0f, -1.8f),
        V3( 0.8f, 0.7f, -1.8f), V3(-0.8f, 0.7f, -1.8f),
        V3(-0.8f, 0.0f,  1.8f), V3( 0.8f, 0.0f,  1.8f),
        V3( 0.8f, 0.7f,  1.8f), V3(-0.8f, 0.7f,  1.8f),
    };
    /* cabin: 1.2 wide, 0.6 high, 1.8 long */
    Vec3 cabin_l[8] = {
        V3(-0.6f, 0.7f, -0.9f), V3( 0.6f, 0.7f, -0.9f),
        V3( 0.6f, 1.3f, -0.9f), V3(-0.6f, 1.3f, -0.9f),
        V3(-0.6f, 0.7f,  0.9f), V3( 0.6f, 0.7f,  0.9f),
        V3( 0.6f, 1.3f,  0.9f), V3(-0.6f, 1.3f,  0.9f),
    };

    Vec3 body_w[8], cabin_w[8];
    for (int i = 0; i < 8; i++) {
        body_w[i]  = vadd(car->pos, car_local_to_world(body_l[i],  car->yaw));
        cabin_w[i] = vadd(car->pos, car_local_to_world(cabin_l[i], car->yaw));
    }
    render_box(cam, body_w,  car->color);
    render_box(cam, cabin_w, scale_color(car->color, 0.7f));
}

/* ===================== VIEWPORT CAMERA + RENDER ===================== */
static void camera_for_car(Camera *cam, Car *car,
                           int vpx, int vpy, int vpw, int vph) {
    float c = cosf(car->yaw), s = sinf(car->yaw);
    Vec3 fwd = V3(s, 0, c);
    Vec3 cam_pos    = vadd(vadd(car->pos, vmul(fwd, -10.0f)), V3(0, 6.0f, 0));
    Vec3 cam_target = vadd(vadd(car->pos, vmul(fwd,   5.0f)), V3(0, 1.5f, 0));
    camera_build(cam, cam_pos, cam_target, vpx, vpy, vpw, vph);
}

static void render_view(Camera *cam, Car *camera_car) {
    render_viewport_bg(cam);
    render_ground(cam);
    render_track(cam);
    render_car(cam, &cars[0]);
    render_car(cam, &cars[1]);
    (void)camera_car;
}

static void render_hud(void) {
    char buf[64];

    for (int i = 0; i < 2; i++) {
        int x0 = (i == 0 ? 8 : VW/2 + 8);
        int y0 = 8;
        sprintf(buf, "P%d LAP %d", i + 1, cars[i].lap + 1);
        draw_text(x0, y0, 2, buf, cars[i].color);
        sprintf(buf, "SPD %d", (int)fabsf(cars[i].speed * 2.0f));
        draw_text(x0, y0 + 16, 2, buf, 0xFFFFFFFF);
    }

    const char *names[3] = { "OVAL", "WINDING", "BIG LOOP" };
    draw_text(8, VH - 16, 2, names[current_track], rgb(255, 220, 50));
    draw_text(VW - 110, VH - 16, 2, "SELECT:NEXT TRACK", rgb(180, 180, 180));
}

static void render_game(u32 *fb) {
    Camera cam0, cam1;
    camera_for_car(&cam0, &cars[0], 0,      0, VHW, VH);
    camera_for_car(&cam1, &cars[1], VHW,    0, VHW, VH);

    render_view(&cam0, &cars[0]);
    render_view(&cam1, &cars[1]);
    render_hud();

    /* upscale backbuf → real framebuffer */
    int w = (int)res.width, h = (int)res.height;
    for (int y = 0; y < h; y++) {
        const u32 *src = &backbuf[((y * VH) / h) * VW];
        u32 *dst = fb + y * w;
        for (int x = 0; x < w; x++) dst[x] = src[(x * VW) / w];
    }
}

/* ===================== GAME UPDATE ===================== */
static void update_game(const padData *p0, const padData *p1,
                        int p2_connected, float dt) {
    static int prev_sel = 0;

    if (p0->BTN_SELECT && !prev_sel) {
        current_track = (current_track + 1) % 3;
        T = &tracks[current_track];
        reset_cars();
    }
    prev_sel = p0->BTN_SELECT;

    if (p0->BTN_START) {
        reset_cars();
    }

    car_update(&cars[0], p0, dt);
    if (p2_connected) {
        car_update(&cars[1], p1, dt);
    }
}

/* ===================== MAIN ===================== */
int main(void) {
    void *host_addr = memalign(1024 * 1024, HOST_SIZE);
    rsxInit(&context, CB_SIZE, HOST_SIZE, host_addr);

    videoState state;
    videoGetState(0, 0, &state);
    u32 targetResId = state.displayMode.resolution;
    if (videoGetResolutionAvailability(VIDEO_PRIMARY, VIDEO_RESOLUTION_720,
                                       VIDEO_BUFFER_FORMAT_XRGB, 0)) {
        targetResId = VIDEO_RESOLUTION_720;
    }
    videoGetResolution(targetResId, &res);

    videoConfiguration vconfig;
    memset(&vconfig, 0, sizeof(vconfig));
    vconfig.resolution = targetResId;
    vconfig.format     = VIDEO_BUFFER_FORMAT_XRGB;
    vconfig.pitch      = res.width * sizeof(u32);
    videoConfigure(0, &vconfig, NULL, 0);

    gcmSetFlipMode(GCM_FLIP_VSYNC);
    for (int i = 0; i < 2; i++) {
        buffers[i] = (u32 *)rsxMemalign(64, res.width * res.height * sizeof(u32));
        rsxAddressToOffset(buffers[i], &buffer_offset[i]);
        gcmSetDisplayBuffer(i, buffer_offset[i],
                            res.width * sizeof(u32), res.width, res.height);
    }

    ioPadInit(7);
    sysUtilRegisterCallback(0, sys_callback, NULL);

    init_tracks();
    T = &tracks[0];
    reset_cars();

    padInfo padinfo;
    padData p0, p1;
    memset(&p0, 0, sizeof(p0));
    memset(&p1, 0, sizeof(p1));

    const float dt = 1.0f / 60.0f;

    while (running) {
        sysUtilCheckCallback();
        ioPadGetInfo(&padinfo);
        if (padinfo.status[0]) ioPadGetData(0, &p0); else memset(&p0, 0, sizeof(p0));
        if (padinfo.status[1]) ioPadGetData(1, &p1); else memset(&p1, 0, sizeof(p1));

        update_game(&p0, &p1, padinfo.status[1], dt);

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
