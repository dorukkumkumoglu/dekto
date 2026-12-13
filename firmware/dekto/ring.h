// ring.h - the things that ring at a time: the alarm (alarm.h), the timer
// (timer.h) and reminders (remind.h). One ring screen (app_alarm.cpp) shows
// whichever came due, over any screen, and one sleep timer wakes the device
// for the soonest of them.
#pragma once
#include <stdint.h>

namespace Ring {

// Loop task, a few times a second: opens the ring screen when one is due and
// none is ringing. The alarm first, then the timer, then reminders; another
// one due meanwhile rings when that screen closes.
void poll();

// True once, in the enter() of the screen the ring screen went back to, so
// that screen can come back as it was rather than as freshly opened.
bool returning();

// Seconds to the soonest ring of any kind, -1 when there is none.
int32_t secondsToWake();

}  // namespace Ring
