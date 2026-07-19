# Waveshare RP2040-Touch-LCD-1.69 — PlatformIO / arduino-pico project

Full peripheral bring-up for https://www.waveshare.com/wiki/RP2040-Touch-LCD-1.69:
- Display: ST7789V2, 240×280, SPI — composed via an off-screen canvas framebuffer
- Touch: CST816T, I2C — fading touch-point feedback
- IMU: QMI8658 (accel + gyro), I2C — live scrolling graphs
- RTC: PCF85063ATL, I2C — analog clock page
- Buzzer, backlight PWM, battery ADC
- Three pages (analog clock / graphs / diagnostics), cycled with the PWR button
- Serial command interface for status/diagnostics (see below)

## Hardware verification

Pin assignments in `include/board_pins.h` were pulled directly from the
board's schematic PDF (Waveshare's wiki page itself returns bot-detection
errors to automated fetches, so I went to the schematic instead of trusting
a secondhand pinout table). Cross-checked against Waveshare's sibling board
(RP2040-Touch-LCD-1.28), which shares the same SPI/touch/IMU pin layout —
the numbers agree.

**One thing I could not verify from the schematic text dump:** the QMI8658's
SA0 strap, which determines whether its I2C address is `0x6B` or `0x6A`.
I've defaulted to `0x6B`. If `imu.begin()` reports "not detected" over
serial, flip `IMU_I2C_ADDR` in `board_pins.h` to `0x6A`, or better, flash
`extras/i2c_scanner/i2c_scanner.cpp` first and read the actual address off
the bus.

The battery ADC reading (`readBatteryVoltage()` in `main.cpp`) returns the
raw pin voltage, not true VBAT — the resistor-divider ratio wasn't legible
in the schematic text extraction. Measure your actual battery voltage with
a multimeter once and derive the divider ratio, then hardcode it.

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

The firmware was originally one ~970-line `main.cpp`; it's now split by
concern so each page/subsystem is editable on its own. `include/Globals.h`
is the shared contract every module includes — peripheral objects, shared
state (`extern`), and function prototypes. Each `.cpp` below defines only
what it owns; nothing outside `main.cpp`'s `loop()` reaches into another
module's internals.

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
  (`PageClock.cpp`/`PageGraphs.cpp`/`PageDiag.cpp`). Each owns its own
  layout constants.
- **Add a new page** → add it to the `Page` enum in `Globals.h`, write a
  `PageWhatever.cpp` following the existing pattern (compose into `canvas`,
  blit once), and add its dispatch block to `main.cpp`'s `loop()`.
- **Tune backlight wake / buzzer / I2C recovery behavior** → the relevant
  single file (`Backlight.cpp`, `Buzzer.cpp`, `I2CRecovery.cpp`) — each has
  its own tunable constants near the top.
- **Add a serial command** → `SerialCommands.cpp`'s `handleCommand()`.

Key behaviors, unchanged from before the split:

- **Canvas framebuffer** (`Globals.cpp`): everything below the static
  header composes into an off-screen `GFXcanvas16` (~119KB RAM) before
  being blitted to the display, so redraws never show a "cleared, not yet
  redrawn" flash.
- **Fading touch dots** (`TouchFade.cpp`): snapshot the real pixels under
  them before drawing, so they restore exactly rather than assuming a
  black background.
- **I2C fault recovery** (`I2CRecovery.cpp`): see below — this is the most
  fragile part of the system and the one most likely to need further
  tuning on your unit.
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

## Known issue: touch-related I2C stalls, and what's been done about it

**Root cause:** the CST816T touch controller uses I2C clock stretching (a
legitimate I2C mechanism where a slave holds SCL low while it's busy) while
processing touch data. Under light use this is brief and invisible; under
heavy, sustained multi-touch it appears to stretch for unusually long
periods — likely the chip's internal processing backing up under continuous
contact data, not a documented behavior Waveshare specifically designed
around. Since all three peripherals share one I2C bus, a long stretch from
the touch controller blocks IMU/RTC reads too.

This is *partly* "by design": clock stretching is standard I2C, and the
RP2040 I2C hardware waiting for it is correct master behavior. The problem
is the touch chip's stretch duration under stress being impractically long
for a bus shared with time-sensitive peripherals.

**Mitigations currently in place** (see `noteI2CResult()`, `recoverI2CBus()`,
`CST816T::reset()` in `main.cpp`):
1. `Wire1.setTimeout(50)` — makes a stuck transaction fail after 50ms
   instead of blocking for seconds. This is the fix that mattered most:
   before it, a stall could block the *entire* main loop (display, buzzer,
   button, everything) for ~2.5 seconds. After it, the same event resolves
   in ~250-300ms.
2. After 2 consecutive failures, the code actively pulses the I2C bus free,
   restarts `Wire1`, resets the touch controller, and re-runs `imu.begin()`/
   `rtc.begin()` — rather than just waiting for the next transaction to
   spontaneously work.

**What's left:** the remaining ~250-300ms per event is now mostly the
recovery procedure itself (bus pulses + the touch chip's required 50ms
reset settle time + peripheral re-init), not blocking. It's a hiccup, not a
freeze, but it's still there.

## Findings from Waveshare's own reference code

Waveshare publishes C (pico-sdk), Arduino, and Python examples for this
board directly (not through this project) — comparing against them
confirmed some things and corrected others:

**Confirmed correct:** every pin in `board_pins.h` matches Waveshare's own
`DEV_Config.h` exactly (SDA/SCL, all display SPI pins, touch INT/RST, both
IMU INT pins, RTC INT, buzzer, battery ADC+channel, both PWR pins).

**Tried and reverted:**
- `IMU_I2C_ADDR`: Waveshare's own driver tries `0x6A` first, `0x6B`
  second, so this was changed to `0x6A` on that basis. **Tested on this
  actual unit and it broke IMU detection entirely** (and, since a
  continuously-failing 20Hz IMU read drives the I2C fault-recovery logic
  into a tight loop, cascaded into constant I2C recovery cycles and a
  collapsed touch rate too). Reverted to `0x6B`, which is what this unit
  has used reliably all along. Lesson: SA0 strapping likely varies by
  manufacturing batch — trust your own unit's empirical behavior over a
  vendor reference default. If IMU detection ever fails on a different
  unit, `0x6A` is worth trying, but verify it doesn't regress before
  keeping it.
- PWR button pin: changed to `INPUT_PULLUP` per Waveshare's config, but
  reverted alongside the IMU change without independent re-verification
  (the IMU regression made isolating each change's effect impractical in
  the moment). Back to plain `INPUT`, the last known-working state. This
  one is worth revisiting on its own, separately from the IMU change, if
  button behavior ever needs more work.

**Corrects an earlier roadmap assumption:** Waveshare's touch examples use
a real hardware interrupt on **RISING** edge (not falling, which is what
I'd guessed at when this idea first came up). Both their examples also do
the I2C read directly inside the ISR — not something I'd recommend copying
as-is (flag-and-defer-to-loop is the safer pattern), but it confirms
edge-triggered interrupts are the intended approach for this chip, and
that the RP2040 tolerates I2C-in-ISR fine here if you did want to match
their pattern exactly.

**New information, not yet applied:**
- `CST816_DisAutoSleep` (register `0xFE`) is written on every touch-chip
  init in Waveshare's code to disable its automatic 2-second idle sleep.
  Our driver never touches this register.
- The touch chip's INT pulse width defaults to roughly 1ms (possibly as
  short as 0.1ms) — too brief to reliably catch with a polled
  `digitalRead()`, which is why any move to interrupt-driven touch needs a
  true `attachInterrupt()`, not a level poll of the INT pin.
- Waveshare's touch driver does a real `WHO_AM_I` check (register `0xA7`
  should read `0xB5`) before considering the chip detected — stronger than
  our driver's plain "did it ACK" check.
- No battery-voltage divider ratio anywhere in Waveshare's own examples
  either — genuinely undocumented, not something specific to this project.
- The pico-sdk C example requests a 200MHz SPI clock (the SDK silently
  clamps to whatever's achievable) — there's likely real headroom above
  our current 24MHz if display refresh speed becomes worth prioritizing
  over the buzzer-coupling concern again.

## Roadmap: making this less hiccup-prone

None of these are implemented yet — they're options worth picking between
rather than defaults to silently add, since each has a real trade-off.

1. **Interrupt-driven touch instead of fixed-interval polling.**
   `TOUCH_INT_PIN` is wired but currently unused — the driver polls every
   16ms regardless of whether the chip is mid-scan, which is exactly the
   condition that triggers the long stretch. Waveshare's own examples
   confirm this chip pulses INT on **RISING** edge (corrected from an
   earlier guess of falling) and that a true `attachInterrupt()` is needed
   rather than a polled `digitalRead()`, since the pulse can be as short as
   ~1ms. Also worth adding alongside this: `CST816_DisAutoSleep` (register
   `0xFE`) to disable the chip's 2-second auto-sleep, and a proper
   `WHO_AM_I` check (register `0xA7` == `0xB5`) for detection instead of a
   bare I2C ACK — both present in Waveshare's reference driver, absent from
   ours. This is the most likely candidate to meaningfully reduce *how
   often* stalls happen, not just how fast they resolve.

2. **Adaptive backoff during heavy touch.** The touch report includes a
   finger/contact count; when it's high (heavy multi-touch), temporarily
   slow down or pause IMU/RTC polling for a short window rather than
   contending for the bus at the exact moment it's most likely to stall.

3. **Non-blocking / async I2C.** The RP2040 SDK supports IRQ-driven I2C
   transactions (start a transfer, return immediately, check a completion
   flag later) instead of the blocking calls the Arduino Wire API uses
   under the hood. This would let the display/buzzer/button logic keep
   running smoothly even during a slow transaction, hiding the latency
   from the user experience entirely rather than shortening it. Bigger
   rewrite — touches all three driver files, not just `main.cpp`.

4. **Hardware watchdog** (RP2040 has one, exposed via `rp2040.wdt_begin()`
   in arduino-pico) as a last-resort safety net — if some future edge case
   produces a hang longer than the current mitigations handle, the MCU
   resets itself rather than staying stuck indefinitely. Cheap to add,
   purely defensive, doesn't address the root cause.

5. **Touch chip power/scan-mode registers.** The CST816T likely has
   configuration registers affecting its internal scan rate or power mode
   that could reduce how loaded it gets under sustained contact — this
   would need the actual datasheet (not just the schematic) to pursue, and
   wasn't investigated in this session.

If you pick this back up later, #1 (interrupt-driven touch) is the best
first move — it directly targets the trigger condition rather than reacting
faster after the fact, and it's a contained change to `CST816T.h` +
`main.cpp`'s touch-polling block.

