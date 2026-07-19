// Waveshare RP2040-Touch-LCD-1.69 - full peripheral demo
// Display (ST7789V2) + Touch (CST816T) + IMU (QMI8658) + RTC (PCF85063) + Buzzer
//
// Three pages, cycled with the PWR button or a swipe gesture:
//   1. Analog clock (station-clock style)          - PageClock.cpp
//   2. Rolling accel/gyro graphs                    - PageGraphs.cpp
//   3. Diagnostics (status, I2C health, loop rate)   - PageDiag.cpp
//
// This file is intentionally thin: setup() initializes peripherals, loop()
// dispatches to each module at its own rate. All actual logic lives in the
// per-concern files below - see Globals.h for the full module map and the
// shared-state contract between them.
//
// Rendering model: everything below the static header is composed into an
// off-screen 16-bit canvas (GFXcanvas16) in RAM, then blitted to the real
// display - see Globals.cpp for why (no visible "cleared but not yet
// redrawn" flash during redraws).
//
// Build: PlatformIO, framework = arduino, board_build.core = earlephilhower

#include "Globals.h"

void setup() {
    Serial.begin(115200);
    // Give the USB CDC stack time to enumerate so early setup() prints
    // aren't lost. This waits up to 3s for a monitor to attach but won't
    // hang forever if none is connected. In practice this is rarely caught
    // live anyway - use the `status`/`log` serial commands instead (see
    // SerialCommands.cpp) rather than relying on catching this boot output.
    uint32_t serialWaitStart = millis();
    while (!Serial && (millis() - serialWaitStart) < 3000) {
        delay(10);
    }
    Serial.println("\nBooting RP2040-Touch-LCD-1.69 demo...");

    if (!canvas.getBuffer()) {
        Serial.println("[FATAL] Canvas allocation failed - out of RAM. Reduce CANVAS size.");
    }

    // --- Shared I2C bus for touch + IMU + RTC ---
    recoverI2CBus(I2C_SDA_PIN, I2C_SCL_PIN);
    Wire1.setSDA(I2C_SDA_PIN);
    Wire1.setSCL(I2C_SCL_PIN);
    Wire1.begin();
    Wire1.setClock(400000);
    // Without this, a stuck I2C transaction (e.g. the touch controller
    // stretching the clock during heavy multi-touch) can block for a couple
    // of SECONDS before the call finally gives up and returns failure - this
    // was the real cause of the "freeze" symptom, not something the
    // streak-based active recovery in I2CRecovery.cpp could react to, since
    // it only runs *after* a call returns. 50ms makes a stuck transaction
    // fail fast enough for that recovery logic to actually do its job.
    Wire1.setTimeout(50);

    // --- Display SPI ---
    SPI1.setSCK(LCD_SPI_SCK_PIN);
    SPI1.setTX(LCD_SPI_MOSI_PIN);

    pinMode(LCD_BL_PIN, OUTPUT);
    setBacklight(BACKLIGHT_ON_LEVEL);
    wakeBacklight(); // arms the wake-timeout window so boot stays visible,
                      // then normal wake-on-motion/touch rules take over

    tft.init(LCD_WIDTH, LCD_HEIGHT);
    tft.setRotation(0);
    tft.setOffset(LCD_COL_OFFSET, LCD_ROW_OFFSET);
    tft.setSPISpeed(24000000); // was 40MHz - lowered as an experiment: faster
                                 // edge rates on large canvas blits are a
                                 // plausible source of the buzzer-click
                                 // coupling. Raise back toward 40MHz if this
                                 // doesn't help and refresh speed matters more.
    tft.invertDisplay(true);
    Serial.println("Display initialized.");
    drawStaticUI();
    canvas.setTextColor(ST77XX_WHITE, ST77XX_BLACK); // opaque text within the canvas

    // --- Sensors ---
    if (touch.begin()) {
        Serial.println("Touch (CST816T): OK");
    } else {
        Serial.println("[WARN] CST816T touch controller not detected on I2C1");
    }
    if (imu.begin()) {
        Serial.println("IMU (QMI8658): OK");
    } else {
        Serial.println("[WARN] QMI8658 IMU not detected at 0x6B - try IMU_I2C_ADDR = 0x6A");
    }
    if (rtc.begin()) {
        Serial.println("RTC (PCF85063): OK");
        // TEMPORARY - see RtcSeed.cpp. Remove this call once an RTC backup
        // battery is installed.
        seedRtcFromCompileTime();
    } else {
        Serial.println("[WARN] PCF85063 RTC not detected on I2C1");
    }

    pinMode(BUZZER_PIN, OUTPUT);
    digitalWrite(BUZZER_PIN, LOW);
    beep(2000, 80); // startup chirp

    pinMode(PWR_SYS_EN_PIN, OUTPUT);
    digitalWrite(PWR_SYS_EN_PIN, HIGH);
    // Confirmed against Waveshare's own reference code: plain active-low
    // momentary button. INPUT_PULLUP gives a clean idle-high state instead
    // of floating.
    pinMode(PWR_SYS_OUT_PIN, INPUT_PULLUP);

    switchToPage(PAGE_CLOCK);

    Serial.println("Setup complete. Type 'help' + Enter in the serial monitor for commands.");
}

void loop() {
    uint32_t now = millis();
    loopCounter++;
    if (now - lastLoopRateCalc >= 1000) {
        loopsPerSecond = loopCounter;
        loopCounter = 0;
        lastLoopRateCalc = now;
    }

    checkPwrButton();
    serviceBuzzerWatchdog();
    serviceBacklightWake();
    pollSerialCommands();
    if (streamStatus && now - lastStreamPrint >= 200) { // 5Hz
        lastStreamPrint = now;
        printStatus();
    }

    // --- Touch (60Hz) ---
    if (now - lastTouchPoll >= 16) {
        lastTouchPoll = now;
        touch.read(lastTouch);
        if (lastTouch.touched) {
            // Flip to match the display's 180-degree-rotated touch frame,
            // then convert to canvas-local (subtract the header height).
            int16_t absX = LCD_WIDTH  - 1 - lastTouch.x;
            int16_t absY = LCD_HEIGHT - 1 - lastTouch.y;
            lastTouch.x = absX;
            lastTouch.y = absY;
            int16_t canvasY = absY - HEADER_H;
            if (canvasY >= 0 && canvasY < CANVAS_H) {
                addFadeDot(absX, canvasY);
            }
            wakeBacklight();
        }

        // Gesture handling - edge-triggered against lastActedGesture so a
        // gesture value that stays latched across several polls only fires
        // its action ONCE, not repeatedly. (An earlier unguarded version of
        // the tap check was the cause of an occasional multi-second stuck
        // beep - see Buzzer.cpp's watchdog comment.)
        //
        // Control scheme: swipe UP/DOWN always switches pages, on every
        // page including the game. Swipe LEFT/RIGHT and the PWR button are
        // freed up from page-switching duty specifically so the game page
        // can use them as controls (move ship / fire) - left/right does
        // nothing on the other pages. Direction mapping is flipped
        // (UP<->DOWN) to match the same 180-degree touch/display rotation
        // already applied to point coordinates above - untested which way
        // this actually feels right in practice; if page navigation goes
        // the opposite way from the physical swipe, swap the two cases.
        if (lastTouch.gesture != GESTURE_NONE) {
            if (lastTouch.gesture != lastActedGesture && (now - lastGestureActionMs) > GESTURE_COOLDOWN_MS) {
                switch (lastTouch.gesture) {
                    case GESTURE_SINGLE_TAP:
                        beep(3000, 30);
                        lastGestureActionMs = now;
                        break;
                    case GESTURE_SWIPE_UP:
                        previousPage();
                        lastGestureActionMs = now;
                        break;
                    case GESTURE_SWIPE_DOWN:
                        advancePage();
                        lastGestureActionMs = now;
                        break;
                    case GESTURE_SWIPE_LEFT:
                        if (currentPage == PAGE_GAME) {
                            gameMoveLeft();
                            lastGestureActionMs = now;
                        }
                        break;
                    case GESTURE_SWIPE_RIGHT:
                        if (currentPage == PAGE_GAME) {
                            gameMoveRight();
                            lastGestureActionMs = now;
                        }
                        break;
                    default:
                        break;
                }
                lastActedGesture = lastTouch.gesture;
            }
        } else {
            lastActedGesture = GESTURE_NONE; // cleared - next real gesture can re-trigger
        }
    }

    // --- Touch-dot fade animation (~30Hz) ---
    if (now - lastFadeUpdate >= 33) {
        lastFadeUpdate = now;
        updateFadeDots();
    }

    // --- IMU sampling (20Hz) ---
    if (now - lastImuSample >= 50) {
        lastImuSample = now;
        latestImuOk = imu.read(latestImu);
        if (latestImuOk != prevImuOk) {
            Serial.print("[IMU] ");
            Serial.print(latestImuOk ? "recovered at t=" : "read failing, t=");
            Serial.println(now);
            logEvent(latestImuOk ? "IMU recovered" : "IMU read failing");
            prevImuOk = latestImuOk;
        }
        noteI2CResult(latestImuOk);
        if (latestImuOk) {
            pushSample(accelBuf[0], latestImu.ax);
            pushSample(accelBuf[1], latestImu.ay);
            pushSample(accelBuf[2], latestImu.az);
            pushSample(gyroBuf[0], latestImu.gx);
            pushSample(gyroBuf[1], latestImu.gy);
            pushSample(gyroBuf[2], latestImu.gz);
            updateWristRaiseDetector(latestImu.ax, latestImu.ay, latestImu.az);
        }
    }

    // --- RTC (1Hz) ---
    if (now - lastRtcRead >= 1000) {
        lastRtcRead = now;
        latestRtcOk = rtc.getDateTime(latestRtc);
        if (latestRtcOk != prevRtcOk) {
            Serial.print("[RTC] ");
            Serial.print(latestRtcOk ? "recovered at t=" : "read failing, t=");
            Serial.println(now);
            logEvent(latestRtcOk ? "RTC recovered" : "RTC read failing");
            prevRtcOk = latestRtcOk;
        }
        noteI2CResult(latestRtcOk);
    }

    // --- Page dispatch: each page only redraws while it's the active one ---
    if (currentPage == PAGE_CLOCK) {
        if (!clockFaceDrawn || now - lastClockDraw >= 1000) {
            lastClockDraw = now;
            drawClock(latestRtc, latestRtcOk);
        }
    }
    if (currentPage == PAGE_GRAPHS && now - lastGraphDraw >= 100) {
        lastGraphDraw = now;
        drawGraphsPage();
    }
    if (currentPage == PAGE_DIAG && now - lastDiagUpdate >= 500) {
        lastDiagUpdate = now;
        drawDiagnostics(now);
    }
    if (currentPage == PAGE_GAME) {
        updateAndDrawGame(now); // rate-limits itself internally
    }
}
