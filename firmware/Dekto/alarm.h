// alarm.h - one daily alarm, which rings whether or not the device is asleep.
//
// The time and the on switch are settings (alarmMinute, alarmOn in
// settings.h), kept in flash. What only matters until the next power cycle
// lives in RTC memory: which ring has been dealt with, a snooze, and the time
// the sleep timer was set for. All of it needs the wall clock: until NTP has
// set it once, the alarm cannot know when 7:00 is, and it says so.
//
// Asleep, the chip wakes on a timer (Power::sleepNow asks Ring::secondsToWake,
// which asks secondsLeft()). The RTC clock that times the sleep is the same
// one that keeps the time, so the wake lands on the minute; one that lands
// early goes back to sleep for the rest (Power::confirmWake).
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace Alarm {

constexpr uint32_t SNOOZE_S = 9 * 60;           // the classic nine minutes
constexpr uint32_t RING_S = 5 * 60;             // unanswered this long: snooze
constexpr uint8_t  AUTO_SNOOZES = 2;            // then a third unanswered ring stops it
constexpr uint32_t LATE_S = 10 * 60;            // a ring missed by more than this is let go

void begin();                   // after settingsLoad()

bool     on();
uint16_t minute();              // 0..1439, local time
void     set(uint16_t minute);  // sets the time and turns it on
void     setOn(bool on);

// Loop task. True when a ring should start now: the alarm's time has come
// (and that ring has not been dealt with), or a snooze has run out.
bool due();
void started();                 // the ring screen is up; this ring is dealt with
uint16_t ringMinute();          // what started() rang for: the alarm's minute, or the snooze's
void snooze(bool byHand = true);
void stop();
bool snoozed();
uint32_t snoozeEnd();           // epoch; 0 when not snoozed
uint8_t  autoSnoozes();         // unanswered rings so far in this run

// Seconds to the next ring, snooze included; -1 when there is none or the
// clock is not set. What the deep-sleep wake is set from.
int32_t secondsLeft();
// "Rings in 7 h 12 min", "Snoozed until 7:09", "Off", "Clock not set".
void status(char* out, size_t cap);
// "7:00"
void timeStr(uint16_t minute, char* out, size_t cap);

}  // namespace Alarm
