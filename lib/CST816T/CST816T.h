#pragma once
#include <Arduino.h>
#include <Wire.h>

enum CST816Gesture : uint8_t {
    GESTURE_NONE       = 0x00,
    GESTURE_SWIPE_UP   = 0x01,
    GESTURE_SWIPE_DOWN = 0x02,
    GESTURE_SWIPE_LEFT = 0x03,
    GESTURE_SWIPE_RIGHT= 0x04,
    GESTURE_SINGLE_TAP = 0x05,
    GESTURE_DOUBLE_TAP = 0x0B,
    GESTURE_LONG_PRESS = 0x0C,
};

enum CST816Event : uint8_t {
    TOUCH_DOWN    = 0,
    TOUCH_UP      = 1,
    TOUCH_CONTACT = 2,
};

struct CST816Point {
    uint16_t x = 0;
    uint16_t y = 0;
    uint8_t  event = TOUCH_UP;
    uint8_t  gesture = GESTURE_NONE;
    bool     touched = false;
};

// Minimal driver for the CST816T/CST816S capacitive touch controller
// used on the Waveshare RP2040-Touch-LCD-1.69.
class CST816T {
public:
    CST816T(TwoWire &wire, uint8_t addr, int8_t rstPin, int8_t intPin)
        : _wire(wire), _addr(addr), _rstPin(rstPin), _intPin(intPin) {}

    bool begin() {
        reset();
        if (_intPin >= 0) {
            pinMode(_intPin, INPUT_PULLUP); // active-low interrupt, open-drain
        }
        _wire.beginTransmission(_addr);
        return (_wire.endTransmission() == 0);
    }

    // Pulses the hardware reset line. Split out from begin() so bus-recovery
    // code can re-issue it later if the chip seems to be in a stuck state
    // (e.g. after a heavy multi-touch event stalls the shared I2C bus) -
    // this is a full internal-state reset for the touch chip itself, not
    // just a bus-level fix.
    void reset() {
        if (_rstPin >= 0) {
            pinMode(_rstPin, OUTPUT);
            digitalWrite(_rstPin, LOW);
            delay(10);
            digitalWrite(_rstPin, HIGH);
            delay(50); // datasheet recommends >=50ms after reset before comms
        }
    }

    // Poll-based read. Works regardless of whether you also wire the INT pin.
    // Returns true if a touch/gesture event is currently active.
    bool read(CST816Point &pt) {
        uint8_t buf[6];
        if (!readRegs(0x01, buf, 6)) {
            pt.touched = false;
            return false;
        }
        pt.gesture = buf[0];
        uint8_t fingers = buf[1] & 0x0F;
        pt.event   = (buf[2] >> 6) & 0x03;
        pt.x       = ((buf[2] & 0x0F) << 8) | buf[3];
        pt.y       = ((buf[4] & 0x0F) << 8) | buf[5];
        pt.touched = (fingers > 0) && (pt.event != TOUCH_UP);
        return pt.touched || pt.gesture != GESTURE_NONE;
    }

    // True while the physical INT line is asserted (if wired up and you
    // want to use it for an interrupt/wake source instead of polling).
    bool irqAsserted() const {
        return (_intPin >= 0) && (digitalRead(_intPin) == LOW);
    }

private:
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
    int8_t  _rstPin;
    int8_t  _intPin;
};
