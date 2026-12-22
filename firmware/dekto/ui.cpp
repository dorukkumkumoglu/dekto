#include "ui.h"
#include "power.h"
#include "net.h"
#include "settings.h"
#include <math.h>

// Settings > Interface (2026-12-16; settings.cpp loads and saves them). Each
// starts as the device behaved before it was a setting.
bool    calmMotion = false;
uint8_t clockOpenFace = CLOCK_OPEN_FLIP;
uint8_t clockFullAfter = 1;                // 20 s
uint8_t wheelSpeed = WHEEL_NORMAL;
bool    hideKeyHints = false;
// Normal is the Clock's old spin test (90 ms); Quick takes a slower turn as a
// spin too, and Steady never does.
uint32_t wheelSpinMs() { return wheelSpeed == WHEEL_STEADY ? 0 : wheelSpeed == WHEEL_QUICK ? 150 : 90; }

namespace ui {

// A plain white bar with the title centred, closed by a 2 px rule and a
// dithered shadow fading under it. Content starts under the shadow, at
// CONTENT_Y.
//
// The shadow, from the rule down: one solid row, two rows of the 50%
// checkerboard, one white row - a 4x4 ordered dither of a 75/50/25/6% fade,
// as picked from the tests on 2026-12-15. Until then it was two rows of the
// checkerboard and two of the 25% dots, which read as a repeating pattern;
// a blue-noise strip was tried and replaced the same day.
//
// Over a highlighted row the shadow is solid: a shadow on black is black.
// Left light, it read as a separate pale strip between the rule and the
// highlight. List::paintSpan switches it as the band comes and goes.
static bool shadowDark = false;

static_assert(BAR_SHADOW == 4, "the shadow has four rows");
static const uint8_t SHADOW_ROW[BAR_SHADOW] = { 0x00, 0x55, 0xAA, 0xFF };   // set = white
void barShadow(bool dark) {
  shadowDark = dark;
  int16_t c0, c1;                 // the shadow is outside any list's clip
  gfx::getClip(c0, c1);
  gfx::noClip();
  for (int16_t r = 0; r < BAR_SHADOW; r++) {
    if (dark) gfx::fillRect(0, TOPBAR_H + r, SCREEN_W, 1, gfx::BLACK);
    else {
      uint8_t bits[SCREEN_W / 8];
      memset(bits, SHADOW_ROW[r], sizeof(bits));
      gfx::rowBits(TOPBAR_H + r, bits);
    }
  }
  gfx::clipRows(c0, c1);
}

void barRule() {
  gfx::fillRect(0, BAR_RULE_Y, SCREEN_W, RULE_H, gfx::BLACK);
  barShadow(false);
}

// The width of the right-hand word as last drawn: a shorter one must clear it
// all ("13m" over "Updating" used to leave "Upda" showing).
static int16_t rightShownW = 0;

static bool bare = false;
void bareChrome(bool on) { bare = on; }

void topBar(const char* title, const char* right) {
  if (!bare) gfx::fillRect(0, 0, SCREEN_W, BAR_RULE_Y, gfx::WHITE);
  rightShownW = 0;
  // The menu size: caps 16 px, 5 px of white above and below them.
  // Reserve the status word first. Keep short titles centred and slide
  // long ones to the left before resorting to an ellipsis.
  int16_t limit = SCREEN_W - PAD_X - (right ? gfx::textBW(right, 2) + ROW_GAP : 0);
  int16_t tw = gfx::textFW(title, MENU_S, true);
  char clipped[80];
  if (tw > limit - PAD_X) {
    strlcpy(clipped, title, sizeof(clipped) - 3);
    size_t n = strlen(clipped);
    do {
      if (n) --n;
      strcpy(clipped + n, "...");
      tw = gfx::textFW(clipped, MENU_S, true);
    } while (n && tw > limit - PAD_X);
    title = clipped;
  }
  int16_t x = (SCREEN_W - tw) / 2;
  if (x + tw > limit) x = limit - tw;
  gfx::textF(x, BAR_TEXT_Y - 1, title, MENU_S, true, gfx::BLACK);
  if (right) topBarRight(right);
  if (!bare) barRule();
}

void topBarRight(const char* right) {
  int16_t w = gfx::textBW(right, 2);
  int16_t clear = w > rightShownW ? w : rightShownW;
  rightShownW = w;
  if (!bare) gfx::fillRect(SCREEN_W - clear - PAD_X - 4, 0, clear + PAD_X + 4, BAR_RULE_Y, gfx::WHITE);
  gfx::textB(SCREEN_W - w - PAD_X, BAR_TEXT_Y, right, 2, gfx::BLACK);
}

void topBarLeft(const char* left) {
  // As far as the title's left edge could reach, cleared; the text where the
  // home screen keeps its time.
  gfx::fillRect(0, 0, PAD_X + 90, BAR_RULE_Y, gfx::WHITE);
  gfx::textB(PAD_X, BAR_TEXT_Y, left, 2, gfx::BLACK);
}

void battery(int16_t x, int16_t y) {
  const int16_t w = 30, h = 14;
  gfx::fillRect(x - 1, y - 1, w + 5, h + 2, gfx::WHITE);
  gfx::rect(x, y, w, h, gfx::BLACK);
  gfx::rect(x + 1, y + 1, w - 2, h - 2, gfx::BLACK);
  gfx::fillRect(x + w, y + 4, 3, 6, gfx::BLACK);
  uint8_t p = Power::percent();
  if (p <= Power::LOW_PCT) {
    // Low: an exclamation mark in an empty case. The sliver of charge it
    // stands in for was a pixel or two, and read as a smudge.
    gfx::fillRect(x + 13, y + 3, 4, 5, gfx::BLACK);
    gfx::fillRect(x + 13, y + 9, 4, 2, gfx::BLACK);
    return;
  }
  int16_t fw = (int16_t)((w - 6) * p / 100);
  if (fw > 0) gfx::fillRect(x + 3, y + 3, fw, h - 6, gfx::BLACK);
}

void bell(int16_t x, int16_t y) {
  // BELL_W x BELL_H: a knob, a dome widening to the lip, and the clapper
  // under it. Half-widths by row from the top; ink only, the caller clears.
  static const uint8_t HALF[15] = { 2, 2, 0, 4, 5, 5, 5, 5, 5, 6, 6, 7, 7, 8, 8 };
  for (int16_t r = 0; r < 15; r++)
    if (HALF[r]) gfx::hline(x + 8 - HALF[r], y + r, 2 * HALF[r] - 1, gfx::BLACK);
  gfx::fillRect(x + 6, y + 15, 3, 2, gfx::BLACK);
}

void signal(int16_t x, int16_t y, uint8_t bars) {
  for (uint8_t i = 0; i < 4; i++) {
    int16_t h = (int16_t)(5 + i * 3);
    int16_t bx = x + i * 6, by = y + 14 - h;
    if (i < bars) gfx::fillRect(bx, by, 4, h, gfx::BLACK);
    else          gfx::rect(bx, by, 4, h, gfx::BLACK);
  }
}

void fitName(int16_t x, int16_t y, int16_t w, const char* name, uint8_t fg, bool center) {
  static const float STEPS[] = { ROW_S, MENU_S, 2.0f, 1.75f, 1.5f, 1.25f, 1.0f };
  for (float s : STEPS) {
    int16_t tw = gfx::textFW(name, s, true);
    if (tw > w) continue;
    gfx::textF(center ? x + (w - tw) / 2 : x, y + (int16_t)lroundf((14 - 7 * s) / 2), name, s, true, fg);
    return;
  }
  char cut[64];
  size_t n = (size_t)(w / gfx::textBW("M", 1));
  if (n < 3) return;
  if (n > sizeof(cut) - 1) n = sizeof(cut) - 1;
  strlcpy(cut, name, n - 1);
  strlcat(cut, "..", sizeof(cut));
  gfx::textB(x, y + 4, cut, 1, fg);
}

void padlock(int16_t x, int16_t y) {
  gfx::rect(x + 2, y,     7, 7, gfx::BLACK);      // the shackle
  gfx::rect(x + 3, y + 1, 5, 6, gfx::BLACK);
  gfx::fillRect(x, y + 6, 11, 8, gfx::BLACK);     // the body
  gfx::fillRect(x + 5, y + 9, 1, 3, gfx::WHITE);  // the keyhole
}

// Four states, and the first is drawn as nothing at all: a device not using
// WiFi should not carry a permanent reminder that it could.
//
//   down      nothing
//   up, idle  a cross and two bars
//   working   bars filling and draining, one step per call
//   joined    filled to strength, the rest outlined
//
void wifi(int16_t x, int16_t y, uint8_t phase) {
  gfx::fillRect(x, y - 1, WIFI_W + 2, 16, gfx::WHITE);
  if (!Net::radioUp()) return;

  uint8_t solid = 0;
  bool    dim   = true;          // how the bars above `solid` are drawn
  if (Net::state() == Net::ONLINE) {
    solid = Net::bars();
    if (solid == 0) solid = 1;   // joined is never "no signal"; one bar is the floor
    dim = false;
  } else if (Net::state() == Net::SCANNING || Net::state() == Net::CONNECTING) {
    // A triangle, not a sawtooth: 0,1,2,3,4,3,2,1 and round again, so the bars
    // fill and drain instead of snapping back to empty. Eight steps.
    uint8_t p = (uint8_t)(phase & 7);
    solid = (p <= 4) ? p : (uint8_t)(8 - p);
  } else {
    // Disconnected: a distinct cross at the foot of the signal ramp.
    for (int i=0; i<2; ++i) {
      gfx::line(x+i, y+5, x+8+i, y+13, gfx::BLACK);
      gfx::line(x+i, y+13, x+8+i, y+5, gfx::BLACK);
    }
    gfx::frame(x+16, y+3, 6, 11, 2, gfx::BLACK);
    gfx::frame(x+24, y, 6, 14, 2, gfx::BLACK);
    return;
  }

  // The unlit bars have the battery's 2 px outline (1 px until 2026-12-15),
  // so the bars are 6 px wide, not 4: two px of white or grey still shows
  // inside, and an empty bar never reads as a lit one.
  for (uint8_t i = 0; i < 4; i++) {
    int16_t h = (int16_t)(5 + i * 3), bx = x + i * 8, by = y + 14 - h;
    if (i < solid) {
      gfx::fillRect(bx, by, 6, h, gfx::BLACK);
    } else {
      gfx::frame(bx, by, 6, h, 2, gfx::BLACK);
      if (dim) gfx::gray50(bx + 2, by + 2, 2, h - 4);
    }
  }
}

// The top bar's shadow, for anything that sits on top of the screen: 2 px of
// 50% then 2 px of 25%, down and to the right of a box. Replaced the hard
// black drop shadows on 2026-12-12, so alerts and buttons read as the same
// chrome as the bar.
void shadow(int16_t x, int16_t y, int16_t w, int16_t h) {
  gfx::fillRect(x + 4, y + h, w, 4, gfx::WHITE);
  gfx::fillRect(x + w, y + 4, 4, h, gfx::WHITE);
  gfx::gray50(x + 4, y + h, w - 2, 2);         // under it, round the corner
  gfx::gray50(x + w, y + 4, 2, h - 4);         // beside it
  gfx::gray25(x + 6, y + h + 2, w - 2, 2);
  gfx::gray25(x + w + 2, y + 6, 2, h - 4);
}

void deepShadow(int16_t x, int16_t y, int16_t w, int16_t h) {
  static const uint8_t STEP[3] = { 75, 50, 25 };
  for (uint8_t i = 0; i < 3; i++) {
    int16_t o = (int16_t)(2 * i);
    gfx::darken(x + 6 + o - 4, y + h + o, w - 2 - o + 4, 2, STEP[i]);   // under, round the corner
    gfx::darken(x + w + o, y + 2 + o, 2, h - 2, STEP[i]);                // beside
  }
}

// One 2 px outline, no inner ring: the bar's weight. `isDefault` is kept for
// callers; every button is drawn the same now.
void button(int16_t x, int16_t y, int16_t w, int16_t h, const char* label,
            bool isDefault, bool pressed) {
  (void)isDefault;
  shadow(x, y, w, h);
  gfx::fillRect(x, y, w, h, gfx::WHITE);
  gfx::frame(x, y, w, h, 2, gfx::BLACK);
  gfx::textBCenter(x + w / 2, y + (h - 16) / 2, label, 2, gfx::BLACK);
  if (pressed) gfx::invertRect(x + 2, y + 2, w - 4, h - 4);
}

// A small arrow pointing down at the switch under a label: these are buttons,
// not words on a screen. 7 px wide, 4 tall.
void downArrow(int16_t x, int16_t y, uint8_t c = gfx::BLACK) {
  for (int16_t k = 0; k < 4; k++) gfx::hline(x + k, y + k, 7 - 2 * k, c);
}
// Navigation text is 15% over the 1x font, the one size between 1x and 2x.
constexpr float KEY_TEXT = 1.15f;
// The arrow's top for a label drawn at `y`: centred on the x-height, the
// height most of each label's letters have (rounded up a row: the capitals
// pull the eye that way). Follows the font, so both faces line up.
int16_t arrowY(int16_t y) { return y + (gfx::textFMid2(KEY_TEXT, true) - 4) / 2; }
// A bold label with its arrow after it, the pair centred on cx.
void keyLabel(int16_t cx, int16_t y, const char* s) {
  int16_t w = gfx::textFW(s, KEY_TEXT, true) + 10;
  gfx::textF(cx - w / 2, y, s, KEY_TEXT, true, gfx::BLACK);
  downArrow(cx + w / 2 - 7, arrowY(y));
}

void keys(const char* one, const char* two, const char* three,
          const char* hold1) {
  if (hideKeyHints) return;
  if (!bare) gfx::fillRect(0, KEYS_SLIM, SCREEN_W, SCREEN_H - KEYS_SLIM, gfx::WHITE);
  const char* label[3] = { one, two, three };
  for (uint8_t i = 0; i < 3; i++) {
    if (!label[i] || !*label[i]) continue;
    keyLabel(KEY_COL * (i + 1) + KEY_COL / 2, KEYS_Y, label[i]);
  }
  if (hold1 && *hold1) {
    // A key whose only job is a hold says so in its own slot, in bold. One
    // that also has a tap puts the hold in the empty left quarter, in the
    // plain weight, set against switch 1's slot: the bar stays one row.
    char h[32];
    bool only = !one || !*one;
    snprintf(h, sizeof(h), "Hold: %s", hold1);
    if (only) keyLabel(KEY_COL + KEY_COL / 2, KEYS_Y, h);
    else {
      int16_t w = gfx::textFW(h, KEY_TEXT, false), x = KEY_COL - 6 - w;
      if (x < SAFE_X) x = SAFE_X;
      gfx::textF(x, KEYS_Y, h, KEY_TEXT, false, gfx::BLACK);
    }
  }
}

constexpr int8_t KEY_HALO = 2;   // the key tags' white outline, px
static int16_t tagX(uint8_t i, int16_t w) {
  int16_t x = KEY_COL * (i + 1) + KEY_COL / 2 - w / 2;
  if (x + w > SCREEN_W - SAFE_X) x = SCREEN_W - SAFE_X - w;   // a long one stays clear of the bezel
  return x;
}
int16_t keyTagLeft(uint8_t i, const char* label) {
  return tagX(i, gfx::textFW(label, KEY_TEXT, true) + 10) - KEY_HALO;
}

void keyTags(const char* one, const char* two, const char* three, const char* hint) {
  if (hideKeyHints) return;
  const char* label[4] = { one, two, three, hint };
  for (uint8_t i = 0; i < 4; i++) {
    if (!label[i] || !*label[i]) continue;
    // No box: the label and its arrow, each with a KEY_HALO px white outline
    // so they read on the dithered floor (1 px until 2026-12-15). The outline
    // is the same text and arrow drawn in white up to KEY_HALO px off in every
    // direction, the corners rounded off, then black on top.
    const char* s = label[i];
    int16_t w = gfx::textFW(s, KEY_TEXT, true) + 10;
    int16_t x = i == 3 ? SAFE_X + 2 : tagX(i, w), y = KEYS_Y;
    for (int8_t dy = -KEY_HALO; dy <= KEY_HALO; dy++)
      for (int8_t dx = -KEY_HALO; dx <= KEY_HALO; dx++) {
        if (!dx && !dy) continue;
        if (dx * dx + dy * dy > KEY_HALO * KEY_HALO + 1) continue;   // round, not square
        gfx::textF(x + dx, y + dy, s, KEY_TEXT, true, gfx::WHITE);
        if (i < 3) downArrow(x + w - 7 + dx, arrowY(y) + dy, gfx::WHITE);
      }
    gfx::textF(x, y, s, KEY_TEXT, true, gfx::BLACK);
    if (i < 3) downArrow(x + w - 7, arrowY(y));
  }
}

void alert(const char* line1, const char* line2, const char* btn) {
  const int16_t w = 330, h = 160;
  const int16_t x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;

  shadow(x, y, w, h);
  gfx::fillRect(x, y, w, h, gfx::WHITE);
  gfx::frame(x, y, w, h, 2, gfx::BLACK);

  gfx::textBCenter(x + w / 2, y + 24, line1, 3, gfx::BLACK);
  // A network's name can run to 32 characters: past the box at 2x, it drops
  // to 1x on the same centre line rather than spill over the frame.
  if (line2 && *line2) {
    bool fits = gfx::textW(line2, 2) <= w - 24;
    gfx::textCenter(x + w / 2, y + (fits ? 62 : 66), line2, fits ? 2 : 1, gfx::BLACK);
  }
  button(x + (w - 190) / 2, y + h - 56, 190, 34, btn, true, false);
}

// Rows are told apart by one thing only: a 2 px rule the full width of the
// panel under each. A selected row inverts edge to edge between its rules,
// the way a pulled-down menu item does.
void rowEnd(int16_t y, bool selected) {
  if (selected) gfx::invertRect(0, y, SCREEN_W, ROW_H - RULE_H);
  gfx::fillRect(0, y + ROW_H - RULE_H, SCREEN_W, RULE_H, gfx::BLACK);
}

// A nameplate-style box: 2 px border and a hard 2 px shadow, the same
// construction as the key tags and buttons. On, it carries a heavy check
// cut from 45-degree stair steps, which is the only diagonal a 1-bit panel
// draws without jaggies.
// Square-cornered, like everything else in the chrome: a 2 px frame and a
// square knob. Flipped, the knob slides across on settle() (a hair past the
// end and back) and the track fills with black from the left as it goes. No shadow, no
// pattern.
void onOff(int16_t x, int16_t y, bool on, int16_t ms) {
  const int16_t w = SWITCH_W, h = SWITCH_H, ks = h - 10;   // knob side, 3 px clear
  float rest = ms < 0 ? 0 : settle((uint32_t)ms);          // 1 -> 0, with a dip
  float p = on ? 1 - rest : rest;                          // 0 off .. 1 on
  if (p < -0.06f) p = -0.06f;
  if (p > 1.06f) p = 1.06f;
  const int16_t travel = w - 10 - ks;
  int16_t kx = (int16_t)lroundf(x + 5 + p * travel);       // the knob's left edge
  gfx::fillRect(x, y, w, h, gfx::WHITE);
  gfx::frame(x, y, w, h, 2, gfx::BLACK);
  // The black grows from the left as the knob travels: none at off, the
  // whole track at on.
  float q = p < 0 ? 0 : (p > 1 ? 1 : p);
  int16_t fw = (int16_t)lroundf(q * (w - 4));
  if (fw > 0) gfx::fillRect(x + 2, y + 2, fw, h - 4, gfx::BLACK);
  // White on the black of on, black on the white of off; it changes colour
  // as it crosses the middle.
  gfx::fillRect(kx, y + 5, ks, ks, p > 0.5f ? gfx::WHITE : gfx::BLACK);
}

void scrollMark(int16_t x, int16_t y0, int16_t h, float first, float shown, float total) {
  if (total <= shown || h <= 0) return;
  int16_t th = (int16_t)lroundf(h * shown / total);
  if (th < 12) th = 12;
  if (th > h) th = h;
  float k = first / (total - shown);
  if (k < 0) k = 0;
  if (k > 1) k = 1;
  gfx::invertRect(x, y0 + (int16_t)lroundf((h - th) * k), SCROLL_W, th);
}

// ------------------------------------------------------------------ motion
// A damped spring released from 1: ~8% overshoot (3 px on a row's slide, the
// launcher's figure), past the target at 70 ms, under half a pixel by 250.
float settle(uint32_t ms) {
  if (ms >= MOTION_MS) return 0;
  constexpr float W = 30, Z = 0.62f;
  const float wd = W * sqrtf(1 - Z * Z), t = ms / 1000.0f;
  return expf(-Z * W * t) * (cosf(wd * t) + Z * W / wd * sinf(wd * t));
}

// The band's pop when a click changes something (2026-12-15): it grows
// POP_Y px taller at each end and springs back, never smaller than it is
// (it squeezed in at first), POP_MS in all. pop() is how far out, 1 at the
// most (below 0 on the spring's ring, drawn as its own size).
constexpr uint32_t POP_MS = 300;
constexpr int16_t POP_Y = 4;                  // px out at the most, each end
float pop(uint32_t ms) {
  if (ms >= POP_MS) return 0;
  constexpr float W = 34, Z = 0.42f;
  const float wd = W * sqrtf(1 - Z * Z);
  const float tp = atanf(wd / (Z * W)) / wd;   // the deepest moment
  const float peak = expf(-Z * W * tp) * sinf(wd * tp), t = ms / 1000.0f;
  return expf(-Z * W * t) * sinf(wd * t) / peak;
}

RowFx rowFx;

enum : uint8_t { FX_NONE, FX_VALUE, FX_CHECK };

// Initial velocity term of the same damped spring as settle(). Velocity
// is in pixels per millisecond, sampled just before retargeting.
static float carry(float velocity, uint32_t ms) {
  if (!velocity || ms >= MOTION_MS) return 0;
  constexpr float wd = 30.f * .7846018f;
  float t = ms*.001f;
  return velocity * 1000.f * expf(-18.6f*t) * sinf(wd*t)/wd;
}
static float toward(float velocity, float offset) {
  if (velocity*offset >= 0) return 0;
  float limit = fabsf(offset)*.022f;
  return velocity < -limit ? -limit : velocity > limit ? limit : velocity;
}

// The band as two edges. The leading one, the side it is moving toward, runs
// on settle() and so carries a few px past the row and springs back. The
// trailing one follows a beat behind and never overshoots, so the band
// stretches as it goes and the edge it settles on stays on its line. When the
// rows themselves overshoot (a scroll), the trailing edge reaches to stay on
// the selected row rather than leave a gap above (or below) it.
void List::bandSpan(uint32_t now, int16_t& t0, int16_t& t1) const {
  const int16_t bh = ROW_H - RULE_H;
  uint32_t ms = travel(now - bandAt);
  float lead = settle(ms), trail = settle(ms * 3 / 4);
  if (trail < 0) trail = 0;
  float rest = rowY(sel), top, bot;
  if (dir > 0) { top = rest + bandOff * trail; bot = rest + bh + tailOff * lead; }
  else         { top = rest + bandOff * lead;  bot = rest + bh + tailOff * trail; }
  float momentum = carry(bandVelocity, ms);
  top += momentum; bot += momentum;
  float row = rest + scrollNow(now);
  // Blend the scroll overshoot correction in from zero. Applying it in
  // full at the instant of a reversal would jump to the new row.
  float follow = ms < 65 ? ms/65.f : 1.f;
  if (scrollOff && dir > 0 && row < top) top += (row-top)*follow;
  if (scrollOff && dir < 0 && row + bh > bot) bot += (row+bh-bot)*follow;
  // Keep lettering inside a stable band during a quick reversal.
  if (bot-top < bh-3) bot = top+bh-3;
  t0 = (int16_t)lroundf(top);
  t1 = (int16_t)lroundf(bot);
}

int16_t List::scrollNow(uint32_t now) const {
  uint32_t ms = travel(now - scrollAt);
  int16_t offset = (int16_t)lroundf(scrollOff * settle(ms) + carry(scrollVelocity, ms));
  // The spring must not pull blank space into view beyond the list.
  if ((!top && offset > 0) || (top + visible >= count && offset < 0)) return 0;
  return offset;
}

bool List::moving(uint32_t now) const {
  return (popping && now - popAt < POP_MS) ||
         ((bandOff != 0 || tailOff != 0) && travel(now - bandAt) < MOTION_MS) ||
         (scrollOff != 0 && travel(now - scrollAt) < MOTION_MS) ||
         (fxKind != FX_NONE && now - fxAt < MOTION_MS);
}

void List::stop() {
  bandOff = tailOff = scrollOff = 0;
  bandVelocity = scrollVelocity = 0;
  fxKind = FX_NONE;
  popping = false;
  settling = false;
}

void List::setCount(uint8_t n) {
  if (count != n) wheel.reset();
  count = n;
  if (sel >= n) sel = n ? (uint8_t)(n - 1) : 0;
  if (top + visible > n) top = n > visible ? (uint8_t)(n - visible) : 0;
  if (sel < top) top = sel;
  if (sel >= top + visible) top = sel - visible + 1;
}

void List::select(uint8_t idx) {
  stop();
  sel = idx < count ? idx : (count ? (uint8_t)(count - 1) : 0);
  if (sel < top) top = sel;
  if (sel >= top + visible) top = (uint8_t)(sel - visible + 1);
}

bool List::move(int16_t d) {
  if (count == 0) return false;
  uint32_t now = millis();
  int16_t n = sel + wheel.turn(d, now, count > 10);
  if (n < 0) n = 0;
  if (n >= count) n = count - 1;
  if (n == sel) return false;
  // Everything starts from where it is on screen now, so a turn that lands
  // mid-motion carries on from there instead of jumping.
  int16_t band, bandEnd, scroll = scrollNow(now);
  bandSpan(now, band, bandEnd);
  int16_t prevTop=band, prevBot=bandEnd, prevScroll=scroll;
  if (moving(now) && now-bandAt >= 12) {
    bandSpan(now-12, prevTop, prevBot);
    prevScroll=scrollNow(now-12);
  }
  dir = n > sel ? 1 : -1;
  sel = (uint8_t)n;
  uint8_t was = top;
  if (sel < top) top = sel;
  if (sel >= top + visible) top = (uint8_t)(sel - visible + 1);
  // Rows keep their screen place as `top` changes; the offset absorbs it.
  scrollOff = scroll + (top - was) * ROW_H;
  if (scrollOff > visible * ROW_H) scrollOff = visible * ROW_H;
  if (scrollOff < -visible * ROW_H) scrollOff = -visible * ROW_H;
  scrollAt = now;
  pace = wheel.speed;
  bandOff = band - rowY(sel);
  tailOff = bandEnd - rowY(sel) - (ROW_H - RULE_H);
  float dt = 12.f*(1+.3f*pace);
  bandVelocity = toward((band+bandEnd-prevTop-prevBot)/(2*dt), bandOff);
  scrollVelocity = toward((scroll-prevScroll)/dt, scrollOff);
  if (calmMotion) bandOff = tailOff = scrollOff = bandVelocity = scrollVelocity = 0;
  bandAt = now;
  if (fxKind != FX_NONE && fxIdx != sel) fxKind = FX_NONE;
  settling = true;
  return true;
}

void List::changed(int8_t dir) {
  fxKind = FX_VALUE; fxIdx = sel; fxDir = dir; fxAt = millis();
  settling = true;
}

int16_t List::popGrow(uint32_t now) const {
  if (!popping || now - popAt >= POP_MS) return 0;
  const float v = pop(now - popAt);
  return v > 0 ? (int16_t)lroundf(POP_Y * v) : 0;
}

void List::toggled() {
  fxKind = FX_CHECK; fxIdx = sel; fxAt = popAt = millis();
  popping = true;
  settling = true;
}

// Repaint rows [a, b) of the window: white, every row that reaches into it
// at its moving place, then the band XORed over the lot. Clipped to the
// window, so nothing touches the heading's shadow or the key bar.
void List::paintSpan(int16_t a, int16_t b, uint32_t now) {
  const int16_t y1 = y0 + visible * ROW_H;
  if (a < y0) a = y0;
  if (b > y1) b = y1;
  if (a >= b) return;
  int16_t c0, c1;
  gfx::getClip(c0, c1);
  gfx::clipRows(a, b);
  if (backdrop) backdrop(a, b);
  else gfx::fillRect(0, a, SCREEN_W, b - a, gfx::WHITE);
  int16_t scroll = scrollNow(now);
  bool fx = fxKind != FX_NONE && now - fxAt < MOTION_MS;
  for (uint8_t i = 0; i < count; i++) {
    int16_t y = rowY(i) + scroll;
    if (y + ROW_H + overhang <= a || y >= b) continue;
    if (fx && i == fxIdx) {
      float r = settle(now - fxAt);
      if (fxKind == FX_VALUE) rowFx.valueDy = (int16_t)lroundf(fxDir * 16 * r);
      else rowFx.checkMs = (int16_t)(now - fxAt);
    }
    if (row) row(i, y);
    rowFx = RowFx();
  }
  int16_t band, bandEnd;
  bandSpan(now, band, bandEnd);
  if (count && this->band) {
    const int16_t bh = bandEnd - band;
    // Popping, the band reaches out over the rows either side and back.
    const int16_t g = popGrow(now);
    gfx::invertRect(0, band - g, SCREEN_W, bh + 2 * g);
    // Mid-slide the band crosses a rule, and XOR would cut it white across
    // the bar. Put the rule's rows back to solid black inside the band.
    for (uint8_t i = 0; i < count; i++) {
      int16_t r0 = rowY(i) + scroll + ROW_H - RULE_H, r1 = r0 + RULE_H;
      if (r0 < band - g) r0 = band - g;
      if (r1 > bandEnd + g) r1 = bandEnd + g;
      if (r1 > r0) gfx::fillRect(0, r0, SCREEN_W, r1 - r0, gfx::BLACK);
    }
  }
  shownTop = band - popGrow(now); shownBot = bandEnd + popGrow(now);
  gfx::clipRows(c0, c1);
  // A band right under the bar takes the bar's shadow into it.
  if (y0 == CONTENT_Y) {
    bool dark = count && this->band && band <= y0;
    if (dark != shadowDark) barShadow(dark);
  }
}

void List::paint() { paintSpan(y0, y0 + visible * ROW_H, millis()); }

void List::refresh(uint8_t idx) {
  if (idx < top || idx >= top + visible) return;
  uint32_t now = millis();
  if (scrollNow(now) != 0) { paint(); return; }
  paintSpan(rowY(idx), rowY(idx) + ROW_H, now);
}

void List::tick(uint32_t now) {
  bool live = moving(now);
  // The animations' fast mode while the band, the scroll or a row moves.
  // (On every live frame: the OS may have dropped it between screens.)
  if (live) { animOn = true; Display::animate(true); }
  else if (animOn) { animOn = false; Display::animate(false); }
  if (!live && !settling) return;
  if (!live) stop();                              // the frame at rest
  if (scrollOff != 0 || !live) { paint(); return; }
  // Only the band moves (or one row plays): redraw the rows it crossed since
  // the last frame and the row playing.
  int16_t t0, t1;
  bandSpan(now, t0, t1);
  const int16_t g = popGrow(now);
  t0 -= g; t1 += g;
  int16_t a = t0 < shownTop ? t0 : shownTop;
  int16_t b = (t1 > shownBot ? t1 : shownBot) + RULE_H;
  if (fxKind != FX_NONE) {
    int16_t fy = rowY(fxIdx);
    if (fy < a) a = fy;
    if (fy + ROW_H > b) b = fy + ROW_H;
  }
  paintSpan(a, b, now);
}

void rowText(int16_t x, int16_t y, const char* s) {
  gfx::textF(x, y + ROW_TEXT_DY, s, ROW_S, true, gfx::BLACK);
}
int16_t rowTextW(const char* s) { return gfx::textFW(s, ROW_S, true); }

// Right-align every value and keep an explicit gap even with the wider
// font, long model names or an editing highlight.
static int16_t rowValue(int16_t y, const char* label, const char* value, int16_t right) {
  int16_t room = right - PAD_X - rowTextW(label) - ROW_GAP;
  constexpr float sizes[] = {ROW_S, MENU_S, 2.f, 1.75f, 1.5f, 1.25f, 1.f};
  for (float size : sizes) {
    int16_t w = gfx::textFW(value, size, true);
    if (w > room) continue;
    int16_t dy = (ROW_H - RULE_H - (int16_t)lroundf(7*size))/2;
    gfx::textF(right-w, y+dy, value, size, true, gfx::BLACK);
    return right-w;
  }
  if (room>0) fitName(right-room, y+(ROW_H-RULE_H-14)/2, room, value, gfx::BLACK);
  return right-room;
}

void row(int16_t y, const char* label, const char* value, bool selected, bool editing) {
  gfx::fillRect(0, y, SCREEN_W, ROW_H, gfx::WHITE);
  rowText(PAD_X, y, label);
  if (value && *value) {
    int16_t vx;
    if (rowFx.valueDy) {
      // Rolling in: shown only inside its own row, like a drum in a window.
      int16_t c0, c1;
      gfx::getClip(c0, c1);
      int16_t r0 = y > c0 ? y : c0, r1 = y + ROW_H - RULE_H < c1 ? y + ROW_H - RULE_H : c1;
      gfx::clipRows(r0, r1 > r0 ? r1 : r0);
      vx = rowValue(y + rowFx.valueDy, label, value, SCREEN_W-PAD_X);
      gfx::clipRows(c0, c1);
    } else {
      vx = rowValue(y, label, value, SCREEN_W-PAD_X);
    }
    // Editing shows as an inverted value, so the wheel's target is obvious
    // without a second selection idiom.
    if (editing) gfx::invertRect(vx - 6, y + 4, SCREEN_W-PAD_X-vx + 12, ROW_H - RULE_H - 8);
  }
  rowEnd(y, selected);
}

void rowCheck(int16_t y, const char* label, bool on, bool selected) {
  gfx::fillRect(0, y, SCREEN_W, ROW_H, gfx::WHITE);
  rowText(PAD_X, y, label);
  onOff(SCREEN_W - PAD_X - SWITCH_W, y + (ROW_H - RULE_H - SWITCH_H) / 2, on, rowFx.checkMs);
  rowEnd(y, selected);
}

// A solid triangle pointing right, its edges 45-degree stair steps (one px
// in each row), ARROW_H tall and (ARROW_H + 1) / 2 wide. (Outline chevrons
// were tried on 2026-12-16 and dropped the same day.)
constexpr int16_t ARROW_H = 15, ARROW_W = (ARROW_H + 1) / 2;
void rowMore(int16_t y, const char* label, const char* value, bool selected) {
  gfx::fillRect(0, y, SCREEN_W, ROW_H, gfx::WHITE);
  rowText(PAD_X, y, label);
  const int16_t ax = SCREEN_W - PAD_X - ARROW_W, ay = y + (ROW_H - RULE_H - ARROW_H) / 2;
  for (int16_t k = 0; k < ARROW_H; k++) {
    const int16_t d = k < ARROW_H / 2 ? k : ARROW_H - 1 - k;
    gfx::hline(ax, ay + k, d + 1, gfx::BLACK);
  }
  if (value && *value) rowValue(y, label, value, ax-ROW_GAP);
  rowEnd(y, selected);
}

void rowDim(int16_t y) {
  for (int16_t yy = y; yy < y + ROW_H - RULE_H; yy++)
    for (int16_t x = (yy & 1); x < SCREEN_W; x += 2) gfx::pixel(x, yy, gfx::WHITE);
}

void zoomRects(Rect from, Rect to) {
  for (uint8_t s = 1; s <= 5; s++) {
    Rect r;
    r.x = (int16_t)(from.x + (to.x - from.x) * s / 5);
    r.y = (int16_t)(from.y + (to.y - from.y) * s / 5);
    r.w = (int16_t)(from.w + (to.w - from.w) * s / 5);
    r.h = (int16_t)(from.h + (to.h - from.h) * s / 5);
    // XOR in, show, XOR out: whatever was underneath comes back exactly.
    for (uint8_t pass = 0; pass < 2; pass++) {
      gfx::invertRect(r.x, r.y, r.w, 2);
      gfx::invertRect(r.x, r.y + r.h - 2, r.w, 2);
      gfx::invertRect(r.x, r.y + 2, 2, r.h - 4);
      gfx::invertRect(r.x + r.w - 2, r.y + 2, 2, r.h - 4);
      Display::flushNow();
    }
  }
}

// ------------------------------------------------------------ RowAsk
namespace {
inline int16_t askHeight() { return 2 * ROW_H; }          // the open row: its line, then the buttons;
                                              // two rows, so the rest stay whole
constexpr int16_t ASK_BTN_W = 92, ASK_BTN_H = 30;
void askButton(int16_t cx, int16_t y, const char* label) {
  gfx::fillRect(cx - ASK_BTN_W / 2, y, ASK_BTN_W, ASK_BTN_H, gfx::WHITE);   // square, like the rows
  gfx::textBCenter(cx, y + (ASK_BTN_H - 16) / 2, label, 2, gfx::BLACK);
}
// Ease-out-back: 0 to 1, past 1 on the way (further the larger c1 is).
float backOut(float t, float c1) {
  if (t <= 0) return 0;
  if (t >= 1) return 1;
  const float c3 = c1 + 1, u = t - 1;
  return 1 + c3 * u * u * u + c1 * u * u;
}
}  // namespace

void RowAsk::open(const char* l, const char* y, const List& list) {
  line = l;
  yes = y;
  at = millis();
  closing = false;
  draw(list, 0);
}

void RowAsk::close() {
  closing = true;
  at = millis();
}

void RowAsk::draw(const List& l, float k) {
  shown = k;
  const uint8_t sel = l.sel;
  int16_t rest = l.rowY(sel);
  int16_t to = rest;                            // where the open row sits: as low
  if (to + askHeight() > contentBottom()) to = contentBottom() - askHeight();   // as it fits
  if (to < CONTENT_Y) to = CONTENT_Y;
  int16_t y = (int16_t)lroundf(rest + (to - rest) * k);
  int16_t h = (int16_t)lroundf(ROW_H + (askHeight() - ROW_H) * k);

  gfx::clipRows(CONTENT_Y, contentBottom());
  if (l.backdrop) l.backdrop(CONTENT_Y, contentBottom());
  else gfx::fillRect(0, CONTENT_Y, SCREEN_W, contentBottom() - CONTENT_Y, gfx::WHITE);
  // The rows over it, top down, so a row that overhangs is under the next.
  int16_t first = (int16_t)sel, yy = y;
  while (first > 0 && yy + l.overhang > CONTENT_Y) { first--; yy -= ROW_H; }
  for (int16_t i = first; i < (int16_t)sel; i++, yy += ROW_H) l.row((uint8_t)i, yy);
  yy = y + h;
  for (uint8_t i = (uint8_t)(sel + 1); i < l.count && yy < contentBottom(); i++, yy += ROW_H)
    l.row(i, yy);

  // The open row, still highlighted; the buttons come into view as it grows.
  gfx::fillRect(0, y, SCREEN_W, h, gfx::BLACK);
  gfx::textF(PAD_X, y + ROW_TEXT_DY, line, ROW_S, true, gfx::WHITE);
  int16_t c0 = y > CONTENT_Y ? y : CONTENT_Y, c1 = y + h < contentBottom() ? y + h : contentBottom();
  gfx::clipRows(c0, c1);
  int16_t by = y + ROW_H + (askHeight() - ROW_H - ASK_BTN_H) / 2 - 3;
  askButton(KEY_COL + KEY_COL / 2, by, yes);
  askButton(2 * KEY_COL + KEY_COL / 2, by, "Cancel");
  gfx::noClip();
}

bool RowAsk::tick(const List& l, uint32_t now) {
  if (!up()) return false;
  if (!closing) {
    // The row opens ~10% past its size and settles back.
    float t = (float)(now - at) / OPEN_MS;
    if (t > 1) t = 1;
    const float k = backOut(t, 1.7f);
    if (k != shown) draw(l, k);
    return false;
  }
  float t = (float)(now - at) / MS;
  if (t > 1) t = 1;
  float k = 1 - (1 - (1 - t) * (1 - t) * (1 - t));   // ease out, back down
  if (k > shown) k = shown;                     // from wherever the opening had got to
  if (k != shown) draw(l, k);
  if (k <= 0) { shut(); return true; }
  return false;
}

void takeScreen(uint8_t* to) {
  for (int16_t y = 0; y < SCREEN_H; y++) memcpy(to + y * (SCREEN_W / 8), Display::fb[y], SCREEN_W / 8);
}

bool bothBarred(const uint8_t* a, const uint8_t* b) {
  for (int16_t j = 0; j < SCREEN_W / 8; j++)
    if (a[BAR_RULE_Y * (SCREEN_W / 8) + j] || b[BAR_RULE_Y * (SCREEN_W / 8) + j]) return false;
  return true;
}

int16_t slideX(uint32_t ms, int8_t dir) {
  if (ms >= SLIDE_MS) return 0;
  // Eased out with one overshoot, ~12 px, and straight back: no second
  // swing (the menus' spring rang on a move this long). An ease-out-back.
  constexpr float C1 = 0.9f, C3 = C1 + 1;
  const float t = (float)ms / SLIDE_MS - 1;
  const float k = -(C3 * t * t * t + C1 * t * t);   // 1 to 0, dipping below 0 once
  return (int16_t)lroundf(dir * SCREEN_W * k);
}

// Composite the ink in a source rectangle, clipping partial bytes at
// both ends. Positions stay pixel precise even for narrow forecast cells.
void shiftedInk(const uint8_t* src, int dx, int top, int bottom, int left, int right) {
  if (left+dx < 0) left = -dx;
  if (right+dx > SCREEN_W) right = SCREEN_W-dx;
  if (left >= right) return;
  const int first = left/8, last = (right-1)/8;
  const int shift = dx & 7, bytes = (dx-shift)/8;
  for (int y=top; y<bottom; ++y) {
    auto* dst = Display::fb[y];
    const auto* row = src + y*Display::STRIDE;
    for (int i=first; i<=last; ++i) {
      unsigned ink = row[i]^255u;
      if (i==first) ink &= 255u << (left&7);
      if (i==last) ink &= 255u >> (7-((right-1)&7));
      int j=i+bytes;
      if (j>=0) dst[j] &= ~(ink << shift);
      if (shift && j+1<Display::STRIDE) dst[j+1] &= ~(ink >> (8-shift));
    }
  }
}

int16_t SectionSlide::offset(float order) const { return sectionOffset(ms, dir, order); }

int16_t sectionOffset(uint32_t ms, int8_t dir, float order) {
  // Eight beats fit inside 420 ms. Each successive item starts later,
  // travels a little slower and has its own short settle.
  int elapsed = (int)lroundf((float)ms - 18*order);
  int duration = (int)lroundf(238 + 8*order);
  if (elapsed<=0) return dir*SCREEN_W;
  if (elapsed>=duration) return 0;
  float u = 1.f - (float)elapsed/duration;
  return (int16_t)lroundf(dir*SCREEN_W*u*u*(1.75f*u-.75f));
}

SectionSlide::SectionSlide(const uint8_t* from, const uint8_t* to, int8_t direction, uint32_t elapsed)
    : page(to), dir(direction), ms(elapsed) {
  // The destination controls are active immediately. Keep their labels
  // fixed while the content moves, including on a mid-slide reversal.
  const int end = contentBottom();
  memset(Display::fb, 255, end*Display::STRIDE);
  if (end < SCREEN_H)
    memcpy(Display::fb[end], to + end*Display::STRIDE, (SCREEN_H-end)*Display::STRIDE);
  int x=offset(0)*dir;
  if (x>0) shiftedInk(from,dir*(x-SCREEN_W),0,end,0,SCREEN_W);
  Display::markRows(0, SCREEN_H-1);
}

void SectionSlide::part(float order, int top, int bottom, int left, int right) const {
  shiftedInk(page, order<0 ? 0 : offset(order), top,bottom,left,right);
}

void SectionSlide::hold(int top, int bottom) const {
  memcpy(Display::fb[top], page + top*Display::STRIDE, (bottom-top)*Display::STRIDE);
}

void slideRows(const uint8_t* from, const uint8_t* to, int8_t dir, int16_t x, bool keepBar) {
  constexpr int16_t RB = SCREEN_W / 8, PAD = 8;           // PAD bytes of white each end
  uint8_t strip[PAD + 2 * RB + PAD + 1];
  memset(strip, 0xFF, sizeof(strip));
  // Turning on (+1) the new page is to the right of the old: [old][new].
  const uint8_t* left = dir > 0 ? from : to;
  const uint8_t* right = dir > 0 ? to : from;
  int16_t start = PAD * 8 + (dir > 0 ? SCREEN_W : 0) - x;
  int16_t b0 = start >> 3, sh = start & 7;
  for (int16_t y = 0; y < SCREEN_H; y++) {
    // Between two pages with the top bar, its rule and shadow stay where
    // they are and only what is above and below them slides: a rule that
    // slid showed its two ends passing.
    if (keepBar && y >= BAR_RULE_Y && y < CONTENT_Y) {
      memcpy(Display::fb[y], to + y * RB, RB);
      continue;
    }
    // So does a rule across the whole width on both pages, such as Weather's
    // line under the reading (2026-12-16): sliding, its ends and the white
    // between the pages went by.
    bool rule = true;
    for (int16_t j = 0; j < RB && rule; j++) rule = !from[y * RB + j] && !to[y * RB + j];
    if (rule) { memset(Display::fb[y], 0, RB); continue; }
    memcpy(strip + PAD, left + y * RB, RB);
    memcpy(strip + PAD + RB, right + y * RB, RB);
    uint8_t* d = Display::fb[y];
    if (!sh) memcpy(d, strip + b0, RB);
    else
      for (int16_t j = 0; j < RB; j++)
        d[j] = (uint8_t)((strip[b0 + j] >> sh) | (strip[b0 + j + 1] << (8 - sh)));
  }
  Display::markRows(0, SCREEN_H - 1);
}

}  // namespace ui
