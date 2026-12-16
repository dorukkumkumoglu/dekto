// remind.h - reminders: a few lines of text, each to ring at a time.
//
// Set by voice through the Assistant ("remind me at 5 to call the bank"),
// shown and deleted on Clock's Reminders page, and rung over any screen by
// the ring screen (app_alarm.cpp), asleep or not. Kept in their own NVS blob,
// so they outlast a flat battery; the times are UTC epoch seconds, so they
// need the wall clock, and without it nothing can be set or ring.
//
// A reminder leaves the list when it starts ringing. Snooze puts it back ten
// minutes on; unanswered it snoozes itself twice, then it is let go. One whose
// time passed while the device was off rings late rather than never.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace Remind {

constexpr uint8_t  MAX = 8;                     // reminders kept
constexpr uint8_t  TEXT_MAX = 60;               // characters each; longer is cut at a word
constexpr uint32_t SNOOZE_S = 10 * 60;
constexpr uint8_t  AUTO_SNOOZES = 2;            // unanswered rings that snooze; the next lets go
constexpr uint32_t AHEAD_S = 366UL * 86400;     // the furthest ahead one may be set

enum Result : uint8_t { OK, EMPTY, FULL, PAST, TOO_FAR, NO_CLOCK, STORAGE, MISSING };

void begin();

uint8_t     count();
uint32_t    at(uint8_t i);      // UTC epoch; 0 is the soonest
const char* text(uint8_t i);

// The text is folded to the panel's characters like a note, and cut at a word
// past TEXT_MAX rather than refused: a reminder is still worth having short.
Result add(const char* text, uint32_t at);
Result remove(uint8_t i);
const char* why(Result r);      // a short reason, for the Assistant's reply

// "2026-12-15 09:30" (or "2026-12-15T09:30"), local time, to UTC epoch
// seconds at that offset; 0 for anything else.
uint32_t parse(const char* s, int32_t utcOffset);
// When `at` falls as seen from `now`, both UTC epoch, in local time:
// "Today", "Tomorrow", or "Tue 15 Dec". "9:30" for the time.
void dayStr(uint32_t at, uint32_t now, int32_t utcOffset, char* out, size_t cap);
void timeStr(uint32_t at, int32_t utcOffset, char* out, size_t cap);
// "2026-12-15 09:30" for `at`: what the Assistant is shown.
void isoStr(uint32_t at, int32_t utcOffset, char* out, size_t cap);

// Loop task. due(): the soonest has come. started() takes it out of the list
// into the ringing slot, which the ring screen reads; then one of stop()
// (done) or snooze() (back in the list, SNOOZE_S on). False keeps it active.
bool        due();
void        started();
const char* ringText();
uint32_t    ringAt();           // when it was set for, before any snooze
bool        snooze(bool byHand = true);
bool        stop();

// Seconds to the soonest, -1 when there is none or no clock. For the wake.
int32_t secondsLeft();

}  // namespace Remind
