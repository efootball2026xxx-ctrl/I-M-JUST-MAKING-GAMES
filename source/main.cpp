/* Game 1: PONG — C++ with connected-controller input and smooth paddle motion. */
#include <stdint.h>
#include <stddef.h>
#include <tiny3d.h>
#include <io/pad.h>

#include "background_audio.h"

#define SCREEN_W       848
#define SCREEN_H       512

#define PADDLE_W       14
#define PADDLE_H       90
#define BALL_SIZE      14

#define LEFT_X         32
#define RIGHT_X        (SCREEN_W - 32 - PADDLE_W)

#define PLAYER_SPEED      13.0f
#define PLAYER_RESPONSE   0.45f
#define ANALOG_DEADZONE   25

#define CPU_SPEED      4.4f
#define WIN_SCORE      7

#define COLOR_BG       0xff101018u
#define COLOR_GRID     0xff3a3a48u
#define COLOR_WHITE    0xffffffffu
#define COLOR_CYAN     0xff00e5ffu
#define COLOR_ORANGE   0xffffaa00u
#define COLOR_P1_WIN   0xff00252cu
#define COLOR_P2_WIN   0xff302000u

typedef struct {
    float x;
    float y;
    float vx;
    float vy;
} Ball;

static void drawRect(float x, float y, float w, float h, uint32_t color)
{
    tiny3d_SetPolygon(TINY3D_QUADS);

    tiny3d_VertexPos(x, y, 0.0f);
    tiny3d_VertexColor(color);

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
        drawRect(
            250 + i * 22,
            20,
            14,
            14,
            i < playerScore ? COLOR_CYAN : COLOR_GRID
        );

        drawRect(
            584 - i * 22,
            20,
            14,
            14,
            i < cpuScore ? COLOR_ORANGE : COLOR_GRID
        );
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
    sys_ppu_thread_t audioThread;
    u64 audioThreadResult = 0;
    bool audioThreadStarted = false;
    char audioThreadName[] = "pong-audio";

    float playerY = SCREEN_H / 2.0f - PADDLE_H / 2.0f;
    float playerVelocity = 0.0f;
    float cpuY = SCREEN_H / 2.0f - PADDLE_H / 2.0f;

    int playerScore = 0;
    int cpuScore = 0;
    int winner = 0;

    tiny3d_Init(1024 * 1024);
    ioPadInit(7);

    g_audio_running = 1;
    if (sysThreadCreate(&audioThread, background_audio_thread, NULL,
                        1001, 0x10000, THREAD_JOINABLE,
                        audioThreadName) == 0) {
        audioThreadStarted = true;
    }

    resetBall(&ball, 1);

    padData lastPadData[MAX_PADS] = {};
    bool havePadData[MAX_PADS] = {};

    while (1) {
        padData pad = {0};
        padInfo info = {0};
        bool padConnected = false;

        /* Find the first connected controller */
        ioPadGetInfo(&info);

        for (int port = 0; port < MAX_PADS; port++) {
            if (!info.status[port]) {
                havePadData[port] = false;
                continue;
            }

            padData current = {0};
            if (ioPadGetData(port, &current) == 0) {
                /* PSL1GHT only fills padData when input changes. Keep the
                   last state between changes so held controls keep working. */
                if (current.len > 0) {
                    lastPadData[port] = current;
                    havePadData[port] = true;
                }
                pad = havePadData[port] ? lastPadData[port] : current;
                padConnected = true;
                break;
            }
        }

        if (pad.BTN_SELECT)
            break;

        /* START restarts the match */
        if (pad.BTN_START) {
            playerScore = 0;
            cpuScore = 0;
            winner = 0;

            playerY = SCREEN_H / 2.0f - PADDLE_H / 2.0f;
            playerVelocity = 0.0f;
            cpuY = playerY;

            resetBall(&ball, 1);
        }

        if (winner != 0) {
            /* X starts another match */
            if (pad.BTN_CROSS) {
                playerScore = 0;
                cpuScore = 0;
                winner = 0;

                playerY = SCREEN_H / 2.0f - PADDLE_H / 2.0f;
                playerVelocity = 0.0f;
                cpuY = playerY;

                resetBall(&ball, 1);
            }
        } else {
            /* Player movement with smooth acceleration and analog deadzone. */
            float targetVelocity = 0.0f;

            if (padConnected) {
                if (pad.BTN_UP) {
                    targetVelocity = -PLAYER_SPEED;
                } else if (pad.BTN_DOWN) {
                    targetVelocity = PLAYER_SPEED;
                } else {
                    const int stickY =
                        static_cast<int>(pad.ANA_L_V) - 128;

                    if (stickY > ANALOG_DEADZONE) {
                        float amount = static_cast<float>(
                            stickY - ANALOG_DEADZONE
                        ) / (127.0f - ANALOG_DEADZONE);
                        if (amount > 1.0f) amount = 1.0f;
                        targetVelocity = amount * PLAYER_SPEED;
                    } else if (stickY < -ANALOG_DEADZONE) {
                        float amount = static_cast<float>(
                            -stickY - ANALOG_DEADZONE
                        ) / (128.0f - ANALOG_DEADZONE);
                        if (amount > 1.0f) amount = 1.0f;
                        targetVelocity = -amount * PLAYER_SPEED;
                    }
                }
            }

            playerVelocity +=
                (targetVelocity - playerVelocity) * PLAYER_RESPONSE;
            if (playerVelocity > -0.01f && playerVelocity < 0.01f)
                playerVelocity = 0.0f;

            playerY += playerVelocity;
            if (playerY < 0.0f) {
                playerY = 0.0f;
                playerVelocity = 0.0f;
            }
            if (playerY > SCREEN_H - PADDLE_H) {
                playerY = SCREEN_H - PADDLE_H;
                playerVelocity = 0.0f;
            }

            /* CPU movement */
            {
                float cpuCenter = cpuY + PADDLE_H / 2.0f;

                float target = ball.vx > 0.0f
                    ? ball.y + BALL_SIZE / 2.0f
                    : SCREEN_H / 2.0f;

                if (cpuCenter < target - 8.0f)
                    cpuY += CPU_SPEED;
                else if (cpuCenter > target + 8.0f)
                    cpuY -= CPU_SPEED;

                if (cpuY < 0)
                    cpuY = 0;

                if (cpuY > SCREEN_H - PADDLE_H)
                    cpuY = SCREEN_H - PADDLE_H;
            }

            /* Ball movement */
            ball.x += ball.vx;
            ball.y += ball.vy;

            /* Ceiling collision */
            if (ball.y < 0) {
                ball.y = 0;
                ball.vy = -ball.vy;
            }

            /* Floor collision */
            if (ball.y + BALL_SIZE > SCREEN_H) {
                ball.y = SCREEN_H - BALL_SIZE;
                ball.vy = -ball.vy;
            }

            /* Player paddle collision */
            if (ball.vx < 0.0f &&
                ball.x <= LEFT_X + PADDLE_W &&
                ball.x + BALL_SIZE >= LEFT_X &&
                ball.y + BALL_SIZE >= playerY &&
                ball.y <= playerY + PADDLE_H) {

                float hitPosition;

                ball.x = LEFT_X + PADDLE_W;
                ball.vx = -ball.vx * 1.04f;

                if (ball.vx > 12.0f)
                    ball.vx = 12.0f;

                hitPosition =
                    (ball.y + BALL_SIZE / 2.0f) -
                    (playerY + PADDLE_H / 2.0f);

                ball.vy += hitPosition * 0.08f;

                if (ball.vy > 8.0f)
                    ball.vy = 8.0f;

                if (ball.vy < -8.0f)
                    ball.vy = -8.0f;
            }

            /* CPU paddle collision */
            if (ball.vx > 0.0f &&
                ball.x + BALL_SIZE >= RIGHT_X &&
                ball.x <= RIGHT_X + PADDLE_W &&
                ball.y + BALL_SIZE >= cpuY &&
                ball.y <= cpuY + PADDLE_H) {

                float hitPosition;

                ball.x = RIGHT_X - BALL_SIZE;
                ball.vx = -ball.vx * 1.04f;

                if (ball.vx < -12.0f)
                    ball.vx = -12.0f;

                hitPosition =
                    (ball.y + BALL_SIZE / 2.0f) -
                    (cpuY + PADDLE_H / 2.0f);

                ball.vy += hitPosition * 0.08f;

                if (ball.vy > 8.0f)
                    ball.vy = 8.0f;

                if (ball.vy < -8.0f)
                    ball.vy = -8.0f;
            }

            /* CPU scores */
            if (ball.x + BALL_SIZE < 0) {
                cpuScore++;
                resetBall(&ball, 1);

                if (cpuScore >= WIN_SCORE)
                    winner = 2;
            }

            /* Player scores */
            if (ball.x > SCREEN_W) {
                playerScore++;
                resetBall(&ball, -1);

                if (playerScore >= WIN_SCORE)
                    winner = 1;
            }
        }

        /* Rendering */
        if (winner == 1) {
            tiny3d_Clear(COLOR_P1_WIN, TINY3D_CLEAR_ALL);
        } else if (winner == 2) {
            tiny3d_Clear(COLOR_P2_WIN, TINY3D_CLEAR_ALL);
        } else {
            tiny3d_Clear(COLOR_BG, TINY3D_CLEAR_ALL);
        }

        tiny3d_Project2D();

        /* Center net */
        for (int y = 0; y < SCREEN_H; y += 32) {
            drawRect(
                SCREEN_W / 2 - 2,
                y,
                4,
                16,
                COLOR_GRID
            );
        }

        drawScores(playerScore, cpuScore);

        drawRect(
            LEFT_X,
            playerY,
            PADDLE_W,
            PADDLE_H,
            COLOR_CYAN
        );

        drawRect(
            RIGHT_X,
            cpuY,
            PADDLE_W,
            PADDLE_H,
            COLOR_ORANGE
        );

        drawRect(
            ball.x,
            ball.y,
            BALL_SIZE,
            BALL_SIZE,
            COLOR_WHITE
        );

        if (winner != 0) {
            drawTrophy(
                winner == 1 ? COLOR_CYAN : COLOR_ORANGE
            );
        }

        tiny3d_Flip();
    }

    g_audio_running = 0;
    if (audioThreadStarted)
        sysThreadJoin(audioThread, &audioThreadResult);

    ioPadEnd();
    return 0;
}