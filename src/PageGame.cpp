#include "Globals.h"

// ---------------- Space Invaders ----------------
// A compact, simplified clone: one player bullet at a time, a fixed-size
// invader formation that marches side to side and steps down on each wall
// hit, speeding up as fewer invaders remain (classic Space Invaders
// pacing). Simplification worth knowing about: wall-bounce uses the
// original full formation width even after edge columns are wiped out
// (rather than recomputing a tighter bounding box each time) - visually
// harmless, just keeps the logic simple.

static const int16_t GAME_TOP    = 16;             // below the score line
static const int16_t GAME_BOTTOM = CANVAS_H - 14;   // leaves room for the control hint at the very bottom

static const uint8_t  INV_COLS   = 5;
static const uint8_t  INV_ROWS   = 3;
static const int16_t  INV_W      = 18;
static const int16_t  INV_H      = 10;
static const int16_t  INV_GAP_X  = 8;
static const int16_t  INV_GAP_Y  = 8;
static const int16_t  INV_GRID_W = INV_COLS * INV_W + (INV_COLS - 1) * INV_GAP_X;
static const int16_t  INV_START_Y = GAME_TOP + 6;
static const int16_t  INV_STEP_PX = 6;             // horizontal px per formation step

static const int16_t  PLAYER_W = 20;
static const int16_t  PLAYER_H = 8;
static const int16_t  PLAYER_Y = GAME_BOTTOM - PLAYER_H;
static const int16_t  PLAYER_STEP = 16;            // px moved per swipe

static const int16_t  BULLET_W = 2;
static const int16_t  BULLET_H = 6;
static const int16_t  BULLET_SPEED = 6;            // px per render tick

static const uint32_t RENDER_INTERVAL_MS   = 50;   // ~20Hz whole-game tick
static const uint32_t INVADER_STEP_MS_BASE = 500;  // slowest marching speed, at full formation
static const uint32_t GAME_OVER_PAUSE_MS   = 2500; // how long WIN/LOSE stays on screen before auto-restart

static bool     invaderAlive[INV_ROWS][INV_COLS];
static int16_t  invaderGridX, invaderGridY;
static int8_t   invaderDir = 1; // +1 = moving right, -1 = moving left
static uint32_t lastInvaderStep = 0;

static int16_t  playerX;
static bool     bulletActive = false;
static int16_t  bulletX = 0, bulletY = 0;

static uint16_t score = 0;
enum GameState { GAME_PLAYING, GAME_WON, GAME_LOST };
static GameState gameState = GAME_PLAYING;
static uint32_t  gameOverAt = 0;

static uint32_t lastRenderMs = 0;

static uint8_t countAliveInvaders() {
    uint8_t n = 0;
    for (uint8_t r = 0; r < INV_ROWS; r++)
        for (uint8_t c = 0; c < INV_COLS; c++)
            if (invaderAlive[r][c]) n++;
    return n;
}

void initGame() {
    for (uint8_t r = 0; r < INV_ROWS; r++)
        for (uint8_t c = 0; c < INV_COLS; c++)
            invaderAlive[r][c] = true;
    invaderGridX = (LCD_WIDTH - INV_GRID_W) / 2;
    invaderGridY = INV_START_Y;
    invaderDir = 1;
    lastInvaderStep = millis();

    playerX = (LCD_WIDTH - PLAYER_W) / 2;
    bulletActive = false;
    score = 0;
    gameState = GAME_PLAYING;
}

void gameMoveLeft() {
    if (gameState != GAME_PLAYING) return;
    playerX -= PLAYER_STEP;
    if (playerX < 0) playerX = 0;
}

void gameMoveRight() {
    if (gameState != GAME_PLAYING) return;
    playerX += PLAYER_STEP;
    if (playerX > LCD_WIDTH - PLAYER_W) playerX = LCD_WIDTH - PLAYER_W;
}

void gameFire() {
    if (gameState != GAME_PLAYING || bulletActive) return;
    bulletActive = true;
    bulletX = playerX + PLAYER_W / 2 - BULLET_W / 2;
    bulletY = PLAYER_Y - BULLET_H;
    beep(1200, 20);
}

static void updateGameLogic(uint32_t now) {
    if (gameState != GAME_PLAYING) {
        if (now - gameOverAt > GAME_OVER_PAUSE_MS) initGame();
        return;
    }

    // Bullet
    if (bulletActive) {
        bulletY -= BULLET_SPEED;
        if (bulletY < GAME_TOP) bulletActive = false;
    }

    // Invader formation march - speeds up as fewer remain
    uint8_t alive = countAliveInvaders();
    uint32_t stepInterval = INVADER_STEP_MS_BASE * (alive == 0 ? 1 : alive) / (INV_ROWS * INV_COLS) + 80;
    if (now - lastInvaderStep >= stepInterval) {
        lastInvaderStep = now;
        int16_t nextX = invaderGridX + invaderDir * INV_STEP_PX;
        bool hitWall = (nextX < 4) || (nextX + INV_GRID_W > LCD_WIDTH - 4);
        if (hitWall) {
            invaderDir = -invaderDir;
            invaderGridY += INV_H / 2 + 2; // step down
        } else {
            invaderGridX = nextX;
        }
        if (invaderGridY + INV_ROWS * (INV_H + INV_GAP_Y) >= PLAYER_Y) {
            gameState = GAME_LOST;
            gameOverAt = now;
            beep(200, 400);
        }
    }

    // Bullet-vs-invader collision
    if (bulletActive) {
        for (uint8_t r = 0; r < INV_ROWS && bulletActive; r++) {
            for (uint8_t c = 0; c < INV_COLS && bulletActive; c++) {
                if (!invaderAlive[r][c]) continue;
                int16_t ix = invaderGridX + c * (INV_W + INV_GAP_X);
                int16_t iy = invaderGridY + r * (INV_H + INV_GAP_Y);
                bool hit = bulletX + BULLET_W >= ix && bulletX <= ix + INV_W &&
                           bulletY <= iy + INV_H && bulletY + BULLET_H >= iy;
                if (hit) {
                    invaderAlive[r][c] = false;
                    bulletActive = false;
                    score++;
                    beep(2500, 15);
                }
            }
        }
        if (countAliveInvaders() == 0 && gameState == GAME_PLAYING) {
            gameState = GAME_WON;
            gameOverAt = now;
            beep(1000, 100);
        }
    }
}

static void drawGame() {
    canvas.fillRect(0, 0, LCD_WIDTH, CANVAS_H, ST77XX_BLACK);

    canvas.setCursor(4, 2);
    canvas.print("SCORE ");
    canvas.print(score);

    for (uint8_t r = 0; r < INV_ROWS; r++) {
        for (uint8_t c = 0; c < INV_COLS; c++) {
            if (!invaderAlive[r][c]) continue;
            int16_t ix = invaderGridX + c * (INV_W + INV_GAP_X);
            int16_t iy = invaderGridY + r * (INV_H + INV_GAP_Y);
            canvas.fillRect(ix, iy, INV_W, INV_H, ST77XX_GREEN);
            canvas.drawFastVLine(ix + 2, iy + INV_H, 2, ST77XX_GREEN);       // little "legs" for an alien silhouette
            canvas.drawFastVLine(ix + INV_W - 3, iy + INV_H, 2, ST77XX_GREEN);
        }
    }

    canvas.fillRect(playerX, PLAYER_Y, PLAYER_W, PLAYER_H, ST77XX_CYAN);
    canvas.fillRect(playerX + PLAYER_W / 2 - 2, PLAYER_Y - 4, 4, 4, ST77XX_CYAN); // turret

    if (bulletActive) {
        canvas.fillRect(bulletX, bulletY, BULLET_W, BULLET_H, ST77XX_YELLOW);
    }

    if (gameState == GAME_LOST) {
        canvas.setCursor(LCD_WIDTH / 2 - 30, CANVAS_H / 2 - 12);
        canvas.print("GAME OVER");
    } else if (gameState == GAME_WON) {
        canvas.setCursor(LCD_WIDTH / 2 - 27, CANVAS_H / 2 - 12);
        canvas.print("YOU WIN!");
    }

    canvas.setCursor(4, CANVAS_H - 10);
    canvas.print("swipe L/R move - PWR fire");

    blitCanvasFull();
}

void updateAndDrawGame(uint32_t now) {
    if (now - lastRenderMs < RENDER_INTERVAL_MS) return;
    lastRenderMs = now;
    updateGameLogic(now);
    drawGame();
}
