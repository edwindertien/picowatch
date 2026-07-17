#pragma once
#include <Arduino.h>
#include <Wire.h>

// Minimal driver for the NXP PCF85063ATL RTC used on the
// Waveshare RP2040-Touch-LCD-1.69. Register map per PCF85063A datasheet.

struct RTCDateTime {
    uint16_t year;   // full year e.g. 2026
    uint8_t  month;  // 1-12
    uint8_t  day;    // 1-31
    uint8_t  weekday; // 0=Sunday .. 6=Saturday
    uint8_t  hour;   // 0-23
    uint8_t  minute; // 0-59
    uint8_t  second; // 0-59
};

class PCF85063 {
public:
    PCF85063(TwoWire &wire, uint8_t addr) : _wire(wire), _addr(addr) {}

    bool begin() {
        _wire.beginTransmission(_addr);
        if (_wire.endTransmission() != 0) return false;
        // Control_1: 24-hour mode, RTC running (defaults are fine, just
        // make sure STOP bit (bit5) is 0 and 12/24 bit (bit1) is 0 for 24h)
        writeReg(0x00, 0x00);
        return true;
    }

    bool setDateTime(const RTCDateTime &dt) {
        uint8_t buf[7];
        buf[0] = toBCD(dt.second) & 0x7F; // bit7 = OS flag, clear it on set
        buf[1] = toBCD(dt.minute);
        buf[2] = toBCD(dt.hour);
        buf[3] = toBCD(dt.day);
        buf[4] = dt.weekday & 0x07;
        buf[5] = toBCD(dt.month);
        buf[6] = toBCD(dt.year % 100);

        _wire.beginTransmission(_addr);
        _wire.write(0x04); // seconds register - first of the time block
        for (uint8_t i = 0; i < 7; i++) _wire.write(buf[i]);
        return (_wire.endTransmission() == 0);
    }

    bool getDateTime(RTCDateTime &dt) {
        uint8_t buf[7];
        if (!readRegs(0x04, buf, 7)) return false;

        bool oscillatorStopped = buf[0] & 0x80;
        dt.second  = fromBCD(buf[0] & 0x7F);
        dt.minute  = fromBCD(buf[1] & 0x7F);
        dt.hour    = fromBCD(buf[2] & 0x3F);
        dt.day     = fromBCD(buf[3] & 0x3F);
        dt.weekday = buf[4] & 0x07;
        dt.month   = fromBCD(buf[5] & 0x1F);
        dt.year    = 2000 + fromBCD(buf[6]);

        return !oscillatorStopped; // false means clock lost power/time is invalid
    }

private:
    static uint8_t toBCD(uint8_t val) {
        return ((val / 10) << 4) | (val % 10);
    }
    static uint8_t fromBCD(uint8_t val) {
        return ((val >> 4) * 10) + (val & 0x0F);
    }

    void writeReg(uint8_t reg, uint8_t val) {
        _wire.beginTransmission(_addr);
        _wire.write(reg);
        _wire.write(val);
        _wire.endTransmission();
    }

    bool readRegs(uint8_t reg, uint8_t *buf, uint8_t len) {
        _wire.beginTransmission(_addr);
        _wire.write(reg);
        if (_wire.endTransmission(false) != 0) return false;
        if (_wire.requestFrom((int)_addr, (int)len) != len) return false;
        for (uint8_t i = 0; i < len; i++) buf[i] = _wire.read();
        return true;
    }

    TwoWire &_wire;
    uint8_t _addr;
};
