// Waveshare RP2040-Touch-LCD-1.69 - full peripheral demo
// Display (ST7789V2) + Touch (CST816T) + IMU (QMI8658) + RTC (PCF85063) + Buzzer
//
// Three pages, cycled with the PWR button:
//   1. Analog clock (station-clock style)
//   2. Rolling accel/gyro graphs
//   3. Diagnostics (peripheral status, I2C health, uptime, loop rate)
//
// Rendering model: everything below the static header is composed into an
// off-screen 16-bit canvas (GFXcanvas16) in RAM, then blitted to the real
// display. This means:
//   - The physical screen only ever shows *completed* frames - no visible
//     "cleared but not yet redrawn" flash during graph/clock redraws.
//   - Fading touch dots can snapshot the exact pixels they're about to draw
//     over and restore them exactly once the fade finishes, instead of
//     assuming a black background (which was leaving artifacts wherever a
//     dot overlapped non-black content).
//
// Build: PlatformIO, framework = arduino, board_build.core = earlephilhower

#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

#include "board_pins.h"
#include "CST816T.h"
#include "QMI8658.h"
#include "PCF85063.h"

// Adafruit_ST77xx::setColRowStart() is `protected`, not public, in this
// library version - so it can't be called on a plain Adafruit_ST7789
// instance from outside the class. A derived class *can* call protected
// members, so this thin subclass just exposes it.
class ST7789_Custom : public Adafruit_ST7789 {
public:
    using Adafruit_ST7789::Adafruit_ST7789; // inherit constructors
    void setOffset(int8_t col, int8_t row) {
        setColRowStart(col, row);
    }
};

// --- Peripheral objects ---
ST7789_Custom tft(&SPI1, LCD_CS_PIN, LCD_DC_PIN, LCD_RST_PIN);

CST816T   touch(Wire1, TOUCH_I2C_ADDR, TOUCH_RST_PIN, TOUCH_INT_PIN);
QMI8658   imu(Wire1, IMU_I2C_ADDR);
PCF85063  rtc(Wire1, RTC_I2C_ADDR);

// --- Off-screen canvas covering everything below the static header ---
// The header (top 26px) never changes after boot, so it's drawn directly to
// the display once and left out of the canvas to save RAM.
const int16_t HEADER_H  = 26;
const int16_t CANVAS_H  = LCD_HEIGHT - HEADER_H; // 254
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

// --- Timers ---
uint32_t lastTouchPoll  = 0; // 60Hz
uint32_t lastImuSample  = 0; // 20Hz - feeds graphs + text readouts
uint32_t lastRtcRead    = 0; // 1Hz
uint32_t lastGraphDraw  = 0; // ~10Hz
uint32_t lastDiagUpdate = 0; // 2Hz
uint32_t lastFadeUpdate = 0; // ~30Hz
uint32_t lastClockDraw  = 0; // 1Hz

CST816Point   lastTouch;
uint8_t       lastActedGesture   = GESTURE_NONE;
uint32_t      lastGestureActionMs = 0;
const uint32_t GESTURE_COOLDOWN_MS = 400;
QMI8658Data   latestImu;
bool          latestImuOk = false;
bool          prevImuOk   = true; // for edge-triggered serial logging, not polling logic
RTCDateTime   latestRtc;
bool          latestRtcOk = false;
bool          prevRtcOk   = true;

// Diagnostics counters
uint16_t i2cRecoveryCount  = 0;
uint16_t pwrPressCount     = 0;
uint32_t loopCounter       = 0;
uint32_t loopsPerSecond    = 0;
uint32_t lastLoopRateCalc  = 0;

// ---------------- Compile-time RTC seeding ----------------
// TEMPORARY until an RTC backup battery is installed: without one, the
// PCF85063 loses time on every power cycle, so this re-seeds it from the
// firmware's own build timestamp (__DATE__/__TIME__, filled in by the
// compiler) every time you flash. Remove the seedRtcFromCompileTime() call
// in setup() once a battery is on the RTC battery header and the clock
// keeps real time across power cycles on its own.
int dayOfWeekSakamoto(int y, int m, int d) {
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7; // 0=Sunday..6=Saturday
}

bool seedRtcFromCompileTime() {
    static const char *monthNames = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char monStr[4] = { __DATE__[0], __DATE__[1], __DATE__[2], '\0' };
    const char *pos = strstr(monthNames, monStr);
    if (!pos) return false;
    int month = (pos - monthNames) / 3 + 1;

    int day  = atoi(__DATE__ + 4);
    int year = atoi(__DATE__ + 7);
    int hour = atoi(__TIME__);
    int minute = atoi(__TIME__ + 3);
    int second = atoi(__TIME__ + 6);

    RTCDateTime dt;
    dt.year = year; dt.month = month; dt.day = day;
    dt.hour = hour; dt.minute = minute; dt.second = second;
    dt.weekday = dayOfWeekSakamoto(year, month, day);

    bool ok = rtc.setDateTime(dt);
    if (ok) {
        Serial.print("RTC seeded from compile time: ");
        Serial.print(year); Serial.print('-'); Serial.print(month); Serial.print('-'); Serial.print(day);
        Serial.print(' '); Serial.print(hour); Serial.print(':'); Serial.print(minute); Serial.print(':'); Serial.println(second);
    }
    return ok;
}

// tone()'s built-in duration timer runs as an internal callback - under
// heavy interrupt/DMA load (e.g. large SPI canvas blits) there's a chance
// it misfires and leaves the pin oscillating. This tracks our own
// authoritative off-time and force-silences the pin from the main loop,
// independent of whatever the core's tone() implementation is doing
// internally.
uint32_t buzzerOffAt   = 0;
bool     buzzerActive  = false;

void beep(uint16_t freqHz, uint16_t durationMs) {
    noTone(BUZZER_PIN); // clear any previous tone state before starting a new one
    tone(BUZZER_PIN, freqHz, durationMs);
    buzzerOffAt  = millis() + durationMs;
    buzzerActive = true;
}

void serviceBuzzerWatchdog() {
    if (buzzerActive && (int32_t)(millis() - buzzerOffAt) >= 0) {
        noTone(BUZZER_PIN);
        digitalWrite(BUZZER_PIN, LOW);
        buzzerActive = false;
    }
}

void setBacklight(uint8_t brightness /* 0-255 */) {
    analogWrite(LCD_BL_PIN, brightness);
}

// ---------------- Backlight wake-on-motion / wrist-raise detection ----------------
// Two layers:
//  1. Any large, sudden reorientation ("rotate event") is a candidate.
//  2. It only counts as a deliberate "raise to look" if the device then
//     HOLDS that new orientation steady for a short window afterward -
//     this is what distinguishes it from continuous arm-swinging while
//     walking (which keeps rotating) or a brief knock/bump (which
//     rotates back immediately). This approach deliberately doesn't
//     assume which IMU axis faces the screen (unverified without the
//     board in hand) - it reacts to the rotate-then-settle *pattern*
//     instead of a fixed axis/angle threshold, so it should work
//     regardless of mounting orientation.
// Tuning: watch the diagnostics page isn't needed for this - if wake
// triggers too easily/rarely, adjust ROTATE_THRESHOLD_DEG below.
const float    ROTATE_THRESHOLD_DEG   = 35.0f;  // how much reorientation counts as a candidate
const float    SETTLE_CONFIRM_DEG     = 25.0f;  // must still be roughly this rotated when confirming (allows a little settle-in drift)
const uint32_t SETTLE_CHECK_MS        = 300;    // delay before confirming it was a hold, not a bump
const float    REF_EMA_ALPHA          = 0.02f;  // how fast the "resting orientation" reference adapts
const float    STABLE_JERK_DEG        = 3.0f;   // per-sample rotation below this = "stable enough to update reference"
const uint32_t BACKLIGHT_WAKE_MS      = 5000;   // how long the backlight stays on after any wake
const uint8_t  BACKLIGHT_ON_LEVEL     = 200;
const uint8_t  BACKLIGHT_IDLE_LEVEL   = 0;

float    refGx = 0, refGy = 0, refGz = 1;
float    prevGx = 0, prevGy = 0, prevGz = 1;
bool     gravityRefInit  = false;
bool     pendingWake     = false;
uint32_t pendingWakeAt   = 0;
uint32_t backlightWakeUntil = 0;
bool     backlightIsOn      = true; // starts on so boot/setup is visible

void wakeBacklight() {
    if (!backlightIsOn) setBacklight(BACKLIGHT_ON_LEVEL);
    backlightIsOn = true;
    backlightWakeUntil = millis() + BACKLIGHT_WAKE_MS;
}

float vectorAngleDeg(float ax, float ay, float az, float bx, float by, float bz) {
    float dot = ax * bx + ay * by + az * bz;
    if (dot > 1.0f) dot = 1.0f;
    if (dot < -1.0f) dot = -1.0f;
    return acosf(dot) * 180.0f / (float)M_PI;
}

// Feed one new accelerometer sample through the wrist-raise detector.
// Call this every IMU sample (the accel vector doesn't need to be
// perfectly gravity-only - small dynamic acceleration during a real
// wrist-raise is fine, this just needs the dominant direction).
void updateWristRaiseDetector(float ax, float ay, float az) {
    float mag = sqrtf(ax * ax + ay * ay + az * az);
    if (mag < 0.2f) return; // avoid divide-by-zero / garbage samples near freefall
    float gx = ax / mag, gy = ay / mag, gz = az / mag;

    if (!gravityRefInit) {
        refGx = prevGx = gx; refGy = prevGy = gy; refGz = prevGz = gz;
        gravityRefInit = true;
        return;
    }

    float perSampleJerkDeg = vectorAngleDeg(gx, gy, gz, prevGx, prevGy, prevGz);
    float angleFromRefDeg  = vectorAngleDeg(gx, gy, gz, refGx, refGy, refGz);

    if (!pendingWake && angleFromRefDeg > ROTATE_THRESHOLD_DEG) {
        pendingWake = true;
        pendingWakeAt = millis() + SETTLE_CHECK_MS;
    } else if (pendingWake && (int32_t)(millis() - pendingWakeAt) >= 0) {
        if (angleFromRefDeg > SETTLE_CONFIRM_DEG) {
            wakeBacklight();
            // Adopt the new held orientation as the reference immediately,
            // so we don't re-trigger repeatedly while still holding it up.
            refGx = gx; refGy = gy; refGz = gz;
        }
        pendingWake = false;
    }

    // Slowly track the resting orientation while stable and not mid-check,
    // so "resting" always means wherever it's been held steady recently
    // (arm down OR arm already raised and left there), not just the
    // orientation at boot.
    if (!pendingWake && perSampleJerkDeg < STABLE_JERK_DEG) {
        refGx = refGx * (1.0f - REF_EMA_ALPHA) + gx * REF_EMA_ALPHA;
        refGy = refGy * (1.0f - REF_EMA_ALPHA) + gy * REF_EMA_ALPHA;
        refGz = refGz * (1.0f - REF_EMA_ALPHA) + gz * REF_EMA_ALPHA;
        float refMag = sqrtf(refGx * refGx + refGy * refGy + refGz * refGz);
        if (refMag > 0.01f) { refGx /= refMag; refGy /= refMag; refGz /= refMag; }
    }

    prevGx = gx; prevGy = gy; prevGz = gz;
}

void serviceBacklightWake() {
    if (backlightIsOn && (int32_t)(millis() - backlightWakeUntil) >= 0) {
        setBacklight(BACKLIGHT_IDLE_LEVEL);
        backlightIsOn = false;
    }
}

// Opaque text only erases pixels under the glyphs it actually draws (into
// the canvas). Padding every line to a fixed width prevents a shrinking
// value (e.g. "-1.23" -> "0.98") from leaving a stray leftover character.
void printPaddedLine(const char *s, uint8_t width = 38) {
    char buf[48];
    snprintf(buf, sizeof(buf), "%-*s", width, s);
    canvas.println(buf);
}

float readBatteryVoltage(uint16_t *rawOut = nullptr) {
    uint16_t raw = analogRead(BAT_ADC_PIN);
    if (rawOut) *rawOut = raw;
    float pinVoltage = (raw / 4095.0f) * 3.3f;
    return pinVoltage; // TODO: multiply by your measured divider ratio for true VBAT
}

// ---------------- I2C bus recovery ----------------
uint8_t i2cFailStreak = 0;

void recoverI2CBus(uint8_t sdaPin, uint8_t sclPin) {
    pinMode(sdaPin, INPUT_PULLUP);
    pinMode(sclPin, OUTPUT);
    for (uint8_t i = 0; i < 9; i++) {
        if (digitalRead(sdaPin) == HIGH) break;
        digitalWrite(sclPin, LOW);
        delayMicroseconds(5);
        digitalWrite(sclPin, HIGH);
        delayMicroseconds(5);
    }
    pinMode(sclPin, INPUT_PULLUP);
}

void logEvent(const char *msg); // defined later, alongside the rest of the command/log system

void noteI2CResult(bool ok) {
    if (ok) {
        i2cFailStreak = 0;
        return;
    }
    if (++i2cFailStreak >= 2) { // was 4 - react sooner
        Serial.println("[I2C] Fault streak reached - running recovery...");
        logEvent("I2C fault streak - running recovery");
        recoverI2CBus(I2C_SDA_PIN, I2C_SCL_PIN);
        Wire1.end();
        Wire1.begin();
        Wire1.setClock(400000);
        Wire1.setTimeout(50); // see setup() comment - keeps a stuck transaction
                               // from blocking for seconds
        touch.reset(); // heavy multi-touch is the known trigger - give the
                        // touch chip itself a fresh internal state too, not
                        // just the bus
        // Also re-run full sensor init, not just restart the bus - if a
        // chip's own internal registers glitched (not just the bus), a
        // bus-only fix won't bring it back; this makes recovery actually
        // reprogram them again.
        bool imuReinit = imu.begin();
        bool rtcReinit = rtc.begin();
        Serial.print("[I2C] Recovery done. IMU reinit=");
        Serial.print(imuReinit ? "OK" : "FAIL");
        Serial.print(" RTC reinit=");
        Serial.println(rtcReinit ? "OK" : "FAIL");
        char msg[40];
        snprintf(msg, sizeof(msg), "Recovery done, IMU=%s RTC=%s", imuReinit ? "OK" : "FAIL", rtcReinit ? "OK" : "FAIL");
        logEvent(msg);
        i2cFailStreak = 0;
        i2cRecoveryCount++;
    }
}

// ---------------- Rolling accel/gyro graphs (canvas-local coordinates) ----------------
#define GRAPH_SAMPLES 80
float accelBuf[3][GRAPH_SAMPLES] = {{0}};
float gyroBuf[3][GRAPH_SAMPLES]  = {{0}};

const int16_t GRAPH_X       = 4;
const int16_t GRAPH_W       = LCD_WIDTH - 2 * GRAPH_X;
const int16_t ACCEL_GRAPH_Y = 18;  // canvas-local (was 44 absolute, minus HEADER_H)
const int16_t ACCEL_GRAPH_H = 100;
const int16_t GYRO_GRAPH_Y  = ACCEL_GRAPH_Y + ACCEL_GRAPH_H + 20;
const int16_t GYRO_GRAPH_H  = 100;
const float ACCEL_PLOT_RANGE_G  = 2.0f;
const float GYRO_PLOT_RANGE_DPS = 250.0f;

void pushSample(float buf[GRAPH_SAMPLES], float v) {
    memmove(&buf[0], &buf[1], (GRAPH_SAMPLES - 1) * sizeof(float));
    buf[GRAPH_SAMPLES - 1] = v;
}

int16_t plotY(float val, float range, int16_t y0, int16_t h) {
    if (val > range) val = range;
    if (val < -range) val = -range;
    return y0 + h / 2 - (int16_t)((val / range) * (h / 2 - 2));
}

// Composes the whole graph into the canvas first, then blits the finished
// result in one shot - the display never sees an intermediate "cleared"
// state, which is what caused the visible blackout before.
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

// ---------------- Fading touch markers ----------------
// Each dot snapshots the actual canvas pixels under it before drawing, and
// blends toward THAT saved background (not toward an assumed black) as it
// fades - so the final state is a pixel-exact restore, not a guess. Note:
// if the real content under a dot changes mid-fade (e.g. a graph redraw
// happens underneath it), the snapshot is stale for that one dot's
// lifetime - but the very next graph/clock/text redraw of that area will
// immediately overwrite it correctly, so it's a self-healing, sub-100ms
// visual glitch at worst rather than a permanent artifact.
#define MAX_FADE_DOTS 6
#define FADE_DURATION_MS 500
#define FADE_RADIUS 5
#define FADE_BOX (2 * FADE_RADIUS + 1)

struct FadeDot {
    int16_t x, y; // canvas-local
    uint32_t startedAt;
    bool active;
    uint16_t snapshot[FADE_BOX * FADE_BOX];
};
FadeDot fadeDots[MAX_FADE_DOTS];

void restoreFadeDot(FadeDot &d) {
    for (int8_t dy = -FADE_RADIUS; dy <= FADE_RADIUS; dy++) {
        for (int8_t dx = -FADE_RADIUS; dx <= FADE_RADIUS; dx++) {
            if (dx * dx + dy * dy > FADE_RADIUS * FADE_RADIUS) continue;
            int16_t px = d.x + dx, py = d.y + dy;
            if (px < 0 || px >= LCD_WIDTH || py < 0 || py >= CANVAS_H) continue;
            canvas.drawPixel(px, py, d.snapshot[(dy + FADE_RADIUS) * FADE_BOX + (dx + FADE_RADIUS)]);
        }
    }
    blitCanvasRows(d.y - FADE_RADIUS, d.y + FADE_RADIUS);
}

void addFadeDot(int16_t cx, int16_t cy) {
    static uint8_t nextSlot = 0;
    FadeDot &d = fadeDots[nextSlot];
    if (d.active) restoreFadeDot(d); // don't orphan a still-fading dot when its slot is reused
    d.x = cx; d.y = cy; d.startedAt = millis(); d.active = true;
    for (int8_t dy = -FADE_RADIUS; dy <= FADE_RADIUS; dy++) {
        for (int8_t dx = -FADE_RADIUS; dx <= FADE_RADIUS; dx++) {
            int16_t px = cx + dx, py = cy + dy;
            uint16_t bg = ST77XX_BLACK;
            if (px >= 0 && px < LCD_WIDTH && py >= 0 && py < CANVAS_H) bg = canvas.getPixel(px, py);
            d.snapshot[(dy + FADE_RADIUS) * FADE_BOX + (dx + FADE_RADIUS)] = bg;
        }
    }
    nextSlot = (nextSlot + 1) % MAX_FADE_DOTS;
}

uint16_t lerpColor565(uint16_t from, uint16_t to, float t) {
    uint8_t fr = (from >> 11) & 0x1F, fg = (from >> 5) & 0x3F, fb = from & 0x1F;
    uint8_t tr = (to >> 11) & 0x1F,   tg = (to >> 5) & 0x3F,   tb = to & 0x1F;
    uint8_t r = fr + (int16_t)((tr - fr) * t);
    uint8_t g = fg + (int16_t)((tg - fg) * t);
    uint8_t b = fb + (int16_t)((tb - fb) * t);
    return (r << 11) | (g << 5) | b;
}

void updateFadeDots() {
    uint32_t now = millis();
    for (uint8_t i = 0; i < MAX_FADE_DOTS; i++) {
        if (!fadeDots[i].active) continue;
        uint32_t elapsed = now - fadeDots[i].startedAt;
        if (elapsed >= FADE_DURATION_MS) {
            restoreFadeDot(fadeDots[i]); // exact pixel restore, not an assumed-black fill
            fadeDots[i].active = false;
            continue;
        }
        float t = (float)elapsed / FADE_DURATION_MS; // 0 = fresh yellow, 1 = fully restored
        for (int8_t dy = -FADE_RADIUS; dy <= FADE_RADIUS; dy++) {
            for (int8_t dx = -FADE_RADIUS; dx <= FADE_RADIUS; dx++) {
                if (dx * dx + dy * dy > FADE_RADIUS * FADE_RADIUS) continue;
                int16_t px = fadeDots[i].x + dx, py = fadeDots[i].y + dy;
                if (px < 0 || px >= LCD_WIDTH || py < 0 || py >= CANVAS_H) continue;
                uint16_t bg = fadeDots[i].snapshot[(dy + FADE_RADIUS) * FADE_BOX + (dx + FADE_RADIUS)];
                canvas.drawPixel(px, py, lerpColor565(ST77XX_YELLOW, bg, t));
            }
        }
        blitCanvasRows(fadeDots[i].y - FADE_RADIUS, fadeDots[i].y + FADE_RADIUS);
    }
}

// ---------------- Analog clock page (canvas-local coordinates) ----------------
// No date text row anymore - the clock now uses the freed-up space to be
// bigger instead.
const int16_t CLOCK_CX = LCD_WIDTH / 2;
const int16_t CLOCK_CY = 127; // canvas-local
const int16_t CLOCK_R  = 110;

bool clockFaceDrawn = false;

void clockPoint(float fraction, float length, int16_t &outX, int16_t &outY) {
    float angle = fraction * 2.0f * (float)M_PI; // 0 = 12 o'clock, increases clockwise
    outX = CLOCK_CX + (int16_t)(length * sinf(angle));
    outY = CLOCK_CY - (int16_t)(length * cosf(angle));
}

// Composes the full face+hands into the canvas, then blits once - same
// "no visible clear" benefit as the graph page.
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

void drawStaticUI() {
    tft.fillScreen(ST77XX_BLACK);
    tft.setTextSize(1);
    tft.setCursor(10, 10);
    tft.print("RP2040-Touch-LCD-1.69");
    tft.drawFastHLine(0, 24, LCD_WIDTH, ST77XX_WHITE);
}

// ---------------- Page switching (PWR button) ----------------
enum Page { PAGE_CLOCK = 0, PAGE_GRAPHS = 1, PAGE_DIAG = 2, PAGE_COUNT = 3 };
Page currentPage = PAGE_CLOCK;

int      pwrIdleLevel   = -1;
bool     pwrActive      = false;
uint32_t pwrPressStart  = 0;
uint32_t pwrLastEventMs = 0;
const uint32_t PWR_MIN_PRESS_MS = 15;
const uint32_t PWR_COOLDOWN_MS  = 250;

void switchToPage(Page p) {
    currentPage = p;
    canvas.fillScreen(ST77XX_BLACK);
    blitCanvasFull();
    lastGraphDraw  = 0;
    lastDiagUpdate = 0;
    lastClockDraw  = 0;
    clockFaceDrawn = false;
    // Any in-flight fade dots reference canvas content that's just been
    // wiped - drop them rather than let them restore stale pixels later.
    for (uint8_t i = 0; i < MAX_FADE_DOTS; i++) fadeDots[i].active = false;
    wakeBacklight();
    beep(1800, 25);
}

void advancePage() {
    currentPage = (Page)((currentPage + 1) % PAGE_COUNT);
    switchToPage(currentPage);
}

void previousPage() {
    currentPage = (Page)((currentPage + PAGE_COUNT - 1) % PAGE_COUNT);
    switchToPage(currentPage);
}

void checkPwrButton() {
    int state = digitalRead(PWR_SYS_OUT_PIN);
    if (pwrIdleLevel < 0) {
        pwrIdleLevel = state;
        return;
    }
    uint32_t now = millis();
    bool asserted = (state != pwrIdleLevel);

    if (asserted && !pwrActive) {
        pwrActive = true;
        pwrPressStart = now;
    } else if (!asserted && pwrActive) {
        pwrActive = false;
        uint32_t pressDur = now - pwrPressStart;
        if (pressDur >= PWR_MIN_PRESS_MS && (now - pwrLastEventMs) > PWR_COOLDOWN_MS) {
            pwrLastEventMs = now;
            pwrPressCount++;
            Serial.print("PWR button press detected, duration ms=");
            Serial.println(pressDur);
            advancePage();
        }
    }
}

// ---------------- Persistent event log ----------------
// Anything printed live is lost if no monitor was connected at the time -
// this keeps the last N events in RAM so `log` can retrieve history after
// connecting, regardless of when the events actually happened.
#define LOG_CAPACITY 20
struct LogEntry { uint32_t t; char msg[40]; };
LogEntry eventLog[LOG_CAPACITY];
uint8_t  logHead  = 0;
uint8_t  logCount = 0;

void logEvent(const char *msg) {
    LogEntry &e = eventLog[logHead];
    e.t = millis();
    strncpy(e.msg, msg, sizeof(e.msg) - 1);
    e.msg[sizeof(e.msg) - 1] = '\0';
    logHead = (logHead + 1) % LOG_CAPACITY;
    if (logCount < LOG_CAPACITY) logCount++;
}

// ---------------- Serial command interface ----------------
// Query/response instead of relying on catching a live stream at the right
// moment - type a command, get an answer, any time.
bool     streamStatus     = false;
uint32_t lastStreamPrint  = 0;
char     cmdBuf[32];
uint8_t  cmdLen           = 0;

void printStatus() {
    Serial.print("[status] t=");
    Serial.print(millis() / 1000);
    Serial.print("s page=");
    Serial.print((int)currentPage);
    Serial.print(" touch=");
    Serial.print(touch.irqAsserted() ? "irq" : "poll");
    Serial.print(" imu=");
    Serial.print(latestImuOk ? "ok" : "FAIL");
    Serial.print(" rtc=");
    Serial.print(latestRtcOk ? "ok" : "FAIL");
    Serial.print(" i2cRecoveries=");
    Serial.print(i2cRecoveryCount);
    Serial.print(" pwrPresses=");
    Serial.print(pwrPressCount);
    Serial.print(" loopsPerSec=");
    Serial.println(loopsPerSecond);
}

void printLog() {
    if (logCount == 0) {
        Serial.println("[log] (empty - no fault/recovery events recorded yet)");
        return;
    }
    Serial.print("[log] last ");
    Serial.print(logCount);
    Serial.println(" events, oldest first:");
    uint8_t start = (logCount < LOG_CAPACITY) ? 0 : logHead;
    for (uint8_t i = 0; i < logCount; i++) {
        uint8_t idx = (start + i) % LOG_CAPACITY;
        Serial.print("  t=");
        Serial.print(eventLog[idx].t);
        Serial.print("ms  ");
        Serial.println(eventLog[idx].msg);
    }
}

void printHelp() {
    Serial.println("Commands (case-sensitive, then press Enter):");
    Serial.println("  status      - one-shot status line");
    Serial.println("  log         - dump recorded fault/recovery history");
    Serial.println("  stream on   - print status at 5Hz until 'stream off'");
    Serial.println("  stream off  - stop streaming");
    Serial.println("  help        - this message");
}

void handleCommand(const char *cmd) {
    if (strcmp(cmd, "status") == 0) {
        printStatus();
    } else if (strcmp(cmd, "log") == 0 || strcmp(cmd, "faults") == 0) {
        printLog();
    } else if (strcmp(cmd, "stream on") == 0) {
        streamStatus = true;
        Serial.println("Streaming status at 5Hz. Send 'stream off' to stop.");
    } else if (strcmp(cmd, "stream off") == 0) {
        streamStatus = false;
        Serial.println("Streaming stopped.");
    } else if (strcmp(cmd, "help") == 0) {
        printHelp();
    } else {
        Serial.print("Unknown command: '");
        Serial.print(cmd);
        Serial.println("'");
        printHelp();
    }
}

void pollSerialCommands() {
    while (Serial.available()) {
        char c = Serial.read();
        if (c == '\n' || c == '\r') {
            if (cmdLen > 0) {
                cmdBuf[cmdLen] = '\0';
                handleCommand(cmdBuf);
                cmdLen = 0;
            }
        } else if (cmdLen < sizeof(cmdBuf) - 1) {
            cmdBuf[cmdLen++] = c;
        }
    }
}

void setup() {
    Serial.begin(115200);
    uint32_t serialWaitStart = millis();
    while (!Serial && (millis() - serialWaitStart) < 3000) {
        delay(10);
    }
    Serial.println("\nBooting RP2040-Touch-LCD-1.69 demo...");

    if (!canvas.getBuffer()) {
        Serial.println("[FATAL] Canvas allocation failed - out of RAM. Reduce CANVAS size.");
    }

    // --- Shared I2C bus for touch + IMU + RTC ---
    recoverI2CBus(I2C_SDA_PIN, I2C_SCL_PIN);
    Wire1.setSDA(I2C_SDA_PIN);
    Wire1.setSCL(I2C_SCL_PIN);
    Wire1.begin();
    Wire1.setClock(400000);
    // Without this, a stuck I2C transaction (e.g. the touch controller
    // stretching the clock during heavy multi-touch) can block for a couple
    // of SECONDS before the call finally gives up and returns failure - this
    // was the real cause of the "freeze" symptom, not something the
    // streak-based active recovery could react to, since it only runs
    // *after* a call returns. 50ms makes a stuck transaction fail fast
    // enough for that recovery logic to actually do its job.
    Wire1.setTimeout(50);

    // --- Display SPI ---
    SPI1.setSCK(LCD_SPI_SCK_PIN);
    SPI1.setTX(LCD_SPI_MOSI_PIN);

    pinMode(LCD_BL_PIN, OUTPUT);
    setBacklight(BACKLIGHT_ON_LEVEL);
    backlightIsOn = true;
    backlightWakeUntil = millis() + BACKLIGHT_WAKE_MS; // stays on to show boot, then follows normal wake rules

    tft.init(LCD_WIDTH, LCD_HEIGHT);
    tft.setRotation(0);
    tft.setOffset(LCD_COL_OFFSET, LCD_ROW_OFFSET);
    tft.setSPISpeed(24000000); // was 40MHz - lowered as an experiment: faster
                                 // edge rates on large canvas blits are a
                                 // plausible source of the buzzer-click
                                 // coupling. Raise back toward 40MHz if this
                                 // doesn't help and refresh speed matters more.
    tft.invertDisplay(true);
    Serial.println("Display initialized.");
    drawStaticUI();
    canvas.setTextColor(ST77XX_WHITE, ST77XX_BLACK); // opaque text within the canvas

    // --- Sensors ---
    if (touch.begin()) {
        Serial.println("Touch (CST816T): OK");
    } else {
        Serial.println("[WARN] CST816T touch controller not detected on I2C1");
    }
    if (imu.begin()) {
        Serial.println("IMU (QMI8658): OK");
    } else {
        Serial.println("[WARN] QMI8658 IMU not detected at 0x6B - try IMU_I2C_ADDR = 0x6A");
    }
    if (rtc.begin()) {
        Serial.println("RTC (PCF85063): OK");
        // TEMPORARY - see comment on seedRtcFromCompileTime(). Remove this
        // call once an RTC backup battery is installed.
        seedRtcFromCompileTime();
    } else {
        Serial.println("[WARN] PCF85063 RTC not detected on I2C1");
    }

    pinMode(BUZZER_PIN, OUTPUT);
    digitalWrite(BUZZER_PIN, LOW);
    beep(2000, 80); // startup chirp

    pinMode(PWR_SYS_EN_PIN, OUTPUT);
    digitalWrite(PWR_SYS_EN_PIN, HIGH);
    // Re-testing INPUT_PULLUP on its own this time (previously changed
    // alongside the IMU address fix, which caused a severe regression that
    // made it impossible to tell whether this specific change was fine).
    // Gives a clean idle-high state instead of floating.
    pinMode(PWR_SYS_OUT_PIN, INPUT_PULLUP);

    switchToPage(PAGE_CLOCK);

    Serial.println("Setup complete. Type 'help' + Enter in the serial monitor for commands.");
}

void loop() {
    uint32_t now = millis();
    loopCounter++;
    if (now - lastLoopRateCalc >= 1000) {
        loopsPerSecond = loopCounter;
        loopCounter = 0;
        lastLoopRateCalc = now;
    }

    checkPwrButton();
    serviceBuzzerWatchdog();
    serviceBacklightWake();
    pollSerialCommands();
    if (streamStatus && now - lastStreamPrint >= 200) { // 5Hz
        lastStreamPrint = now;
        printStatus();
    }

    // --- Touch (60Hz) ---
    if (now - lastTouchPoll >= 16) {
        lastTouchPoll = now;
        touch.read(lastTouch);
        if (lastTouch.touched) {
            // Flip to match the display's 180-degree-rotated touch frame,
            // then convert to canvas-local (subtract the header height).
            int16_t absX = LCD_WIDTH  - 1 - lastTouch.x;
            int16_t absY = LCD_HEIGHT - 1 - lastTouch.y;
            lastTouch.x = absX;
            lastTouch.y = absY;
            int16_t canvasY = absY - HEADER_H;
            if (canvasY >= 0 && canvasY < CANVAS_H) {
                addFadeDot(absX, canvasY);
            }
            wakeBacklight();
        }
        if (lastTouch.gesture == GESTURE_SINGLE_TAP) {
            beep(3000, 30);
        }

        // Swipe-to-switch-page. Edge-triggered against lastActedGesture so
        // a gesture value that stays latched across several polls only
        // fires once, not repeatedly; the cooldown is extra insurance.
        // Direction mapping is flipped (UP<->DOWN, LEFT<->RIGHT) to match
        // the same 180-degree touch/display rotation already applied to
        // point coordinates above - the chip reports swipe direction in
        // its own raw frame, not the rotated one. Untested which way this
        // actually feels right in practice - if page navigation goes the
        // opposite way from the physical swipe, flip the two switch cases
        // below.
        if (lastTouch.gesture != GESTURE_NONE) {
            if (lastTouch.gesture != lastActedGesture && (now - lastGestureActionMs) > GESTURE_COOLDOWN_MS) {
                switch (lastTouch.gesture) {
                    case GESTURE_SWIPE_LEFT:
                    case GESTURE_SWIPE_UP:
                        previousPage();
                        lastGestureActionMs = now;
                        break;
                    case GESTURE_SWIPE_RIGHT:
                    case GESTURE_SWIPE_DOWN:
                        advancePage();
                        lastGestureActionMs = now;
                        break;
                    default:
                        break;
                }
                lastActedGesture = lastTouch.gesture;
            }
        } else {
            lastActedGesture = GESTURE_NONE; // cleared - next real gesture can re-trigger
        }
    }

    // --- Touch-dot fade animation (~30Hz) ---
    if (now - lastFadeUpdate >= 33) {
        lastFadeUpdate = now;
        updateFadeDots();
    }

    // --- IMU sampling (20Hz) ---
    if (now - lastImuSample >= 50) {
        lastImuSample = now;
        latestImuOk = imu.read(latestImu);
        if (latestImuOk != prevImuOk) {
            Serial.print("[IMU] ");
            Serial.print(latestImuOk ? "recovered at t=" : "read failing, t=");
            Serial.println(now);
            logEvent(latestImuOk ? "IMU recovered" : "IMU read failing");
            prevImuOk = latestImuOk;
        }
        noteI2CResult(latestImuOk);
        if (latestImuOk) {
            pushSample(accelBuf[0], latestImu.ax);
            pushSample(accelBuf[1], latestImu.ay);
            pushSample(accelBuf[2], latestImu.az);
            pushSample(gyroBuf[0], latestImu.gx);
            pushSample(gyroBuf[1], latestImu.gy);
            pushSample(gyroBuf[2], latestImu.gz);
            updateWristRaiseDetector(latestImu.ax, latestImu.ay, latestImu.az);
        }
    }

    // --- RTC (1Hz) ---
    if (now - lastRtcRead >= 1000) {
        lastRtcRead = now;
        latestRtcOk = rtc.getDateTime(latestRtc);
        if (latestRtcOk != prevRtcOk) {
            Serial.print("[RTC] ");
            Serial.print(latestRtcOk ? "recovered at t=" : "read failing, t=");
            Serial.println(now);
            logEvent(latestRtcOk ? "RTC recovered" : "RTC read failing");
            prevRtcOk = latestRtcOk;
        }
        noteI2CResult(latestRtcOk);
    }

    // --- Page 1: analog clock ---
    if (currentPage == PAGE_CLOCK) {
        if (!clockFaceDrawn || now - lastClockDraw >= 1000) {
            lastClockDraw = now;
            drawClock(latestRtc, latestRtcOk);
        }
    }

    // --- Page 2: graphs (~10Hz redraw) ---
    if (currentPage == PAGE_GRAPHS && now - lastGraphDraw >= 100) {
        lastGraphDraw = now;
        drawGraph(ACCEL_GRAPH_Y, ACCEL_GRAPH_H, "Accel (g)  R=X G=Y C=Z", accelBuf, ACCEL_PLOT_RANGE_G);
        drawGraph(GYRO_GRAPH_Y, GYRO_GRAPH_H, "Gyro (dps) R=X G=Y C=Z", gyroBuf, GYRO_PLOT_RANGE_DPS);
    }

    // --- Page 3: diagnostics (2Hz) ---
    if (currentPage == PAGE_DIAG && now - lastDiagUpdate >= 500) {
        lastDiagUpdate = now;

        uint16_t batRaw;
        float batV = readBatteryVoltage(&batRaw);
        char line[48];

        canvas.setTextSize(1);

        canvas.setCursor(10, 8);
        snprintf(line, sizeof(line), "Touch: %s", touch.irqAsserted() ? "wired,ok" : "polling ok");
        printPaddedLine(line);

        canvas.setCursor(10, 21);
        snprintf(line, sizeof(line), "IMU: %s", latestImuOk ? "OK" : "FAIL");
        printPaddedLine(line);

        canvas.setCursor(10, 34);
        snprintf(line, sizeof(line), "RTC: %s", latestRtcOk ? "OK" : "FAIL");
        printPaddedLine(line);

        canvas.setCursor(10, 47);
        snprintf(line, sizeof(line), "I2C recoveries: %u", i2cRecoveryCount);
        printPaddedLine(line);

        canvas.setCursor(10, 60);
        snprintf(line, sizeof(line), "PWR presses: %u", pwrPressCount);
        printPaddedLine(line);

        canvas.setCursor(10, 73);
        snprintf(line, sizeof(line), "Loop rate: %lu /s", (unsigned long)loopsPerSecond);
        printPaddedLine(line);

        canvas.setCursor(10, 86);
        snprintf(line, sizeof(line), "Uptime: %lus", (unsigned long)(now / 1000));
        printPaddedLine(line);

        canvas.setCursor(10, 99);
        snprintf(line, sizeof(line), "Batt raw: %u (%.2fV pin)", batRaw, batV);
        printPaddedLine(line);

        canvas.setCursor(10, 112);
        if (lastTouch.touched) {
            snprintf(line, sizeof(line), "Touch xy: %3d,%3d", lastTouch.x, lastTouch.y);
        } else {
            snprintf(line, sizeof(line), "Touch xy: (none)");
        }
        printPaddedLine(line);

        int16_t bottomLine = 112;
#if defined(ARDUINO_ARCH_RP2040)
        canvas.setCursor(10, 125);
        snprintf(line, sizeof(line), "Free heap: %u B", rp2040.getFreeHeap());
        printPaddedLine(line);
        bottomLine = 125;
#endif
        blitCanvasRows(0, bottomLine + 12);
    }
}