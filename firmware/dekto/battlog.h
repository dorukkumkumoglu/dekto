// battlog.h - how fast the battery goes, measured by the device itself.
//
// Nothing on the board senses current, so this is the gauge's own percentage
// against the clock: awake and asleep kept apart, across deep sleep (the
// record lives in RTC memory). It is only as good as the gauge's curve, so it
// wants hours, not minutes. Charging is not sensed either: a reading that has
// climbed is taken as the charger, and starts the record again. Pure, for the
// host tests (tests/test_power.cpp).
#pragma once
#include <stdint.h>

namespace BattLog {

struct Log {
  uint32_t magic;
  float    pct;          // the last reading
  float    low;          // the lowest since the record began
  uint64_t at;           // when it was, RTC ms
  float    drop[2];      // percent lost, [0] awake, [1] asleep
  uint64_t ms[2];        // over this long
};
constexpr uint32_t MAGIC = 0xBA77106;
constexpr float    CHARGED = 4.0f;                    // this far over the lowest is a charger
constexpr float    MIN_DROP = 4.0f;                   // enough lost to divide by
constexpr uint64_t MIN_MS = 45ULL * 60 * 1000;

inline void restart(Log& l, float pct, uint64_t now) {
  l = {};
  l.magic = MAGIC;
  l.pct = l.low = pct;
  l.at = now;
}
// A reading; `slept` when the time since the last one was spent in deep sleep.
inline void add(Log& l, float pct, uint64_t now, bool slept) {
  if (l.magic != MAGIC || now < l.at || pct > l.low + CHARGED) { restart(l, pct, now); return; }
  const uint8_t k = slept ? 1 : 0;
  l.drop[k] += l.pct - pct;
  l.ms[k] += now - l.at;
  l.pct = pct;
  l.at = now;
  if (pct < l.low) l.low = pct;
}
// Percent an hour awake, or -1 until there is enough to go on.
inline float perHour(const Log& l) {
  if (l.magic != MAGIC || l.drop[0] < MIN_DROP || l.ms[0] < MIN_MS) return -1;
  return l.drop[0] * 3600000.0f / (float)l.ms[0];
}

}  // namespace BattLog
