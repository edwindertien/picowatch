# Waveshare RP2040-Touch-LCD-1.69 — PlatformIO / arduino-pico project

Full peripheral bring-up for https://www.waveshare.com/wiki/RP2040-Touch-LCD-1.69:
- Display: ST7789V2, 240×280, SPI — composed via an off-screen canvas framebuffer
- Touch: CST816T, I2C — fading touch-point feedback, swipe + tap gestures
- IMU: QMI8658 (accel + gyro), I2C — live scrolling graphs, wrist-raise backlight wake
- RTC: PCF85063ATL, I2C — analog clock page
- Buzzer, backlight PWM, battery ADC
- Four pages — analog clock, graphs, diagnostics, and a Space Invaders game
- Serial command interface for status/diagnostics (see below)

See `context.md` for the technical development history — root causes,
what was tried and reverted, vendor-code findings, and open questions.
This file just covers the project as it currently stands.

## Hardware verification

Pin assignments in `include/board_pins.h` were pulled directly from the
board's schematic PDF and cross-checked against Waveshare's own reference
code — see `context.md` for how. All confirmed correct.

The QMI8658 IMU's I2C address is `0x6B` on this unit (see `IMU_I2C_ADDR`
in `board_pins.h`). If `imu.begin()` reports "not detected" on a different
unit, try `0x6A`, or flash `extras/i2c_scanner/i2c_scanner.cpp` and read
the actual address off the bus.

The battery ADC reading (`readBatteryVoltage()` in `Globals.cpp`) returns
the raw pin voltage, not true VBAT — the resistor-divider ratio isn't
documented anywhere (checked the schematic and Waveshare's own examples).
Measure your actual battery voltage with a multimeter once and derive the
divider ratio, then hardcode it.

## Controls

- **PWR button**: advances to the next page, *except* on the game page,
  where it fires instead.
- **Swipe up/down**: switches pages — this works from every page,
  including the game, and is the only gesture-based way to switch pages.
- **Swipe left/right**: does nothing except on the game page, where it
  moves the ship.
- **Tap**: a short confirmation beep on any page (no other effect yet).

## Getting started

1. Install the PlatformIO extension in VS Code.
2. Open this folder as a PlatformIO project (`File > Open Folder`).
3. Connect the board: hold BOOT, plug in USB-C, release BOOT (it will
   mount as a USB drive the first time — after that, PlatformIO's normal
   upload works directly).
4. Build & Upload (PlatformIO icon in the sidebar, or `pio run -t upload`).
5. Open the Serial Monitor at 115200 baud.

## Serial commands

Boot-time log lines are usually lost (the USB CDC port typically isn't open
yet when `setup()` runs, and there's no buffering of missed output), so
day-to-day diagnostics work by typing a command + Enter instead of trying to
catch a live stream at the right moment:

| Command      | Effect                                                        |
|--------------|-----------------------------------------------------------------|
| `status`     | One-shot line: page, touch mode, IMU/RTC OK/FAIL, I2C recovery count, PWR press count, loop rate |
| `log`        | Dumps the last 20 recorded fault/recovery events with timestamps — recorded into a RAM ring buffer as they happen, so history is available even if nothing was connected at the time |
| `stream on`  | Prints `status` continuously at 5Hz                              |
| `stream off` | Stops streaming                                                  |
| `help`       | Lists commands                                                  |

## Project layout

`include/Globals.h` is the shared contract every module includes —
peripheral objects, shared state (`extern`), and function prototypes.
Each `.cpp` below defines only what it owns; nothing outside `main.cpp`'s
`loop()` reaches into another module's internals.

```
platformio.ini          - build config, board = rpipico, core = earlephilhower
include/board_pins.h     - all verified GPIO/I2C pin + address definitions
include/Globals.h        - shared peripheral objects, state, function prototypes
lib/CST816T/             - touch controller driver (polling-based, + reset())
lib/QMI8658/              - IMU driver (accel + gyro + temp)
lib/PCF85063/             - RTC driver (get/set date-time)
src/main.cpp             - setup() + loop() only - dispatches to the modules below
src/Globals.cpp          - definitions for everything declared extern in Globals.h
src/PageClock.cpp        - page 1: analog station-clock face
src/PageGraphs.cpp       - page 2: scrolling accel/gyro graphs
src/PageDiag.cpp         - page 3: diagnostics readout
src/PageGame.cpp         - page 4: Space Invaders (swipe L/R move, PWR fires)
src/PageManager.cpp      - page switching + PWR button handling
src/TouchFade.cpp        - fading touch-point feedback (pixel-accurate restore)
src/Backlight.cpp        - backlight control + wrist-raise wake detector
src/Buzzer.cpp           - beep() + its off-timer watchdog
src/I2CRecovery.cpp      - bus recovery + fault-streak-triggered active recovery
src/RtcSeed.cpp          - compile-time RTC seeding (temporary, see below)
src/SerialCommands.cpp   - event log + status/log/stream/help commands
extras/i2c_scanner/      - standalone I2C bus scanner sketch
```

Quick pointers for common edits:
- **Change what a page looks like** → that page's file only
  (`PageClock.cpp`/`PageGraphs.cpp`/`PageDiag.cpp`/`PageGame.cpp`). Each
  owns its own layout constants.
- **Add a new page** → add it to the `Page` enum in `Globals.h`, write a
  `PageWhatever.cpp` following the existing pattern (compose into `canvas`,
  blit once), and add its dispatch block to `main.cpp`'s `loop()`.
- **Tune backlight wake / buzzer / I2C recovery behavior** → the relevant
  single file (`Backlight.cpp`, `Buzzer.cpp`, `I2CRecovery.cpp`) — each has
  its own tunable constants near the top.
- **Add a serial command** → `SerialCommands.cpp`'s `handleCommand()`.

Key behaviors:

- **Canvas framebuffer** (`Globals.cpp`): everything below the static
  header composes into an off-screen `GFXcanvas16` (~119KB RAM) before
  being blitted to the display, so redraws never show a "cleared, not yet
  redrawn" flash.
- **Fading touch dots** (`TouchFade.cpp`): snapshot the real pixels under
  them before drawing, so they restore exactly rather than assuming a
  black background.
- **I2C fault recovery** (`I2CRecovery.cpp`): after 2 consecutive read
  failures, actively pulses the bus free, restarts `Wire1`, resets the
  touch controller, and re-runs sensor init.
- **RTC seeding** (`RtcSeed.cpp`): `seedRtcFromCompileTime()` sets the
  clock from the firmware's own build timestamp on every boot. This is a
  **temporary** stand-in for not having an RTC backup battery installed —
  remove the call in `main.cpp`'s `setup()` once you add one, or it'll
  keep overwriting the RTC's real time on every reflash.

## Notes / things worth double-checking on your unit

- **Display offset**: `LCD_ROW_OFFSET = 20` in `board_pins.h` is the typical
  value for a 240×280 ST7789 panel that isn't fully addressed by the
  controller's native 240×320 RAM. If the image is shifted or clipped,
  adjust this.
- **Display inversion**: `tft.invertDisplay(true)` is called in `setup()`.
  Some ST7789V2 batches need this, some don't — if colors look like a
  photo negative, remove that line.
- **IMU scale factors**: `QMI8658.h` configures ±4g / ±512dps ranges with
  scale factors computed from those settings. Double check against the
  QMI8658A datasheet if you need tighter accuracy or different ranges
  (ODR/range are both set via the `CTRL2`/`CTRL3` registers).
- **RTC backup battery**: PCF85063 keeps time via its own battery header
  (separate from the main LiPo). Without one installed, it loses time on
  every power cycle — hence the compile-time seeding described above.

## Known limitations

- **Touch-related I2C hiccups**: under heavy/sustained multi-touch, the
  shared I2C bus can briefly stall (~250-300ms) while recovery logic
  kicks in. Mitigated but not eliminated — see `context.md` for the root
  cause and possible next steps.
- **Battery voltage** is uncalibrated (raw ADC pin voltage, see above).
- **Buzzer click on screen refresh**: an experimental SPI-speed reduction
  was applied as a possible mitigation; not confirmed either way — see
  `context.md`.
- **Swipe direction mapping** (up/down for page navigation) was
  compensated for the touch panel's 180° rotation by reasoning, not by a
  confirmed test — if it goes the wrong way, it's a one-line swap in
  `main.cpp`'s gesture handling.