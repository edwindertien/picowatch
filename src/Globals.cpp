#include "Globals.h"

// --- Peripheral objects ---
ST7789_Custom tft(&SPI1, LCD_CS_PIN, LCD_DC_PIN, LCD_RST_PIN);
CST816T   touch(Wire1, TOUCH_I2C_ADDR, TOUCH_RST_PIN, TOUCH_INT_PIN);
QMI8658   imu(Wire1, IMU_I2C_ADDR);
PCF85063  rtc(Wire1, RTC_I2C_ADDR);

// --- Off-screen canvas ---
const int16_t HEADER_H = 26;
const int16_t CANVAS_H = LCD_HEIGHT - HEADER_H; // 254
GFXcanvas16 canvas(LCD_WIDTH, CANVAS_H);

// Blits canvas rows [y0..y1] (canvas-local, inclusive) to the real display.
void blitCanvasRows(int16_t y0, int16_t y1) {
    if (y0 < 0) y0 = 0;
    if (y1 > CANVAS_H - 1) y1 = CANVAS_H - 1;
    if (y1 < y0) return;
    int16_t rows = y1 - y0 + 1;
    tft.drawRGBBitmap(0, HEADER_H + y0, canvas.getBuffer() + (uint32_t)y0 * LCD_WIDTH, LCD_WIDTH, rows);
}

void blitCanvasFull() {
    blitCanvasRows(0, CANVAS_H - 1);
}

void drawStaticUI() {
    tft.fillScreen(ST77XX_BLACK);
    tft.setTextSize(1);
    tft.setCursor(10, 10);
    tft.print("RP2040-Touch-LCD-1.69");
    tft.drawFastHLine(0, 24, LCD_WIDTH, ST77XX_WHITE);
}

// Opaque text only erases pixels under the glyphs it actually draws (into
// the canvas). Padding every line to a fixed width prevents a shrinking
// value (e.g. "-1.23" -> "0.98") from leaving a stray leftover character.
void printPaddedLine(const char *s, uint8_t width) {
    char buf[48];
    snprintf(buf, sizeof(buf), "%-*s", width, s);
    canvas.println(buf);
}

float readBatteryVoltage(uint16_t *rawOut) {
    uint16_t raw = analogRead(BAT_ADC_PIN);
    if (rawOut) *rawOut = raw;
    float pinVoltage = (raw / 4095.0f) * 3.3f;
    return pinVoltage; // TODO: multiply by your measured divider ratio for true VBAT
}

// --- Pages ---
Page currentPage = PAGE_CLOCK;

// --- Sensor state ---
CST816Point lastTouch;
uint8_t     lastActedGesture    = GESTURE_NONE;
uint32_t    lastGestureActionMs = 0;

QMI8658Data latestImu;
bool        latestImuOk = false;
bool        prevImuOk   = true; // for edge-triggered serial logging, not polling logic
RTCDateTime latestRtc;
bool        latestRtcOk = false;
bool        prevRtcOk   = true;

// --- Diagnostics counters ---
uint16_t i2cRecoveryCount = 0;
uint16_t pwrPressCount    = 0;
uint32_t loopCounter      = 0;
uint32_t loopsPerSecond   = 0;
uint32_t lastLoopRateCalc = 0;

// --- Timers ---
uint32_t lastTouchPoll  = 0; // 60Hz
uint32_t lastImuSample  = 0; // 20Hz - feeds graphs + text readouts
uint32_t lastRtcRead    = 0; // 1Hz
uint32_t lastGraphDraw  = 0; // ~10Hz
uint32_t lastDiagUpdate = 0; // 2Hz
uint32_t lastFadeUpdate = 0; // ~30Hz
uint32_t lastClockDraw  = 0; // 1Hz
