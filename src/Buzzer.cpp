#include "Globals.h"

// tone()'s built-in duration timer runs as an internal callback - under
// heavy interrupt/DMA load (e.g. large SPI canvas blits) there's a chance
// it misfires and leaves the pin oscillating. This tracks our own
// authoritative off-time and force-silences the pin from the main loop,
// independent of whatever the core's tone() implementation is doing
// internally.
static uint32_t buzzerOffAt  = 0;
static bool     buzzerActive = false;

void beep(uint16_t freqHz, uint16_t durationMs) {
    noTone(BUZZER_PIN); // clear any previous tone state before starting a new one
    tone(BUZZER_PIN, freqHz, durationMs);
    buzzerOffAt  = millis() + durationMs;
    buzzerActive = true;
}

void serviceBuzzerWatchdog() {
    if (buzzerActive && (int32_t)(millis() - buzzerOffAt) >= 0) {
        noTone(BUZZER_PIN);
        digitalWrite(BUZZER_PIN, LOW);
        buzzerActive = false;
    }
}
