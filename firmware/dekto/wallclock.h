// wallclock.h — what time it is, which this device has never known.
//
// Deep sleep reboots the chip, so millis() is uptime since the last wake and
// nothing more. The RTC timer keeps counting through deep sleep though, and
// ESP-IDF carries system time across it, so one NTP sync survives every
// subsequent wake until the battery comes out.
//
// The power rule this module lives under: **it never turns the radio on.** It
// syncs opportunistically, only when something else already had the radio up,
// and only when the clock is stale. Bringing up WiFi to learn the time would
// cost more than not knowing it.
//
// Keep the last offset for the home coordinates in NVS. A home forecast
// refreshes it. UTC can be usable for TLS before local time is available.
#pragma once
#include "config.h"

namespace Clock {

void begin();
void tick(uint32_t now);

bool valid();                 // UTC is synchronized
bool localValid();            // UTC and a known home offset
void setHome(float lat, float lon);
// The offset now, from a home forecast, and its time zone's name if it gave
// one ("Europe/London"): from that, the changes to come are worked out (dst.h).
void setUtcOffset(int32_t seconds, const char* zone = nullptr);
// Local minus UTC, seconds, at a UTC epoch; 0 is now.
int32_t utcOffset(uint32_t at = 0);
// Local wall time, as seconds since 1970-01-01 00:00 local, to a UTC epoch. An
// hour that happens twice is its first; one that is skipped is an hour later.
uint32_t toUtc(int64_t local);
const char* zoneName();       // the home city's, "" when not known

// "14:32" into a caller's buffer of at least 6 bytes. Writes "--:--" when the
// clock has never been set, which is honest and tells you to go online.
void hhmm(char* out, size_t cap);
void dateStr(char* out, size_t cap);        // "Mon 7 Sep"
uint16_t minuteOfDay();                     // 0..1439; 0xFFFF when unset
int32_t  secondOfDay();                     // 0..86399; -1 when unset

// For stamping things that are kept: UTC seconds now, 0 when the clock has
// never been set. A stamp is shown later in the then-current UTC offset.
uint32_t epoch();
void stampStr(uint32_t epoch, char* out, size_t cap);   // "Tue 3 Nov 14:32"; "" for 0

// Milliseconds on the RTC timer: counts from power-on, straight through deep
// sleep, and is never moved by NTP. For durations that must outlast a sleep
// (the timer), whether or not the time of day is known. Calibrated RC, so it
// can drift by about as much as the time of day does asleep.
uint64_t monoMs();

}  // namespace Clock
