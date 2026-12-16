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
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "net.h"
#include "weather.h"
#include "wallclock.h"
#include "mascot.h"
#include <math.h>

namespace {

// The top band, left to right and each centred on its middle row: the icon,
// the temperature, then a column with the condition, the wind and today's
// high and low.
constexpr int16_t RULE_Y = 134;
constexpr int16_t MID_Y  = (CONTENT_Y + RULE_Y) / 2;          // 85
// The icon is Dekto standing in the weather: a still of the mascot with the
// sky drawn around it.
constexpr int16_t DK_L = PAD_X - 4, DK_W = 92;                // its patch of the band
constexpr int16_t DK_CX = DK_L + 38, DK_FLOOR = RULE_Y - 5;   // left of centre: the crook is right
constexpr float   DK_SCALE = 0.68f;                           // a 49 px body
constexpr int16_t DK_BODY = (int16_t)(72 * DK_SCALE);
constexpr int16_t TEMP_L = DK_L + DK_W + 4;                   // the reading never starts before here
constexpr int16_t TEMP_L_DRY = DK_L + DK_W - 8;               // nor here, with no umbrella (Dekto ends by 87)
constexpr int16_t TEMP_CX = 3 * (SCREEN_W / 8);               // 150: centred over the strip's second day
// The column of words is centred, as a block, over the strip's last two days.
constexpr int16_t COL_CX = 3 * (SCREEN_W / 4);                // 300
constexpr int16_t COL_MAX_W = SCREEN_W / 2 - 2 * PAD_X;       // the widest it may be
constexpr int16_t COL_PITCH = 22;                             // the column's lines
constexpr int16_t COL_Y  = MID_Y - (16 + 2 * COL_PITCH) / 2;  // first line's top
constexpr int16_t STRIP_Y = 138;                             // day / icon / hi-lo
constexpr int16_t CELL_W  = SCREEN_W / Wx::DAYS;             // 100
constexpr int16_t DIV_EXTRA = 6;                              // the dividers, past the strip
static_assert(STRIP_Y + 66 + DIV_EXTRA <= KEYS_SLIM, "the dividers stop above the key labels");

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
bool     slideBar = false;
int8_t   slideDir = 1;
uint32_t slideAt = 0;

// The slide put down where it ends: the new screen as it is.
void land() {
  if (!sliding) return;
  sliding = false;
  Display::animate(false);
  for (int16_t y = 0; y < SCREEN_H; y++) memcpy(Display::fb[y], shotB + y * (SCREEN_W / 8), SCREEN_W / 8);
  Display::markRows(0, SCREEN_H - 1);
}

void slideFrame(uint32_t now) {
  const uint32_t ms = now - slideAt;
  if (ms >= ui::SLIDE_MS) { land(); return; }
  ui::slideRows(shotA, shotB, slideDir, ui::slideX(ms, slideDir), slideBar);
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
void bigTemp(int16_t x, int16_t capTop, int16_t c10) {
  char t[8];
  tempText(t, sizeof(t), c10);
  gfx::textLight(x, capTop, t, gfx::BLACK);
  int16_t cx = x + gfx::textLightW(t) + RING_GAP + RING_R, cy = capTop + RING_R;
  for (int16_t r = RING_R; r > RING_R - 3; r--) gfx::circle(cx, cy, r, gfx::BLACK);
}

// A line of the column at the menu size, stepping down until it fits.
static const float LINE_STEPS[] = { 2.0f, 1.75f, 1.5f, 1.25f, 1.0f };
void fitLine(int16_t x, int16_t y, int16_t w, const char* str) {
  for (float sz : LINE_STEPS) {
    if (gfx::textFW(str, sz, false) > w && sz > 1.0f) continue;
    gfx::textF(x, y + (int16_t)lroundf((14 - 7 * sz) / 2), str, sz, false, gfx::BLACK);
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

// ---------------------------------------------------------------- Dekto
void thick(int16_t x0, int16_t y0, int16_t x1, int16_t y1) {
  gfx::line(x0, y0, x1, y1, gfx::BLACK);
  gfx::line(x0 + 1, y0, x1 + 1, y1, gfx::BLACK);
}
void raindrop(int16_t x, int16_t y) { thick(x, y, x - 2, y + 6); }
void flake(int16_t x, int16_t y) {
  gfx::hline(x - 3, y, 7, gfx::BLACK);
  gfx::line(x - 2, y - 3, x + 2, y + 3, gfx::BLACK);
  gfx::line(x - 2, y + 3, x + 2, y - 3, gfx::BLACK);
}
// An umbrella leaning over Dekto, held at its side: the canopy tilted, its
// stick running down behind the body and out at the right to a crook. Both
// are drawn before Dekto, so the body covers the stick and the hem's corner.
// (cx, cy) is the middle of the hem.
constexpr float UMB_SIN = 0.5f, UMB_COS = 0.866f;            // 30 degrees
void umbrellaStick(int16_t cx, int16_t cy, int16_t len) {
  int16_t ex = cx + (int16_t)lroundf(UMB_SIN * len), ey = cy + (int16_t)lroundf(UMB_COS * len);
  for (int16_t t = -1; t <= 1; t++) gfx::line(cx + t, cy, ex + t, ey, gfx::BLACK);
  // The crook, curling back up on the right.
  static const int8_t H[][2] = { {0,0}, {1,4}, {4,6}, {7,5}, {8,2} };
  for (uint8_t i = 0; i + 1 < sizeof(H) / sizeof(H[0]); i++)
    for (int16_t t = 0; t < 2; t++)
      gfx::line(ex + H[i][0] + t, ey + H[i][1], ex + H[i + 1][0] + t, ey + H[i + 1][1], gfx::BLACK);
}
void umbrellaCanopy(int16_t cx, int16_t cy, int16_t r) {
  // Half a disc, turned: up is (-sin, -cos), across is (cos, -sin). Filled a
  // row at a time between the outline's crossings (it is convex).
  constexpr int N = 24;
  float px[N + 1], py[N + 1];
  for (int i = 0; i <= N; i++) {
    float a = 3.14159265f * i / N, c = cosf(a), sn = sinf(a);
    px[i] = cx + r * (c * UMB_COS - sn * UMB_SIN);
    py[i] = cy + r * (-c * UMB_SIN - sn * UMB_COS);
  }
  float y0 = 1e9f, y1 = -1e9f;
  for (int i = 0; i <= N; i++) { if (py[i] < y0) y0 = py[i]; if (py[i] > y1) y1 = py[i]; }
  for (int16_t y = (int16_t)ceilf(y0); y <= (int16_t)y1; y++) {
    float lo = 1e9f, hi = -1e9f, fy = y + 0.5f;
    for (int i = 0; i <= N; i++) {
      int j = (i + 1) % (N + 1);              // the last edge is the hem, back to the start
      float ya = py[i], yb = py[j];
      if ((fy < ya) == (fy < yb)) continue;
      float x = px[i] + (fy - ya) / (yb - ya) * (px[j] - px[i]);
      if (x < lo) lo = x;
      if (x > hi) hi = x;
    }
    if (hi >= lo) gfx::hline((int16_t)lroundf(lo), y, (int16_t)lroundf(hi - lo) + 1, gfx::BLACK);
  }
  // The scalloped hem: bites out of it along the edge.
  for (int k = -3; k <= 3; k += 2) {
    float t = k * r / 4.0f;
    gfx::fillCircle((int16_t)lroundf(cx + t * UMB_COS + 2 * UMB_SIN), (int16_t)lroundf(cy - t * UMB_SIN + 2 * UMB_COS),
                    r / 4, gfx::WHITE);
  }
  // The tip.
  float tx = cx - r * UMB_SIN, ty = cy - r * UMB_COS;
  for (int16_t t = 0; t < 2; t++)
    gfx::line((int16_t)lroundf(tx) + t, (int16_t)lroundf(ty), (int16_t)lroundf(tx - 4 * UMB_SIN) + t,
              (int16_t)lroundf(ty - 2 * UMB_COS), gfx::BLACK);
}

// The sky over it, bigger than the forecast icons: a cloud of three puffs on
// a flat base, drawn in `c` grown by `g` px (a white halo, when g > 0).
void cloud(int16_t cx, int16_t cy, int16_t g, uint8_t c) {
  gfx::fillCircle(cx - 11, cy + 3, 8 + g, c);
  gfx::fillCircle(cx + 1, cy - 3, 11 + g, c);
  gfx::fillCircle(cx + 13, cy + 3, 8 + g, c);
  gfx::fillRect(cx - 11 - g, cy + 3 - g, 24 + 2 * g, 8 + 2 * g, c);
}
void sun(int16_t cx, int16_t cy) {
  gfx::fillCircle(cx, cy, 8, gfx::BLACK);
  static const int8_t R[8][2] = { {0,-1}, {1,-1}, {1,0}, {1,1}, {0,1}, {-1,1}, {-1,0}, {-1,-1} };
  for (auto& d : R) {
    int16_t k = (d[0] && d[1]) ? 9 : 12, e = (d[0] && d[1]) ? 12 : 16;
    thick(cx + d[0] * k, cy + d[1] * k, cx + d[0] * e, cy + d[1] * e);
  }
}
void bolt(int16_t x, int16_t y) {
  for (int16_t t = 0; t < 3; t++) {
    gfx::line(x + 3 + t, y, x - 2 + t, y + 9, gfx::BLACK);
    gfx::line(x - 2 + t, y + 9, x + 4 + t, y + 9, gfx::BLACK);
    gfx::line(x + 4 + t, y + 9, x - 1 + t, y + 18, gfx::BLACK);
  }
}

void dekto(uint8_t c) {
  gfx::fillRect(DK_L, CONTENT_Y, DK_W, RULE_Y - CONTENT_Y, gfx::WHITE);
  Mascot::StillFace face = Mascot::STILL_OPEN;
  float lookX = 0.3f, lookY = 0.2f;
  bool rain = c == Wx::DRIZZLE || c == Wx::RAIN || c == Wx::SHOWER;
  switch (c) {
    case Wx::CLEAR:  face = Mascot::STILL_HAPPY; sun(DK_CX + 20, CONTENT_Y + 19); break;
    case Wx::PARTLY:
      face = Mascot::STILL_SMILE; lookY = -0.4f;
      sun(DK_CX + 16, CONTENT_Y + 15);
      cloud(DK_CX - 4, CONTENT_Y + 24, 2, gfx::WHITE);
      cloud(DK_CX - 4, CONTENT_Y + 24, 0, gfx::BLACK);
      break;
    case Wx::CLOUD:  face = Mascot::STILL_FLAT; lookY = -0.4f; cloud(DK_CX, CONTENT_Y + 20, 0, gfx::BLACK); break;
    case Wx::STORM:
      face = Mascot::STILL_WIDE; lookY = -0.5f;
      cloud(DK_CX - 2, CONTENT_Y + 16, 0, gfx::BLACK);
      bolt(DK_CX + 16, CONTENT_Y + 27);                          // striking past its shoulder
      break;
    case Wx::SNOW:   face = Mascot::STILL_HAPPY; lookY = -0.3f; break;
    case Wx::FOG:    face = Mascot::STILL_FLAT;  break;
    default:         lookY = -0.5f; lookX = 0.15f; break;       // rain: up at the umbrella
  }
  // Under an umbrella Dekto steps left; the hem's middle is at its right
  // shoulder, so the stick runs down beside it and the canopy leans over.
  int16_t mx = rain ? DK_CX - 6 : DK_CX;
  const int16_t UMB_R = 40, HEM_X = mx + DK_BODY / 2 - 4;
  const int16_t HEM_Y = CONTENT_Y + 6 + (int16_t)(UMB_R * UMB_COS);
  if (rain) {
    umbrellaStick(HEM_X, HEM_Y, 50);
    umbrellaCanopy(HEM_X, HEM_Y, UMB_R);
    uint8_t n = c == Wx::DRIZZLE ? 2 : 4;
    for (uint8_t i = 0; i < n; i++) {                            // falling past the hem
      raindrop(DK_L - 3 + (i & 1) * 3, CONTENT_Y + 56 + i * 10);   // clear of the body
      raindrop(DK_L + DK_W - (i & 1) * 4, CONTENT_Y + 38 + i * 10); // clear of the stick
    }
  }
  if (c == Wx::SNOW) {
    static const int8_t F[][2] = { {-30,10}, {-12,4}, {8,14}, {28,6}, {-34,34}, {32,30}, {-20,24}, {18,26} };
    for (auto& p : F) flake(DK_CX + p[0], CONTENT_Y + p[1]);
  }
  Mascot::still(mx, DK_FLOOR, DK_SCALE, face, lookX, lookY);
  if (c == Wx::SNOW) {                                           // a cap of it on top
    int16_t w = DK_BODY * 4 / 5, y = DK_FLOOR - DK_BODY - 8;
    gfx::fillRoundRect(DK_CX - w / 2 - 1, y, w, 7, 3, gfx::WHITE);
    gfx::roundRect(DK_CX - w / 2 - 1, y, w, 7, 3, gfx::BLACK);
  }
  if (c == Wx::FOG) {                                            // drifting across it
    for (uint8_t i = 0; i < 3; i++) {
      int16_t y = DK_FLOOR - DK_BODY * 4 / 5 + i * DK_BODY / 4, x = DK_CX - DK_BODY / 2 - 6 + (i & 1) * 12;
      gfx::fillRect(x - 1, y - 1, DK_BODY + 2, 5, gfx::WHITE);
      gfx::fillRoundRect(x, y, DK_BODY, 3, 1, gfx::BLACK);
    }
  }
}

void drawCurrent() {
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, RULE_Y - CONTENT_Y, gfx::WHITE);
  if (!Wx::have()) return;

  dekto(Wx::cond());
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
  const uint8_t c = Wx::cond();
  const int16_t minX = (c == Wx::DRIZZLE || c == Wx::RAIN || c == Wx::SHOWER) ? TEMP_L : TEMP_L_DRY;
  if (inkX < minX) inkX = minX;
  if (inkX + inkW + 12 > colX) {
    colX = inkX + inkW + 12;
    if (colX + colW > SCREEN_W - PAD_X) colW = SCREEN_W - PAD_X - colX;
  }
  bigTemp(inkX - inkL, MID_Y - gfx::textLightCap() / 2, c10);

  ui::fitName(colX, COL_Y, colW, cond, gfx::BLACK);
  fitLine(colX, COL_Y + COL_PITCH, colW, wind);
  fitLine(colX, COL_Y + 2 * COL_PITCH, colW, hilo);
}

void drawStrip() {
  gfx::fillRect(0, RULE_Y, SCREEN_W, STRIP_Y + 66 + DIV_EXTRA - RULE_Y, gfx::WHITE);
  if (!Wx::have()) return;
  gfx::fillRect(0, RULE_Y, SCREEN_W, 2, gfx::BLACK);

  for (uint8_t i = 0; i < Wx::DAYS; i++) {
    const Wx::Day& d = Wx::day(i);
    int16_t cx = i * CELL_W + CELL_W / 2;
    gfx::textBCenter(cx, STRIP_Y + 6, i == 0 ? "Today" : WD[d.wday % 7], 1, gfx::BLACK);
    wxIcon(d.cond, cx - 16, STRIP_Y + 16, 1);
    char hl[16];
    snprintf(hl, sizeof(hl), "%d/%d", (int)d.hi, (int)d.lo);
    gfx::textBCenter(cx, STRIP_Y + 50, hl, 2, gfx::BLACK);
    // As thick as the rule, and hanging from it, a little past the strip
    // (DIV_EXTRA, into the white above the key labels).
    if (i) gfx::fillRect(i * CELL_W - 1, RULE_Y + 2, 2, STRIP_Y + 66 + DIV_EXTRA - RULE_Y - 2, gfx::BLACK);
  }
}

void drawBody() {
  drawCurrent();
  drawStrip();
  if (!Wx::have()) {
    gfx::textBCenter(SCREEN_W / 2, 110, Net::state()!=Net::ONLINE ? Net::offlineMessage() : busy ? "Getting forecast" : "No forecast yet",
                     2, gfx::BLACK);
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

void enter() {
  gfx::clear(gfx::WHITE);
  shownAge[0] = 0;
  if (Wx::fetching()) busy=true;
  else if (!Wx::fresh()) startRefresh();
  drawBody();
  drawAge();
  ui::keys(Net::needsSetup() ? "Network" : "Refresh", "Back", "Desktop");
  shownRev = Wx::revision();
}

void leave() {
  if (sliding) { sliding = false; Display::animate(false); }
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
    land();
    if (!shotA) shotA = (uint8_t*)malloc(SCREEN_BYTES);
    if (!shotB) shotB = (uint8_t*)malloc(SCREEN_BYTES);
    if (shotA && shotB) ui::takeScreen(shotA);
    Wx::setCity(n);
    enter();                    // redraws the whole screen under the new title
    if (!shotA || !shotB) return true;
    // Then the new city slides in over the old, from the side the wheel turned.
    ui::takeScreen(shotB);
    slideBar = ui::bothBarred(shotA, shotB);
    slideDir = e.v > 0 ? 1 : -1;
    slideAt = millis();
    sliding = true;
    Display::animate(true);
    slideFrame(slideAt);
    return true;
  }
  return false;
}

void tick(uint32_t now) {
  if (sliding) { slideFrame(now); return; }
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
