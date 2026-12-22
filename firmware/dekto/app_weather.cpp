// app_weather.cpp — the forecast, and the first screen on this device that
// needs the internet to be worth anything.
//
// The power shape matters more than the layout here, so it is the thing the
// code is organised around:
//
//   Cached data draws immediately, with the radio still down. The cache lives
//   in RTC memory, so it survives deep sleep — waking the device and opening
//   this screen costs nothing at all until the data has actually aged out.
//
//   Stale data still draws immediately. It is not replaced by a spinner; it is
//   shown with its age in the top bar while a refresh happens behind it. A
//   fifteen-minute-old temperature is worth more than a progress indicator.
//
//   The radio goes back down on the way out, but only if this screen was what
//   brought it up. A connection somebody else is holding is not ours to drop.
#include "ring.h"
#include "apps.h"
#include "settings.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "net.h"
#include "weather.h"
#include "wallclock.h"
#include "mascot.h"
#include <math.h>

// Off only in the layout tests, which measure the reading by its ink.
bool weatherScenery = true;

namespace {

// The top band, left to right and each centred on its middle row: the icon,
// the temperature, then a column with the condition, the wind and today's
// high and low.
inline int16_t ruleY() { return 134 + ui::extraHeight() * 2 / 3; }
inline int16_t midY() { return (CONTENT_Y + ruleY()) / 2; }          // 85
// The icon is Dekto standing in the weather: a still of the mascot with the
// sky drawn around it.
constexpr int16_t DK_L = PAD_X - 4, DK_W = 92;                // its patch of the band
constexpr int16_t DK_CX = DK_L + 38;
inline int16_t dkFloor() { return ruleY() - 5; }   // left of centre: the crook is right
constexpr float   DK_SCALE = 0.68f;                           // a 49 px body
constexpr int16_t DK_BODY = (int16_t)(72 * DK_SCALE);
constexpr int16_t TEMP_L_DRY = DK_L + DK_W - 8;               // the reading never starts before here (Dekto ends by 87)
constexpr int16_t TEMP_CX = 3 * (SCREEN_W / 8);               // 150: centred over the strip's second day
// The column of words is centred, as a block, over the strip's last two days.
constexpr int16_t COL_CX = 3 * (SCREEN_W / 4);                // 300
constexpr int16_t COL_MAX_W = SCREEN_W / 2 - 2 * PAD_X;       // the widest it may be
constexpr int16_t COL_PITCH = 22;                             // the column's lines
inline int16_t colY() { return midY() - (16 + 2 * COL_PITCH) / 2; }  // first line's top
inline int16_t stripY() { return 138 + ui::extraHeight(); }                             // day / icon / hi-lo
constexpr int16_t CELL_W  = SCREEN_W / Wx::DAYS;             // 100
constexpr int16_t DIV_EXTRA = 6;                              // the dividers, past the strip
static_assert(138 + 66 + DIV_EXTRA <= KEYS_SLIM, "the dividers stop above the key labels");

constexpr uint32_t GIVE_UP_MS = 25000;

bool     busy = false;         // this screen asked for a refresh
bool     owned = false;        // this screen is what turned the radio on
uint32_t deadline = 0;
char     shownAge[16] = "";
uint32_t shownRev = 0;         // Wx publishes on its own schedule now
uint32_t nextWork = 0;         // the once-a-second watch below; tick() runs faster for the slide

// The wheel slides the next city in, as the Clock's pages do (2026-12-15):
// the screen before and after, kept while it moves, given back on the way out.
constexpr size_t SCREEN_BYTES = (size_t)SCREEN_H * (SCREEN_W / 8);
uint8_t* shotA = nullptr;
uint8_t* shotB = nullptr;
bool     sliding = false;
int8_t   slideDir = 1;
uint32_t slideAt = 0;
ui::Wheel pageWheel;

// The slide put down where it ends: the new screen as it is.
void land() {
  if (!sliding) return;
  sliding = false;
  Display::animate(false);
  for (int16_t y = 0; y < SCREEN_H; y++) memcpy(Display::fb[y], shotB + y * (SCREEN_W / 8), SCREEN_W / 8);
  Display::markRows(0, SCREEN_H - 1);
}

int readingEnd = 0;
void slideFrame(uint32_t now) {
  const uint32_t ms = pageWheel.time(now - slideAt);
  if (ms >= ui::SLIDE_MS) { land(); return; }
  ui::SectionSlide slide(shotA,shotB,slideDir,ms);
  slide.hold(0,CONTENT_Y);              // the top bar stays put, as the key bar does
  int end=ui::contentBottom();
  if (readingEnd) {
    // The sections' lag, gentler than the default steps since 2026-12-16:
    // three quarters of a step at the top, half a step across the days.
    constexpr float TOP = .75f, DAY = .5f;
    slide.part((slideDir>0 ? 1 : 3)*TOP,CONTENT_Y,ruleY(),0,readingEnd);
    for (int i=0;i<3;++i)
      slide.part(((slideDir>0 ? 2 : 0)+i)*TOP,i ? colY()+i*COL_PITCH-1 : CONTENT_Y,
                 i==2 ? ruleY() : colY()+(i+1)*COL_PITCH-1,readingEnd,SCREEN_W);
    slide.part(2*TOP,ruleY(),ruleY()+2);
    for (int i=0;i<Wx::DAYS;++i)
      slide.part(3*TOP+(slideDir>0 ? i : Wx::DAYS-1-i)*DAY,ruleY()+2,end,
                 i ? i*CELL_W-1 : 0,i+1==Wx::DAYS ? SCREEN_W : (i+1)*CELL_W-1);
  } else slide.part(2,CONTENT_Y,end);
}

const char* WD[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };

// "Now" / "12m" / "3h" / "--". Short because it shares the top bar with a title.
void ageText(char* out, size_t cap) {
  if (busy) { snprintf(out, cap, "%s", Net::state()==Net::ONLINE ? "Updating" : "Joining"); return; }
  if (Net::state()!=Net::ONLINE && !Wx::have()) { snprintf(out, cap, "Offline"); return; }
  if (!Wx::have()) { snprintf(out, cap, "--"); return; }
  uint32_t a = Wx::ageSeconds();
  if (a == 0xFFFFFFFFu) snprintf(out, cap, "Saved");
  else if (a < 90)      snprintf(out, cap, "Now");
  else if (a < 3600)    snprintf(out, cap, "%um", (unsigned)(a / 60));
  else                  snprintf(out, cap, "%uh", (unsigned)(a / 3600));
}

void drawAge() {
  char v[16];
  ageText(v, sizeof(v));
  if (!busy && Wx::have() && Net::state()!=Net::ONLINE) {
    char age[16]; strlcpy(age,v,sizeof(age));
    snprintf(v,sizeof(v),"Offline %.7s",age);
  }
  if (!strcmp(v, shownAge)) return;
  strlcpy(shownAge, v, sizeof(shownAge));
  ui::topBar(Wx::cityName(Wx::city()), shownAge);
}

// The reading, in the large light numerals (gfx::textLight). The fonts have
// no degree sign, so the ring is drawn, about as heavy as the figures' stems.
constexpr int16_t RING_R = 7, RING_GAP = 5;
constexpr int16_t NO_MINUS_DX = 4;
void tempText(char* t, size_t n, int16_t c10) { snprintf(t, n, "%d", (int)lroundf(c10 / 10.0f)); }
int16_t bigTempW(int16_t c10) {
  char t[8];
  tempText(t, sizeof(t), c10);
  return gfx::textLightW(t) + RING_GAP + 2 * RING_R + 1;
}
// The reading's ink, from the first figure's edge to the ring's: where it
// starts after the x it is drawn at, and how wide it is.
int16_t bigTempInkL(int16_t c10) {
  char t[8];
  tempText(t, sizeof(t), c10);
  return gfx::textLightLeft(t);
}
void bigTemp(int16_t x, int16_t capTop, int16_t c10, uint8_t col = gfx::BLACK) {
  char t[8];
  tempText(t, sizeof(t), c10);
  gfx::textLight(x, capTop, t, col);
  int16_t cx = x + gfx::textLightW(t) + RING_GAP + RING_R, cy = capTop + RING_R;
  for (int16_t r = RING_R; r > RING_R - 3; r--) gfx::circle(cx, cy, r, col);
}

// A line of the column at the menu size, stepping down until it fits.
static const float LINE_STEPS[] = { 2.0f, 1.75f, 1.5f, 1.25f, 1.0f };
void fitLine(int16_t x, int16_t y, int16_t w, const char* str, uint8_t col = gfx::BLACK) {
  for (float sz : LINE_STEPS) {
    if (gfx::textFW(str, sz, false) > w && sz > 1.0f) continue;
    gfx::textF(x, y + (int16_t)lroundf((14 - 7 * sz) / 2), str, sz, false, col);
    return;
  }
}
// How wide fitLine and ui::fitName draw `str` in `w`, for centring the block.
int16_t lineW(const char* str, int16_t w) {
  for (float sz : LINE_STEPS) {
    int16_t tw = gfx::textFW(str, sz, false);
    if (tw <= w || sz <= 1.0f) return tw;
  }
  return w;
}
int16_t nameW(const char* str, int16_t w) {
  static const float STEPS[] = { ui::ROW_S, ui::MENU_S, 2.0f, 1.75f, 1.5f, 1.25f, 1.0f };
  for (float sz : STEPS) {
    int16_t tw = gfx::textFW(str, sz, true);
    if (tw <= w) return tw;
  }
  return w;
}

// ---------------------------------------------------------------- the scene
// The top band is the weather itself (2026-12-16; Dekto stood beside small
// icons of it): a dithered sky drawn straight into the band, strongest on
// the left where Dekto stands and gone by two thirds across, under the
// reading; rain, snow and wind run across all of it, sparser to the right.
// It moves at SCENE_MS a frame. Dekto carries no props: it reacts, basking
// in the sun, shivering in the cold, soaked and drooping in the rain,
// leaning into the wind, jumping at the lightning.
constexpr uint32_t SCENE_MS = 90;
uint32_t sceneNext = 0;

constexpr uint8_t BAYER[4][4] = { {0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5} };
bool dither(int16_t x, int16_t y, float level) {
  return level * 16 > BAYER[y & 3][x & 3] + .5f;
}
// Where the scene ends: just past the reading's degree ring (2026-12-16; it
// ran on under the words), fading out over the SCENE_RAMP px before it.
int16_t sceneEnd = 200;
constexpr float SCENE_RAMP = 110;
inline float fadeX(float x) { float f = (sceneEnd - x) / SCENE_RAMP; return f < 0 ? 0 : f > 1 ? 1 : f; }
// Everything the scene inks thins out in the same ramp, so rain and snow end
// in it as the sky does (whose levels carry the fade themselves: two masks
// of one dither pattern take the lesser level, not the product).
inline void ink(int16_t x, int16_t y) {
  if (x < 0 || x >= sceneEnd || y < CONTENT_Y || y >= ruleY()) return;
  if (x > sceneEnd - SCENE_RAMP && !dither(x, y, fadeX(x))) return;
  Display::fb[y][x >> 3] &= (uint8_t)~(1 << (x & 7));
}
inline void blank(int16_t x, int16_t y) {
  if (x < 0 || x >= SCREEN_W || y < CONTENT_Y || y >= ruleY()) return;
  Display::fb[y][x >> 3] |= (uint8_t)(1 << (x & 7));
}
// A cheap repeatable random, 0..1, from a seed.
inline float rnd01(uint32_t n) { n = n * 2654435761u; n ^= n >> 15; n *= 2246822519u; n ^= n >> 13; return (n & 0xFFFF) / 65535.f; }

void thick(int16_t x0, int16_t y0, int16_t x1, int16_t y1) {
  gfx::line(x0, y0, x1, y1, gfx::BLACK);
  gfx::line(x0 + 1, y0, x1 + 1, y1, gfx::BLACK);
}

// The sky: `top` at the band's top, falling to `foot` at its foot, faded
// across.
void sky(float top, float foot) {
  const int16_t h = ruleY() - CONTENT_Y;
  for (int16_t y = CONTENT_Y; y < ruleY(); y++) {
    const float v = top + (foot - top) * (y - CONTENT_Y) / h;
    for (int16_t x = 0; x < sceneEnd; x++) if (dither(x, y, v * fadeX(x))) ink(x, y);
  }
}

// A cloud: three puffs on a flat base, `s` its size, a black rim around a
// dithered fill of `level`.
void cloud(float cx, float cy, float s, float level) {
  const float P[3][3] = { {-1.1f, .3f, .75f}, {0, -.25f, 1.05f}, {1.15f, .3f, .75f} };
  auto inside = [&](float x, float y, float grow) {
    for (auto& p : P) {
      float dx = x - (cx + p[0] * 10 * s), dy = y - (cy + p[1] * 10 * s), r = p[2] * 10 * s + grow;
      if (dx * dx + dy * dy <= r * r) return true;
    }
    return y >= cy && y <= cy + 8 * s + grow && x >= cx - 11 * s - grow && x <= cx + 11.5f * s + grow;
  };
  for (int16_t y = (int16_t)(cy - 22 * s); y <= (int16_t)(cy + 10 * s); y++)
    for (int16_t x = (int16_t)(cx - 21 * s); x <= (int16_t)(cx + 21 * s); x++) {
      if (inside(x, y, 0)) { if (dither(x, y, level * fadeX(x))) ink(x, y); else blank(x, y); }
      else if (inside(x, y, 1.6f)) ink(x, y);
    }
}

// The sun, no glow: kept light (2026-12-16).
void sunAt(float cx, float cy, float t) {
  gfx::fillCircle((int16_t)lroundf(cx), (int16_t)lroundf(cy), 10, gfx::BLACK);
  for (int i = 0; i < 10; i++) {                                         // its rays, turning
    float a = i * 0.6283f + t * .35f, r0 = 14, r1 = i & 1 ? 20 : 24;
    thick((int16_t)lroundf(cx + r0 * cosf(a)), (int16_t)lroundf(cy + r0 * sinf(a)),
          (int16_t)lroundf(cx + r1 * cosf(a)), (int16_t)lroundf(cy + r1 * sinf(a)));
  }
}

// Falling things across the band, more of them on the left: `n` of them,
// `speed` px a second down, `slant` px across for each px down.
template <typename Draw>
void falling(float t, uint8_t n, float speed, float slant, Draw draw) {
  const float h = ruleY() - CONTENT_Y + 12;
  for (uint8_t i = 0; i < n; i++) {
    float u = rnd01(i * 7 + 1), x0 = SCREEN_W * u * u * 1.1f - 20;      // squared: more on the left
    float sp = speed * (0.8f + .4f * rnd01(i * 7 + 2));
    float y = fmodf(rnd01(i * 7 + 3) * h + t * sp, h);
    draw(x0 + y * slant, CONTENT_Y - 8 + y, i, t);
  }
}

// Dekto in it: where it stands and how, from the weather and the clock.
void dekto(uint8_t c, float t, bool flash) {
  const int16_t c10 = Wx::tempC10();
  const bool windy = Wx::windK10() >= 300, cold = c10 < 50;
  const bool wet = c == Wx::DRIZZLE || c == Wx::RAIN || c == Wx::SHOWER || c == Wx::STORM;
  Mascot::StillFace face = Mascot::STILL_OPEN;
  float lookX = 0.3f, lookY = 0.2f, squash = 0, lift = 0, dx = 0;
  switch (c) {
    case Wx::CLEAR: case Wx::PARTLY:                   // basking: a slow, content sway
      face = c10 >= 280 ? Mascot::STILL_FLAT : Mascot::STILL_HAPPY;
      lookY = -0.35f; lookX = -0.25f + .12f * sinf(t * 1.3f);
      squash = .04f * sinf(t * 2.6f);
      break;
    case Wx::CLOUD: face = Mascot::STILL_OPEN; lookX = .3f * sinf(t * .5f); lookY = -.3f; break;
    case Wx::FOG:   face = Mascot::STILL_FLAT; lookX = .45f * sinf(t * .7f); break;
    case Wx::SNOW:  face = Mascot::STILL_WIDE; lookY = -.4f; break;
    case Wx::STORM: face = Mascot::STILL_WIDE; lookY = .35f; squash = .08f; break;
    default:        face = Mascot::STILL_CROSS; lookY = .5f; squash = .1f; break;   // soaked, drooping
  }
  if (cold || c == Wx::SNOW) dx += (((uint32_t)(t * 22)) & 1) ? 1 : -1;  // shivering
  if (windy) {                                          // leaning out of the gusts
    float g = .5f + .5f * sinf(t * 2.3f) * sinf(t * .9f);
    dx -= 1 + 3 * g; lookX = -.55f; squash -= .03f * g;
  }
  if (flash) { face = Mascot::STILL_WIDE; lift = 7; squash = -.08f; }
  const float mx = DK_CX + dx;
  if (wet) {                                            // a puddle under it, and drips off it
    for (int16_t y = dkFloor() - 2; y <= dkFloor() + 2; y++)
      for (int16_t x = DK_CX - 32; x <= DK_CX + 32; x++) {
        float e = (x - DK_CX) / 32.f, f = (y - dkFloor()) / 3.f;
        if (e * e + f * f <= 1) { if (dither(x, y, .5f)) ink(x, y); else blank(x, y); }
      }
  }
  Mascot::still((int16_t)lroundf(mx), dkFloor(), DK_SCALE, face, lookX, lookY, squash, lift);
  if (wet) {
    for (int i = 0; i < 2; i++) {
      float k = fmodf(t * 1.6f + i * .5f, 1);
      int16_t x = (int16_t)lroundf(mx + (i ? 1 : -1) * (DK_BODY / 2 + 2)), y = (int16_t)(dkFloor() - DK_BODY * .55f + k * DK_BODY * .5f);
      gfx::fillRect(x, y, 2, 3, gfx::BLACK);
    }
  }
  if (c == Wx::SNOW) {                                  // a cap of it on top
    int16_t w = DK_BODY * 4 / 5, y = dkFloor() - DK_BODY - 8;
    gfx::fillRoundRect((int16_t)lroundf(mx) - w / 2 - 1, y, w, 7, 3, gfx::WHITE);
    gfx::roundRect((int16_t)lroundf(mx) - w / 2 - 1, y, w, 7, 3, gfx::BLACK);
  }
  if (cold) {                                           // its breath, rising and fading
    float k = fmodf(t * .7f, 1);
    float bx = mx + DK_BODY * .55f + k * 10, by = dkFloor() - DK_BODY * .6f - k * 12, r = 3 + k * 6;
    for (int16_t y = (int16_t)(by - r); y <= (int16_t)(by + r); y++)
      for (int16_t x = (int16_t)(bx - r); x <= (int16_t)(bx + r); x++)
        if (hypotf(x - bx, y - by) <= r && dither(x, y, .5f * (1 - k))) ink(x, y);
  }
}

// The band behind the reading, at time `t` seconds. Kept light (2026-12-16:
// the first had a sun glow, denser skies and fills, and twice the rain and
// snow, and was too heavy).
void scene(uint8_t c, float t) {
  if (!weatherScenery) { dekto(c, t, false); return; }
  const bool windy = Wx::windK10() >= 300;
  const float slant = windy ? .55f : .25f;
  // Lightning: a stroke every few seconds, the sky white for a moment.
  const bool flash = c == Wx::STORM && fmodf(t, 3.7f) < .16f;
  switch (c) {
    case Wx::CLEAR:  sunAt(22, CONTENT_Y + 17, t); break;
    case Wx::PARTLY:
      sunAt(26, CONTENT_Y + 17, t);
      cloud(fmodf(t * 5, 330) - 40, CONTENT_Y + 36, 1.2f, .08f);
      break;
    case Wx::CLOUD:
      sky(.1f, 0);
      cloud(fmodf(t * 4 + 60, 340) - 40, CONTENT_Y + 26, 1.4f, .1f);
      cloud(fmodf(t * 6.5f + 220, 340) - 40, CONTENT_Y + 46, 1.0f, .06f);
      break;
    case Wx::FOG: {
      // Bands drifting and waving: sin(a(y) + b(x)), its sines and cosines
      // per row and per column so a pixel costs only multiplies.
      // Kept in bytes: 600 of them, not 2.4 KB, of the RAM the Assistant's
      // connections need.
      static int8_t sb[300], cb[300];
      for (int16_t x = 0; x < 300; x++) {
        float b = sinf(x * .018f + t * .6f) * 1.5f;
        sb[x] = (int8_t)lroundf(sinf(b) * 127); cb[x] = (int8_t)lroundf(cosf(b) * 127);
      }
      for (int16_t y = CONTENT_Y; y < ruleY(); y++) {
        const float sa = sinf(y * .21f), ca = cosf(y * .21f);
        for (int16_t x = 0; x < 300; x++) {
          if (x >= sceneEnd) break;
          float v = (.14f + .14f / 127 * (sa * cb[x] + ca * sb[x])) * fadeX(x);
          if (dither(x, y, v)) ink(x, y);
        }
      }
      break;
    }
    case Wx::SNOW:
      break;
    default:                                            // rain, and storms
      if (!flash) sky(c == Wx::STORM ? .3f : c == Wx::DRIZZLE ? .08f : .16f, 0);
      break;
  }
  if (flash) {                                          // the stroke itself
    static const int8_t Z[][2] = { {0, 0}, {-5, 11}, {3, 13}, {-6, 26}, {1, 28}, {-7, 40} };
    const int16_t bx = 74, by = CONTENT_Y - 4;           // over Dekto, in the empty sky
    for (size_t i = 0; i + 1 < sizeof(Z) / sizeof(Z[0]); i++)
      for (int k = 0; k < 3; k++)
        gfx::line(bx + Z[i][0] + k, by + Z[i][1], bx + Z[i + 1][0] + k, by + Z[i + 1][1], gfx::BLACK);
  }
  if (c == Wx::DRIZZLE || c == Wx::RAIN || c == Wx::SHOWER || c == Wx::STORM) {
    const uint8_t n = c == Wx::DRIZZLE ? 14 : c == Wx::RAIN ? 22 : 30;
    const int len = c == Wx::DRIZZLE ? 5 : 10;
    const bool heavy = c != Wx::DRIZZLE;
    falling(t, n, 300, slant, [&](float x, float y, uint8_t, float) {
      for (int k = 0; k < len; k++) {
        int16_t px = (int16_t)lroundf(x + k * slant), py = (int16_t)(y + k);
        ink(px, py);
        if (heavy) ink(px + 1, py);
      }
    });
  }
  if (c == Wx::SNOW) {
    falling(t, 24, 26, 0, [&](float x, float y, uint8_t i, float tt) {
      int16_t fx = (int16_t)lroundf(x + 6 * sinf(tt * 1.3f + i)), fy = (int16_t)lroundf(y);
      if (i % 2 == 0) {                                 // bigger flakes among the specks
        for (int k = -2; k <= 2; k++) { ink(fx + k, fy); ink(fx, fy + k); }
        ink(fx - 1, fy - 1); ink(fx + 1, fy + 1); ink(fx - 1, fy + 1); ink(fx + 1, fy - 1);
      } else { ink(fx, fy); ink(fx + 1, fy); ink(fx, fy + 1); ink(fx + 1, fy + 1); }
    });
  }
  if (windy) {                                          // gusts streaming past
    for (int i = 0; i < 4; i++) {
      float sp = 160 + 80 * rnd01(i + 50), y = CONTENT_Y + 8 + rnd01(i + 60) * (ruleY() - CONTENT_Y - 20);
      float x = fmodf(t * sp + rnd01(i + 70) * 500, 520) - 60, w = 18 + 16 * rnd01(i + 80);
      for (int16_t k = 0; k < (int16_t)w; k++) if ((k & 3) != 3) ink((int16_t)(x + k), (int16_t)y);
    }
  }
  dekto(c, t, flash);
}

// Words over the scene keep a white halo, 2 px about, so they read over it.
template <typename Draw>
void haloed(Draw draw) {
  static const int8_t O[][2] = { {-2,0}, {2,0}, {0,-2}, {0,2}, {-1,-1}, {1,-1}, {-1,1}, {1,1} };
  for (auto& o : O) draw(o[0], o[1], gfx::WHITE);
  draw(0, 0, gfx::BLACK);
}

void drawCurrent(uint32_t now = millis()) {
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, ruleY() - CONTENT_Y, gfx::WHITE);
  if (!Wx::have()) return;

  // The column: the condition, the wind and today's high and low, its lines
  // left-aligned and the block centred over the strip's last two days. A long
  // condition ("Thunderstorms") steps down in size rather than run off. A
  // cached forecast always holds all four days (fetch() refuses less).
  const char* cond = Wx::condWord(Wx::cond());
  char wind[32], hilo[32];
  snprintf(wind, sizeof(wind), "Wind %d km/h", (int)lroundf(Wx::windK10() / 10.0f));
  snprintf(hilo, sizeof(hilo), "High %d  Low %d", (int)Wx::day(0).hi, (int)Wx::day(0).lo);
  int16_t colW = nameW(cond, COL_MAX_W);
  if (lineW(wind, COL_MAX_W) > colW) colW = lineW(wind, COL_MAX_W);
  if (lineW(hilo, COL_MAX_W) > colW) colW = lineW(hilo, COL_MAX_W);
  int16_t colX = COL_CX - colW / 2;

  // The reading's ink centred over the strip's second day, whatever its
  // width ("7", "22", "-12"), but never into Dekto's patch; a wide one pushes
  // the column right, and its lines step down to fit.
  int16_t c10 = Wx::tempC10(), inkL = bigTempInkL(c10);
  int16_t inkW = bigTempW(c10) - 1 - inkL;
  int16_t inkX = TEMP_CX - inkW / 2;
  // Without a minus the figures sit NO_MINUS_DX right of centre (2026-12-15).
  if (lroundf(c10 / 10.0f) >= 0) inkX += NO_MINUS_DX;
  if (inkX < TEMP_L_DRY) inkX = TEMP_L_DRY;
  if (inkX + inkW + 12 > colX) {
    colX = inkX + inkW + 12;
    if (colX + colW > SCREEN_W - PAD_X) colW = SCREEN_W - PAD_X - colX;
  }
  readingEnd = colX-4;
  sceneEnd = (int16_t)(inkX + inkW + 6);
  scene(Wx::cond(), calmMotion || !weatherScenery ? 1.f : (now % 600000u) / 1000.f);   // wraps every ten minutes, for float precision
  haloed([&](int dx, int dy, uint8_t col) {
    bigTemp(inkX - inkL + dx, midY() - gfx::textLightCap() / 2 + dy, c10, col);
    ui::fitName(colX + dx, colY() + dy, colW, cond, col);
    fitLine(colX + dx, colY() + COL_PITCH + dy, colW, wind, col);
    fitLine(colX + dx, colY() + 2 * COL_PITCH + dy, colW, hilo, col);
  });
  Display::markRows(CONTENT_Y, ruleY() - 1);
}

void drawStrip() {
  gfx::fillRect(0, ruleY(), SCREEN_W, stripY() + 66 + DIV_EXTRA - ruleY(), gfx::WHITE);
  if (!Wx::have()) return;
  gfx::fillRect(0, ruleY(), SCREEN_W, 2, gfx::BLACK);

  for (uint8_t i = 0; i < Wx::DAYS; i++) {
    const Wx::Day& d = Wx::day(i);
    int16_t cx = i * CELL_W + CELL_W / 2;
    gfx::textBCenter(cx, stripY() + 6, i == 0 ? "Today" : WD[d.wday % 7], 1, gfx::BLACK);
    wxIcon(d.cond, cx - 16, stripY() + 16, 1);
    char hl[16];
    snprintf(hl, sizeof(hl), "%d/%d", (int)d.hi, (int)d.lo);
    gfx::textBCenter(cx, stripY() + 50, hl, 2, gfx::BLACK);
    // As thick as the rule, and hanging from it, a little past the strip
    // (DIV_EXTRA, into the white above the key labels).
    if (i) gfx::fillRect(i * CELL_W - 1, ruleY() + 2, 2, stripY() + 66 + DIV_EXTRA - ruleY() - 2, gfx::BLACK);
  }
}

void drawBody() {
  readingEnd = 0;
  drawCurrent();
  drawStrip();
  if (!Wx::have()) {
    const char* status = Net::state()!=Net::ONLINE ? Net::offlineMessage() :
                         busy ? "Getting forecast" : "No forecast yet";
    ui::fitName(PAD_X, (CONTENT_Y + ui::contentBottom())/2-9, SCREEN_W-2*PAD_X, status, gfx::BLACK, true);
  }
}

// Only ever called when the data is actually stale. Everything else draws from
// the cache and leaves the radio alone.
void startRefresh() {
  if (busy || Net::needsSetup()) return;
  busy = true;
  deadline = millis() + GIVE_UP_MS;
  if (Net::state() != Net::ONLINE) {
    owned = owned || !Net::radioUp();
    if (Net::access()==Net::DISCONNECTED) Net::joinBest();
  }
}

void show() {
  gfx::clear(gfx::WHITE);
  shownAge[0] = 0;
  if (Wx::fetching()) busy=true;
  else if (!Wx::fresh()) startRefresh();
  drawBody();
  drawAge();
  ui::keys(Net::needsSetup() ? "Network" : "Refresh", "Back", "Desktop");
  shownRev = Wx::revision();
}

bool haveShots() {
  if (!shotA) shotA = (uint8_t*)malloc(SCREEN_BYTES);
  if (!shotB) shotB = (uint8_t*)malloc(SCREEN_BYTES);
  return shotA && shotB;
}

// shotA slides out and the screen as it now stands slides in, from the right
// for +1.
void startSlide(int8_t dir) {
  ui::takeScreen(shotB);
  slideDir = dir;
  slideAt = millis();
  sliding = true;
  Display::animate(true);
  slideFrame(slideAt);
}

// Opening it plays the slide between cities, with nothing to slide out
// (2026-12-23). Not on the way back from an alarm or from Network: those
// return to a screen that was already here.
void enter() {
  const bool back = Ring::returning() || OS::returningFrom(&app_wifi);
  show();
  if (back || calmMotion || !haveShots()) return;
  memset(shotA, 0xFF, SCREEN_BYTES);
  pageWheel.reset();
  startSlide(1);
}

void leave() {
  if (sliding) { sliding = false; Display::animate(false); }
  pageWheel.reset();
  free(shotA); free(shotB);
  shotA = shotB = nullptr;
  busy = false;
  // Ours to drop only if ours to begin with.
  if (owned && Net::state() != Net::ONLINE) Net::radioOff();
  owned = false;
}

bool event(const Event& e) {
  if (e.type != EV_ENC) land();
  if (e.type == EV_SELECT) {
    if (Net::needsSetup()) { OS::open(&app_wifi); return true; }
    if (!busy) { Wx::requestRefresh(); startRefresh(); if (!Wx::have()) drawBody(); drawAge(); Buzzer::sfx(SFX_SELECT); }
    return true;
  }
  if (e.type == EV_ENC) {
    // The wheel picks the city. Each has its own cache, so the other city's
    // last reading is on screen before the radio is even consulted.
    uint8_t c = Wx::cityCount();
    uint8_t n = (uint8_t)((Wx::city() + (e.v > 0 ? 1 : c - 1)) % c);
    Buzzer::sfx(SFX_TICK);
    pageWheel.turn(e.v, millis());
    sliding = false;
    const bool shots = haveShots();
    if (shots) ui::takeScreen(shotA);
    Wx::setCity(n);
    show();                     // redraws the whole screen under the new title
    if (!shots || calmMotion) return true;   // Limit animations: no slide
    // Then the new city slides in over the old, from the side the wheel turned.
    startSlide(e.v > 0 ? 1 : -1);
    return true;
  }
  return false;
}

void tick(uint32_t now) {
  if (sliding) { slideFrame(now); return; }
  if (Wx::have() && !calmMotion && (int32_t)(now - sceneNext) >= 0) {
    sceneNext = now + SCENE_MS;
    drawCurrent(now);
  }
  if ((int32_t)(now - nextWork) < 0) return;
  nextWork = now + 1000;
  // Wx::tick() in the OS loop owns the fetch now, so this screen watches for a
  // publication instead of driving one. That also means a refresh that lands
  // while you are on another screen is already drawn when you come back.
  if (Wx::revision() != shownRev) {
    shownRev = Wx::revision();
    drawBody(); drawAge();
  }
  if (!busy) { drawAge(); return; }

  if (Wx::fetching()) { drawAge(); return; }
  if (Net::state() == Net::ONLINE) {
    if (!Wx::fresh() && Wx::fetch()) { drawAge(); return; }
    busy = false;
    if (owned) { Net::radioOff(); owned = false; }
    Buzzer::sfx(Wx::have() ? SFX_SELECT : SFX_DENY, CAT_ALERT);
    drawBody();
    drawAge();
    return;
  }

  if (Net::needsSetup() || Net::state()==Net::FAILED || (int32_t)(now - deadline) >= 0) {          // no network, or it never came
    busy = false;
    if (owned) { Net::radioOff(); owned = false; }
    Buzzer::sfx(SFX_DENY, CAT_ALERT);
    drawBody();
    drawAge();
    return;
  }
  drawAge();
}

}  // namespace

// 30 ms for the slide; the rest of tick() keeps to once a second.
const App app_weather = { "Weather", iconWeather, enter, leave, event, tick, 30 };
