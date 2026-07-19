// Shared declarations for the RP2040-Touch-LCD-1.69 firmware.
//
// This project is split by concern into one .cpp per module (Buzzer,
// Backlight, I2CRecovery, TouchFade, PageClock, PageGraphs, PageDiag,
// PageManager, RtcSeed, SerialCommands) plus Globals.cpp for shared state
// and main.cpp for just setup()/loop(). Every module includes this header
// as its contract with the rest of the firmware - peripheral objects,
// shared mutable state (as `extern`), and function prototypes live here;
// each module's own .cpp defines/implements only what belongs to it.
//
// Small `const` tuning values (thresholds, durations, colors) are defined
// directly in this header rather than declared `extern` - each .cpp that
// includes this gets its own identical copy, which is harmless for a
// constant and avoids needing a matching definition elsewhere.
#pragma once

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

// ---------------- Display ----------------
// Adafruit_ST77xx::setColRowStart() is `protected`, not public, in this
// library version - so it can't be called on a plain Adafruit_ST7789
// instance from outside the class. A derived class *can* call protected
// members, so this thin subclass just exposes it. Defined here (not in a
// .cpp) so every module that touches `tft` agrees on its exact type -
// declaring `extern Adafruit_ST7789 tft` in one file while defining
// `ST7789_Custom tft` in another would be an ODR violation.
class ST7789_Custom : public Adafruit_ST7789 {
public:
    using Adafruit_ST7789::Adafruit_ST7789; // inherit constructors
    void setOffset(int8_t col, int8_t row) {
        setColRowStart(col, row);
    }
};

extern ST7789_Custom tft;
extern CST816T   touch;
extern QMI8658   imu;
extern PCF85063  rtc;

// Off-screen canvas covering everything below the static header (the
// header never changes after boot, so it's drawn directly to the display
// once and left out of the canvas to save RAM).
extern const int16_t HEADER_H;
extern const int16_t CANVAS_H;
extern GFXcanvas16 canvas;

void blitCanvasRows(int16_t y0, int16_t y1); // canvas-local rows, inclusive
void blitCanvasFull();
void drawStaticUI();
void printPaddedLine(const char *s, uint8_t width = 38);
float readBatteryVoltage(uint16_t *rawOut = nullptr);

// ---------------- Pages ----------------
enum Page { PAGE_CLOCK = 0, PAGE_GRAPHS = 1, PAGE_DIAG = 2, PAGE_GAME = 3, PAGE_COUNT = 4 };
extern Page currentPage;

void switchToPage(Page p);
void advancePage();
void previousPage();
void checkPwrButton();

// Page 1: analog clock (PageClock.cpp)
extern bool clockFaceDrawn;
void drawClock(const RTCDateTime &dt, bool rtcOk);

// Page 2: rolling accel/gyro graphs (PageGraphs.cpp)
#define GRAPH_SAMPLES 80
extern float accelBuf[3][GRAPH_SAMPLES];
extern float gyroBuf[3][GRAPH_SAMPLES];
void pushSample(float buf[GRAPH_SAMPLES], float v);
void drawGraph(int16_t y0, int16_t h, const char *label, float bufs[3][GRAPH_SAMPLES], float range);
void drawGraphsPage(); // draws both accel + gyro graphs using this module's own layout constants

// Page 3: diagnostics (PageDiag.cpp)
void drawDiagnostics(uint32_t now);

// Page 4: Space Invaders (PageGame.cpp)
// Controls (see main.cpp's gesture dispatch and PageManager.cpp's
// checkPwrButton): swipe left/right moves the ship, PWR button fires.
// Swipe up/down always switches pages, on every page including this one -
// left/right and PWR are freed up from page-switching duty specifically so
// this page can use them as game controls.
void initGame();          // called by switchToPage() when entering this page
void updateAndDrawGame(uint32_t now); // call every loop() iteration while on this page - it rate-limits itself internally
void gameMoveLeft();
void gameMoveRight();
void gameFire();

// ---------------- Sensor state (updated in main.cpp's loop(), read everywhere) ----------------
extern CST816Point lastTouch;
extern uint8_t     lastActedGesture;
extern uint32_t    lastGestureActionMs;
const uint32_t GESTURE_COOLDOWN_MS = 400;

extern QMI8658Data latestImu;
extern bool        latestImuOk;
extern bool        prevImuOk;
extern RTCDateTime latestRtc;
extern bool        latestRtcOk;
extern bool        prevRtcOk;

// ---------------- Diagnostics counters ----------------
extern uint16_t i2cRecoveryCount;
extern uint16_t pwrPressCount;
extern uint32_t loopCounter;
extern uint32_t loopsPerSecond;
extern uint32_t lastLoopRateCalc;

// ---------------- Timers (all owned/advanced in main.cpp's loop()) ----------------
extern uint32_t lastTouchPoll;
extern uint32_t lastImuSample;
extern uint32_t lastRtcRead;
extern uint32_t lastGraphDraw;
extern uint32_t lastDiagUpdate;
extern uint32_t lastFadeUpdate;
extern uint32_t lastClockDraw;

// ---------------- Buzzer (Buzzer.cpp) ----------------
void beep(uint16_t freqHz, uint16_t durationMs);
void serviceBuzzerWatchdog();

// ---------------- Backlight / wrist-raise detection (Backlight.cpp) ----------------
const uint32_t BACKLIGHT_WAKE_MS    = 5000; // how long the backlight stays on after any wake
const uint8_t  BACKLIGHT_ON_LEVEL   = 200;
const uint8_t  BACKLIGHT_IDLE_LEVEL = 0;
extern bool backlightIsOn;

void setBacklight(uint8_t brightness /* 0-255 */);
void wakeBacklight();
void updateWristRaiseDetector(float ax, float ay, float az);
void serviceBacklightWake();

// ---------------- I2C fault recovery (I2CRecovery.cpp) ----------------
void recoverI2CBus(uint8_t sdaPin, uint8_t sclPin);
void noteI2CResult(bool ok);

// ---------------- Fading touch markers (TouchFade.cpp) ----------------
#define MAX_FADE_DOTS 6
struct FadeDot {
    int16_t x, y; // canvas-local
    uint32_t startedAt;
    bool active;
    uint16_t snapshot[121]; // (2*FADE_RADIUS+1)^2, see TouchFade.cpp - FADE_RADIUS=5
};
extern FadeDot fadeDots[MAX_FADE_DOTS];

void addFadeDot(int16_t cx, int16_t cy);
void updateFadeDots();

// ---------------- Compile-time RTC seeding (RtcSeed.cpp) ----------------
// TEMPORARY until an RTC backup battery is installed - see RtcSeed.cpp.
bool seedRtcFromCompileTime();

// ---------------- Persistent event log + serial commands (SerialCommands.cpp) ----------------
void logEvent(const char *msg);
void printStatus();
void pollSerialCommands();
extern bool     streamStatus;
extern uint32_t lastStreamPrint;
