// dst.h - when a home city's clock changes, worked out on the device.
//
// The forecast brings the UTC offset as it is now (weather.cpp), and nothing
// about the next change. That was enough while awake and online, but an alarm
// or a reminder set before a change rang an hour off after it. The forecast
// also names the time zone; the zones here follow one of four rules, simple
// enough to compute. A zone that is not here keeps the forecast's offset as
// it always did. Pure arithmetic: tests/test_wallclock.cpp.
#pragma once
#include <stdint.h>
#include <string.h>

namespace Dst {

enum Rule : uint8_t { NONE, EU, US, AU, NZ };

struct Zone { const char* name; Rule rule; int16_t stdMin; };   // standard time, minutes from UTC

// Zones whose standard offset is known here, so a forecast that disagrees
// (the law changed) turns the rule off rather than being argued with.
constexpr Zone ZONES[] = {
  { "America/New_York", US, -300 },   { "America/Detroit", US, -300 },
  { "America/Toronto", US, -300 },    { "America/Nassau", US, -300 },
  { "America/Chicago", US, -360 },    { "America/Winnipeg", US, -360 },
  { "America/Denver", US, -420 },     { "America/Boise", US, -420 },
  { "America/Edmonton", US, -420 },   { "America/Los_Angeles", US, -480 },
  { "America/Vancouver", US, -480 },  { "America/Tijuana", US, -480 },
  { "America/Anchorage", US, -540 },  { "America/Halifax", US, -240 },
  { "America/Moncton", US, -240 },    { "America/St_Johns", US, -210 },
  { "Atlantic/Bermuda", US, -240 },
  { "Australia/Sydney", AU, 600 },    { "Australia/Melbourne", AU, 600 },
  { "Australia/Hobart", AU, 600 },    { "Australia/Canberra", AU, 600 },
  { "Australia/Adelaide", AU, 570 },  { "Pacific/Auckland", NZ, 720 },
};

inline const Zone* find(const char* name) {
  for (const Zone& z : ZONES) if (!strcmp(z.name, name)) return &z;
  return nullptr;
}

// Europe changes everywhere at the same moment, 01:00 UTC, so one rule does
// for all of it, less the places that stopped.
inline bool european(const char* name) {
  static const char* const ALSO[] = { "Atlantic/Canary", "Atlantic/Madeira", "Atlantic/Faroe", "Atlantic/Azores",
                                      "Arctic/Longyearbyen", "Africa/Ceuta", "Asia/Nicosia" };
  for (const char* s : ALSO) if (!strcmp(s, name)) return true;
  if (strncmp(name, "Europe/", 7)) return false;
  static const char* const NOT[] = { "Istanbul", "Moscow", "Minsk", "Kaliningrad", "Simferopol", "Volgograd",
                                     "Samara", "Saratov", "Astrakhan", "Ulyanovsk", "Kirov" };
  for (const char* s : NOT) if (!strcmp(s, name + 7)) return false;
  return true;
}

// Days since 1970-01-01 (Howard Hinnant's algorithm, as in remind.cpp).
inline int32_t days(int32_t y, uint32_t m, uint32_t d) {
  y -= m <= 2;
  int32_t era = y / 400;
  uint32_t yoe = (uint32_t)(y - era * 400);
  uint32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + (int32_t)(yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468;
}
// The first Sunday on or after a day. 1970-01-01 was a Thursday.
inline int32_t sunday(int32_t day) { return day + (7 - (day + 4) % 7) % 7; }

inline int32_t yearOf(int64_t local) {
  int32_t day = (int32_t)(local / 86400), y = 1970 + day / 366;
  while (days(y + 1, 1, 1) <= day) ++y;
  return y;
}

// Is summer time on at `t` (UTC epoch)? `stdSec` is the zone's standard offset.
inline bool on(Rule r, int32_t stdSec, uint32_t t) {
  if (r == NONE) return false;
  const int32_t y = yearOf((int64_t)t + stdSec);
  auto utc = [](int32_t day, int32_t sec) { return (int64_t)day * 86400 + sec; };
  int64_t from, to;
  switch (r) {
    case EU:                                                     // last Sundays of March and October
      from = utc(sunday(days(y, 3, 25)), 3600);
      to   = utc(sunday(days(y, 10, 25)), 3600);
      break;
    case US:                                                     // second of March, first of November
      from = utc(sunday(days(y, 3, 8)), 7200 - stdSec);
      to   = utc(sunday(days(y, 11, 1)), 3600 - stdSec);
      break;
    default:                                                     // the south: on over New Year
      from = utc(sunday(r == AU ? days(y, 10, 1) : days(y, 9, 24)), 7200 - stdSec);
      to   = utc(sunday(days(y, 4, 1)), 7200 - stdSec);
      return t < to || t >= from;
  }
  return t >= from && t < to;
}

}  // namespace Dst
