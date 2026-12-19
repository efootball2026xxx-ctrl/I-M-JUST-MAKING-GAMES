#include <stdint.h>
#include <tiny3d.h>
#include <io/pad.h>

/* Game 1: Pong — lightweight Tiny3D/RSX arcade game for PS3. */
#define SCREEN_W       848
#define SCREEN_H       512
#define PADDLE_W       14
#define PADDLE_H       90
#define BALL_SIZE      14
#define LEFT_X         32
#define RIGHT_X        (SCREEN_W - 32 - PADDLE_W)
#define PLAYER_SPEED   7.0f
#define CPU_SPEED      4.4f
#define WIN_SCORE      7

#define COLOR_BG       0xff101018u
#define COLOR_GRID     0xff3a3a48u
#define COLOR_WHITE    0xffffffffu
#define COLOR_CYAN     0xff00e5ffu
#define COLOR_ORANGE   0xffffaa00u
#define COLOR_P1_WIN   0xff00252cu
#define COLOR_P2_WIN   0xff302000u

typedef struct { float x, y, vx, vy; } Ball;

static void drawRect(float x, float y, float w, float h, uint32_t color)
{
    tiny3d_SetPolygon(TINY3D_QUADS);
    tiny3d_VertexPos(x, y, 0.0f); tiny3d_VertexColor(color);
    tiny3d_VertexPos(x + w, y, 0.0f);
    tiny3d_VertexPos(x + w, y + h, 0.0f);
    tiny3d_VertexPos(x, y + h, 0.0f);
    tiny3d_End();
}

static void resetBall(Ball *ball, int direction)
{
    ball->x = SCREEN_W / 2.0f - BALL_SIZE / 2.0f;
    ball->y = SCREEN_H / 2.0f - BALL_SIZE / 2.0f;
    ball->vx = 6.0f * direction;
    ball->vy = direction > 0 ? 3.0f : -3.0f;
}

static void drawScores(int playerScore, int cpuScore)
{
    int i;
    for (i = 0; i < WIN_SCORE; i++) {
        drawRect(250 + i * 22, 20, 14, 14,
                 i < playerScore ? COLOR_CYAN : COLOR_GRID);
        drawRect(584 - i * 22, 20, 14, 14,
                 i < cpuScore ? COLOR_ORANGE : COLOR_GRID);
    }
}

static void drawTrophy(uint32_t color)
{
    drawRect(374, 175, 100, 70, color);
    drawRect(350, 185, 24, 45, color);
    drawRect(474, 185, 24, 45, color);
    drawRect(414, 245, 20, 55, color);
    drawRect(384, 300, 80, 20, color);
}

int main(void)
{
    Ball ball;
    float playerY = SCREEN_H / 2.0f - PADDLE_H / 2.0f;
    float cpuY = playerY;
    int playerScore = 0, cpuScore = 0, winner = 0;

    tiny3d_Init(1024 * 1024);
    ioPadInit(7);
    resetBall(&ball, 1);

    while (1) {
        padData pad = {0};
        ioPadGetData(0, &pad);
        if (pad.BTN_SELECT) break;

        if (pad.BTN_START || (winner && pad.BTN_CROSS)) {
            playerScore = cpuScore = winner = 0;
            playerY = cpuY = SCREEN_H / 2.0f - PADDLE_H / 2.0f;
            resetBall(&ball, 1);
        }

        if (!winner) {
            if (pad.BTN_UP) playerY -= PLAYER_SPEED;
            if (pad.BTN_DOWN) playerY += PLAYER_SPEED;
            if (playerY < 0) playerY = 0;
            if (playerY > SCREEN_H - PADDLE_H) playerY = SCREEN_H - PADDLE_H;

            {
                float center = cpuY + PADDLE_H / 2.0f;
                float target = ball.vx > 0.0f
                    ? ball.y + BALL_SIZE / 2.0f : SCREEN_H / 2.0f;
                if (center < target - 8.0f) cpuY += CPU_SPEED;
                else if (center > target + 8.0f) cpuY -= CPU_SPEED;
                if (cpuY < 0) cpuY = 0;
                if (cpuY > SCREEN_H - PADDLE_H) cpuY = SCREEN_H - PADDLE_H;
            }

            ball.x += ball.vx;
            ball.y += ball.vy;
            if (ball.y < 0) { ball.y = 0; ball.vy = -ball.vy; }
            if (ball.y + BALL_SIZE > SCREEN_H) {
                ball.y = SCREEN_H - BALL_SIZE; ball.vy = -ball.vy;
            }

            if (ball.vx < 0.0f && ball.x <= LEFT_X + PADDLE_W &&
                ball.x + BALL_SIZE >= LEFT_X &&
                ball.y + BALL_SIZE >= playerY && ball.y <= playerY + PADDLE_H) {
                float hit;
                ball.x = LEFT_X + PADDLE_W;
                ball.vx = -ball.vx * 1.04f;
                if (ball.vx > 12.0f) ball.vx = 12.0f;
                hit = (ball.y + BALL_SIZE / 2.0f) - (playerY + PADDLE_H / 2.0f);
                ball.vy += hit * 0.08f;
                if (ball.vy > 8.0f) ball.vy = 8.0f;
                if (ball.vy < -8.0f) ball.vy = -8.0f;
            }

            if (ball.vx > 0.0f && ball.x + BALL_SIZE >= RIGHT_X &&
                ball.x <= RIGHT_X + PADDLE_W &&
                ball.y + BALL_SIZE >= cpuY && ball.y <= cpuY + PADDLE_H) {
                float hit;
                ball.x = RIGHT_X - BALL_SIZE;
                ball.vx = -ball.vx * 1.04f;
                if (ball.vx < -12.0f) ball.vx = -12.0f;
                hit = (ball.y + BALL_SIZE / 2.0f) - (cpuY + PADDLE_H / 2.0f);
                ball.vy += hit * 0.08f;
                if (ball.vy > 8.0f) ball.vy = 8.0f;
                if (ball.vy < -8.0f) ball.vy = -8.0f;
            }

            if (ball.x + BALL_SIZE < 0) {
                cpuScore++; resetBall(&ball, 1);
                if (cpuScore >= WIN_SCORE) winner = 2;
            }
            if (ball.x > SCREEN_W) {
                playerScore++; resetBall(&ball, -1);
                if (playerScore >= WIN_SCORE) winner = 1;
            }
        }

        if (winner == 1) tiny3d_Clear(COLOR_P1_WIN, TINY3D_CLEAR_ALL);
        else if (winner == 2) tiny3d_Clear(COLOR_P2_WIN, TINY3D_CLEAR_ALL);
        else tiny3d_Clear(COLOR_BG, TINY3D_CLEAR_ALL);

        tiny3d_Project2D();
        {
            int y;
            for (y = 0; y < SCREEN_H; y += 32)
                drawRect(SCREEN_W / 2 - 2, y, 4, 16, COLOR_GRID);
        }
        drawScores(playerScore, cpuScore);
        drawRect(LEFT_X, playerY, PADDLE_W, PADDLE_H, COLOR_CYAN);
        drawRect(RIGHT_X, cpuY, PADDLE_W, PADDLE_H, COLOR_ORANGE);
        drawRect(ball.x, ball.y, BALL_SIZE, BALL_SIZE, COLOR_WHITE);
        if (winner) drawTrophy(winner == 1 ? COLOR_CYAN : COLOR_ORANGE);
        tiny3d_Flip();
    }

    ioPadEnd();
    return 0;
}
