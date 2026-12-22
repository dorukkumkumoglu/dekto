// timer.h - one countdown timer, which rings whether or not the device is asleep.
//
// It counts on Clock::monoMs(), the RTC timer, which runs through deep sleep
// and is never moved by NTP: so a timer works before WiFi has ever set the
// time, and survives the device going to sleep halfway through. Its state
// lives in RTC memory (gone with the battery, like the snooze); the length
// last set is a setting (timerSec), so the page opens on it next time.
//
// Asleep, the chip wakes on a timer for it, as for the alarm (Ring::secondsToWake).
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace Timer {

constexpr uint32_t MAX_S = 99 * 60 + 59;        // "99:59", the page's four figures
constexpr uint32_t MORE_S = 60;                 // the ring screen's "1 more min"

enum State : uint8_t { IDLE, RUNNING, PAUSED };

void begin();                   // after settingsLoad()

State    state();
uint32_t length();              // the length last set, seconds (shown when idle)
void     setLength(uint32_t s); // 1..MAX_S; kept for next time

// Starts from the length last set; start(s) sets the length first. extend()
// runs for `s` without changing the length (the ring screen's one more minute).
void start();
void start(uint32_t s);
void extend(uint32_t s);
void pause();
void resume();
void reset();                   // back to idle, the length unchanged

// Milliseconds left, running or paused; the length when idle.
uint32_t leftMs();
// Milliseconds this run was started or extended for, 0 when idle: the
// Timer page's sweep turns once over it.
uint32_t runMs();
// The figures for leftMs(): rounded up, so it shows 5:00 for the first
// second and rings as 0:00 arrives. "05:00" into at least 6 bytes.
void     figures(uint32_t ms, char* out, size_t cap);

// Loop task. True when it has run out, until started() takes it (the ring
// screen is up): back to idle, and rang() is how long it ran for.
bool     due();
void     started();
uint32_t rang();                // seconds it ran for, for the ring screen

// Seconds to the end, -1 when not running. For the deep-sleep wake.
int32_t  secondsLeft();

}  // namespace Timer
