#include "Globals.h"

static uint8_t i2cFailStreak = 0;

// If a previous I2C transaction was interrupted mid-byte (e.g. by a reset
// while a slave was holding SDA low), the bus can stay stuck. This bit-bangs
// up to 9 SCL pulses to force any stuck slave to release the line -
// standard I2C bus recovery procedure.
void recoverI2CBus(uint8_t sdaPin, uint8_t sclPin) {
    pinMode(sdaPin, INPUT_PULLUP);
    pinMode(sclPin, OUTPUT);
    for (uint8_t i = 0; i < 9; i++) {
        if (digitalRead(sdaPin) == HIGH) break; // bus already free
        digitalWrite(sclPin, LOW);
        delayMicroseconds(5);
        digitalWrite(sclPin, HIGH);
        delayMicroseconds(5);
    }
    pinMode(sclPin, INPUT_PULLUP); // hand both lines back to the I2C peripheral
}

// A full-fingertip touch (more internal datapoints for the CST816T to
// process) can occasionally stretch/stall a transaction on the shared I2C1
// bus long enough that the next IMU/RTC read fails. After 2 consecutive
// failures, this actively pulses the bus free, restarts Wire1, resets the
// touch controller, and re-runs full sensor init (not just the bus restart
// - if a chip's own internal registers glitched, not just the bus, a
// bus-only fix won't bring it back).
void noteI2CResult(bool ok) {
    if (ok) {
        i2cFailStreak = 0;
        return;
    }
    if (++i2cFailStreak >= 2) {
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
