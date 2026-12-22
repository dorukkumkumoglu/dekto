// power.h — battery gauge, idle sleep.
#pragma once
#include "config.h"

namespace Power {

void begin();
void tick(uint32_t now);

float   volts();
uint8_t percent();

// At or under this the pip shows an exclamation mark (ui::battery).
constexpr uint8_t LOW_PCT = 10;
// "3.1% an hour" awake, as measured since the last charge (battlog.h).
void useText(char* out, size_t cap);

// The mic's analog front end shares the rail the ADC samples, and WiFi/SPI
// bursts sag the cell 100-200 mV through its internal resistance. Anything
// that cares holds the gauge off rather than reading a lie.
//
// Claims are counted, not latched: the mic and the radio can be up at once, and
// whichever released first would otherwise re-arm the gauge under the other.
// Every suppress(true) needs its suppress(false).
void suppress(bool v);

// The CPU idles at CPU_MHZ and runs at BOOST_MHZ while anything holds a claim:
// the desk scrolling, an Assistant request, a game. Counted like suppress(),
// so one claimant letting go never slows another down, and every boost(true)
// needs its boost(false). Only the CPU changes: APB stays at 80 MHz across
// 80/160/240, so SPI, LEDC, I2S, UART and the timers do not notice.
void boost(bool v);
// The clock boost() runs at: Settings > Performance's CPU clock (BOOST_MHZ
// until 2026-12-16). Applied at once if a claim is held.
void setBoostMhz(uint32_t mhz);

void sleepNow();               // blank the panel, EXT1 wake on switch 3
// First line of setup(). After an EXT1 wake, returns only if switch 3 is still
// held at WAKE_HOLD_MS; a short press goes straight back to sleep.
void confirmWake();
// Deep sleep reboots, so RAM is gone on wake. An app holding state that only
// it can save (a running game) registers here; null clears it.
void onSleep(void (*fn)());
void setIdleTimeout(uint16_t seconds);   // 0 disables

}  // namespace Power
