// remind.cpp - see remind.h.
#include "remind.h"
#include "notes.h"
#include "wallclock.h"
#include <Preferences.h>
#include <stdio.h>
#include <string.h>

namespace Remind {
namespace {

struct Item {
  uint32_t at;                    // when it rings next
  uint32_t first;                 // when it was set for, snoozes aside
  uint8_t  snoozes;               // unanswered rings so far
  char     text[TEXT_MAX + 1];
};

// One blob, written whole (under 600 bytes), kept soonest first. The magic
// changes whenever this layout does, so an unknown blob reads as empty.
struct Store {
  uint8_t magic;
  uint8_t count;
  Item    items[MAX];
};
constexpr uint8_t MAGIC = 0x52;

Store st = {};
Item  ring = {};                  // the one ringing, out of the list
bool  ringing = false;

bool save() {
  Preferences p;
  if (!p.begin("remind", false)) return false;
  bool ok = p.putBytes("list", &st, sizeof(st)) == sizeof(st);
  p.end();
  return ok;
}

// Into the list at its place by time; false when full.
bool insert(const Item& it) {
  if (st.count >= MAX) return false;
  uint8_t i = st.count;
  while (i > 0 && st.items[i - 1].at > it.at) { st.items[i] = st.items[i - 1]; i--; }
  st.items[i] = it;
  st.count++;
  return true;
}

// Days since 1970-01-01 for a date in the proleptic Gregorian calendar, and
// back (Howard Hinnant's algorithms): no timegm, no time zone database.
int32_t daysFrom(int32_t y, uint32_t m, uint32_t d) {
  y -= m <= 2;
  int32_t era = (y >= 0 ? y : y - 399) / 400;
  uint32_t yoe = (uint32_t)(y - era * 400);
  uint32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int32_t)doe - 719468;
}

void civil(int32_t z, int32_t& y, uint32_t& m, uint32_t& d) {
  z += 719468;
  int32_t era = (z >= 0 ? z : z - 146096) / 146097;
  uint32_t doe = (uint32_t)(z - era * 146097);
  uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  y = (int32_t)yoe + era * 400;
  uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  uint32_t mp = (5 * doy + 2) / 153;
  d = doy - (153 * mp + 2) / 5 + 1;
  m = mp < 10 ? mp + 3 : mp - 9;
  y += m <= 2;
}

int64_t localOf(uint32_t at, int32_t off) { return (int64_t)at + off; }
int32_t dayOf(int64_t local) { return (int32_t)((local - (((local % 86400) + 86400) % 86400)) / 86400); }

}  // namespace

void begin() {
  st = {};
  st.magic = MAGIC;
  Preferences p;
  if (!p.begin("remind", true)) return;
  static Store tmp;
  tmp = {};
  size_t n = p.getBytesLength("list") == sizeof(Store) ? p.getBytes("list", &tmp, sizeof(tmp)) : 0;
  p.end();
  if (n != sizeof(tmp) || tmp.magic != MAGIC || tmp.count > MAX) return;
  for (uint8_t i = 0; i < tmp.count; i++) tmp.items[i].text[TEXT_MAX] = 0;
  st = tmp;
}

uint8_t     count()         { return st.count; }
uint32_t    at(uint8_t i)   { return i < st.count ? st.items[i].at : 0; }
const char* text(uint8_t i) { return i < st.count ? st.items[i].text : ""; }

Result add(const char* in, uint32_t when) {
  uint32_t now = Clock::epoch();
  if (!now) return NO_CLOCK;
  char t[Notes::TEXT_MAX + 1];
  size_t n = Notes::clean(in, t, sizeof(t));
  if (!n) return EMPTY;
  if (n > TEXT_MAX) {
    // At the last space that keeps it in, if that leaves most of it; then no
    // dangling comma or dash.
    size_t cut = TEXT_MAX;
    for (size_t i = TEXT_MAX; i > TEXT_MAX / 2; i--) if (t[i] == ' ') { cut = i; break; }
    t[cut] = 0;
    while (cut > 0 && strchr(" ,;:-", t[cut - 1])) t[--cut] = 0;
  }
  if (when <= now) return PAST;
  if (when - now > AHEAD_S) return TOO_FAR;
  Item it = {};
  it.at = it.first = when;
  strlcpy(it.text, t, sizeof(it.text));
  if (!insert(it)) return FULL;
  return save() ? OK : STORAGE;
}

Result remove(uint8_t i) {
  if (i >= st.count) return MISSING;
  for (uint8_t j = i; j + 1 < st.count; j++) st.items[j] = st.items[j + 1];
  st.count--;
  st.items[st.count] = {};
  return save() ? OK : STORAGE;
}

const char* why(Result r) {
  switch (r) {
    case OK:       return "Saved.";
    case EMPTY:    return "There was nothing to remind.";
    case FULL:     return "Reminders hold 8. Remove one first.";
    case PAST:     return "That time has passed.";
    case TOO_FAR:  return "That is more than a year away.";
    case NO_CLOCK: return "The clock is not set yet: connect WiFi once.";
    case MISSING:  return "There is no such reminder.";
    default:       return "Could not save it.";
  }
}

uint32_t parse(const char* s, int32_t off) {
  if (!s) return 0;
  int y = 0, mo = 0, d = 0, h = 0, mi = 0, n = 0;
  char sep = 0;
  if (sscanf(s, "%4d-%2d-%2d%c%2d:%2d%n", &y, &mo, &d, &sep, &h, &mi, &n) != 6 || s[n]) return 0;
  if ((sep != ' ' && sep != 'T') || y < 2020 || y > 2100 || mo < 1 || mo > 12 || d < 1 || h < 0 || h > 23 || mi < 0 || mi > 59) return 0;
  static const uint8_t DAYS[] = { 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
  bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
  if (d > DAYS[mo - 1] || (mo == 2 && d == 29 && !leap)) return 0;
  int64_t local = (int64_t)daysFrom(y, (uint32_t)mo, (uint32_t)d) * 86400 + h * 3600 + mi * 60;
  int64_t utc = local - off;
  return utc > 0 ? (uint32_t)utc : 0;
}

void dayStr(uint32_t when, uint32_t now, int32_t off, char* out, size_t cap) {
  int32_t day = dayOf(localOf(when, off)), today = dayOf(localOf(now, off));
  if (day == today)     { snprintf(out, cap, "Today"); return; }
  if (day == today + 1) { snprintf(out, cap, "Tomorrow"); return; }
  static const char* const WD[] = { "Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed" };   // 1970-01-01 was a Thursday
  static const char* const MON[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
  int32_t y; uint32_t m, d;
  civil(day, y, m, d);
  snprintf(out, cap, "%s %u %s", WD[((day % 7) + 7) % 7], (unsigned)d, MON[m - 1]);
}

void timeStr(uint32_t when, int32_t off, char* out, size_t cap) {
  int64_t local = localOf(when, off);
  uint32_t sec = (uint32_t)(((local % 86400) + 86400) % 86400);
  snprintf(out, cap, "%u:%02u", (unsigned)(sec / 3600), (unsigned)(sec / 60 % 60));
}

void isoStr(uint32_t when, int32_t off, char* out, size_t cap) {
  int64_t local = localOf(when, off);
  int32_t y; uint32_t m, d;
  civil(dayOf(local), y, m, d);
  uint32_t sec = (uint32_t)(((local % 86400) + 86400) % 86400);
  snprintf(out, cap, "%04d-%02u-%02u %02u:%02u", (int)y, (unsigned)m, (unsigned)d,
           (unsigned)(sec / 3600), (unsigned)(sec / 60 % 60));
}

bool due() {
  uint32_t now = Clock::epoch();
  return now && st.count && st.items[0].at <= now;
}

void started() {
  if (!st.count) return;
  ring = st.items[0];
  ringing = true;
  remove(0);
}

const char* ringText() { return ringing ? ring.text : ""; }
uint32_t    ringAt()   { return ringing ? ring.first : 0; }

void snooze(bool byHand) {
  if (!ringing) return;
  ringing = false;
  uint32_t now = Clock::epoch();
  if (!now) return;
  ring.snoozes = byHand ? 0 : (uint8_t)(ring.snoozes + 1);
  if (!byHand && ring.snoozes > AUTO_SNOOZES) return;   // unanswered three times: let go
  ring.at = now + SNOOZE_S;
  if (insert(ring)) save();
}

void stop() { ringing = false; }

int32_t secondsLeft() {
  uint32_t now = Clock::epoch();
  if (!now || !st.count) return -1;
  return st.items[0].at > now ? (int32_t)(st.items[0].at - now) : 0;
}

}  // namespace Remind
