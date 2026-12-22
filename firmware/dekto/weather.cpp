#include "weather.h"
#include "net.h"
#include "settings.h"
#include "wallclock.h"
#include "assistant_text.h"
#include <Preferences.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <atomic>
#include <math.h>

namespace Wx {
namespace {

constexpr uint32_t MAGIC = 0x57583202;

struct Cache {
  uint32_t magic;
  uint64_t at;              // RTC milliseconds + 1, including sleep. Zero means empty.
  int16_t  tempC10;
  int16_t  windK10;
  uint8_t  cond;
  uint8_t  ndays;
  Day      day[DAYS];
};

struct Place { char name[NAME_CAP]; float lat, lon; };
struct Places { uint8_t magic, count; Place p[CITY_MAX]; };
constexpr uint8_t PLACES_MAGIC = 0xC1;
const Place DEFAULTS[] = {
  { "Istanbul", WX_LAT,    WX_LON     },
  { "London",   51.5074f,  -0.1278f   },
  { "Paris",    48.8566f,   2.3522f   },
  { "New York", 40.7128f, -74.0060f   },
  { "Tokyo",    35.6762f, 139.6503f   },
};
Places places;
char shown[CITY_MAX][NAME_CAP];          // names in the font's encoding

// The caches follow the list: a removed city's slot is closed up, an added one
// starts empty. RTC memory, so they outlive deep sleep; the list itself is in
// flash, and a cache that no longer matches its city's coordinates is dropped.
RTC_DATA_ATTR Cache cache[CITY_MAX];
RTC_DATA_ATTR float cacheLat[CITY_MAX], cacheLon[CITY_MAX];
Cache pending;
std::atomic<bool> fetchDone{false};
bool fetchActive=false, fetchOK=false, pendingOffsetValid=false;
int32_t pendingOffset=0;
char pendingZone[43]={};              // "Europe/London", "" when it was not there
uint8_t fetchCity=0;
float fetchLat=0, fetchLon=0;
uint32_t listGen=0, fetchGen=0;      // a fetch that outlives a list change is dropped
uint32_t rev=1;
// After a failed fetch the next one waits: 30 s, doubling to 10 minutes. The
// tick used to start another the moment one failed, so a server that was down
// or refusing got request after request for as long as the device was awake.
// A success, a press of Refresh or a change of city clears it.
constexpr uint32_t RETRY_MIN_MS=30000, RETRY_MAX_MS=600000;
// Keep the home offset refresh independent of a failed forecast elsewhere.
struct Retry { uint32_t wait, at; };
Retry retry[CITY_MAX] = {};
void postpone(uint8_t i) {
  Retry& r=retry[i];
  r.wait=!r.wait ? RETRY_MIN_MS : r.wait>RETRY_MAX_MS/2 ? RETRY_MAX_MS : 2*r.wait;
  r.at=millis()+r.wait;
}
// Refresh was pressed: what is cached counts as stale until a fetch has been
// tried. A flag, not a zeroed timestamp: zeroing it made have() false, so a
// refresh that failed took the forecast it could not replace off the screen.
bool forceStale=false, forceHome=false;
bool backingOff(uint8_t i) { return retry[i].wait && (int32_t)(millis()-retry[i].at)<0; }
uint8_t currentCity() { return cfg.city<places.count?cfg.city:0; }

void saveList() {
  Preferences p;
  p.begin("wx", false);
  p.putBytes("cities", &places, sizeof(places));
  p.end();
}
void refreshShown(uint8_t i) { AssistantText::displayText(places.p[i].name, shown[i], NAME_CAP); }
bool sameName(const char* a, const char* b) {
  for (; *a && *b; ++a, ++b) {
    char x = *a, y = *b;
    if (x >= 'A' && x <= 'Z') x += 32;
    if (y >= 'A' && y <= 'Z') y += 32;
    if (x != y) return false;
  }
  return !*a && !*b;
}
Cache& c_() { return cache[currentCity()]; }

// ---------------------------------------------------------------- parsing
// Everything below assumes the exact query in fetch(). It is deliberately not
// a JSON parser: it finds a key and reads the number after it.

const char* after(const char* hay, const char* key) {
  const char* p = strstr(hay, key);
  return p ? p + strlen(key) : nullptr;
}

bool numAfter(const char* sec, const char* key, float& out) {
  const char* p = after(sec, key);
  if (!p) return false;
  char* end=nullptr;
  out = strtof(p, &end);
  return end!=p && isfinite(out);
}

// Reads up to n numbers out of a JSON array. `key` must include the opening
// bracket, which is what tells "weather_code":[2,3] apart from "weather_code":0.
uint8_t arrAfter(const char* sec, const char* key, float* out, uint8_t n) {
  const char* p = after(sec, key);
  if (!p) return 0;
  uint8_t got = 0;
  while (got < n && *p && *p != ']') {
    while (*p == ',' || *p == ' ') p++;
    if (*p == ']' || !*p) break;
    char* end=nullptr;
    float value=strtof(p,&end);
    if (end==p || !isfinite(value)) return 0;
    out[got++] = value; p=end;
  }
  return got;
}

// Sakamoto. The weekday comes from the date string rather than the clock, so
// the forecast still reads correctly on a device that has never seen NTP.
uint8_t wdayOf(int y, int m, int d) {
  static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
  if (m < 3) y -= 1;
  return (uint8_t)((y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7);
}

// WMO code to the nine conditions worth drawing differently.
uint8_t condOf(int w) {
  if (w == 0) return CLEAR;
  if (w <= 2)  return PARTLY;
  if (w == 3)  return CLOUD;
  if (w <= 48) return FOG;
  if (w <= 57) return DRIZZLE;
  if (w <= 67) return RAIN;
  if (w <= 77) return SNOW;
  if (w <= 82) return SHOWER;
  if (w <= 86) return SNOW;
  return STORM;
}

}  // namespace

void begin() {
  Preferences p;
  p.begin("wx", true);
  size_t n = p.getBytes("cities", &places, sizeof(places));
  p.end();
  if (n != sizeof(places) || places.magic != PLACES_MAGIC || !places.count || places.count > CITY_MAX) {
    memset(&places, 0, sizeof(places));
    places.magic = PLACES_MAGIC;
    for (const Place& d : DEFAULTS) places.p[places.count++] = d;
  }
  Clock::setHome(places.p[0].lat, places.p[0].lon);
  for (uint8_t i=0;i<CITY_MAX;++i) {
    places.p[i].name[NAME_CAP-1] = 0;
    bool same = i < places.count && cacheLat[i] == places.p[i].lat && cacheLon[i] == places.p[i].lon;
    if (cache[i].magic != MAGIC || !same) { memset(&cache[i], 0, sizeof(cache[i])); cache[i].magic = MAGIC; }
    if (i < places.count) { cacheLat[i] = places.p[i].lat; cacheLon[i] = places.p[i].lon; refreshShown(i); }
  }
}

uint8_t     cityCount() { return places.count; }
const char* cityName(uint8_t i) { return shown[i<places.count?i:0]; }
const char* cityNameUtf8(uint8_t i) { return places.p[i<places.count?i:0].name; }
int8_t findCity(const char* name) {
  for (uint8_t i=0;i<places.count;++i) if (sameName(places.p[i].name, name)) return (int8_t)i;
  return -1;
}
void cityList(char* out, size_t cap) {
  if (!cap) return;
  out[0] = 0;
  for (uint8_t i=0;i<places.count;++i) {
    if (i) strlcat(out, ", ", cap);
    strlcat(out, places.p[i].name, cap);
  }
}
CityResult addCity(const char* name, float lat, float lon) {
  if (!name || !name[0] || strlen(name) >= NAME_CAP || !isfinite(lat) || !isfinite(lon) ||
      lat < -90 || lat > 90 || lon < -180 || lon > 180) return CITY_BAD;
  if (findCity(name) >= 0) return CITY_EXISTS;
  if (places.count >= CITY_MAX) return CITY_FULL;
  uint8_t i = places.count++;
  strlcpy(places.p[i].name, name, NAME_CAP);
  places.p[i].lat = lat; places.p[i].lon = lon;
  memset(&cache[i], 0, sizeof(cache[i])); cache[i].magic = MAGIC;
  cacheLat[i] = lat; cacheLon[i] = lon;
  refreshShown(i);
  ++listGen; ++rev;
  saveList();
  return CITY_OK;
}
CityResult removeCity(const char* name) {
  int8_t at = name ? findCity(name) : -1;
  if (at < 0) return CITY_NOT_FOUND;
  if (places.count == 1) return CITY_LAST;
  uint8_t cur = currentCity();
  for (uint8_t i = (uint8_t)at; i + 1 < places.count; ++i) {
    places.p[i] = places.p[i+1]; cache[i] = cache[i+1]; retry[i] = retry[i+1];
    cacheLat[i] = cacheLat[i+1]; cacheLon[i] = cacheLon[i+1];
    memcpy(shown[i], shown[i+1], NAME_CAP);
  }
  --places.count;
  if (at == 0) {
    Clock::setHome(places.p[0].lat, places.p[0].lon);
    forceHome = true;
  }
  memset(&places.p[places.count], 0, sizeof(Place));
  // The selection stays on the same city, or the one that slid into its place.
  if (cur > at || cur >= places.count) cur = cur > 0 ? cur - 1 : 0;
  if (cur != cfg.city) { cfg.city = cur; settingsMarkDirty(); }
  ++listGen; ++rev; retry[places.count] = {}; forceStale = false;
  saveList();
  return CITY_OK;
}
uint8_t city() { return currentCity(); }
void setCity(uint8_t i) {
  if (i>=places.count || i==currentCity()) return;
  cfg.city=i; settingsMarkDirty(); ++rev; retry[i]={}; forceStale=false;
}
bool fetching() { return fetchActive; }
void requestRefresh() { forceStale=true; ++rev; retry[currentCity()]={}; }
uint32_t revision() { return rev; }

bool     have()  { return c_().at != 0; }
static uint32_t ageOf(const Cache& k) {
  uint64_t now = Clock::monoMs() + 1;
  if (!k.at || now < k.at) return UINT32_MAX;
  return (uint32_t)((now - k.at) / 1000);
}
uint32_t ageSeconds() { return ageOf(c_()); }
bool fresh() { return !forceStale && ageSeconds() <= MAX_AGE_S; }

int16_t    tempC10() { return c_().tempC10; }
int16_t    windK10() { return c_().windK10; }
uint8_t    cond()    { return c_().cond; }
const Day& day(uint8_t i) { return c_().day[i < DAYS ? i : 0]; }

const char* condWord(uint8_t x) {
  switch (x) {
    case CLEAR:   return "Clear";
    case PARTLY:  return "Partly Cloudy";
    case CLOUD:   return "Cloudy";
    case FOG:     return "Fog";
    case DRIZZLE: return "Drizzle";
    case RAIN:    return "Rain";
    case SHOWER:  return "Showers";
    case SNOW:    return "Snow";
    default:      return "Thunderstorms";
  }
}

static bool fetchBlocking(Cache& c, float lat, float lon) {

  char url[320];
  snprintf(url, sizeof(url),
           "http://api.open-meteo.com/v1/forecast"
           "?latitude=%.4f&longitude=%.4f"
           "&current=temperature_2m,weather_code,wind_speed_10m"
           "&daily=weather_code,temperature_2m_max,temperature_2m_min"
           "&timezone=auto&forecast_days=%u",
           lat, lon, (unsigned)DAYS);

  WiFiClient client;
  HTTPClient http;
  http.setTimeout(6000);              // a dead network must not hold the UI
  http.setConnectTimeout(4000);
  if (!http.begin(client, url)) return false;
  int code = http.GET();
  if (code != 200) { http.end(); return false; }
  String body = http.getString();
  http.end();

  const char* s = body.c_str();
  float f;

  // The offset arrives with the forecast, so the clock follows the location
  // without a timezone database on the device.
  if (numAfter(s, "\"utc_offset_seconds\":", f) && f >= -43200 && f <= 50400 && f == truncf(f)) { pendingOffset=(int32_t)f; pendingOffsetValid=true; }

  // The zone's name, for the changes to come. A slash may arrive escaped.
  pendingZone[0]=0;
  if (const char* z=after(s,"\"timezone\":\"")) {
    size_t n=0;
    for (; *z && *z!='"' && n+1<sizeof(pendingZone); ++z) if (*z!='\\') pendingZone[n++]=*z;
    pendingZone[*z=='"'?n:0]=0;
  }

  // "current_units" does not contain the literal "current":{ so this finds the
  // real section and every lookup below is scoped inside it.
  const char* cur = strstr(s, "\"current\":{");
  if (!cur) return false;
  if (!numAfter(cur, "\"temperature_2m\":", f) || f < -100 || f > 100) return false;
  c.tempC10 = (int16_t)lroundf(f * 10);
  if (!numAfter(cur, "\"wind_speed_10m\":", f) || f < 0 || f > 1000) return false;
  c.windK10 = (int16_t)lroundf(f * 10);
  if (!numAfter(cur, "\"weather_code\":", f) || f < 0 || f > 99) return false;
  c.cond = condOf((int)f);

  const char* dly = strstr(s, "\"daily\":{");
  if (!dly) return false;

  float codes[DAYS], his[DAYS], los[DAYS];
  uint8_t n  = arrAfter(dly, "\"weather_code\":[", codes, DAYS);
  uint8_t nh = arrAfter(dly, "\"temperature_2m_max\":[", his, DAYS);
  uint8_t nl = arrAfter(dly, "\"temperature_2m_min\":[", los, DAYS);
  if (nh < n) n = nh;
  if (nl < n) n = nl;

  // Dates come from the same array so the weekday needs no clock.
  const char* t0 = after(dly, "\"time\":[\"");
  for (uint8_t i = 0; i < n; i++) {
    if (codes[i]<0 || codes[i]>99 || his[i]<-100 || his[i]>100 ||
        los[i]<-100 || los[i]>100) return false;
    c.day[i].cond = condOf((int)codes[i]);
    c.day[i].hi   = (int8_t)lroundf(his[i]);
    c.day[i].lo   = (int8_t)lroundf(los[i]);
    c.day[i].wday = 0;
    if (t0) {
      int y, m, d;
      if (sscanf(t0, "%4d-%2d-%2d", &y, &m, &d) != 3 || m<1 || m>12 || d<1 || d>31) return false;
      c.day[i].wday = wdayOf(y, m, d);
      const char* nx = strstr(t0, "\",\"");
      t0 = nx ? nx + 3 : nullptr;
    }
  }
  c.ndays = n;
  return n == DAYS;
}

static void fetchWorker(void*) {
  fetchOK=fetchBlocking(pending,fetchLat,fetchLon);
  fetchDone.store(true,std::memory_order_release);
  vTaskDelete(nullptr);
}
bool fetchFor(uint8_t i) {
  if (fetchActive) return true; // Re-entering the app adopts its pending fetch.
  if (Net::state()!=Net::ONLINE || backingOff(i)) return false;
  fetchCity=i;
  fetchLat=places.p[fetchCity].lat; fetchLon=places.p[fetchCity].lon; fetchGen=listGen;
  pending={}; pending.magic=MAGIC; pendingOffsetValid=false;
  fetchDone.store(false); fetchActive=true;
  if (xTaskCreate(fetchWorker,"weather",8192,nullptr,1,nullptr)!=pdPASS) {
    postpone(i); fetchActive=false; return false;
  }
  return true;
}
bool fetch() { return fetchFor(currentCity()); }
bool pollFetch(bool& ok) {
  if (!fetchActive || !fetchDone.load(std::memory_order_acquire)) return false;
  ok=fetchOK;
  // The offset can be usable even if a forecast field was missing.
  if (fetchGen == listGen && fetchCity == 0 && pendingOffsetValid) {
    Clock::setUtcOffset(pendingOffset, pendingZone);
    forceHome = false;
  }
  if (fetchGen!=listGen) {
    // The list changed under the fetch: its slot may hold another city now.
  } else if (ok) {
    pending.at=Clock::monoMs()+1;
    cache[fetchCity]=pending;
    if (fetchCity == 0) forceHome = false;
    retry[fetchCity]={};
  } else {
    postpone(fetchCity);
  }
  if (fetchGen==listGen && fetchCity==currentCity()) forceStale=false;
  fetchActive=false; ++rev;
  return true;
}

// Runs every loop, from os.cpp. Never brings the radio up - it only rides a
// connection something else already established, which is the same rule the
// clock's own SNTP sync follows.
void tick(uint32_t) {
  bool ok=false;
  if (fetchActive) { pollFetch(ok); return; }
  if (Net::state()!=Net::ONLINE) return;
  if (!fresh() && fetch()) return;
  // Recheck the home offset even while viewing another city.
  if (forceHome || (currentCity()!=0 && ageOf(cache[0]) > MAX_AGE_S)) fetchFor(0);
}

}  // namespace Wx
