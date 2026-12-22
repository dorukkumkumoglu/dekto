// alarm.cpp - see alarm.h.
#include "alarm.h"
#include "settings.h"
#include "wallclock.h"
#include <stdio.h>

#ifndef RTC_DATA_ATTR
#define RTC_DATA_ATTR   // off-target
#endif

namespace Alarm {
namespace {

constexpr uint32_t MAGIC = 0xA1A2A003;

// Survive deep sleep, not a power cycle; a cold boot starts them again.
RTC_DATA_ATTR uint32_t rtcMagic = 0;
// Rings at or before this epoch never sound. Set when the alarm is set or
// turned on (so setting 7:00 at 7:05 waits for tomorrow) and when a ring
// starts. 0: not known yet, taken as "now" the first time the clock is set.
RTC_DATA_ATTR uint32_t rtcDealt = 0;
RTC_DATA_ATTR uint32_t rtcSnooze = 0;     // epoch the snooze ends; 0 for none
RTC_DATA_ATTR uint8_t  rtcAuto = 0;       // unanswered rings in a row
uint16_t ringingFor = 0;                   // minute of the day, for the ring screen

// The most recent time the alarm's minute came round, at or before `now`, as
// UTC epoch seconds.
uint32_t lastRing(uint32_t now) {
  int64_t local = (int64_t)now + Clock::utcOffset();
  int64_t day = local - ((local % 86400) + 86400) % 86400;
  int64_t at = day + (int64_t)alarmMinute * 60;
  if (at > local) at -= 86400;
  return Clock::toUtc(at);
}
// And the next, which can be 23 or 25 hours after it when the clocks change.
uint32_t nextRing(uint32_t now) {
  int64_t local = (int64_t)now + Clock::utcOffset();
  int64_t at = local - ((local % 86400) + 86400) % 86400 + (int64_t)alarmMinute * 60;
  if (at <= local) at += 86400;
  return Clock::toUtc(at);
}

void dealtNow() { rtcDealt = Clock::epoch(); }

}  // namespace

void begin() {
  if (rtcMagic != MAGIC) {
    rtcMagic = MAGIC;
    rtcDealt = rtcSnooze = 0;
    rtcAuto = 0;
  }
}

bool     on()     { return alarmOn; }
uint16_t minute() { return alarmMinute; }

void set(uint16_t m) {
  alarmMinute = m % 1440;
  alarmOn = true;
  rtcSnooze = 0;
  rtcAuto = 0;
  dealtNow();
  settingsMarkDirty();
}

void setOn(bool v) {
  if (v == alarmOn) return;
  alarmOn = v;
  rtcSnooze = 0;
  rtcAuto = 0;
  dealtNow();
  settingsMarkDirty();
}

bool due() {
  uint32_t now = Clock::epoch();
  if (!now) return false;
  if (!rtcDealt) rtcDealt = now;        // the clock was just set: nothing is owed
  if (rtcSnooze && now >= rtcSnooze) return true;
  if (!alarmOn || !Clock::localValid()) return false;
  uint32_t at = lastRing(now);
  return at > rtcDealt && now - at < LATE_S;
}

void started() {
  if (rtcSnooze) {
    int64_t local = (int64_t)rtcSnooze + Clock::utcOffset(rtcSnooze);
    ringingFor = (uint16_t)((((local % 86400) + 86400) % 86400) / 60);
  } else {
    ringingFor = alarmMinute;
  }
  rtcSnooze = 0;
  dealtNow();
}

void snooze(bool byHand) {
  uint32_t now = Clock::epoch();
  if (!now) return;
  rtcAuto = byHand ? 0 : (uint8_t)(rtcAuto + 1);
  if (!byHand && rtcAuto > AUTO_SNOOZES) { stop(); return; }
  rtcSnooze = now + SNOOZE_S;
}

void stop() {
  rtcSnooze = 0;
  rtcAuto = 0;
  dealtNow();
}

uint16_t ringMinute()  { return ringingFor; }
bool     snoozed()     { return rtcSnooze != 0; }
uint32_t snoozeEnd()   { return rtcSnooze; }
uint8_t  autoSnoozes() { return rtcAuto; }

int32_t secondsLeft() {
  uint32_t now = Clock::epoch();
  if (!now) return -1;
  int64_t best = -1;
  if (rtcSnooze) best = rtcSnooze > now ? rtcSnooze - now : 0;
  if (alarmOn && Clock::localValid()) {
    uint32_t at = lastRing(now), dealt = rtcDealt ? rtcDealt : now;
    // Owed and not yet rung (the loop is about to): now. Otherwise tomorrow's.
    int64_t left = (at > dealt && now - at < LATE_S) ? 0 : (int64_t)nextRing(now) - now;
    if (best < 0 || left < best) best = left;
  }
  return (int32_t)best;
}

void timeStr(uint16_t m, char* out, size_t cap) {
  snprintf(out, cap, "%u:%02u", (unsigned)(m / 60 % 24), (unsigned)(m % 60));
}

void status(char* out, size_t cap) {
  if (!alarmOn && !rtcSnooze) { snprintf(out, cap, "Off"); return; }
  if (!Clock::localValid()) { snprintf(out, cap, "Clock not set"); return; }
  if (rtcSnooze) {
    int64_t local = (int64_t)rtcSnooze + Clock::utcOffset(rtcSnooze);
    char t[8];
    timeStr((uint16_t)((((local % 86400) + 86400) % 86400) / 60), t, sizeof(t));
    snprintf(out, cap, "Snoozed until %s", t);
    return;
  }
  int32_t s = secondsLeft();
  // Rounded up: an alarm 30 s away rings "in 1 min", not "in 0 min".
  uint32_t mins = (uint32_t)(s + 59) / 60;
  if (mins >= 60) snprintf(out, cap, "Rings in %u h %u min", (unsigned)(mins / 60), (unsigned)(mins % 60));
  else            snprintf(out, cap, "Rings in %u min", (unsigned)mins);
}

}  // namespace Alarm
