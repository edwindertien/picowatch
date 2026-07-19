#include "Globals.h"

// ---------------- Persistent event log ----------------
// Anything printed live is lost if no monitor was connected at the time -
// this keeps the last N events in RAM so `log` can retrieve history after
// connecting, regardless of when the events actually happened.
static const uint8_t LOG_CAPACITY = 20;
struct LogEntry { uint32_t t; char msg[40]; };
static LogEntry eventLog[LOG_CAPACITY];
static uint8_t  logHead  = 0;
static uint8_t  logCount = 0;

void logEvent(const char *msg) {
    LogEntry &e = eventLog[logHead];
    e.t = millis();
    strncpy(e.msg, msg, sizeof(e.msg) - 1);
    e.msg[sizeof(e.msg) - 1] = '\0';
    logHead = (logHead + 1) % LOG_CAPACITY;
    if (logCount < LOG_CAPACITY) logCount++;
}

static void printLog() {
    if (logCount == 0) {
        Serial.println("[log] (empty - no fault/recovery events recorded yet)");
        return;
    }
    Serial.print("[log] last ");
    Serial.print(logCount);
    Serial.println(" events, oldest first:");
    uint8_t start = (logCount < LOG_CAPACITY) ? 0 : logHead;
    for (uint8_t i = 0; i < logCount; i++) {
        uint8_t idx = (start + i) % LOG_CAPACITY;
        Serial.print("  t=");
        Serial.print(eventLog[idx].t);
        Serial.print("ms  ");
        Serial.println(eventLog[idx].msg);
    }
}

// ---------------- Serial command interface ----------------
// Query/response instead of relying on catching a live stream at the right
// moment - type a command, get an answer, any time.
bool     streamStatus    = false;
uint32_t lastStreamPrint = 0;
static char    cmdBuf[32];
static uint8_t cmdLen = 0;

void printStatus() {
    Serial.print("[status] t=");
    Serial.print(millis() / 1000);
    Serial.print("s page=");
    Serial.print((int)currentPage);
    Serial.print(" touch=");
    Serial.print(touch.irqAsserted() ? "irq" : "poll");
    Serial.print(" imu=");
    Serial.print(latestImuOk ? "ok" : "FAIL");
    Serial.print(" rtc=");
    Serial.print(latestRtcOk ? "ok" : "FAIL");
    Serial.print(" i2cRecoveries=");
    Serial.print(i2cRecoveryCount);
    Serial.print(" pwrPresses=");
    Serial.print(pwrPressCount);
    Serial.print(" loopsPerSec=");
    Serial.println(loopsPerSecond);
}

static void printHelp() {
    Serial.println("Commands (case-sensitive, then press Enter):");
    Serial.println("  status      - one-shot status line");
    Serial.println("  log         - dump recorded fault/recovery history");
    Serial.println("  stream on   - print status at 5Hz until 'stream off'");
    Serial.println("  stream off  - stop streaming");
    Serial.println("  help        - this message");
}

static void handleCommand(const char *cmd) {
    if (strcmp(cmd, "status") == 0) {
        printStatus();
    } else if (strcmp(cmd, "log") == 0 || strcmp(cmd, "faults") == 0) {
        printLog();
    } else if (strcmp(cmd, "stream on") == 0) {
        streamStatus = true;
        Serial.println("Streaming status at 5Hz. Send 'stream off' to stop.");
    } else if (strcmp(cmd, "stream off") == 0) {
        streamStatus = false;
        Serial.println("Streaming stopped.");
    } else if (strcmp(cmd, "help") == 0) {
        printHelp();
    } else {
        Serial.print("Unknown command: '");
        Serial.print(cmd);
        Serial.println("'");
        printHelp();
    }
}

void pollSerialCommands() {
    while (Serial.available()) {
        char c = Serial.read();
        if (c == '\n' || c == '\r') {
            if (cmdLen > 0) {
                cmdBuf[cmdLen] = '\0';
                handleCommand(cmdBuf);
                cmdLen = 0;
            }
        } else if (cmdLen < sizeof(cmdBuf) - 1) {
            cmdBuf[cmdLen++] = c;
        }
    }
}
