// remind.cpp - see remind.h.
#include "remind.h"
#include "notes.h"
#include "wallclock.h"
#include <Preferences.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

namespace Remind {
namespace {

// The store reminders had before they were notes (until 2026-12-16): read
// once by begin(), turned into notes and erased.
struct OldItem { uint32_t at, first; uint8_t snoozes; char text[61]; };
struct OldStore { uint8_t magic, count; OldItem items[8]; };
constexpr uint8_t OLD_MAGIC = 0x52;

// The one ringing: its note, and enough of it to find it again if the
// notes moved under it (nothing should change them while it rings).
bool     ringing = false;
uint8_t  ringNote = 0;
uint32_t ringSaved = 0, ringFirst = 0;
uint8_t  ringSnoozes = 0;
char     ringWords[Notes::TEXT_MAX + 1];

// The notes with a time, soonest first: their indexes in Notes.
uint8_t order(uint8_t (&idx)[Notes::MAX]) {
  uint8_t n = 0;
  for (uint8_t i = 0; i < Notes::count(); i++) {
    uint32_t t = Notes::remindAt(i);
    if (!t) continue;
    uint8_t j = n++;
    while (j > 0 && Notes::remindAt(idx[j - 1]) > t) { idx[j] = idx[j - 1]; j--; }
    idx[j] = i;
  }
  return n;
}

// The ringing note's index now, -1 when it is gone.
int16_t ringIndex() {
  auto same = [](uint8_t i) { return Notes::savedAt(i) == ringSaved && !strcmp(Notes::text(i), ringWords); };
  if (ringNote < Notes::count() && same(ringNote)) return ringNote;
  for (uint8_t i = 0; i < Notes::count(); i++) if (same(i)) return i;
  return -1;
}

// The soonest that is not ringing, -1 for none.
int16_t soonest() {
  int16_t ring = ringing ? ringIndex() : -1, best = -1;
  for (uint8_t i = 0; i < Notes::count(); i++) {
    uint32_t t = Notes::remindAt(i);
    if (t && i != ring && (best < 0 || t < Notes::remindAt((uint8_t)best))) best = i;
  }
  return best;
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
  ringing = false;
  Preferences p;
  if (!p.begin("remind", true)) return;
  bool any = p.isKey("list");
  if (!any) { p.end(); return; }
  OldStore* old = (OldStore*)calloc(1, sizeof(OldStore));   // once: not kept in RAM
  size_t n = old && p.getBytesLength("list") == sizeof(OldStore) ? p.getBytes("list", old, sizeof(*old)) : 0;
  p.end();
  if (n == sizeof(*old) && old->magic == OLD_MAGIC && old->count <= 8) {
    // Latest first, so the soonest ends up nearest the top of Notes.
    for (int i = old->count - 1; i >= 0; i--) {
      old->items[i].text[60] = 0;
      if (Notes::add(old->items[i].text, Clock::epoch(), old->items[i].at) == Notes::OK)
        Notes::setRemind(0, old->items[i].at, old->items[i].first, old->items[i].snoozes);
    }
  }
  free(old);
  if (p.begin("remind", false)) { p.remove("list"); p.end(); }
}

uint8_t count() { uint8_t idx[Notes::MAX]; return order(idx); }
int16_t note(uint8_t i) { uint8_t idx[Notes::MAX]; return i < order(idx) ? idx[i] : -1; }
uint32_t at(uint8_t i) { int16_t n = note(i); return n < 0 ? 0 : Notes::remindAt((uint8_t)n); }
const char* text(uint8_t i) { int16_t n = note(i); return n < 0 ? "" : Notes::text((uint8_t)n); }

Result check(uint32_t when) {
  uint32_t now = Clock::epoch();
  if (!now || !Clock::localValid()) return NO_CLOCK;
  if (when <= now) return PAST;
  if (when - now > AHEAD_S) return TOO_FAR;
  return OK;
}

Result add(const char* in, uint32_t when) {
  Result c = check(when);
  if (c != OK) return c;
  if (ringing) return STORAGE;
  char t[256];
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
  switch (Notes::add(t, Clock::epoch(), when)) {
    case Notes::OK:    return OK;
    case Notes::EMPTY: return EMPTY;
    case Notes::FULL:  return FULL;
    default:           return STORAGE;
  }
}

Result remove(uint8_t i) {
  int16_t n = note(i);
  if (n < 0) return MISSING;
  if (ringing) return STORAGE;
  return Notes::setRemind((uint8_t)n, 0) == Notes::OK ? OK : STORAGE;
}

const char* why(Result r) {
  switch (r) {
    case OK:       return "Saved.";
    case EMPTY:    return "There was nothing to remind.";
    case FULL:     return "Notes is full, 16 of 16. Delete one first.";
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

void shortStr(uint32_t when, uint32_t now, int32_t off, char* out, size_t cap) {
  int32_t day = dayOf(localOf(when, off)), today = dayOf(localOf(now, off));
  char hm[8];
  timeStr(when, off, hm, sizeof(hm));
  static const char* const WD[] = { "Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed" };
  static const char* const MON[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
  if (day == today) { snprintf(out, cap, "%s", hm); return; }
  if (day > today && day < today + 7) { snprintf(out, cap, "%s %s", WD[((day % 7) + 7) % 7], hm); return; }
  int32_t y; uint32_t m, d;
  civil(day, y, m, d);
  snprintf(out, cap, "%u %s", (unsigned)d, MON[m - 1]);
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
  int16_t i = soonest();
  return now && i >= 0 && Notes::remindAt((uint8_t)i) <= now;
}

void started() {
  int16_t i = soonest();
  if (i < 0) return;
  ringing = true;
  ringNote = (uint8_t)i;
  ringSaved = Notes::savedAt(ringNote);
  ringFirst = Notes::remindSet(ringNote);
  ringSnoozes = Notes::snoozes(ringNote);
  strlcpy(ringWords, Notes::text(ringNote), sizeof(ringWords));
}

const char* ringText() { return ringing ? ringWords : ""; }
uint32_t    ringAt()   { return ringing ? ringFirst : 0; }

bool snooze(bool byHand) {
  if (!ringing) return false;
  uint32_t now = Clock::epoch();
  if (!now) return false;
  uint8_t n = byHand ? 0 : (uint8_t)(ringSnoozes + 1);
  if (n > AUTO_SNOOZES) return stop();
  int16_t i = ringIndex();
  if (i >= 0 && Notes::setRemind((uint8_t)i, now + SNOOZE_S, ringFirst, n) != Notes::OK) return false;
  ringing = false;
  return true;
}

bool stop() {
  if (!ringing) return true;
  int16_t i = ringIndex();
  if (i >= 0 && Notes::setRemind((uint8_t)i, 0) != Notes::OK) return false;
  ringing = false;
  return true;
}

int32_t secondsLeft() {
  uint32_t now = Clock::epoch();
  int16_t i = soonest();
  if (!now || i < 0) return -1;
  uint32_t t = Notes::remindAt((uint8_t)i);
  return t > now ? (int32_t)(t - now) : 0;
}

}  // namespace Remind
