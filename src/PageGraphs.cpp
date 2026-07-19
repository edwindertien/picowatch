#include "Globals.h"

float accelBuf[3][GRAPH_SAMPLES] = {{0}}; // [axis][sample], axis 0=X 1=Y 2=Z
float gyroBuf[3][GRAPH_SAMPLES]  = {{0}};

static const int16_t GRAPH_X       = 4;
static const int16_t GRAPH_W       = LCD_WIDTH - 2 * GRAPH_X;
static const int16_t ACCEL_GRAPH_Y = 18; // canvas-local
static const int16_t ACCEL_GRAPH_H = 100;
static const int16_t GYRO_GRAPH_Y  = ACCEL_GRAPH_Y + ACCEL_GRAPH_H + 20;
static const int16_t GYRO_GRAPH_H  = 100;
static const float ACCEL_PLOT_RANGE_G  = 2.0f;
static const float GYRO_PLOT_RANGE_DPS = 250.0f;

void pushSample(float buf[GRAPH_SAMPLES], float v) {
    memmove(&buf[0], &buf[1], (GRAPH_SAMPLES - 1) * sizeof(float));
    buf[GRAPH_SAMPLES - 1] = v;
}

static int16_t plotY(float val, float range, int16_t y0, int16_t h) {
    if (val > range) val = range;
    if (val < -range) val = -range;
    return y0 + h / 2 - (int16_t)((val / range) * (h / 2 - 2));
}

// Composes the whole graph into the canvas first, then blits the finished
// result in one shot - the display never sees an intermediate "cleared"
// state, which is what caused a visible blackout with the earlier
// draw-directly-to-display approach.
void drawGraph(int16_t y0, int16_t h, const char *label, float bufs[3][GRAPH_SAMPLES], float range) {
    canvas.fillRect(0, y0 - 10, LCD_WIDTH, h + 10, ST77XX_BLACK);
    canvas.setCursor(GRAPH_X, y0 - 9);
    canvas.print(label);
    canvas.drawFastHLine(GRAPH_X, y0 + h / 2, GRAPH_W, tft.color565(50, 50, 50));

    static const uint16_t colors[3] = { ST77XX_RED, ST77XX_GREEN, ST77XX_CYAN };
    for (uint8_t axis = 0; axis < 3; axis++) {
        for (int16_t i = 1; i < GRAPH_SAMPLES; i++) {
            int16_t x0 = GRAPH_X + (int32_t)(i - 1) * GRAPH_W / (GRAPH_SAMPLES - 1);
            int16_t x1 = GRAPH_X + (int32_t)i * GRAPH_W / (GRAPH_SAMPLES - 1);
            int16_t py0 = plotY(bufs[axis][i - 1], range, y0, h);
            int16_t py1 = plotY(bufs[axis][i], range, y0, h);
            canvas.drawLine(x0, py0, x1, py1, colors[axis]);
        }
    }
    blitCanvasRows(y0 - 10, y0 + h);
}

// Convenience wrapper used by main.cpp's loop() so it doesn't need to know
// the layout constants (Y positions, heights, ranges) - just call this.
void drawGraphsPage() {
    drawGraph(ACCEL_GRAPH_Y, ACCEL_GRAPH_H, "Accel (g)  R=X G=Y C=Z", accelBuf, ACCEL_PLOT_RANGE_G);
    drawGraph(GYRO_GRAPH_Y, GYRO_GRAPH_H, "Gyro (dps) R=X G=Y C=Z", gyroBuf, GYRO_PLOT_RANGE_DPS);
}
