// remind.h - reminders: notes that ring at a time.
//
// Since 2026-12-16 a reminder is a note with a time on it (notes.h keeps the
// time with the note): made in Notes ("New note or reminder...", saying a time) or by voice through
// the Assistant ("remind me at 5 to call the bank"), shown in Notes with a
// clock beside it, and rung over any screen by the ring screen
// (app_alarm.cpp), asleep or not. The times are UTC epoch seconds, so they
// need the wall clock, and without it nothing can be set or ring.
//
// Done takes the time off and keeps the note. Snooze puts it ten minutes on;
// unanswered it snoozes itself twice, then the time is let go. One whose time
// passed while the device was off rings late rather than never.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "notes.h"

namespace Remind {

constexpr uint8_t  MAX = Notes::MAX;            // every note may have one
constexpr uint8_t  TEXT_MAX = Notes::TEXT_MAX;  // longer is cut at a word
constexpr uint32_t SNOOZE_S = 10 * 60;
constexpr uint8_t  AUTO_SNOOZES = 2;            // unanswered rings that snooze; the next lets go
constexpr uint32_t AHEAD_S = 366UL * 86400;     // the furthest ahead one may be set

enum Result : uint8_t { OK, EMPTY, FULL, PAST, TOO_FAR, NO_CLOCK, STORAGE, MISSING };

// Carries over reminders from the store they had before they were notes,
// once. After Notes::begin().
void begin();

// The notes with a time, soonest first.
uint8_t     count();
uint32_t    at(uint8_t i);
const char* text(uint8_t i);
int16_t     note(uint8_t i);    // its index in Notes; -1 past the end

// Whether `at` can be set now: OK, NO_CLOCK, PAST or TOO_FAR.
Result check(uint32_t at);
// A new note with a time. The text is folded to the panel's characters like
// any note, and cut at a word past TEXT_MAX rather than refused.
Result add(const char* text, uint32_t at);
Result remove(uint8_t i);       // takes the time off; the note stays
const char* why(Result r);      // a short reason, for the Assistant's reply

// "2026-12-15 09:30" (or "2026-12-15T09:30"), local time, to UTC epoch
// seconds at that offset; 0 for anything else.
uint32_t parse(const char* s, int32_t utcOffset);
// When `at` falls as seen from `now`, both UTC epoch, in local time:
// "Today", "Tomorrow", or "Tue 15 Dec". "9:30" for the time.
void dayStr(uint32_t at, uint32_t now, int32_t utcOffset, char* out, size_t cap);
// Short, for a list row: "9:30" today, "Tue 9:30" within the week ahead,
// else "15 Dec".
void shortStr(uint32_t at, uint32_t now, int32_t utcOffset, char* out, size_t cap);
void timeStr(uint32_t at, int32_t utcOffset, char* out, size_t cap);
// "2026-12-15 09:30" for `at`: what the Assistant is shown.
void isoStr(uint32_t at, int32_t utcOffset, char* out, size_t cap);

// Loop task. due(): the soonest has come. started() holds it as ringing,
// which the ring screen reads; then one of stop() (done: the time comes off)
// or snooze() (SNOOZE_S on). Its note keeps its time in flash until one of
// them is saved; false means that failed and it is still ringing.
bool        due();
void        started();
const char* ringText();
uint32_t    ringAt();           // when it was set for, before any snooze
bool        snooze(bool byHand = true);
bool        stop();

// Seconds to the soonest, -1 when there is none or no clock. For the wake.
int32_t secondsLeft();

}  // namespace Remind
