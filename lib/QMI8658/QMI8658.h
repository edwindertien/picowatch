#pragma once
#include <Arduino.h>
#include <Wire.h>

// Minimal driver for the QMI8658 6-axis IMU (3-axis accel + 3-axis gyro)
// used on the Waveshare RP2040-Touch-LCD-1.69.
//
// This covers the common case (normal accel+gyro streaming). For advanced
// features (FIFO, AttitudeEngine/on-chip fusion, wake-on-motion, etc.) see
// the QMI8658A datasheet linked from Waveshare's wiki/resources page.

struct QMI8658Data {
    float ax, ay, az; // g
    float gx, gy, gz; // deg/s
    float temperature; // deg C
};

class QMI8658 {
public:
    QMI8658(TwoWire &wire, uint8_t addr) : _wire(wire), _addr(addr) {}

    bool begin() {
        uint8_t who = readReg(REG_WHO_AM_I);
        if (who != 0x05) {
            return false; // not detected / wrong address - try 0x6A instead of 0x6B
        }
        // Enable address auto-increment, use little-endian sensor data
        writeReg(REG_CTRL1, 0x40);

        // Accelerometer: +-4g range, 500Hz ODR (see datasheet table for CTRL2 encoding)
        writeReg(REG_CTRL2, 0x14);
        _accelScale = 4.0f / 32768.0f; // g per LSB at +-4g

        // Gyroscope: +-512 dps range, 500Hz ODR
        writeReg(REG_CTRL3, 0x64);
        _gyroScale = 512.0f / 32768.0f; // dps per LSB at +-512dps

        // Enable both accelerometer and gyroscope
        writeReg(REG_CTRL7, 0x03);

        delay(10);
        return true;
    }

    bool read(QMI8658Data &d) {
        uint8_t buf[12];
        if (!readRegs(REG_AX_L, buf, 12)) return false;

        int16_t rax = (int16_t)((buf[1]  << 8) | buf[0]);
        int16_t ray = (int16_t)((buf[3]  << 8) | buf[2]);
        int16_t raz = (int16_t)((buf[5]  << 8) | buf[4]);
        int16_t rgx = (int16_t)((buf[7]  << 8) | buf[6]);
        int16_t rgy = (int16_t)((buf[9]  << 8) | buf[8]);
        int16_t rgz = (int16_t)((buf[11] << 8) | buf[10]);

        d.ax = rax * _accelScale;
        d.ay = ray * _accelScale;
        d.az = raz * _accelScale;
        d.gx = rgx * _gyroScale;
        d.gy = rgy * _gyroScale;
        d.gz = rgz * _gyroScale;

        uint8_t tbuf[2];
        if (readRegs(REG_TEMP_L, tbuf, 2)) {
            int16_t rawT = (int16_t)((tbuf[1] << 8) | tbuf[0]);
            d.temperature = rawT / 256.0f;
        }
        return true;
    }

private:
    static const uint8_t REG_WHO_AM_I = 0x00;
    static const uint8_t REG_CTRL1    = 0x02;
    static const uint8_t REG_CTRL2    = 0x03; // accel config
    static const uint8_t REG_CTRL3    = 0x04; // gyro config
    static const uint8_t REG_CTRL7    = 0x08; // sensor enable
    static const uint8_t REG_TEMP_L   = 0x33;
    static const uint8_t REG_AX_L     = 0x35; // accel/gyro output block starts here

    uint8_t readReg(uint8_t reg) {
        uint8_t v = 0;
        readRegs(reg, &v, 1);
        return v;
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
    float _accelScale = 1.0f;
    float _gyroScale  = 1.0f;
};
