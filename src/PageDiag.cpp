#include "Globals.h"

// Extracted from the previously-inline block in loop() so it's editable on
// its own. Takes `now` from the caller rather than calling millis() itself,
// matching how the rest of the loop already threads a single timestamp
// through per iteration.
void drawDiagnostics(uint32_t now) {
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
