// Standalone I2C bus scanner for the shared touch/IMU/RTC bus.
// To use: temporarily copy this over src/main.cpp (or make it its own
// PlatformIO environment) and flash it. Expected results on this board:
//   0x15 - CST816T touch controller
//   0x51 - PCF85063 RTC
//   0x6A or 0x6B - QMI8658 IMU (confirms which address to put in board_pins.h)
#include <Arduino.h>
#include <Wire.h>
#include "board_pins.h"

void setup() {
    Serial.begin(115200);
    while (!Serial) { delay(10); }
    Wire1.setSDA(I2C_SDA_PIN);
    Wire1.setSCL(I2C_SCL_PIN);
    Wire1.begin();
    delay(500);
    Serial.println("Scanning I2C1 bus...");
}

void loop() {
    uint8_t found = 0;
    for (uint8_t addr = 1; addr < 127; addr++) {
        Wire1.beginTransmission(addr);
        if (Wire1.endTransmission() == 0) {
            Serial.print("Found device at 0x");
            if (addr < 16) Serial.print("0");
            Serial.println(addr, HEX);
            found++;
        }
    }
    if (found == 0) Serial.println("No I2C devices found.");
    Serial.println("---");
    delay(3000);
}
