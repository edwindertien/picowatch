#pragma once
// Waveshare RP2040-Touch-LCD-1.69 pin map
// Verified from the official schematic:
// https://files.waveshare.com/wiki/RP2040-Touch-LCD-1.69/RP2040-Touch-LCD-1.69-Sch.pdf
//
// All three sensor peripherals (touch, IMU, RTC) share ONE I2C bus.

// ---- Shared I2C bus (touch + IMU + RTC) ----
#define I2C_SDA_PIN      6
#define I2C_SCL_PIN      7

// ---- Display: ST7789V2, 240x280, SPI1, write-only (no MISO wired) ----
#define LCD_SPI_SCK_PIN  10
#define LCD_SPI_MOSI_PIN 11
#define LCD_CS_PIN       9
#define LCD_DC_PIN       8
#define LCD_RST_PIN      13
#define LCD_BL_PIN       25   // PWM-capable backlight control

#define LCD_WIDTH        240
#define LCD_HEIGHT       280
// Common ST7789 240x280 panel offset (this panel does not use the full
// 240x320 controller address space). If your image is shifted, adjust
// this row offset - 20 is the typical value for this panel size.
#define LCD_ROW_OFFSET   20
#define LCD_COL_OFFSET   0

// ---- Capacitive touch: CST816T, I2C addr 0x15 ----
#define TOUCH_INT_PIN    21
#define TOUCH_RST_PIN    22
#define TOUCH_I2C_ADDR   0x15

// ---- IMU: QMI8658 6-axis (accel + gyro), I2C addr 0x6B (fallback 0x6A) ----
#define IMU_INT1_PIN     23
#define IMU_INT2_PIN     24
#define IMU_I2C_ADDR     0x6B   // Confirmed working on this actual unit throughout
                                 // this project. Waveshare's own reference code
                                 // defaults to 0x6A first - tried that based on
                                 // their example, but it broke IMU detection
                                 // entirely on this board, so SA0 strapping likely
                                 // varies by manufacturing batch. Trust this
                                 // empirical value over the vendor default. If a
                                 // different unit doesn't detect, try 0x6A.

// ---- RTC: PCF85063ATL, I2C addr 0x51 (fixed) ----
#define RTC_INT_PIN      18
#define RTC_I2C_ADDR     0x51

// ---- Misc onboard peripherals ----
#define BUZZER_PIN       2
#define BAT_ADC_PIN      29   // ADC3 - battery voltage divider

// ---- Power button control lines (PWM/multi-press power button circuit) ----
// SYS_EN must be held/driven appropriately at boot to keep the board powered;
// SYS_OUT reflects button state. See Waveshare wiki "PWR button" section for
// the press-pattern behavior if you want to react to it in firmware.
#define PWR_SYS_OUT_PIN  14
#define PWR_SYS_EN_PIN   15
