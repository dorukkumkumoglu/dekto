// weather.h — Open-Meteo, over plain HTTP, cached in RTC memory.
//
// Three decisions worth the words:
//
// **No TLS.** api.open-meteo.com answers on port 80. A TLS session costs
// 40-50 KB of heap and a handshake on a device whose whole budget is 320 KB,
// to protect a public temperature reading that carries no credential. HTTP is
// the honest choice here; it would not be for anything with a key in it.
//
// **No JSON library.** firmware/README.md says no external libraries and this
// does not break that for one field. The query is fixed, so the response shape
// is fixed, and a few hundred bytes of key-scanning reads it.
//
// **The cache lives in RTC memory.** It survives deep sleep, so waking the
// device shows yesterday's-minute weather instantly with the radio still down.
// The radio only comes up when the cache has actually aged out.
#pragma once
#include "config.h"

namespace Wx {

enum Cond : uint8_t {
  CLEAR, PARTLY, CLOUD, FOG, DRIZZLE, RAIN, SHOWER, SNOW, STORM
};

constexpr uint8_t DAYS = 4;
constexpr uint32_t MAX_AGE_S = 15 * 60;    // the radio is the cost; 15 min is plenty

struct Day {
  uint8_t cond;
  int8_t  hi, lo;
  uint8_t wday;        // 0 = Sunday
};

void begin();

// Locations are switched with the wheel in the Weather app. Each keeps its own
// cache, so switching shows the other city instantly and only goes to the radio
// when that city's own data has aged out.
//
// The list is the user's: up to CITY_MAX, added and removed by asking the
// Assistant (which supplies the coordinates), kept in flash. It starts as five
// big cities with Istanbul first. The first city is home: its forecast is what
// sets the clock's UTC offset, so looking at Tokyo does not move the clock.
constexpr uint8_t CITY_MAX = 10, NAME_CAP = 28;   // NAME_CAP: UTF-8 bytes
uint8_t     cityCount();
const char* cityName(uint8_t i);      // for the screen (Turkish letters as font codes)
const char* cityNameUtf8(uint8_t i);  // as given, for the Assistant
uint8_t city();
void setCity(uint8_t i);

enum CityResult : uint8_t { CITY_OK, CITY_FULL, CITY_EXISTS, CITY_NOT_FOUND, CITY_LAST, CITY_BAD };
// Loop task only. Names match without regard to case, ASCII letters only.
CityResult addCity(const char* name, float lat, float lon);
CityResult removeCity(const char* name);
int8_t     findCity(const char* name);
// "Istanbul, London, ..." for the Assistant's context.
void       cityList(char* out, size_t cap);

// Refreshes itself whenever something else already has the radio up. The clock
// gets its UTC offset from this response and has no other source, so waiting
// for someone to open the Weather app meant booting on UTC.
void tick(uint32_t now);
bool fetching();
void requestRefresh();       // forces the current city stale
uint32_t revision();         // bumps when published data or the city changes

bool     have();             // is there anything cached at all?
bool     fresh();            // cached and younger than MAX_AGE_S
uint32_t ageSeconds();       // 0xFFFFFFFF when unknown

// Does the GET and parses it. Requires Net::ONLINE — the caller owns the radio,
// because the caller is the one that knows whether it turned it on.
bool fetch(); // Starts a worker; never blocks the UI.
bool pollFetch(bool& ok); // Publishes a completed result on the loop task.

int16_t     tempC10();       // tenths of a degree
int16_t     windK10();
uint8_t     cond();
const Day&  day(uint8_t i);
const char* condWord(uint8_t c);

}  // namespace Wx
