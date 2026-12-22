#include "wallclock.h"
#include "net.h"
#include "dst.h"
#include <time.h>
#include <initializer_list>
#include <Preferences.h>
#include "esp_sntp.h"
#include "esp_rtc_time.h"

namespace Clock {
namespace {

// Anything before this is the epoch default, not a real reading.
constexpr time_t   SANE_EPOCH   = 1767225600;   // 2026-01-01
constexpr uint32_t RESYNC_AFTER = 12UL * 3600;  // drift on the RTC is minutes/day at worst
constexpr uint32_t POLL_MS      = 2000;
constexpr uint32_t SYNC_WAIT_MS = 30000;        // no reply by then: stop, try again later
constexpr uint32_t SYNC_RETRY_MS = 60000;

// The offset belongs to the home coordinates and survives a power cycle.
struct HomeOffset { float lat, lon; int32_t seconds; };
HomeOffset home{};
bool offsetKnown = false, saved = false;
// Its time zone, for the changes to come. `std` and `rule` are what the last
// forecast agreed with; rule NONE leaves the forecast's own offset in charge.
struct HomeZone { float lat, lon; int32_t std; uint8_t rule; char name[43]; };
HomeZone zone{};
// Only the UTC sync state lives in RTC memory.
RTC_DATA_ATTR uint32_t rtcSyncedAt = 0;     // epoch of the last successful sync
RTC_DATA_ATTR uint32_t rtcMagic    = 0;

constexpr uint32_t MAGIC = 0x0C10CB01;

bool     started = false;      // an SNTP request is in flight
uint32_t startedAt = 0;
uint32_t nextPoll = 0;

time_t nowUtc() { return time(nullptr); }

void makeZone(HomeZone& z, int32_t seconds, const char* name) {
  z = {};                      // padding too: it is compared and stored whole
  z.lat = home.lat; z.lon = home.lon;
  strlcpy(z.name, name, sizeof(z.name));
  if (!valid()) return;        // which side of a change this is cannot be told yet
  const uint32_t now = (uint32_t)nowUtc();
  if (const Dst::Zone* k = Dst::find(name)) {
    int32_t s = k->stdMin * 60;
    if (seconds == s + (Dst::on(k->rule, s, now) ? 3600 : 0)) { z.std = s; z.rule = k->rule; }
  } else if (Dst::european(name)) {
    z.std = seconds - (Dst::on(Dst::EU, 0, now) ? 3600 : 0);
    z.rule = Dst::EU;
  }
}

}  // namespace

void begin() {
  if (rtcMagic != MAGIC) {     // cold boot: nothing above is meaningful
    rtcMagic = MAGIC;
    rtcSyncedAt = 0;
  }
}

bool valid() { return rtcSyncedAt != 0 && nowUtc() > SANE_EPOCH; }

bool localValid() { return valid() && offsetKnown; }

void setHome(float lat, float lon) {
  // A zero offset (e.g. winter in London) is a valid setting in its own right.
  HomeOffset stored{};
  Preferences p;
  saved = false;
  if (p.begin("clock", true)) {
    saved = p.getBytes("home", &stored, sizeof(stored)) == sizeof(stored) &&
            stored.lat == lat && stored.lon == lon &&
            stored.seconds >= -43200 && stored.seconds <= 50400;
    HomeZone z{};
    zone = {};
    if (p.getBytes("zone", &z, sizeof(z)) == sizeof(z) && z.lat == lat && z.lon == lon && z.rule <= Dst::NZ) {
      z.name[sizeof(z.name) - 1] = 0;
      zone = z;
    }
    p.end();
  }
  const bool istanbul = lat == 41.0082f && lon == 28.9784f;
  offsetKnown = saved || istanbul;
  home = {lat, lon, saved ? stored.seconds : (istanbul ? 10800 : 0)};
}

void setUtcOffset(int32_t seconds, const char* name) {
  if (seconds < -43200 || seconds > 50400) return;
  if (name && *name) {
    HomeZone z;
    makeZone(z, seconds, name);
    // Written only when it changes, which is about once per home city.
    if (memcmp(&z, &zone, sizeof(z)) && (valid() || strcmp(z.name, zone.name))) {
      zone = z;
      Preferences p;
      if (p.begin("clock", false)) { p.putBytes("zone", &zone, sizeof(zone)); p.end(); }
    }
  }
  if (saved && home.seconds == seconds) return;
  home.seconds = seconds;
  offsetKnown = true;
  Preferences p;
  saved = false;
  if (p.begin("clock", false)) {
    saved = p.putBytes("home", &home, sizeof(home)) == sizeof(home);
    p.end();
  }
}

int32_t utcOffset(uint32_t at) {
  if (!at) at = epoch();
  if (!at || zone.rule == Dst::NONE) return home.seconds;
  return zone.std + (Dst::on((Dst::Rule)zone.rule, zone.std, at) ? 3600 : 0);
}

uint32_t toUtc(int64_t local) {
  const int32_t near = utcOffset();
  // The larger offset is the earlier moment, so an hour that repeats is its
  // first time round.
  for (int32_t o : { near + 3600, near, near - 3600 }) {
    int64_t t = local - o;
    if (t > 0 && utcOffset((uint32_t)t) == o) return (uint32_t)t;
  }
  // Skipped by a change: by the offset before it.
  int64_t t = local - near;
  if (t <= 86400) return t > 0 ? (uint32_t)t : 0;
  t = local - utcOffset((uint32_t)(t - 43200));
  return (uint32_t)t;
}

const char* zoneName() { return zone.name; }

void tick(uint32_t now) {
  if ((int32_t)(now - nextPoll) < 0) return;
  nextPoll = now + POLL_MS;

  if (started) {
    // Landed is SNTP's word for it, not the date looking plausible: on a
    // resync the clock is already plausible, and that used to pass for a
    // reply two seconds after asking, whether or not one ever came.
    if (sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED && nowUtc() > SANE_EPOCH) {
      rtcSyncedAt = (uint32_t)nowUtc();
      started = false;
      esp_sntp_stop();
    } else if (now - startedAt >= SYNC_WAIT_MS) {
      started = false;
      esp_sntp_stop();
      nextPoll = now + SYNC_RETRY_MS;
    }
    return;
  }

  // Never bring the radio up for this. Sync only when something else already
  // has a connection, and only when the clock is stale or was never set.
  if (Net::state() != Net::ONLINE) return;
  if (valid() && (uint32_t)nowUtc() - rtcSyncedAt < RESYNC_AFTER) return;

  // One-shot, not the polling daemon: the daemon would keep a socket and a
  // timer alive for the rest of the session to correct a drift measured in
  // seconds per day.
  esp_sntp_stop();
  sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
  esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
  esp_sntp_setservername(0, "pool.ntp.org");
  esp_sntp_init();
  started = true;
  startedAt = now;
}

uint16_t minuteOfDay() {
  if (!localValid()) return 0xFFFF;
  time_t t = nowUtc() + utcOffset();
  struct tm g;
  gmtime_r(&t, &g);                 // offset already applied; gmtime avoids TZ entirely
  return (uint16_t)(g.tm_hour * 60 + g.tm_min);
}

int32_t secondOfDay() {
  if (!localValid()) return -1;
  time_t t = nowUtc() + utcOffset();
  return (int32_t)(((t % 86400) + 86400) % 86400);
}

void hhmm(char* out, size_t cap) {
  uint16_t m = minuteOfDay();
  if (m == 0xFFFF) { snprintf(out, cap, "--:--"); return; }
  snprintf(out, cap, "%u:%02u", (unsigned)(m / 60), (unsigned)(m % 60));
}

namespace {
const char* const WD[7] = { "Sun","Mon","Tue","Wed","Thu","Fri","Sat" };
const char* const MO[12] = { "Jan","Feb","Mar","Apr","May","Jun",
                             "Jul","Aug","Sep","Oct","Nov","Dec" };
}  // namespace

void dateStr(char* out, size_t cap) {
  if (!localValid()) { if (cap) out[0] = 0; return; }
  time_t t = nowUtc() + utcOffset();
  struct tm g;
  gmtime_r(&t, &g);
  snprintf(out, cap, "%s %d %s", WD[g.tm_wday], g.tm_mday, MO[g.tm_mon]);
}

uint32_t epoch() { return valid() ? (uint32_t)nowUtc() : 0; }

uint64_t monoMs() { return esp_rtc_get_time_us() / 1000; }

void stampStr(uint32_t epoch, char* out, size_t cap) {
  if (!epoch || !offsetKnown) { if (cap) out[0] = 0; return; }
  time_t t = (time_t)epoch + utcOffset(epoch);
  struct tm g;
  gmtime_r(&t, &g);
  snprintf(out, cap, "%s %d %s %d:%02d", WD[g.tm_wday], g.tm_mday, MO[g.tm_mon],
           g.tm_hour, g.tm_min);
}

}  // namespace Clock
