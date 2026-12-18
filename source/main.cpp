#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <sys/time.h>
#include <unistd.h>
#include <malloc.h>

extern "C" {
#include <sysutil/video.h>
#include <sysutil/sysutil.h>
#include <rsx/rsx.h>
#include <io/pad.h>
}

#include "car_model.h"

#define CB_SIZE   (0x100000)
#define HOST_SIZE (32 * 1024 * 1024)

/* True 720p internal 3D render resolution */
static const int VW = 1280;
static const int VH = 720;
static const float NEAR_Z = 0.45f;
static const float FOV_SCALE = 720.0f;

static gcmContextData *context = NULL;
static u32 *buffers[2];
static u32 buffer_offset[2];
static videoResolution res;
static int curr_fb = 0;
static volatile int running = 1;

static u32 framebuf[VW * VH];
static float zbuf[VW * VH];

static void sys_callback(u64 status, u64 param, void *userdata) {
    if (status == SYSUTIL_EXIT_GAME) running = 0;
}

struct Vec3 {
    float x, y, z;
    Vec3() : x(0), y(0), z(0) {}
    Vec3(float _x, float _y, float _z) : x(_x), y(_y), z(_z) {}
    Vec3 operator+(const Vec3 &b) const { return Vec3(x + b.x, y + b.y, z + b.z); }
    Vec3 operator-(const Vec3 &b) const { return Vec3(x - b.x, y - b.y, z - b.z); }
    Vec3 operator*(float s) const { return Vec3(x * s, y * s, z * s); }
};

static inline float dot(const Vec3 &a, const Vec3 &b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static inline Vec3 cross(const Vec3 &a, const Vec3 &b) {
    return Vec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

static inline Vec3 normalize(const Vec3 &v) {
    float len = sqrtf(dot(v, v));
    if (len < 1e-5f) return Vec3(0, 0, 1);
    return v * (1.0f / len);
}

static inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline Vec3 rotateY(const Vec3 &v, float yaw) {
    float c = cosf(yaw), s = sinf(yaw);
    return Vec3(v.x * c + v.z * s, v.y, -v.x * s + v.z * c);
}

static inline Vec3 rotateX(const Vec3 &v, float pitch) {
    float c = cosf(pitch), s = sinf(pitch);
    return Vec3(v.x, v.y * c - v.z * s, v.y * s + v.z * c);
}
class Renderer3D {
public:
    Vec3 camPos, camRight, camUp, camFwd, sunDir;

    void setCamera(const Vec3 &pos, const Vec3 &target) {
        camPos = pos;
        camFwd = normalize(target - pos);
        camRight = normalize(cross(Vec3(0, 1, 0), camFwd));
        camUp = cross(camFwd, camRight);
        sunDir = normalize(Vec3(0.45f, 0.85f, -0.35f));
    }

    void clearSkyAndGround() {
        for (int y = 0; y < VH; y++) {
            u32 col;
            if (y < VH / 2 + 60) {
                float k = clampf((float)y / (float)(VH / 2 + 60), 0.0f, 1.0f);
                int r = (int)(26 + k * 92);
                int g = (int)(74 + k * 106);
                int b = (int)(168 + k * 62);
                col = 0xFF000000 | (r << 16) | (g << 8) | b;
            } else {
                float k = clampf((float)(y - (VH / 2 + 60)) / (float)(VH / 2 - 60), 0.0f, 1.0f);
                int r = (int)(56 - k * 20);
                int g = (int)(124 - k * 36);
                int b = (int)(50 - k * 15);
                col = 0xFF000000 | (r << 16) | (g << 8) | b;
            }
            u64 col64 = ((u64)col << 32) | col;
            u64 *row64 = (u64 *)&framebuf[y * VW];
            u64 *zrow64 = (u64 *)&zbuf[y * VW];
            for (int x = 0; x < VW / 2; x++) {
                row64[x] = col64;
                zrow64[x] = 0;
            }
        }
    }

    static u32 shadeColor(u32 baseCol, float light, float dist) {
        int br = (baseCol >> 16) & 0xFF;
        int bg = (baseCol >> 8) & 0xFF;
        int bb = baseCol & 0xFF;
        int r = (int)(br * light);
        int g = (int)(bg * light);
        int b = (int)(bb * light);
        float fog = clampf((dist - 70.0f) / 135.0f, 0.0f, 1.0f);
        r = (int)(r + (118 - r) * fog);
        g = (int)(g + (180 - g) * fog);
        b = (int)(b + (230 - b) * fog);
        if (r > 255) r = 255;
        if (g > 255) g = 255;
        if (b > 255) b = 255;
        return 0xFF000000 | (r << 16) | (g << 8) | b;
    }

    Vec3 toCam(const Vec3 &p) const {
        Vec3 d = p - camPos;
        return Vec3(dot(d, camRight), dot(d, camUp), dot(d, camFwd));
    }

    void drawScreenTri(const Vec3 &c0, const Vec3 &c1, const Vec3 &c2, u32 col) {
        struct SV { float x, y, iz; } v[3] = {
            { VW * 0.5f + (c0.x / c0.z) * FOV_SCALE, VH * 0.5f - (c0.y / c0.z) * FOV_SCALE, 1.0f / c0.z },
            { VW * 0.5f + (c1.x / c1.z) * FOV_SCALE, VH * 0.5f - (c1.y / c1.z) * FOV_SCALE, 1.0f / c1.z },
            { VW * 0.5f + (c2.x / c2.z) * FOV_SCALE, VH * 0.5f - (c2.y / c2.z) * FOV_SCALE, 1.0f / c2.z }
        };
        if (v[0].y > v[1].y) { SV t = v[0]; v[0] = v[1]; v[1] = t; }
        if (v[1].y > v[2].y) { SV t = v[1]; v[1] = v[2]; v[2] = t; }
        if (v[0].y > v[1].y) { SV t = v[0]; v[0] = v[1]; v[1] = t; }

        float dy02 = v[2].y - v[0].y;
        if (dy02 < 0.5f) return;

        int y0 = (int)ceilf(v[0].y - 0.5f);
        int y2 = (int)floorf(v[2].y - 0.5f);
        if (y0 < 0) y0 = 0;
        if (y2 >= VH) y2 = VH - 1;

        float dy01 = v[1].y - v[0].y;
        float dy12 = v[2].y - v[1].y;
        float inv02 = 1.0f / dy02;

        for (int y = y0; y <= y2; y++) {
            float py = y + 0.5f;
            float t2 = (py - v[0].y) * inv02;
            float xa = v[0].x + (v[2].x - v[0].x) * t2;
            float iza = v[0].iz + (v[2].iz - v[0].iz) * t2;

            float xb, izb;
            if (py < v[1].y) {
                if (dy01 < 1e-4f) continue;
                float t1 = (py - v[0].y) / dy01;
                xb = v[0].x + (v[1].x - v[0].x) * t1;
                izb = v[0].iz + (v[1].iz - v[0].iz) * t1;
            } else {
                if (dy12 < 1e-4f) continue;
                float t1 = (py - v[1].y) / dy12;
                xb = v[1].x + (v[2].x - v[1].x) * t1;
                izb = v[1].iz + (v[2].iz - v[1].iz) * t1;
            }

            if (xa > xb) {
                float tx = xa; xa = xb; xb = tx;
                float ti = iza; iza = izb; izb = ti;
            }
            float dx = xb - xa;
            if (dx < 1e-4f) continue;

            int lx = (int)ceilf(xa - 0.5f);
            int rx = (int)floorf(xb - 0.5f);
            if (lx < 0) lx = 0;
            if (rx >= VW) rx = VW - 1;
            if (lx > rx) continue;

            float diz = (izb - iza) / dx;
            float iz = iza + ((lx + 0.5f) - xa) * diz;
            u32 *frow = &framebuf[y * VW];
            float *zrow = &zbuf[y * VW];
            for (int x = lx; x <= rx; x++) {
                if (iz > zrow[x]) {
                    zrow[x] = iz;
                    frow[x] = col;
                }
                iz += diz;
            }
        }
    }

    void drawTri3D(const Vec3 &p0, const Vec3 &p1, const Vec3 &p2, u32 baseCol, bool useLight = true) {
        Vec3 c[3] = { toCam(p0), toCam(p1), toCam(p2) };
        if (c[0].z < NEAR_Z && c[1].z < NEAR_Z && c[2].z < NEAR_Z) return;

        float avgZ = (c[0].z + c[1].z + c[2].z) * 0.333f;
        if (avgZ > 200.0f) return;

        float light = 1.0f;
        if (useLight) {
            Vec3 n = normalize(cross(p1 - p0, p2 - p0));
            light = 0.52f + 0.48f * fabsf(dot(n, sunDir));
        }
        u32 col = useLight ? shadeColor(baseCol, light, avgZ) : baseCol;

        Vec3 out[4];
        int outCount = 0;
        for (int i = 0; i < 3; i++) {
            const Vec3 &a = c[i];
            const Vec3 &b = c[(i + 1) % 3];
            bool aIn = (a.z >= NEAR_Z), bIn = (b.z >= NEAR_Z);
            if (aIn && bIn) out[outCount++] = b;
            else if (aIn && !bIn) out[outCount++] = a + (b - a) * ((NEAR_Z - a.z) / (b.z - a.z));
            else if (!aIn && bIn) { out[outCount++] = a + (b - a) * ((NEAR_Z - a.z) / (b.z - a.z)); out[outCount++] = b; }
        }
        if (outCount >= 3) drawScreenTri(out[0], out[1], out[2], col);
        if (outCount == 4) drawScreenTri(out[0], out[2], out[3], col);
    }

    void drawQuad3D(const Vec3 &a, const Vec3 &b, const Vec3 &c, const Vec3 &d, u32 col, bool useLight = true) {
        drawTri3D(a, b, c, col, useLight);
        drawTri3D(a, c, d, col, useLight);
    }

    void drawBox(const Vec3 &center, const Vec3 &halfSize, float yaw, float pitch, u32 col, bool useLight = true) {
        Vec3 local[8] = {
            Vec3(-halfSize.x,-halfSize.y,-halfSize.z), Vec3(halfSize.x,-halfSize.y,-halfSize.z),
            Vec3(halfSize.x, halfSize.y,-halfSize.z),  Vec3(-halfSize.x,halfSize.y,-halfSize.z),
            Vec3(-halfSize.x,-halfSize.y, halfSize.z), Vec3(halfSize.x,-halfSize.y, halfSize.z),
            Vec3(halfSize.x, halfSize.y, halfSize.z),  Vec3(-halfSize.x,halfSize.y, halfSize.z)
        };
        Vec3 w[8];
        for (int i = 0; i < 8; i++) {
            Vec3 v = local[i];
            if (pitch != 0.0f) v = rotateX(v, pitch);
            if (yaw != 0.0f) v = rotateY(v, yaw);
            w[i] = center + v;
        }
        static const int faces[6][4] = {{0,1,2,3},{5,4,7,6},{4,0,3,7},{1,5,6,2},{3,2,6,7},{4,5,1,0}};
        static const Vec3 normals[6] = {Vec3(0,0,-1),Vec3(0,0,1),Vec3(-1,0,0),Vec3(1,0,0),Vec3(0,1,0),Vec3(0,-1,0)};
        for (int f = 0; f < 6; f++) {
            Vec3 n = normals[f];
            if (pitch != 0.0f) n = rotateX(n, pitch);
            if (yaw != 0.0f) n = rotateY(n, yaw);
            Vec3 fc = (w[faces[f][0]] + w[faces[f][2]]) * 0.5f;
            if (dot(n, camPos - fc) <= 0.0f) continue;
            drawQuad3D(w[faces[f][0]], w[faces[f][1]], w[faces[f][2]], w[faces[f][3]], col, useLight);
        }
    }
};
static const u16 font3x5[38] = {
    0x7B6F, 0x2497, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF,
    0x2BED, 0x7AEF, 0x7927, 0x6B6E, 0x79E7, 0x79E4, 0x79AF, 0x5BED, 0x7497, 0x249E,
    0x5AED, 0x4927, 0x5FED, 0x5FFD, 0x7B6F, 0x7BE4, 0x7B7B, 0x7BED, 0x79CF, 0x7492,
    0x5B6F, 0x5B6A, 0x5BFF, 0x5AAD, 0x5AEA, 0x72A7, 0x0000, 0x0402
};

static int char_idx(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'Z') return 10 + (c - 'A');
    if (c >= 'a' && c <= 'z') return 10 + (c - 'a');
    if (c == ':') return 37;
    return 36;
}

static void fill_hud_rect(int rx, int ry, int rw, int rh, u32 col) {
    int x0 = rx < 0 ? 0 : rx, y0 = ry < 0 ? 0 : ry;
    int x1 = (rx + rw > VW) ? VW : rx + rw, y1 = (ry + rh > VH) ? VH : ry + rh;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) framebuf[y * VW + x] = col;
}

static void draw_hud_text(int vx, int vy, int scale, const char *txt, u32 col) {
    while (*txt) {
        u16 g = font3x5[char_idx(*txt)];
        for (int r = 0; r < 5; r++)
            for (int c = 0; c < 3; c++)
                if ((g >> (14 - (r * 3 + c))) & 1)
                    fill_hud_rect(vx + c * scale, vy + r * scale, scale, scale, col);
        vx += 4 * scale;
        txt++;
    }
}

struct Ramp { float x, z, w, len, h, yaw; };
struct Smoke { Vec3 pos, vel; float life; u32 col; };

class Car {
public:
    Vec3 pos, vel;
    float yaw, pitch, steerVis, wheelSpin;
    bool onGround, drifting, braking;
    int camMode;

    void reset() {
        pos = Vec3(0.0f, 0.0f, -45.0f);
        vel = Vec3(0, 0, 0);
        yaw = 1.5708f;
        pitch = 0.0f;
        steerVis = 0.0f;
        wheelSpin = 0.0f;
        onGround = true;
        drifting = false;
        braking = false;
    }

    void update(const padData *pad, const Ramp *ramps, int numRamps, Smoke *smoke, int maxSmoke, int &smokeIdx) {
        float gas = (pad->BTN_R2 || pad->BTN_CROSS) ? 1.0f : 0.0f;
        float brake = (pad->BTN_L2 || pad->BTN_SQUARE) ? 1.0f : 0.0f;
        bool handbrake = (pad->BTN_CIRCLE || pad->BTN_R1);

        float steerIn = 0.0f;
        if (pad->ANA_L_H < 110) steerIn = -(110.0f - pad->ANA_L_H) / 110.0f;
        else if (pad->ANA_L_H > 145) steerIn = (pad->ANA_L_H - 145.0f) / 110.0f;
        if (pad->BTN_LEFT) steerIn = -1.0f;
        if (pad->BTN_RIGHT) steerIn = 1.0f;
        steerIn = clampf(steerIn, -1.0f, 1.0f);
        steerVis += (steerIn * 0.45f - steerVis) * 0.35f;

        static int prevTri = 0;
        if (pad->BTN_TRIANGLE && !prevTri) camMode = (camMode + 1) % 3;
        prevTri = pad->BTN_TRIANGLE;
        if (pad->BTN_START) reset();

        Vec3 fwd(sinf(yaw), 0.0f, cosf(yaw));
        Vec3 right(cosf(yaw), 0.0f, -sinf(yaw));
        float fwdSpd = dot(vel, fwd);
        float latSpd = dot(vel, right);

        braking = (brake > 0.1f);

        /* Tuned cleanly for 30fps smooth responsive driving */
        if (onGround) {
            if (gas > 0.1f) fwdSpd += 0.042f;
            if (brake > 0.1f) {
                if (fwdSpd > 0.08f) fwdSpd -= 0.085f;
                else fwdSpd -= 0.028f;
            }
            if (handbrake && fabsf(fwdSpd) > 0.25f) fwdSpd *= 0.97f;

            fwdSpd = clampf(fwdSpd, -0.75f, 2.35f);
            fwdSpd *= 0.978f;

            float speedFactor = clampf(fabsf(fwdSpd) / 0.55f, 0.0f, 1.0f);
            float dir = (fwdSpd >= -0.04f) ? 1.0f : -1.0f;
            yaw += steerIn * (handbrake ? 0.095f : 0.068f) * speedFactor * dir;

            drifting = (handbrake || fabsf(latSpd) > 0.24f) && fabsf(fwdSpd) > 0.45f;
            latSpd *= (handbrake ? 0.90f : 0.68f);

            Vec3 newFwd(sinf(yaw), 0.0f, cosf(yaw));
            Vec3 newRight(cosf(yaw), 0.0f, -sinf(yaw));
            vel.x = newFwd.x * fwdSpd + newRight.x * latSpd;
            vel.z = newFwd.z * fwdSpd + newRight.z * latSpd;

            if (drifting) {
                for (int w = -1; w <= 1; w += 2) {
                    Smoke &s = smoke[smokeIdx];
                    smokeIdx = (smokeIdx + 1) % maxSmoke;
                    s.pos = pos - newFwd * 1.6f + newRight * (w * 0.75f) + Vec3(0, 0.25f, 0);
                    s.vel = Vec3(((rand() % 100) - 50) * 0.003f, 0.07f, ((rand() % 100) - 50) * 0.003f);
                    s.life = 1.0f;
                    s.col = 0xFFDCDCE6;
                }
            }
        } else {
            yaw += steerIn * 0.03f;
        }

        if (pos.z > -50.0f && pos.z < -40.0f && pos.x > 10.0f && pos.x < 18.0f && onGround) {
            vel = vel + fwd * 0.11f;
        }

        vel.y -= 0.075f;
        pos = pos + vel;

        if (pos.x > 88.0f) { pos.x = 88.0f; vel.x *= -0.4f; }
        if (pos.x < -88.0f) { pos.x = -88.0f; vel.x *= -0.4f; }
        if (pos.z > 68.0f) { pos.z = 68.0f; vel.z *= -0.4f; }
        if (pos.z < -68.0f) { pos.z = -68.0f; vel.z *= -0.4f; }

        float groundY = 0.0f, targetPitch = 0.0f;
        for (int i = 0; i < numRamps; i++) {
            const Ramp &r = ramps[i];
            Vec3 d = rotateY(pos - Vec3(r.x, 0, r.z), -r.yaw);
            if (fabsf(d.x) <= r.w * 0.5f && d.z >= -r.len * 0.5f && d.z <= r.len * 0.5f) {
                float ry = ((d.z + r.len * 0.5f) / r.len) * r.h;
                if (ry > groundY && pos.y >= ry - 1.0f) {
                    groundY = ry;
                    targetPitch = -atan2f(r.h, r.len);
                }
            }
        }
        if (pos.y <= groundY) {
            pos.y = groundY;
            vel.y = (vel.y < -0.25f) ? -vel.y * 0.2f : 0.0f;
            onGround = true;
            pitch += (targetPitch - pitch) * 0.45f;
        } else {
            onGround = false;
            pitch += (clampf(-vel.y * 0.4f, -0.4f, 0.4f) - pitch) * 0.18f;
        }

        wheelSpin += fwdSpd * 0.48f;
    }

    Vec3 toWorld(const Vec3 &local) const {
        Vec3 v = local;
        if (pitch != 0.0f) v = rotateX(v, pitch);
        if (yaw != 0.0f) v = rotateY(v, yaw);
        return pos + v;
    }

    void draw(Renderer3D &r) const {
        Vec3 fwd(sinf(yaw), 0, cosf(yaw));
        Vec3 rgt(cosf(yaw), 0, -sinf(yaw));
        Vec3 sp(pos.x, 0.03f, pos.z);
        r.drawQuad3D(sp - rgt * 1.0f - fwd * 1.9f, sp + rgt * 1.0f - fwd * 1.9f,
                     sp + rgt * 1.0f + fwd * 1.9f, sp - rgt * 1.0f + fwd * 1.9f, 0xFF1A281A, false);

        if (HAS_GLB_BODY) {
            for (int i = 0; i < GLB_BODY_COUNT; i++) {
                const CarTri &t = glbBodyTris[i];
                r.drawTri3D(toWorld(Vec3(t.x0, t.y0, t.z0)),
                            toWorld(Vec3(t.x1, t.y1, t.z1)),
                            toWorld(Vec3(t.x2, t.y2, t.z2)), t.col, true);
            }
            for (int w = 0; w < 4; w++) {
                if (GLB_WHEEL_COUNT[w] > 0) {
                    Vec3 piv(glbWheelPivot[w][0], glbWheelPivot[w][1], glbWheelPivot[w][2]);
                    float st = (w < 2) ? steerVis : 0.0f;
                    for (int i = 0; i < GLB_WHEEL_COUNT[w]; i++) {
                        const CarTri &t = glbWheelTris[w][i];
                        Vec3 v0 = rotateY(rotateX(Vec3(t.x0, t.y0, t.z0), wheelSpin), st) + piv;
                        Vec3 v1 = rotateY(rotateX(Vec3(t.x1, t.y1, t.z1), wheelSpin), st) + piv;
                        Vec3 v2 = rotateY(rotateX(Vec3(t.x2, t.y2, t.z2), wheelSpin), st) + piv;
                        r.drawTri3D(toWorld(v0), toWorld(v1), toWorld(v2), t.col, true);
                    }
                }
            }
            if (GLB_BRAKE_COUNT > 0) {
                for (int i = 0; i < GLB_BRAKE_COUNT; i++) {
                    const CarTri &t = glbBrakeTris[i];
                    u32 col = braking ? 0xFFFF1A1A : 0xFF660808;
                    r.drawTri3D(toWorld(Vec3(t.x0, t.y0, t.z0)),
                                toWorld(Vec3(t.x1, t.y1, t.z1)),
                                toWorld(Vec3(t.x2, t.y2, t.z2)), col, !braking);
                }
            } else {
                u32 tailCol = braking ? 0xFFFF1A1A : 0xFF770B0B;
                r.drawBox(toWorld(Vec3(-glbRearX, glbRearY, glbRearZ)), Vec3(0.22f, 0.09f, 0.05f), yaw, pitch, tailCol, !braking);
                r.drawBox(toWorld(Vec3( glbRearX, glbRearY, glbRearZ)), Vec3(0.22f, 0.09f, 0.05f), yaw, pitch, tailCol, !braking);
            }
            return;
        }

        /* Built-in fallback sports car */
        Vec3 wheelOffsets[4] = {
            Vec3(-0.92f, 0.32f, 1.25f), Vec3(0.92f, 0.32f, 1.25f),
            Vec3(-0.92f, 0.32f,-1.25f), Vec3(0.92f, 0.32f,-1.25f)
        };
        for (int i = 0; i < 4; i++) {
            float wyaw = yaw + ((i < 2) ? steerVis : 0.0f);
            r.drawBox(pos + rotateY(wheelOffsets[i], yaw), Vec3(0.20f, 0.32f, 0.32f), wyaw, wheelSpin, 0xFF222228);
        }
        r.drawBox(pos + Vec3(0, 0.56f, 0), Vec3(0.95f, 0.28f, 1.95f), yaw, pitch, 0xFFE62828);
        r.drawBox(pos + rotateY(Vec3(0, 0.98f, -0.15f), yaw), Vec3(0.76f, 0.22f, 0.95f), yaw, pitch, 0xFF243044);
        r.drawBox(pos + rotateY(Vec3(0, 0.85f, 1.05f), yaw), Vec3(0.22f, 0.02f, 0.85f), yaw, pitch, 0xFFFFFFFF);
        r.drawBox(pos + rotateY(Vec3(0, 1.05f, -1.78f), yaw), Vec3(0.92f, 0.06f, 0.22f), yaw, pitch, 0xFF1E1E24);

        u32 tailCol = braking ? 0xFFFF1A1A : 0xFF770B0B;
        r.drawBox(pos + rotateY(Vec3(-0.65f, 0.62f, -1.96f), yaw), Vec3(0.22f, 0.10f, 0.04f), yaw, pitch, tailCol, !braking);
        r.drawBox(pos + rotateY(Vec3( 0.65f, 0.62f, -1.96f), yaw), Vec3(0.22f, 0.10f, 0.04f), yaw, pitch, tailCol, !braking);
        r.drawBox(pos + rotateY(Vec3(-0.65f, 0.58f,  1.96f), yaw), Vec3(0.20f, 0.10f, 0.04f), yaw, pitch, 0xFFFFFFBB, false);
        r.drawBox(pos + rotateY(Vec3( 0.65f, 0.58f,  1.96f), yaw), Vec3(0.20f, 0.10f, 0.04f), yaw, pitch, 0xFFFFFFBB, false);
    }
};
static const Ramp ramps[3] = {
    {  38.0f, -45.0f, 8.0f, 14.0f, 2.8f,  1.5708f },
    { -30.0f,  45.0f, 8.0f, 14.0f, 2.8f, -1.5708f },
    {   0.0f,   0.0f, 9.0f, 15.0f, 3.4f,  0.0f    }
};

static void drawTrackAndWorld(Renderer3D &r) {
    const u32 ASPHALT = 0xFF3A3C44, STRIPE = 0xFFEEEEEE, CURB_R = 0xFFDD3333, CURB_W = 0xFFEEEEEE;
    for (int side = -1; side <= 1; side += 2) {
        float cz = side * 45.0f;
        for (int x = -60; x < 60; x += 15) {
            r.drawQuad3D(Vec3(x,0.01f,cz-7), Vec3(x+15,0.01f,cz-7), Vec3(x+15,0.01f,cz+7), Vec3(x,0.01f,cz+7), ASPHALT, false);
            r.drawQuad3D(Vec3(x+3,0.02f,cz-0.3f), Vec3(x+11,0.02f,cz-0.3f), Vec3(x+11,0.02f,cz+0.3f), Vec3(x+3,0.02f,cz+0.3f), STRIPE, false);
            u32 cc = ((x / 15) & 1) ? CURB_R : CURB_W;
            r.drawQuad3D(Vec3(x,0.02f,cz-8), Vec3(x+15,0.02f,cz-8), Vec3(x+15,0.02f,cz-7), Vec3(x,0.02f,cz-7), cc, false);
            r.drawQuad3D(Vec3(x,0.02f,cz+7), Vec3(x+15,0.02f,cz+7), Vec3(x+15,0.02f,cz+8), Vec3(x,0.02f,cz+8), cc, false);
        }
    }
    for (int side = -1; side <= 1; side += 2) {
        float cx = side * 60.0f;
        for (int z = -52; z < 52; z += 13) {
            r.drawQuad3D(Vec3(cx-7,0.01f,z), Vec3(cx+7,0.01f,z), Vec3(cx+7,0.01f,z+13), Vec3(cx-7,0.01f,z+13), ASPHALT, false);
            r.drawQuad3D(Vec3(cx-0.3f,0.02f,z+3), Vec3(cx+0.3f,0.02f,z+3), Vec3(cx+0.3f,0.02f,z+10), Vec3(cx-0.3f,0.02f,z+10), STRIPE, false);
        }
    }
    r.drawQuad3D(Vec3(-22,0.01f,-22), Vec3(22,0.01f,-22), Vec3(22,0.01f,22), Vec3(-22,0.01f,22), 0xFF454852, false);
    r.drawQuad3D(Vec3(10,0.025f,-50), Vec3(18,0.025f,-50), Vec3(18,0.025f,-40), Vec3(10,0.025f,-40), 0xFF22EE66, false);

    r.drawBox(Vec3(0,3.0f,-53.0f), Vec3(0.6f,3.0f,0.6f), 0, 0, 0xFFDDDDDD);
    r.drawBox(Vec3(0,3.0f,-37.0f), Vec3(0.6f,3.0f,0.6f), 0, 0, 0xFFDDDDDD);
    r.drawBox(Vec3(0,6.0f,-45.0f), Vec3(0.8f,0.7f,9.0f), 0, 0, 0xFFDD3333);

    for (int i = 0; i < 3; i++) {
        const Ramp &rm = ramps[i];
        Vec3 c(rm.x, 0, rm.z);
        Vec3 p0 = c + rotateY(Vec3(-rm.w*0.5f,0.03f,-rm.len*0.5f), rm.yaw);
        Vec3 p1 = c + rotateY(Vec3( rm.w*0.5f,0.03f,-rm.len*0.5f), rm.yaw);
        Vec3 p2 = c + rotateY(Vec3( rm.w*0.5f,rm.h,  rm.len*0.5f), rm.yaw);
        Vec3 p3 = c + rotateY(Vec3(-rm.w*0.5f,rm.h,  rm.len*0.5f), rm.yaw);
        Vec3 b2 = c + rotateY(Vec3( rm.w*0.5f,0.0f,  rm.len*0.5f), rm.yaw);
        Vec3 b3 = c + rotateY(Vec3(-rm.w*0.5f,0.0f,  rm.len*0.5f), rm.yaw);
        r.drawQuad3D(p0, p1, p2, p3, 0xFFFFAA22, true);
        r.drawQuad3D(p3, p2, b2, b3, 0xFFAA6611, true);
        r.drawTri3D(p0, p3, b3, 0xFFCC7711, true);
        r.drawTri3D(p1, b2, p2, 0xFFCC7711, true);
    }

    static const float bldgs[8][4] = {
        {-80,-60,8,16}, {80,-60,9,20}, {-80,60,10,18}, {80,60,8,22},
        {-25,-62,6,10}, {25,62,7,14}, {-82,0,7,15}, {82,0,7,17}
    };
    static const u32 bCols[4] = { 0xFF667799, 0xFF887766, 0xFF556688, 0xFF778899 };
    for (int i = 0; i < 8; i++)
        r.drawBox(Vec3(bldgs[i][0],bldgs[i][3]*0.5f,bldgs[i][1]), Vec3(bldgs[i][2],bldgs[i][3]*0.5f,bldgs[i][2]), 0, 0, bCols[i&3]);

    for (int i = -1; i <= 1; i += 2) {
        for (int j = -1; j <= 1; j += 2) {
            float tx = i * 32.0f, tz = j * 22.0f;
            r.drawBox(Vec3(tx,1.5f,tz), Vec3(0.5f,1.5f,0.5f), 0, 0, 0xFF6B4226);
            r.drawBox(Vec3(tx,4.0f,tz), Vec3(2.0f,1.8f,2.0f), 0, 0, 0xFF288838);
        }
    }
}

static void presentFrame(u32 *fb) {
    int w = (int)res.width, h = (int)res.height;
    if (w == VW && h == VH) {
        memcpy(fb, framebuf, VW * VH * sizeof(u32));
        return;
    }
    for (int y = 0; y < h; y++) {
        const u32 *src = &framebuf[((y * VH) / h) * VW];
        u32 *dst = fb + y * w;
        for (int x = 0; x < w; x++) dst[x] = src[(x * VW) / w];
    }
}

static u64 now_us() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (u64)tv.tv_sec * 1000000ULL + (u64)tv.tv_usec;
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

    Renderer3D renderer;
    Car car;
    car.camMode = 0;
    car.reset();

    const int MAX_SMOKE = 40;
    Smoke smoke[MAX_SMOKE];
    for (int i = 0; i < MAX_SMOKE; i++) smoke[i].life = 0.0f;
    int smokeIdx = 0;

    Vec3 smoothCamPos = car.pos + Vec3(-9.0f, 4.2f, 0.0f);
    Vec3 smoothCamTarget = car.pos + Vec3(0, 1.0f, 0);

    padInfo padinfo;
    padData paddata;
    memset(&paddata, 0, sizeof(paddata));

    while (running) {
        u64 t0 = now_us();
        sysUtilCheckCallback();

        ioPadGetInfo(&padinfo);
        if (padinfo.status[0]) ioPadGetData(0, &paddata);

        car.update(&paddata, ramps, 3, smoke, MAX_SMOKE, smokeIdx);
        for (int i = 0; i < MAX_SMOKE; i++) {
            if (smoke[i].life > 0.0f) {
                smoke[i].pos = smoke[i].pos + smoke[i].vel;
                smoke[i].life -= 0.06f;
            }
        }

        Vec3 fwd(sinf(car.yaw), 0.0f, cosf(car.yaw));
        float camDist = (car.camMode == 0) ? 7.8f : (car.camMode == 1 ? 5.2f : 12.0f);
        float camHeight = (car.camMode == 0) ? 3.3f : (car.camMode == 1 ? 2.1f : 6.0f);
        smoothCamPos = smoothCamPos + ((car.pos - fwd * camDist + Vec3(0, camHeight, 0)) - smoothCamPos) * 0.24f;
        smoothCamTarget = smoothCamTarget + ((car.pos + fwd * 3.5f + Vec3(0, 1.1f, 0)) - smoothCamTarget) * 0.34f;

        renderer.setCamera(smoothCamPos, smoothCamTarget);
        renderer.clearSkyAndGround();
        drawTrackAndWorld(renderer);
        car.draw(renderer);

        for (int i = 0; i < MAX_SMOKE; i++) {
            if (smoke[i].life > 0.0f) {
                float sz = 0.18f + (1.0f - smoke[i].life) * 0.45f;
                renderer.drawBox(smoke[i].pos, Vec3(sz, sz, sz), 0, 0, smoke[i].col);
            }
        }

        float spdKmh = sqrtf(car.vel.x * car.vel.x + car.vel.z * car.vel.z) * 84.0f;
        char hud[48];
        sprintf(hud, "KAWAR CAR3D   %d KMH", (int)spdKmh);
        draw_hud_text(30, 24, 6, hud, 0xFFFFFFFF);
        if (car.drifting) draw_hud_text(30, 72, 6, "DRIFT!", 0xFFFFCC33);
        draw_hud_text(30, VH - 42, 4, "R2 OR X: GAS   L2: BRAKE   O: DRIFT   TRI: CAM", 0xFFDDDDDD);

        while (gcmGetFlipStatus() != 0) usleep(200);
        gcmResetFlipStatus();
        presentFrame(buffers[curr_fb]);
        gcmSetFlip(context, curr_fb);
        rsxFlushBuffer(context);
        gcmSetWaitFlip(context);
        curr_fb = !curr_fb;

        /* Lock steady 30 FPS (33.3 ms per frame) */
        u64 elapsed = now_us() - t0;
        if (elapsed < 33333ULL) usleep((useconds_t)(33333ULL - elapsed));
    }

    ioPadEnd();
    return 0;
}
