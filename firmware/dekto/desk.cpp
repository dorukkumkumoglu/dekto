#include "desk.h"
#include "gfx.h"
#include "icons.h"
#include "wallclock.h"
#include "launcher_art.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include "display.h"
#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
#endif
// A scroll is only as smooth as a frame is quick; the sketch is built for size.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O2")
#endif

// The launcher's desk: a round table seen from the front, an icon standing at
// each place round its rim.
//
// The icons are the user's (2026-12-23, tools/launcher/icons.png), brought to
// the panel's pixels on the Mac, not here: where one stands on the table
// settles its size, so every step round is one ready frame, kept in flash as
// runs of black and white (launcher_art.h, by tools/launcher/bake.py). A
// scrolling frame is the empty table copied back and three or four of those
// run over it. Nothing is worked out on the way but the clock's digits, which
// show the time.

// Everything the desk keeps goes in PSRAM, asked for by name: malloc() puts
// anything of 4 KB or less in internal RAM (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL),
// which WiFi and the microphone's DMA buffers need (2026-12-16).
static void* deskAlloc(size_t n) {
#ifdef ESP_PLATFORM
  return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
  return malloc(n);
#endif
}

namespace {
using namespace gfx;
namespace Art = LauncherArt;

constexpr int16_t RB = SCREEN_W / 8;
constexpr int16_t TOP = CONTENT_Y, BAND = Desk::BAND_END;
constexpr float   PLACE = 6.2831853f / Art::PLACES;     // a place round, in radians

// ------------------------------------------------------------------ turntable
// Since 2026-12-16 the desk is a round table seen from the front, turning.
// The object at the front is in the middle at full size; turning away, each
// goes round toward the back: sideways by RIM_X * sin, up the screen by
// RIM_LIFT * (1 - cos) and smaller in perspective (baked in its frames,
// Art::PERSP). Past Art::REACH it is off the panel's edge. The table's back
// edge is above the screen; only its front, an arc lowest under the middle
// object, shows.
constexpr float RIM_X = 215, RIM_LIFT = 94;
constexpr int   DESK_FRONT = 192;                       // the arc's lowest row
constexpr float TABLE_CY = Desk::MASCOT_FLOOR - RIM_LIFT, TABLE_RY = DESK_FRONT - TABLE_CY,
                TABLE_RX = RIM_X * TABLE_RY / RIM_LIFT;
int frontEdge(int x) {
  const float u = (x + 0.5f - SCREEN_W / 2) / TABLE_RX;
  return (int)lroundf(TABLE_CY + TABLE_RY * sqrtf(u < 1 ? 1 - u * u : 0));
}

// The table and the floor, without anything on them.
void drawScene() {
  // The table runs to the bottom edge; the key labels sit on it as tags.
  fillRect(0, CONTENT_Y, SCREEN_W, SCREEN_H - CONTENT_Y, WHITE);   // under the bar's shadow
  // The table: a sparse top from the bar down to its round front edge, a 2 px
  // rule like the top bar's. The shadow it casts on the floor fades the same
  // way, deeper: 3 px of 75%, 3 of 50%, onto a 25% floor (lighter than the
  // shadow, or the fade would not show). Column by column, along the arc.
  for (int x = 0; x < SCREEN_W; ++x) {
    const int f = frontEdge(x);
    for (int y = CONTENT_Y; y < f; ++y)
      if (y % 2 == 0 && (x + 2 * ((y / 2) & 1)) % 4 == 0) pixel(x, y, BLACK);
    fillRect(x, f, 1, 2, BLACK);
    darken(x, f + 2, 1, 3, 75);
    darken(x, f + 5, 1, 3, 50);
    gray25(x, f + 8, 1, SCREEN_H - f - 8);
  }
}

// The empty table, drawn once and kept. Rows [y0, y1) of it onto the panel;
// if it cannot be had it is drawn each time, which is slow but right.
uint8_t* scene = nullptr;
void table(int16_t y0, int16_t y1) {
  if (!scene) {
    int16_t c0, c1;
    getClip(c0, c1);
    scene = static_cast<uint8_t*>(deskAlloc((size_t)(SCREEN_H - TOP) * RB));
    if (!scene) {
      clipRows(y0, y1);
      drawScene();
      clipRows(c0, c1);
      return;
    }
    // Made on the panel's own rows; what was on them is put back.
    uint8_t* keep = static_cast<uint8_t*>(deskAlloc((size_t)(SCREEN_H - TOP) * RB));
    if (keep) memcpy(keep, Display::fb[TOP], (size_t)(SCREEN_H - TOP) * RB);
    clipRows(TOP, SCREEN_H);
    drawScene();
    clipRows(c0, c1);
    memcpy(scene, Display::fb[TOP], (size_t)(SCREEN_H - TOP) * RB);
    if (keep) memcpy(Display::fb[TOP], keep, (size_t)(SCREEN_H - TOP) * RB);
    free(keep);
  }
  memcpy(Display::fb[y0], scene + (y0 - TOP) * RB, (size_t)(y1 - y0) * RB);
}

// ------------------------------------------------------------------ frames
int artOf(const App* app) {
  static const IconFn ICONS[Art::COUNT] = {
    iconAssistant, iconNotes, iconTetris, iconClock,
    iconMetronome, iconWeather, iconNews, iconSettings };
  for (int i = 0; i < Art::COUNT; i++) if (app->icon == ICONS[i]) return i;
  return Art::SETTINGS;          // an app without art of its own (bake.py makes it)
}

inline void run(uint8_t* row, int x0, int x1, bool white) {
  if (x0 < 0) x0 = 0;
  if (x1 > SCREEN_W) x1 = SCREEN_W;
  if (x0 >= x1) return;
  uint8_t* p = row + (x0 >> 3);
  uint8_t* const e = row + (x1 >> 3);
  uint8_t a = (uint8_t)(0xFF << (x0 & 7));
  const uint8_t z = (uint8_t)~(0xFF << (x1 & 7));
  if (p == e) {
    a &= z;
    *p = white ? *p | a : *p & ~a;
    return;
  }
  if (white) {
    *p++ |= a;
    while (p < e) *p++ = 0xFF;
    if (z) *p |= z;
  } else {
    *p++ &= ~a;
    while (p < e) *p++ = 0x00;
    if (z) *p &= ~z;
  }
}

// Frame `k` of icon `art`, standing at `center` on row `floor`.
void frame(int art, int k, int center, int floor) {
  const uint8_t* d = Art::DATA + Art::AT[Art::FIRST[art] + k];
  int y = floor - *d++;
  const int end = y + *d++;
  const int left = center - Art::CENTRE;
  while (y < end) {
    const uint8_t* const line = d;
    int again = 0;
    do {
      d = line;
      int x = left + *d++;
      const bool in = y >= TOP && y < BAND;
      uint8_t b;
      while ((b = *d++) < 0xC0) {
        const int n = b & 63;
        if (in && b >= 64) run(Display::fb[y], x, x + n, b >= 128);
        x += n;
      }
      if (!again) again = (b & 63) + 1;
      ++y;
    } while (--again);
  }
}

// The time on the clock's two flaps, at frame `k`'s size: the digits are the
// picture's, three samples a pixel each way. The flaps are black, so only
// white is drawn.
float sizeAt(int k) {
  const float u = (float)(k - Art::REACH) / Art::STEPS;
  return Art::SCALE * Art::PERSP / (Art::PERSP + 1 - cosf(u * PLACE));
}
void digits(int k, int center, int floor) {
  const uint16_t m = Clock::minuteOfDay();
  const bool known = m != 0xFFFF;
  const uint8_t show[4] = { (uint8_t)(known ? m / 600 : 10), (uint8_t)(known ? m / 60 % 10 : 10),
                            (uint8_t)(known ? m % 60 / 10 : 10), (uint8_t)(known ? m % 10 : 10) };
  const float s = sizeAt(k);
  const int32_t step = (int32_t)(65536 / (3 * s));       // of the picture, a sample, 16.16
  const int high = (int)ceilf(Art::DIGIT_TOP * s), low = (int)floorf((Art::DIGIT_TOP - Art::DIGIT_H) * s);
  const int32_t top = (int32_t)((Art::DIGIT_TOP - (high - 1.0f / 6) / s) * 65536);
  for (int i = 0; i < 4; i++) {
    const float x0 = (Art::DIGIT_X[i] - Art::CLOCK_LEFT) * s;
    const int from = (int)floorf(x0), to = (int)ceilf(x0 + Art::DIGIT_W * s);
    int32_t c = (int32_t)((from + 1.0f / 6 - x0) / s * 65536);
    for (int px = center + from; px < center + to; px++, c += 3 * step) {
      if (px < 0 || px >= SCREEN_W) continue;
      const uint32_t* cols[3];
      uint8_t n = 0;
      for (int q = 0; q < 3; q++) {
        const int32_t col = (c + q * step) >> 16;
        if (col >= 0 && col < Art::DIGIT_W) cols[n++] = Art::DIGITS[show[i]][col];
      }
      int32_t r = top;
      for (int y = floor - high; y < floor - low; y++) {
        uint8_t hits = 0;
        for (int v = 0; v < 3; v++, r += step) {
          const uint32_t row = (uint32_t)(r >> 16);
          if (row < (uint32_t)Art::DIGIT_H)
            for (uint8_t q = 0; q < n; q++) hits += (cols[q][row >> 5] >> (row & 31)) & 1;
        }
        if (hits >= 5 && y >= TOP) Display::fb[y][px >> 3] |= (uint8_t)(1 << (px & 7));
      }
    }
  }
}

// Where the object `u` places round from the front stands, and its frame.
// False: off the panel.
struct Spot { int k, center, floor; };
bool spot(float u, Spot& s) {
  s.k = Art::REACH + (int)lroundf(u * Art::STEPS);
  if (s.k < 0 || s.k >= Art::TURNS) return false;
  const float a = u * PLACE;
  s.center = SCREEN_W / 2 + (int)lroundf(RIM_X * sinf(a));
  s.floor = Desk::MASCOT_FLOOR - (int)lroundf(RIM_LIFT * (1 - cosf(a)));
  return true;
}

void object(const App* app, const Spot& s) {
  const int art = artOf(app);
  frame(art, s.k, s.center, s.floor);
  if (art == Art::CLOCK) digits(s.k, s.center, s.floor);
}

// The band the objects stand in: the table, and them on it, the furthest
// first so nearer ones are drawn over them.
void band(uint8_t selected, int16_t offset, bool skipMiddle) {
  table(TOP, BAND);
  const float f = (float)offset / Desk::SPACING;
  const int near = (int)lroundf(-f);                    // the place nearest the front
  for (int d = 3; d >= 0; d--) for (int side = d ? -1 : 1; side <= 1; side += 2) {
    const int k = near + side * d;
    if (skipMiddle && k == 0) continue;
    Spot s;
    if (spot(k + f, s)) object(kApps[((int)selected + k + kAppCount * 4) % kAppCount], s);
  }
  Display::markRows(TOP, BAND - 1);
}

// ------------------------------------------------------------------ animation
// The settled desk is kept without its middle object. Each frame the middle
// column is put back from it and the object's frame of the moment run over it:
// an arm where it has swung to, rays where they have got to.
constexpr int16_t COL_X0 = (SCREEN_W / 2 - 88) / 8, COL_X1 = (SCREEN_W / 2 + 88 + 7) / 8;
using Rows = uint8_t[SCREEN_W / 8];
Rows* cache = nullptr;
bool haveCache() {
  if (!cache) cache = static_cast<Rows*>(deskAlloc(sizeof(Rows) * SCREEN_H));
  return cache != nullptr;
}

// The frame `art` shows `ms` after it settled: from the first, exactly the one
// it came to rest on.
int idleFrame(int art, uint32_t ms) {
  const float t = ms / 1000.0f;
  const int own = Art::TURNS;
  switch (art) {
    case Art::ASSISTANT: {
      if (ms < 1200) break;                    // happy to be here; then it looks about
      const int look = 4 + (int)lroundf(4 * sinf((t - 1.2f) * 0.8f));
      return own + look + (ms % 3300 < 140 ? 9 : 0);                       // and blinks
    }
    case Art::METRONOME: return own + 6 + (int)lroundf(6 * cosf(t * 3.9f));
    case Art::WEATHER:   return own + (int)(ms / 140) % Art::IDLE[Art::WEATHER];
    default: break;
  }
  return Art::REACH;
}
}  // namespace

namespace Desk {
bool animated = true;

void draw(uint8_t selected, int16_t offset) { drawExcept(selected, offset, false); }

void drawExcept(uint8_t selected, int16_t offset, bool skipMiddle) {
  under(SCREEN_H);
  band(selected, offset, skipMiddle);
}

void drawBand(uint8_t selected, int16_t offset) { band(selected, offset, false); }

void under(int16_t end) {
  table(BAND, end);
  Display::markRows(BAND, end - 1);
}

void settle(uint8_t selected) {
  if (!haveCache()) { drawBand(selected, 0); return; }
  band(selected, 0, true);                              // the table, the neighbours, no middle
  memcpy(cache, Display::fb, sizeof(Rows) * SCREEN_H);
  if (scene) memcpy(cache[BAND], scene + (BAND - TOP) * RB, sizeof(Rows) * (SCREEN_H - BAND));
  animate(selected, 0);
}

bool cached() { return cache != nullptr; }

void restore(int16_t x, int16_t y, int16_t w, int16_t h) {
  if (!cache) return;
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > SCREEN_W) w = SCREEN_W - x;
  if (y + h > SCREEN_H) h = SCREEN_H - y;
  if (w <= 0 || h <= 0) return;
  int16_t b0 = x >> 3, b1 = (x + w + 7) >> 3;
  for (int16_t r = y; r < y + h; r++) memcpy(&Display::fb[r][b0], &cache[r][b0], b1 - b0);
  Display::markRows(y, y + h - 1);
}

int idleKey(const App* app, uint32_t ms) {
  const int art = artOf(app);
  return art == Art::CLOCK ? Clock::minuteOfDay() * 2 + (ms / COLON_MS & 1) : idleFrame(art, ms);
}

void animate(uint8_t selected, uint32_t ms) {
  if (!cache) { drawBand(selected, 0); return; }
  for (int16_t y = TOP; y < BAND; y++) memcpy(&Display::fb[y][COL_X0], &cache[y][COL_X0], COL_X1 - COL_X0);
  const int art = artOf(kApps[selected]);
  frame(art, idleFrame(art, ms), SCREEN_W / 2, MASCOT_FLOOR);
  if (art == Art::CLOCK) {
    digits(Art::REACH, SCREEN_W / 2, MASCOT_FLOOR);
    if (ms / COLON_MS & 1) {                            // its colon beats the seconds
      const int x = SCREEN_W / 2 + (int)lroundf((2.5f - Art::CLOCK_LEFT) * Art::SCALE);
      fillRect(x - 4, MASCOT_FLOOR - 61, 8, 25, WHITE);
    }
  }
  Display::markRows(TOP, BAND - 1);
}
}  // namespace Desk
