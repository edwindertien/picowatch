#include "Globals.h"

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
// Tuning: if wake triggers too easily/rarely, adjust ROTATE_THRESHOLD_DEG.
static const float    ROTATE_THRESHOLD_DEG = 35.0f; // how much reorientation counts as a candidate
static const float    SETTLE_CONFIRM_DEG   = 25.0f; // must still be roughly this rotated when confirming (allows a little settle-in drift)
static const uint32_t SETTLE_CHECK_MS      = 300;   // delay before confirming it was a hold, not a bump
static const float    REF_EMA_ALPHA        = 0.02f; // how fast the "resting orientation" reference adapts
static const float    STABLE_JERK_DEG      = 3.0f;  // per-sample rotation below this = "stable enough to update reference"

static float    refGx = 0, refGy = 0, refGz = 1;
static float    prevGx = 0, prevGy = 0, prevGz = 1;
static bool     gravityRefInit = false;
static bool     pendingWake    = false;
static uint32_t pendingWakeAt  = 0;
static uint32_t backlightWakeUntil = 0;

bool backlightIsOn = true; // starts on so boot/setup is visible

void setBacklight(uint8_t brightness /* 0-255 */) {
    analogWrite(LCD_BL_PIN, brightness);
}

void wakeBacklight() {
    if (!backlightIsOn) setBacklight(BACKLIGHT_ON_LEVEL);
    backlightIsOn = true;
    backlightWakeUntil = millis() + BACKLIGHT_WAKE_MS;
}

static float vectorAngleDeg(float ax, float ay, float az, float bx, float by, float bz) {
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
