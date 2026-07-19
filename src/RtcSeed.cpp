#include "Globals.h"

// ---------------- Compile-time RTC seeding ----------------
// TEMPORARY until an RTC backup battery is installed: without one, the
// PCF85063 loses time on every power cycle, so this re-seeds it from the
// firmware's own build timestamp (__DATE__/__TIME__, filled in by the
// compiler) every time you flash. Remove the seedRtcFromCompileTime() call
// in setup() once a battery is on the RTC battery header and the clock
// keeps real time across power cycles on its own.
static int dayOfWeekSakamoto(int y, int m, int d) {
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7; // 0=Sunday..6=Saturday
}

bool seedRtcFromCompileTime() {
    static const char *monthNames = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char monStr[4] = { __DATE__[0], __DATE__[1], __DATE__[2], '\0' };
    const char *pos = strstr(monthNames, monStr);
    if (!pos) return false;
    int month = (pos - monthNames) / 3 + 1;

    int day  = atoi(__DATE__ + 4);
    int year = atoi(__DATE__ + 7);
    int hour = atoi(__TIME__);
    int minute = atoi(__TIME__ + 3);
    int second = atoi(__TIME__ + 6);

    RTCDateTime dt;
    dt.year = year; dt.month = month; dt.day = day;
    dt.hour = hour; dt.minute = minute; dt.second = second;
    dt.weekday = dayOfWeekSakamoto(year, month, day);

    bool ok = rtc.setDateTime(dt);
    if (ok) {
        Serial.print("RTC seeded from compile time: ");
        Serial.print(year); Serial.print('-'); Serial.print(month); Serial.print('-'); Serial.print(day);
        Serial.print(' '); Serial.print(hour); Serial.print(':'); Serial.print(minute); Serial.print(':'); Serial.println(second);
    }
    return ok;
}
