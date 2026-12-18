#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <unistd.h>
#include <malloc.h>

extern "C" {
#include <sysutil/video.h>
#include <sysutil/sysutil.h>
#include <rsx/rsx.h>
#include <io/pad.h>
}

#define CB_SIZE   (0x100000)
#define HOST_SIZE (32 * 1024 * 1024)

static const int VW = 480;
static const int VH = 270;
static const float NEAR_Z = 0.45f;
static const float FOV_SCALE = 270.0f;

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
    Vec3 camPos, camRight, camUp, camFwd;
    Vec3 sunDir;

    void setCamera(const Vec3 &pos, const Vec3 &target) {
        camPos = pos;
        camFwd = normalize(target - pos);
        camRight = normalize(cross(Vec3(0, 1, 0), camFwd));
        camUp = cross(camFwd, camRight);
        sunDir = normalize(Vec3(0.45f, 0.85f, -0.35f));
    }

    void clearSkyAndGround() {
        for (int y = 0; y < VH; y++) {
            float t = (float)y / (float)(VH - 1);
            u32 col;
            if (y < VH / 2 + 25) {
                float k = clampf((float)y / (float)(VH / 2 + 25), 0.0f, 1.0f);
                int r = (int)(28 + k * 90);
                int g = (int)(75 + k * 105);
                int b = (int)(165 + k * 65);
                col = 0xFF000000 | (r << 16) | (g << 8) | b;
            } else {
                float k = clampf((t - 0.55f) / 0.45f, 0.0f, 1.0f);
                int r = (int)(55 - k * 20);
                int g = (int)(120 - k * 35);
                int b = (int)(50 - k * 15);
                col = 0xFF000000 | (r << 16) | (g << 8) | b;
            }
            u32 *row = &framebuf[y * VW];
            float *zrow = &zbuf[y * VW];
            for (int x = 0; x < VW; x++) {
                row[x] = col;
                zrow[x] = 0.0f;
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

        float fog = clampf((dist - 65.0f) / 130.0f, 0.0f, 1.0f);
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
        float iz0 = 1.0f / c0.z;
        float iz1 = 1.0f / c1.z;
        float iz2 = 1.0f / c2.z;

        float x0 = VW * 0.5f + c0.x * iz0 * FOV_SCALE;
        float y0 = VH * 0.5f - c0.y * iz0 * FOV_SCALE;
        float x1 = VW * 0.5f + c1.x * iz1 * FOV_SCALE;
        float y1 = VH * 0.5f - c1.y * iz1 * FOV_SCALE;
        float x2 = VW * 0.5f + c2.x * iz2 * FOV_SCALE;
        float y2 = VH * 0.5f - c2.y * iz2 * FOV_SCALE;

        float area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
        if (fabsf(area) < 0.25f) return;
        float absInv = 1.0f / fabsf(area);

        int minX = (int)floorf(fminf(x0, fminf(x1, x2)));
        int maxX = (int)ceilf(fmaxf(x0, fmaxf(x1, x2)));
        int minY = (int)floorf(fminf(y0, fminf(y1, y2)));
        int maxY = (int)ceilf(fmaxf(y0, fmaxf(y1, y2)));

        if (minX < 0) minX = 0;
        if (minY < 0) minY = 0;
        if (maxX >= VW) maxX = VW - 1;
        if (maxY >= VH) maxY = VH - 1;
        if (minX > maxX || minY > maxY) return;

        float sign = (area > 0.0f) ? 1.0f : -1.0f;

        for (int y = minY; y <= maxY; y++) {
            float py = y + 0.5f;
            u32 *frow = &framebuf[y * VW];
            float *zrow = &zbuf[y * VW];
            for (int x = minX; x <= maxX; x++) {
                float px = x + 0.5f;
                float w0 = ((x1 - px) * (y2 - py) - (y1 - py) * (x2 - px)) * sign;
                float w1 = ((x2 - px) * (y0 - py) - (y2 - py) * (x0 - px)) * sign;
                float w2 = ((x0 - px) * (y1 - py) - (y0 - py) * (x1 - px)) * sign;

                if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) {
                    float iz = (w0 * iz0 + w1 * iz1 + w2 * iz2) * absInv;
                    if (iz > zrow[x]) {
                        zrow[x] = iz;
                        frow[x] = col;
                    }
                }
            }
        }
}
    void drawTri3D(const Vec3 &p0, const Vec3 &p1, const Vec3 &p2, u32 baseCol, bool useLight = true) {
        Vec3 c[3] = { toCam(p0), toCam(p1), toCam(p2) };
        if (c[0].z < NEAR_Z && c[1].z < NEAR_Z && c[2].z < NEAR_Z) return;

        float light = 1.0f;
        if (useLight) {
            Vec3 n = normalize(cross(p1 - p0, p2 - p0));
            float ndotl = fabsf(dot(n, sunDir));
            light = 0.52f + 0.48f * ndotl;
        }
        float avgZ = (c[0].z + c[1].z + c[2].z) * 0.333f;
        if (avgZ > 195.0f) return;
        u32 col = shadeColor(baseCol, light, avgZ);

        Vec3 out[4];
        int outCount = 0;
        for (int i = 0; i < 3; i++) {
            const Vec3 &a = c[i];
            const Vec3 &b = c[(i + 1) % 3];
            bool aIn = (a.z >= NEAR_Z);
            bool bIn = (b.z >= NEAR_Z);
            if (aIn && bIn) {
                out[outCount++] = b;
            } else if (aIn && !bIn) {
                float t = (NEAR_Z - a.z) / (b.z - a.z);
                out[outCount++] = a + (b - a) * t;
            } else if (!aIn && bIn) {
                float t = (NEAR_Z - a.z) / (b.z - a.z);
                out[outCount++] = a + (b - a) * t;
                out[outCount++] = b;
            }
        }

        if (outCount >= 3) drawScreenTri(out[0], out[1], out[2], col);
        if (outCount == 4) drawScreenTri(out[0], out[2], out[3], col);
    }

    void drawQuad3D(const Vec3 &a, const Vec3 &b, const Vec3 &c, const Vec3 &d, u32 col, bool useLight = true) {
        drawTri3D(a, b, c, col, useLight);
        drawTri3D(a, c, d, col, useLight);
    }

    void drawBox(const Vec3 &center, const Vec3 &halfSize, float yaw, float pitch, u32 col) {
        Vec3 local[8] = {
            Vec3(-halfSize.x, -halfSize.y, -halfSize.z),
            Vec3( halfSize.x, -halfSize.y, -halfSize.z),
            Vec3( halfSize.x,  halfSize.y, -halfSize.z),
            Vec3(-halfSize.x,  halfSize.y, -halfSize.z),
            Vec3(-halfSize.x, -halfSize.y,  halfSize.z),
            Vec3( halfSize.x, -halfSize.y,  halfSize.z),
            Vec3( halfSize.x,  halfSize.y,  halfSize.z),
            Vec3(-halfSize.x,  halfSize.y,  halfSize.z)
        };
        Vec3 w[8];
        for (int i = 0; i < 8; i++) {
            Vec3 v = local[i];
            if (pitch != 0.0f) v = rotateX(v, pitch);
            if (yaw != 0.0f) v = rotateY(v, yaw);
            w[i] = center + v;
        }

        static const int faces[6][4] = {
            {0, 1, 2, 3}, {5, 4, 7, 6}, {4, 0, 3, 7},
            {1, 5, 6, 2}, {3, 2, 6, 7}, {4, 5, 1, 0}
        };
        static const Vec3 normals[6] = {
            Vec3(0, 0, -1), Vec3(0, 0, 1), Vec3(-1, 0, 0),
            Vec3(1, 0, 0),  Vec3(0, 1, 0), Vec3(0, -1, 0)
        };

        for (int f = 0; f < 6; f++) {
            Vec3 n = normals[f];
            if (pitch != 0.0f) n = rotateX(n, pitch);
            if (yaw != 0.0f) n = rotateY(n, yaw);
            Vec3 fc = (w[faces[f][0]] + w[faces[f][2]]) * 0.5f;
            if (dot(n, camPos - fc) <= 0.0f) continue;

            drawQuad3D(w[faces[f][0]], w[faces[f][1]], w[faces[f][2]], w[faces[f][3]], col, true);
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
    int x0 = rx < 0 ? 0 : rx;
    int y0 = ry < 0 ? 0 : ry;
    int x1 = (rx + rw > VW) ? VW : rx + rw;
    int y1 = (ry + rh > VH) ? VH : ry + rh;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) framebuf[y * VW + x] = col;
    }
}

static void draw_hud_text(int vx, int vy, int scale, const char *txt, u32 col) {
    while (*txt) {
        u16 g = font3x5[char_idx(*txt)];
        for (int r = 0; r < 5; r++) {
            for (int c = 0; c < 3; c++) {
                if ((g >> (14 - (r * 3 + c))) & 1) {
                    fill_hud_rect(vx + c * scale, vy + r * scale, scale, scale, col);
                }
            }
        }
        vx += 4 * scale;
        txt++;
    }
}
struct Ramp {
    float x, z, w, len, h, yaw;
};

struct Smoke {
    Vec3 pos, vel;
    float life;
    u32 col;
};

class Car {
public:
    Vec3 pos, vel;
    float yaw, pitch;
    float steerVis, wheelSpin;
    float bodyRoll;
    bool onGround, drifting, braking;
    int camMode;

    void reset() {
        pos = Vec3(0.0f, 0.0f, -45.0f);
        vel = Vec3(0, 0, 0);
        yaw = 1.5708f;
        pitch = 0.0f;
        steerVis = 0.0f;
        wheelSpin = 0.0f;
        bodyRoll = 0.0f;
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
        steerVis += (steerIn * 0.45f - steerVis) * 0.25f;

        static int prevTri = 0;
        if (pad->BTN_TRIANGLE && !prevTri) camMode = (camMode + 1) % 3;
        prevTri = pad->BTN_TRIANGLE;

        if (pad->BTN_START) reset();

        Vec3 fwd(sinf(yaw), 0.0f, cosf(yaw));
        Vec3 right(cosf(yaw), 0.0f, -sinf(yaw));

        float fwdSpd = dot(vel, fwd);
        float latSpd = dot(vel, right);

        braking = (brake > 0.1f && fwdSpd > 0.05f);

        if (onGround) {
            if (gas > 0.1f) fwdSpd += 0.022f;
            if (brake > 0.1f) {
                if (fwdSpd > 0.05f) fwdSpd -= 0.045f;
                else fwdSpd -= 0.015f;
            }
            if (handbrake && fabsf(fwdSpd) > 0.15f) fwdSpd *= 0.985f;

            fwdSpd = clampf(fwdSpd, -0.45f, 1.35f);
            fwdSpd *= 0.988f;

            float speedFactor = clampf(fabsf(fwdSpd) / 0.35f, 0.0f, 1.0f);
            float dir = (fwdSpd >= -0.02f) ? 1.0f : -1.0f;
            float turnRate = handbrake ? 0.052f : 0.036f;
            yaw += steerIn * turnRate * speedFactor * dir;

            drifting = (handbrake || fabsf(latSpd) > 0.14f) && fabsf(fwdSpd) > 0.25f;
            float grip = handbrake ? 0.94f : 0.80f;
            latSpd *= grip;

            bodyRoll += (-steerIn * speedFactor * 0.12f - bodyRoll) * 0.2f;

            Vec3 newFwd(sinf(yaw), 0.0f, cosf(yaw));
            Vec3 newRight(cosf(yaw), 0.0f, -sinf(yaw));
            vel.x = newFwd.x * fwdSpd + newRight.x * latSpd;
            vel.z = newFwd.z * fwdSpd + newRight.z * latSpd;

            if (drifting) {
                for (int w = -1; w <= 1; w += 2) {
                    Smoke &s = smoke[smokeIdx];
                    smokeIdx = (smokeIdx + 1) % maxSmoke;
                    s.pos = pos - newFwd * 1.6f + newRight * (w * 0.75f) + Vec3(0, 0.25f, 0);
                    s.vel = Vec3(((rand() % 100) - 50) * 0.002f, 0.04f, ((rand() % 100) - 50) * 0.002f);
                    s.life = 1.0f;
                    s.col = 0xFFDCDCE6;
                }
            }
        } else {
            yaw += steerIn * 0.015f;
        }

        if (pos.z > -50.0f && pos.z < -40.0f && pos.x > 10.0f && pos.x < 18.0f && onGround) {
            vel = vel + fwd * 0.06f;
        }

        vel.y -= 0.025f;
        pos = pos + vel;

        if (pos.x > 88.0f) { pos.x = 88.0f; vel.x *= -0.4f; }
        if (pos.x < -88.0f) { pos.x = -88.0f; vel.x *= -0.4f; }
        if (pos.z > 68.0f) { pos.z = 68.0f; vel.z *= -0.4f; }
        if (pos.z < -68.0f) { pos.z = -68.0f; vel.z *= -0.4f; }

        float groundY = 0.0f;
        float targetPitch = 0.0f;
        for (int i = 0; i < numRamps; i++) {
            const Ramp &r = ramps[i];
            Vec3 d = rotateY(pos - Vec3(r.x, 0, r.z), -r.yaw);
            if (fabsf(d.x) <= r.w * 0.5f && d.z >= -r.len * 0.5f && d.z <= r.len * 0.5f) {
                float t = (d.z + r.len * 0.5f) / r.len;
                float ry = t * r.h;
                if (ry > groundY && pos.y >= ry - 0.8f) {
                    groundY = ry;
                    targetPitch = -atan2f(r.h, r.len);
                }
            }
        }

        if (pos.y <= groundY) {
            pos.y = groundY;
            if (vel.y < -0.15f) vel.y = -vel.y * 0.2f;
            else vel.y = 0.0f;
            onGround = true;
            pitch += (targetPitch - pitch) * 0.35f;
        } else {
            onGround = false;
            pitch += (clampf(-vel.y * 0.6f, -0.4f, 0.4f) - pitch) * 0.1f;
        }

        wheelSpin += fwdSpd * 0.45f;
    }

    void draw(Renderer3D &r) const {
        Vec3 fwd(sinf(yaw), 0, cosf(yaw));
        Vec3 rgt(cosf(yaw), 0, -sinf(yaw));
        Vec3 sp(pos.x, 0.03f, pos.z);
        r.drawQuad3D(sp - rgt * 1.0f - fwd * 1.9f, sp + rgt * 1.0f - fwd * 1.9f,
                     sp + rgt * 1.0f + fwd * 1.9f, sp - rgt * 1.0f + fwd * 1.9f, 0xFF1A281A, false);

        Vec3 wheelOffsets[4] = {
            Vec3(-0.92f, 0.32f,  1.25f), Vec3( 0.92f, 0.32f,  1.25f),
            Vec3(-0.92f, 0.32f, -1.25f), Vec3( 0.92f, 0.32f, -1.25f)
        };
        for (int i = 0; i < 4; i++) {
            float wyaw = yaw + ((i < 2) ? steerVis : 0.0f);
            Vec3 wp = pos + rotateY(wheelOffsets[i], yaw);
            r.drawBox(wp, Vec3(0.20f, 0.32f, 0.32f), wyaw, wheelSpin, 0xFF222228);
        }

        r.drawBox(pos + Vec3(0, 0.56f, 0), Vec3(0.95f, 0.28f, 1.95f), yaw, pitch, 0xFFE62828);
        Vec3 cabPos = pos + rotateY(Vec3(0, 0.98f, -0.15f), yaw);
        r.drawBox(cabPos, Vec3(0.76f, 0.22f, 0.95f), yaw, pitch, 0xFF243044);
        Vec3 stripePos = pos + rotateY(Vec3(0, 0.85f, 1.05f), yaw);
        r.drawBox(stripePos, Vec3(0.22f, 0.02f, 0.85f), yaw, pitch, 0xFFFFFFFF);
        Vec3 wingPos = pos + rotateY(Vec3(0, 1.05f, -1.78f), yaw);
        r.drawBox(wingPos, Vec3(0.92f, 0.06f, 0.22f), yaw, pitch, 0xFF1E1E24);

        u32 tailCol = braking ? 0xFFFF3333 : 0xFF881111;
        r.drawBox(pos + rotateY(Vec3(-0.65f, 0.62f, -1.96f), yaw), Vec3(0.22f, 0.10f, 0.04f), yaw, pitch, tailCol);
        r.drawBox(pos + rotateY(Vec3( 0.65f, 0.62f, -1.96f), yaw), Vec3(0.22f, 0.10f, 0.04f), yaw, pitch, tailCol);
        r.drawBox(pos + rotateY(Vec3(-0.65f, 0.58f, 1.96f), yaw), Vec3(0.20f, 0.10f, 0.04f), yaw, pitch, 0xFFFFFFBB);
        r.drawBox(pos + rotateY(Vec3( 0.65f, 0.58f, 1.96f), yaw), Vec3(0.20f, 0.10f, 0.04f), yaw, pitch, 0xFFFFFFBB);
    }
};
static const Ramp ramps[3] = {
    {  38.0f, -45.0f, 8.0f, 14.0f, 2.8f,  1.5708f },
    { -30.0f,  45.0f, 8.0f, 14.0f, 2.8f, -1.5708f },
    {   0.0f,   0.0f, 9.0f, 15.0f, 3.4f,  0.0f    }
};

static void drawTrackAndWorld(Renderer3D &r) {
    const u32 ASPHALT = 0xFF3A3C44;
    const u32 STRIPE  = 0xFFEEEEEE;
    const u32 CURB_R  = 0xFFDD3333;
    const u32 CURB_W  = 0xFFEEEEEE;

    for (int side = -1; side <= 1; side += 2) {
        float cz = side * 45.0f;
        for (int x = -60; x < 60; x += 15) {
            r.drawQuad3D(Vec3(x, 0.01f, cz - 7), Vec3(x + 15, 0.01f, cz - 7),
                         Vec3(x + 15, 0.01f, cz + 7), Vec3(x, 0.01f, cz + 7), ASPHALT, false);
            r.drawQuad3D(Vec3(x + 3, 0.02f, cz - 0.3f), Vec3(x + 11, 0.02f, cz - 0.3f),
                         Vec3(x + 11, 0.02f, cz + 0.3f), Vec3(x + 3, 0.02f, cz + 0.3f), STRIPE, false);
            u32 cc = ((x / 15) & 1) ? CURB_R : CURB_W;
            r.drawQuad3D(Vec3(x, 0.02f, cz - 8.0f), Vec3(x + 15, 0.02f, cz - 8.0f),
                         Vec3(x + 15, 0.02f, cz - 7.0f), Vec3(x, 0.02f, cz - 7.0f), cc, false);
            r.drawQuad3D(Vec3(x, 0.02f, cz + 7.0f), Vec3(x + 15, 0.02f, cz + 7.0f),
                         Vec3(x + 15, 0.02f, cz + 8.0f), Vec3(x, 0.02f, cz + 8.0f), cc, false);
        }
    }

    for (int side = -1; side <= 1; side += 2) {
        float cx = side * 60.0f;
        for (int z = -52; z < 52; z += 13) {
            r.drawQuad3D(Vec3(cx - 7, 0.01f, z), Vec3(cx + 7, 0.01f, z),
                         Vec3(cx + 7, 0.01f, z + 13), Vec3(cx - 7, 0.01f, z + 13), ASPHALT, false);
            r.drawQuad3D(Vec3(cx - 0.3f, 0.02f, z + 3), Vec3(cx + 0.3f, 0.02f, z + 3),
                         Vec3(cx + 0.3f, 0.02f, z + 10), Vec3(cx - 0.3f, 0.02f, z + 10), STRIPE, false);
        }
    }

    r.drawQuad3D(Vec3(-22, 0.01f, -22), Vec3(22, 0.01f, -22),
                 Vec3(22, 0.01f, 22), Vec3(-22, 0.01f, 22), 0xFF454852, false);

    r.drawQuad3D(Vec3(10, 0.025f, -50), Vec3(18, 0.025f, -50),
                 Vec3(18, 0.025f, -40), Vec3(10, 0.025f, -40), 0xFF22EE66, false);

    r.drawBox(Vec3(0, 3.0f, -53.0f), Vec3(0.6f, 3.0f, 0.6f), 0, 0, 0xFFDDDDDD);
    r.drawBox(Vec3(0, 3.0f, -37.0f), Vec3(0.6f, 3.0f, 0.6f), 0, 0, 0xFFDDDDDD);
    r.drawBox(Vec3(0, 6.0f, -45.0f), Vec3(0.8f, 0.7f, 9.0f), 0, 0, 0xFFDD3333);

    for (int i = 0; i < 3; i++) {
        const Ramp &rm = ramps[i];
        Vec3 c(rm.x, 0, rm.z);
        Vec3 p0 = c + rotateY(Vec3(-rm.w * 0.5f, 0.03f, -rm.len * 0.5f), rm.yaw);
        Vec3 p1 = c + rotateY(Vec3( rm.w * 0.5f, 0.03f, -rm.len * 0.5f), rm.yaw);
        Vec3 p2 = c + rotateY(Vec3( rm.w * 0.5f, rm.h,     rm.len * 0.5f), rm.yaw);
        Vec3 p3 = c + rotateY(Vec3(-rm.w * 0.5f, rm.h,     rm.len * 0.5f), rm.yaw);
        Vec3 b2 = c + rotateY(Vec3( rm.w * 0.5f, 0.0f,     rm.len * 0.5f), rm.yaw);
        Vec3 b3 = c + rotateY(Vec3(-rm.w * 0.5f, 0.0f,     rm.len * 0.5f), rm.yaw);
        r.drawQuad3D(p0, p1, p2, p3, 0xFFFFAA22, true);
        r.drawQuad3D(p3, p2, b2, b3, 0xFFAA6611, true);
        r.drawTri3D(p0, p3, b3, 0xFFCC7711, true);
        r.drawTri3D(p1, b2, p2, 0xFFCC7711, true);
    }

    static const float bldgs[8][4] = {
        {-80, -60, 8, 16}, {80, -60, 9, 20}, {-80, 60, 10, 18}, {80, 60, 8, 22},
        {-25, -62, 6, 10}, {25, 62, 7, 14}, {-82, 0, 7, 15}, {82, 0, 7, 17}
    };
    static const u32 bCols[4] = { 0xFF667799, 0xFF887766, 0xFF556688, 0xFF778899 };
    for (int i = 0; i < 8; i++) {
        r.drawBox(Vec3(bldgs[i][0], bldgs[i][3] * 0.5f, bldgs[i][1]),
                  Vec3(bldgs[i][2], bldgs[i][3] * 0.5f, bldgs[i][2]), 0, 0, bCols[i & 3]);
    }

    for (int i = -1; i <= 1; i += 2) {
        for (int j = -1; j <= 1; j += 2) {
            float tx = i * 32.0f, tz = j * 22.0f;
            r.drawBox(Vec3(tx, 1.5f, tz), Vec3(0.5f, 1.5f, 0.5f), 0, 0, 0xFF6B4226);
            r.drawBox(Vec3(tx, 4.0f, tz), Vec3(2.0f, 1.8f, 2.0f), 0, 0, 0xFF288838);
        }
    }
}

static void presentFrame(u32 *fb) {
    int w = (int)res.width;
    int h = (int)res.height;
    for (int y = 0; y < h; y++) {
        int sy = (y * VH) / h;
        const u32 *src = &framebuf[sy * VW];
        u32 *dst = fb + y * w;
        for (int x = 0; x < w; x++) {
            dst[x] = src[(x * VW) / w];
        }
    }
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
        sysUtilCheckCallback();

        ioPadGetInfo(&padinfo);
        if (padinfo.status[0]) ioPadGetData(0, &paddata);

        car.update(&paddata, ramps, 3, smoke, MAX_SMOKE, smokeIdx);

        for (int i = 0; i < MAX_SMOKE; i++) {
            if (smoke[i].life > 0.0f) {
                smoke[i].pos = smoke[i].pos + smoke[i].vel;
                smoke[i].life -= 0.035f;
            }
        }

        Vec3 fwd(sinf(car.yaw), 0.0f, cosf(car.yaw));
        float camDist = (car.camMode == 0) ? 7.8f : (car.camMode == 1 ? 5.2f : 12.0f);
        float camHeight = (car.camMode == 0) ? 3.3f : (car.camMode == 1 ? 2.1f : 6.0f);

        Vec3 desiredPos = car.pos - fwd * camDist + Vec3(0, camHeight, 0);
        Vec3 desiredTarget = car.pos + fwd * 3.5f + Vec3(0, 1.1f, 0);
        smoothCamPos = smoothCamPos + (desiredPos - smoothCamPos) * 0.14f;
        smoothCamTarget = smoothCamTarget + (desiredTarget - smoothCamTarget) * 0.22f;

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

        float spdKmh = sqrtf(car.vel.x * car.vel.x + car.vel.z * car.vel.z) * 145.0f;
        char hud[48];
        std::snprintf(hud, sizeof(hud), "SPEED: %d KMH", (int)spdKmh);
        draw_hud_text(14, 12, 3, hud, 0xFFFFFFFF);
        if (car.drifting) {
            draw_hud_text(14, 34, 3, "DRIFTING", 0xFFFFCC33);
        }
        draw_hud_text(14, VH - 18, 2, "R2 OR X: GAS   L2: BRAKE   O: DRIFT   TRI: CAM", 0xFFDDDDDD);

        while (gcmGetFlipStatus() != 0) usleep(200);
        gcmResetFlipStatus();

        presentFrame(buffers[curr_fb]);

        gcmSetFlip(context, curr_fb);
        rsxFlushBuffer(context);
        gcmSetWaitFlip(context);

        curr_fb = !curr_fb;
    }

    ioPadEnd();
    return 0;
}
