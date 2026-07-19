#include "Globals.h"

static int      pwrIdleLevel   = -1;
static bool     pwrActive      = false;
static uint32_t pwrPressStart  = 0;
static uint32_t pwrLastEventMs = 0;
static const uint32_t PWR_MIN_PRESS_MS = 15;
static const uint32_t PWR_COOLDOWN_MS  = 250;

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
    if (p == PAGE_GAME) initGame();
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

// Plain active-low momentary button (confirmed against Waveshare's own
// reference code - see README). Press-then-release is treated as a single
// event (rather than acting on every level change) so a brief pulse
// doesn't fire the page change twice.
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
            if (currentPage == PAGE_GAME) {
                gameFire();
            } else {
                pwrPressCount++;
                Serial.print("PWR button press detected, duration ms=");
                Serial.println(pressDur);
                advancePage();
            }
        }
    }
}
