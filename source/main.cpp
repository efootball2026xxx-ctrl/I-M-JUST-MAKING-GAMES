#include <cstdint>
#include <cmath>
#include <cstring>

static constexpr int MAP_W = 32;
static constexpr int MAP_H = 18;
static constexpr float TILE = 32.0f;
static constexpr float DT = 1.0f / 60.0f;

enum Tile : uint8_t {
    EMPTY = 0,
    SOLID,
    FAKE,        // disappears when player gets close
    SPIKE_OFF,   // harmless until triggered
    SPIKE_ON,    // deadly
    GOAL
};

struct Input {
    bool left = false;
    bool right = false;
    bool jump = false;
};

struct Game {
    Tile map[MAP_H][MAP_W];
    float px = 64.0f, py = 64.0f;
    float vx = 0.0f, vy = 0.0f;
    bool onGround = false;
    bool win = false;
    bool dead = false;
};

static bool isSolid(const Game& g, int tx, int ty) {
    if (tx < 0 || tx >= MAP_W || ty < 0 || ty >= MAP_H) return true;
    Tile t = g.map[ty][tx];
    return t == SOLID || t == FAKE;
}

static bool overlapsTile(float x, float y, float w, float h, int tx, int ty) {
    float rx = tx * TILE, ry = ty * TILE;
    return x < rx + TILE && x + w > rx &&
           y < ry + TILE && y + h > ry;
}

static void resetPlayer(Game& g) {
    g.px = 64.0f;
    g.py = 64.0f;
    g.vx = g.vy = 0.0f;
    g.dead = false;
    g.win = false;
}

static void updateTraps(Game& g) {
    // Simple proximity trigger: fake tiles vanish, spikes activate.
    for (int ty = 0; ty < MAP_H; ++ty) {
        for (int tx = 0; tx < MAP_W; ++tx) {
            Tile& t = g.map[ty][tx];
            float cx = tx * TILE;
            float cy = ty * TILE;

            if (t == FAKE) {
                if (std::fabs(g.px - cx) < TILE * 2.0f &&
                    std::fabs(g.py - cy) < TILE * 3.0f) {
                    t = EMPTY;
                }
            } else if (t == SPIKE_OFF) {
                if (g.px > cx - TILE * 1.5f) {
                    t = SPIKE_ON;
                }
            }
        }
    }
}

static void moveX(Game& g, float dx) {
    g.px += dx;
    const float w = 24.0f, h = 24.0f;

    int tx0 = int(std::floor(g.px / TILE));
    int tx1 = int(std::floor((g.px + w - 0.01f) / TILE));
    int ty0 = int(std::floor(g.py / TILE));
    int ty1 = int(std::floor((g.py + h - 0.01f) / TILE));

    for (int ty = ty0; ty <= ty1; ++ty) {
        for (int tx = tx0; tx <= tx1; ++tx) {
            if (!isSolid(g, tx, ty)) continue;
            if (dx > 0.0f) g.px = tx * TILE - w;
            else if (dx < 0.0f) g.px = (tx + 1) * TILE;
            g.vx = 0.0f;
            return;
        }
    }
}

static void moveY(Game& g, float dy) {
    g.py += dy;
    const float w = 24.0f, h = 24.0f;
    g.onGround = false;

    int tx0 = int(std::floor(g.px / TILE));
    int tx1 = int(std::floor((g.px + w - 0.01f) / TILE));
    int ty0 = int(std::floor(g.py / TILE));
    int ty1 = int(std::floor((g.py + h - 0.01f) / TILE));

    for (int ty = ty0; ty <= ty1; ++ty) {
        for (int tx = tx0; tx <= tx1; ++tx) {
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

static void update(Game& g, const Input& in) {
    if (g.win || g.dead) {
        // For prototype: auto-restart after death, or wait for input.
        if (g.dead) resetPlayer(g);
        return;
    }

    const float speed = 180.0f;
    const float gravity = 900.0f;
    const float jumpV = -360.0f;

    if (in.left)  g.vx = -speed;
    if (in.right) g.vx =  speed;
    if (!in.left && !in.right) g.vx = 0.0f;

    if (in.jump && g.onGround) {
        g.vy = jumpV;
        g.onGround = false;
    }

    g.vy += gravity * DT;
    if (g.vy > 600.0f) g.vy = 600.0f;

    moveX(g, g.vx * DT);
    moveY(g, g.vy * DT);

    updateTraps(g);

    // Check spikes/goal.
    const float w = 24.0f, h = 24.0f;
    for (int ty = 0; ty < MAP_H; ++ty) {
        for (int tx = 0; tx < MAP_W; ++tx) {
            Tile t = g.map[ty][tx];
            if (t == SPIKE_ON && overlapsTile(g.px, g.py, w, h, tx, ty)) {
                g.dead = true;
            } else if (t == GOAL && overlapsTile(g.px, g.py, w, h, tx, ty)) {
                g.win = true;
            }
        }
    }
}

// You implement this with PS3 GCM/RSX quads.
void render(const Game& g);
