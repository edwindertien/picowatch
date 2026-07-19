#include "Globals.h"

// No date text row - the clock uses the full content area to be as large
// as possible.
static const int16_t CLOCK_CX = LCD_WIDTH / 2;
static const int16_t CLOCK_CY = 127; // canvas-local
static const int16_t CLOCK_R  = 110;

bool clockFaceDrawn = false;

static void clockPoint(float fraction, float length, int16_t &outX, int16_t &outY) {
    float angle = fraction * 2.0f * (float)M_PI; // 0 = 12 o'clock, increases clockwise
    outX = CLOCK_CX + (int16_t)(length * sinf(angle));
    outY = CLOCK_CY - (int16_t)(length * cosf(angle));
}

// Composes the full face+hands into the canvas, then blits once - the
// display never sees an intermediate "cleared" state.
void drawClock(const RTCDateTime &dt, bool rtcOk) {
    canvas.fillRect(0, 0, LCD_WIDTH, CANVAS_H, ST77XX_BLACK);
    canvas.drawCircle(CLOCK_CX, CLOCK_CY, CLOCK_R, ST77XX_WHITE);
    canvas.drawCircle(CLOCK_CX, CLOCK_CY, CLOCK_R - 1, ST77XX_WHITE);
    for (uint8_t i = 0; i < 12; i++) {
        float frac = i / 12.0f;
        int16_t ox, oy, ix, iy;
        bool major = (i % 3 == 0);
        clockPoint(frac, CLOCK_R - 2, ox, oy);
        clockPoint(frac, CLOCK_R - (major ? 12 : 7), ix, iy);
        canvas.drawLine(ox, oy, ix, iy, major ? ST77XX_WHITE : tft.color565(120, 120, 120));
    }

    if (rtcOk) {
        float hourFrac = (((dt.hour % 12) + dt.minute / 60.0f)) / 12.0f;
        float minFrac  = (dt.minute + dt.second / 60.0f) / 60.0f;
        float secFrac  = dt.second / 60.0f;

        int16_t hx, hy, mx, my, sx, sy;
        clockPoint(hourFrac, CLOCK_R * 0.5f, hx, hy);
        clockPoint(minFrac,  CLOCK_R * 0.78f, mx, my);
        clockPoint(secFrac,  CLOCK_R * 0.88f, sx, sy);

        canvas.drawLine(CLOCK_CX, CLOCK_CY, hx, hy, ST77XX_WHITE);
        canvas.drawLine(CLOCK_CX - 1, CLOCK_CY, hx - 1, hy, ST77XX_WHITE); // slightly thicker hour hand
        canvas.drawLine(CLOCK_CX, CLOCK_CY, mx, my, ST77XX_WHITE);
        canvas.drawLine(CLOCK_CX, CLOCK_CY, sx, sy, ST77XX_RED);
    } else {
        canvas.setCursor(CLOCK_CX - 42, CLOCK_CY - 4);
        canvas.print("RTC unavailable");
    }
    canvas.fillCircle(CLOCK_CX, CLOCK_CY, 3, ST77XX_WHITE);

    blitCanvasFull();
    clockFaceDrawn = true;
}
