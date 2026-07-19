# Context notes: Waveshare RP2040-Touch-LCD-1.69 firmware

This is a technical postmortem, not user documentation (see `README.md`
for that). It exists to save whoever picks this project back up - human or
AI - from re-discovering the same gotchas, re-treading the same dead ends,
or trusting a vendor default that turned out to be wrong for this specific
unit.

## Sources used

- **Board schematic PDF**, fetched directly from
  `https://files.waveshare.com/wiki/RP2040-Touch-LCD-1.69/RP2040-Touch-LCD-1.69-Sch.pdf`
  and read as a netlist text dump. This is where every pin in
  `board_pins.h` actually came from. Cross-checked against Waveshare's
  sibling board (RP2040-Touch-LCD-1.28), which shares the same
  SPI/touch/IMU pin layout in its own published reference code — the
  numbers agreed.
- **Waveshare's own reference code**, two archives: `RP2040-Touch-LCD-1.69-Code`
  (bare pico-sdk/Arduino/Python demos) and `RP2040-Touch-LCD-1.69-LVGL`
  (same, with an LVGL UI layer). Used for cross-checking pin assignments,
  I2C addresses, touch controller register configuration, and PWR-button
  wiring. See "What the vendor code got us" below.
- **Adafruit GFX Library** (`^1.11.9`) and **Adafruit ST7735 and ST7789
  Library** (`^1.10.3`) via PlatformIO's registry - the actual display
  driver. Everything display-related in this project builds on top of
  `GFXcanvas16` and `Adafruit_ST7789`/`Adafruit_SPITFT` from these.
- **arduino-pico** (earlephilhower) core, installed automatically by
  PlatformIO's `platform = raspberrypi` when `framework = arduino` is
  selected.

## What DIDN'T help

- **`https://www.waveshare.com/wiki/RP2040-Touch-LCD-1.69`** - the wiki
  page itself. It returns bot-detection errors to automated fetches
  (`web_fetch` and a `r.jina.ai` proxy attempt both failed). Every fact
  that would normally come from a product wiki page had to come from the
  schematic PDF or the vendor's actual reference code instead. If a human
  picks this up, the wiki page is presumably still readable in a normal
  browser - worth checking there for anything this document doesn't cover.
- **The battery-voltage divider ratio** - not documented anywhere,
  including in Waveshare's own reference code (checked both the Arduino
  and pico-sdk C versions of the LVGL package). `readBatteryVoltage()` in
  `Globals.cpp` returns the raw ADC pin voltage, not true VBAT. Needs a
  multimeter measurement against a known battery voltage to calibrate.
- **Waveshare's own `IMU_I2C_ADDR` default (`0x6A`)** - this is the one
  that actually burned us. Their reference code tries `0x6A` first,
  `0x6B` second. Applying that "fix" here caused a severe regression
  (IMU detection failure cascading into runaway I2C recovery, ~10-20
  cycles/sec, which starved the rest of the main loop and collapsed touch
  responsiveness too). Reverted to `0x6B`, which is what this actual unit
  has used reliably throughout the whole project. Takeaway: SA0 strapping
  varies by manufacturing batch - a vendor's example code reflects
  *their* reference unit, not necessarily yours. Trust your own hardware's
  empirical behavior over a secondhand default, and re-verify any
  vendor-sourced correction in isolation before trusting it.

## What DID help: detailed vendor-code findings

Beyond the pin confirmation and the IMU address lesson above, comparing
against Waveshare's own C/Arduino/Python examples turned up several
specifics not otherwise documented anywhere:

- **Every pin in `board_pins.h` matches** Waveshare's own `DEV_Config.h`
  exactly - SDA/SCL, all display SPI pins, touch INT/RST, both IMU INT
  pins, RTC INT, buzzer, battery ADC+channel, both PWR pins.
- **Touch interrupt is RISING edge**, not falling (an earlier guess, made
  before checking, was wrong). Confirmed via `attachInterrupt(...,
  RISING)` in one example package and `GPIO_IRQ_EDGE_RISE` in the other.
  Both vendor examples do the actual I2C read directly inside the ISR -
  not something worth copying as-is (flag-and-defer-to-loop is the safer
  pattern for this codebase), but it does confirm the RP2040 tolerates
  I2C-in-ISR fine on this chip if that pattern were ever wanted.
- **`CST816_DisAutoSleep` (register `0xFE`)** is written on every
  touch-chip init in Waveshare's code, disabling the controller's
  automatic 2-second idle sleep. This project's `CST816T.h` driver never
  touches this register.
- **The touch chip's INT pulse width defaults to roughly 1ms** (possibly
  as short as 0.1ms in one of the two example packages) - too brief to
  reliably catch with a polled `digitalRead()`. Any move to
  interrupt-driven touch needs a true `attachInterrupt()`, not a level
  poll of the INT pin.
- **A real `WHO_AM_I` check** (register `0xA7` should read `0xB5`) is used
  by Waveshare's touch driver before considering the chip detected -
  stronger than this project's driver, which only checks for a bare I2C
  ACK.
- **The pico-sdk C example requests a 200MHz SPI clock** for the display
  (the SDK silently clamps to whatever's actually achievable) - suggests
  real headroom above this project's current 24MHz, if display refresh
  speed is ever worth prioritizing over the buzzer-click-coupling
  experiment again.

## Architecture

The firmware is split by concern (see `README.md`'s "Project layout" for
the full file map). The pattern: `include/Globals.h` is the single shared
contract - peripheral objects, cross-module state (`extern`), and function
prototypes all live there. Each `.cpp` defines/implements only what it
owns. `main.cpp` is intentionally thin (`setup()` + a `loop()` that
dispatches to each module at its own rate) - it has no page-specific
drawing logic itself.

This is a pragmatic split, not a "properly encapsulated" one - modules
share mutable global state rather than being independent objects with
their own lifecycle. That was a deliberate trade-off: the codebase relies
heavily on shared timing/state threaded through nearly every function
(current sensor readings, current page, canvas), and converting that to a
dependency-injected OOP design would have been a much larger, riskier
rewrite for uncertain benefit at this project's scale.

## Technical gotchas encountered (roughly chronological)

**Display init argument order.** `Adafruit_ST7789::init()` takes
`(width, height)`. Got this backwards early on (`init(HEIGHT, WIDTH)`,
with a confidently wrong comment claiming the opposite) - caused the
garbled/torn-color display symptom that kicked off the first real
debugging round.

**`setColRowStart()` is `protected`.** Needed to expose it via a
one-line subclass (`ST7789_Custom` in `Globals.h`) to call it from
outside the class. This panel (240×280) isn't one of the library's
built-in preset sizes, so its automatic column/row-start guess is
unreliable - this call is what actually fixes the offset.

**`color565()` isn't on `GFXcanvas16`.** It lives on `Adafruit_SPITFT`
(which `tft` inherits), not on the base `Adafruit_GFX` that `GFXcanvas16`
extends. Call it on `tft`, not `canvas`, even when composing into the
canvas.

**Opaque text avoids flicker without a framebuffer.**
`setTextColor(fg, bg)` makes each character erase its own background
pixels as it's redrawn, removing the need for a separate
clear-then-redraw step. This was the fix for a visible 2Hz blank/flash on
the original single-page text UI, before the canvas framebuffer existed.
Superseded by the canvas approach for anything more complex than plain
text, but still relevant to know about.

**Canvas framebuffer, and why.** Direct-to-display drawing (clear
rectangle, redraw content) is visible to the physical screen in real time
as SPI streams out - large or frequent redraws (the graph page, the
clock face) showed a visible "blackout" flash during the clear step.
Composing into an off-screen `GFXcanvas16` (~119KB RAM for the 240×254
content area below the static header) and blitting only the *finished*
frame eliminates this entirely, since the display only ever sees complete
frames. `GFXcanvas16::getPixel()` also enables exact background snapshot
before drawing something temporary (the fading touch dots) and exact
restoration afterward, instead of assuming/fading-to a black background
(which was leaving permanent artifacts wherever a dot overlapped
non-black content).

**I2C clock-stretch stalls, the real "freeze" bug.** The CST816T touch
controller stretches the I2C clock (a legitimate I2C mechanism) while
busy - under heavy/sustained touch, this stretch can last on the order of
seconds, and the RP2040's I2C hardware waiting for it is *technically*
correct master behavior, just impractical for a bus shared with
time-sensitive RTC/IMU reads. Root-caused via a single log capture
showing exactly one failing→recovered transition ~2.5s apart with no
recovery cycles logged in between - proof the whole call was blocking,
not failing fast. Fix: `Wire1.setTimeout(50)`, which makes a stuck
transaction fail after 50ms instead of blocking for seconds, so the
active-recovery logic (`I2CRecovery.cpp`) actually gets a chance to run.
Cut the observed stall duration from ~2.5s down to ~250-300ms.

**I2C bus recovery procedure.** Standard bit-bang recovery
(`recoverI2CBus()`): manually pulse SCL up to 9 times if SDA is stuck low,
then hand both lines back to the I2C peripheral. Runs both at boot and as
part of the active fault-streak recovery. The active recovery also
re-runs full sensor `begin()` calls (not just restarting the `Wire1`
peripheral) - restarting the bus doesn't help if a chip's own internal
registers glitched, not just the bus wiring itself.

**Gesture latching → runaway beep, the second real bug hunt.** The
CST816T's gesture register can stay latched at the same value (e.g.
`SINGLE_TAP`) across many consecutive polls, not just one. An early,
unguarded gesture check (`if (gesture == SINGLE_TAP) beep(...)`) fired on
*every* poll while latched - at 16ms polling, a ~2-second latch meant
~125 repeated `beep()` calls, each one resetting the buzzer's own off-timer
before it could ever actually go quiet, producing a stuck multi-second
tone. Fixed by edge-triggering all gesture handling against a
`lastActedGesture` tracking variable, so each distinct gesture value only
fires its action once. Same pattern later reused deliberately for the
swipe-based page navigation and the Space Invaders controls.

**Buzzer off-time needs its own authority.** `tone()`'s built-in duration
timer is an internal callback that (theoretically) can misfire under
heavy interrupt/DMA load from large SPI canvas blits. `Buzzer.cpp` tracks
its own authoritative off-time and force-silences the pin from the main
loop (`serviceBuzzerWatchdog()`), independent of whatever the core's
`tone()` is doing internally. Combined with the gesture-latching fix
above, this resolved the observed "buzzer starts beeping for several
seconds" bug.

**SPI clock lowered 40MHz → 24MHz** as an experiment for a separate,
unresolved symptom: an audible click synced to screen refreshes, with no
code path that should be calling `beep()` on a refresh. Hypothesis:
electrical noise/crosstalk from SPI switching edges coupling into the
buzzer driver transistor - board-level, not something firmware can fully
fix. **Status: inconclusive** - the SPI speed change was applied but
never explicitly confirmed to have helped or not in a later message. Worth
revisiting if the click is still present.

**RTC has no backup battery installed yet.** `RtcSeed.cpp`'s
`seedRtcFromCompileTime()` re-seeds the RTC from the firmware's own build
timestamp (`__DATE__`/`__TIME__`) on every boot, since without a battery
it loses time on every power cycle anyway. This is explicitly temporary -
remove the call in `main.cpp`'s `setup()` once a battery is installed on
the RTC's battery header, or it will keep overwriting the RTC's real time
on every reflash.

**PWR button is a plain active-low momentary switch.** Confirmed via
Waveshare's reference code (`pinMode(PWR_KEY_PIN, INPUT_PULLUP)`) after
initially guessing it involved the transistor-latch circuit visible in
the schematic. That latch circuit is real, but it's for the power-on/off
function (`PWR_SYS_EN_PIN`/GPIO15, driven high to stay powered on
battery) - separate from just reading button presses. `INPUT_PULLUP` was
re-tested in isolation (after an earlier combined test with the IMU
address change made it impossible to isolate) and is the current
configuration. Press-vs-release is still treated as one combined event
(not acting on every level change) as extra insurance against a brief
pulse firing twice.

## Next steps: making this less hiccup-prone

None of these are implemented - options worth picking between rather than
defaults to silently add, since each has a real trade-off.

1. **Interrupt-driven touch instead of fixed-interval polling.**
   `TOUCH_INT_PIN` is wired but currently unused - the driver polls every
   16ms regardless of whether the chip is mid-scan, which is exactly the
   condition that triggers the long clock-stretch stall. Combine with
   `DisAutoSleep` and the `WHO_AM_I` check above while touching this code.
   This is the most likely candidate to meaningfully reduce *how often*
   stalls happen, not just how fast they resolve - the best first move if
   picking this back up, since it targets the trigger condition directly
   rather than reacting faster after the fact. Contained change: `CST816T.h`
   + `main.cpp`'s touch-polling block.
2. **Adaptive backoff during heavy touch.** The touch report includes a
   finger/contact count; when it's high, temporarily slow down or pause
   IMU/RTC polling for a short window rather than contending for the bus
   at the exact moment it's most likely to stall.
3. **Non-blocking / async I2C.** The RP2040 SDK supports IRQ-driven I2C
   transactions (start a transfer, return immediately, check a completion
   flag later) instead of the blocking calls the Arduino Wire API uses
   under the hood. Would hide stall latency from the user experience
   entirely rather than just shortening it. Bigger rewrite - touches all
   three driver files.
4. **Hardware watchdog** (RP2040 has one, exposed via `rp2040.wdt_begin()`
   in arduino-pico) as a last-resort safety net for any future hang longer
   than current mitigations handle. Cheap, purely defensive, doesn't
   address the root cause.
5. **Touch chip power/scan-mode registers** beyond `DisAutoSleep` - would
   need the actual CST816T datasheet (not just the schematic/vendor code)
   to pursue properly.

## Known open items

- **Buzzer-click-on-refresh**: SPI speed was lowered as a hypothesis-driven
  experiment; never explicitly confirmed fixed. If still present, consider
  physical mitigations (decoupling capacitor near the buzzer driver) since
  this may be a board-level issue outside firmware's control.
- **Swipe direction mapping**: the up/down (and formerly left/right)
  gesture-to-page-direction mapping was compensated for the touch panel's
  180° rotation *by reasoning*, not by an actual confirmed test. If page
  navigation goes the opposite way from the physical swipe, it's a one-line
  swap in `main.cpp`'s gesture `switch` statement.
- **QMI8658 sensitivity/scale factors**: configured for ±4g / ±512dps in
  `QMI8658.h` with scale factors computed from datasheet-typical values,
  not independently verified against the actual QMI8658A datasheet.

See "Next steps" above for unimplemented improvements, in particular
interrupt-driven touch (#1), which is the best candidate for reducing how
often the I2C stall condition triggers in the first place, rather than
just recovering faster after it happens.