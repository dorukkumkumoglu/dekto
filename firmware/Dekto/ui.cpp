#include "ui.h"
#include "power.h"
#include "net.h"
#include "settings.h"
#include <math.h>

namespace ui {

// A plain white bar with the title centred, closed by a 2 px rule and a
// dithered shadow fading under it: two rows of 50%, two of 25%. Content
// starts under the shadow, at CONTENT_Y.

void barRule() {
  gfx::fillRect(0, BAR_RULE_Y, SCREEN_W, 2, gfx::BLACK);
  gfx::fillRect(0, TOPBAR_H, SCREEN_W, BAR_SHADOW, gfx::WHITE);
  gfx::gray50(0, TOPBAR_H, SCREEN_W, BAR_SHADOW / 2);
  gfx::gray25(0, TOPBAR_H + BAR_SHADOW / 2, SCREEN_W, BAR_SHADOW / 2);
}

// The width of the right-hand word as last drawn: a shorter one must clear it
// all ("13m" over "Updating" used to leave "Upda" showing).
static int16_t rightShownW = 0;

void topBar(const char* title, const char* right) {
  gfx::fillRect(0, 0, SCREEN_W, BAR_RULE_Y, gfx::WHITE);
  rightShownW = 0;
  // The menu size: caps 16 px, 5 px of white above and below them.
  int16_t tw = gfx::textFW(title, MENU_S, true);
  gfx::textF((SCREEN_W - tw) / 2, BAR_TEXT_Y - 1, title, MENU_S, true, gfx::BLACK);
  if (right) topBarRight(right);
  barRule();
}

void topBarRight(const char* right) {
  int16_t w = gfx::textBW(right, 2);
  int16_t clear = w > rightShownW ? w : rightShownW;
  rightShownW = w;
  gfx::fillRect(SCREEN_W - clear - PAD_X - 4, 0, clear + PAD_X + 4, BAR_RULE_Y, gfx::WHITE);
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
  int16_t fw = (int16_t)((w - 6) * p / 100);
  if (fw > 0) gfx::fillRect(x + 3, y + 3, fw, h - 6, gfx::BLACK);
  if (Power::charging()) gfx::gray50(x + 3 + fw, y + 3, w - 6 - fw, h - 6);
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
//   up, idle  four dithered bars
//   working   bars filling and draining, one step per call
//   joined    filled to strength, the rest outlined
//
// The idle bars are dithered rather than left as empty outlines because the
// shortest bar is four pixels of outline round two of white — an empty set
// reads as one filled bar, and "radio on, no network" would look like
// "connected, weak". 50% fill is the same "present but inactive" the battery
// pip already uses for the charge it has not taken on yet.
void wifi(int16_t x, int16_t y, uint8_t phase) {
  gfx::fillRect(x, y - 1, 24, 16, gfx::WHITE);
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
  }

  for (uint8_t i = 0; i < 4; i++) {
    int16_t h = (int16_t)(5 + i * 3), bx = x + i * 6, by = y + 14 - h;
    if (i < solid) {
      gfx::fillRect(bx, by, 4, h, gfx::BLACK);
    } else {
      gfx::rect(bx, by, 4, h, gfx::BLACK);
      if (dim) gfx::gray50(bx + 1, by + 1, 2, h - 2);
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
  gfx::fillRect(0, KEYS_SLIM, SCREEN_W, SCREEN_H - KEYS_SLIM, gfx::WHITE);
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

static int16_t tagX(uint8_t i, int16_t w) {
  int16_t x = KEY_COL * (i + 1) + KEY_COL / 2 - w / 2;
  if (x + w > SCREEN_W - SAFE_X) x = SCREEN_W - SAFE_X - w;   // a long one stays clear of the bezel
  return x;
}
int16_t keyTagLeft(uint8_t i, const char* label) {
  return tagX(i, gfx::textFW(label, KEY_TEXT, true) + 10) - 1;
}

void keyTags(const char* one, const char* two, const char* three) {
  const char* label[3] = { one, two, three };
  for (uint8_t i = 0; i < 3; i++) {
    if (!label[i] || !*label[i]) continue;
    // No box: the label and its arrow, each with a 1 px white outline so they
    // read on the dithered floor. The outline is the same text and arrow
    // drawn in white one pixel off in every direction, then black on top.
    const char* s = label[i];
    int16_t w = gfx::textFW(s, KEY_TEXT, true) + 10;
    int16_t x = tagX(i, w), y = KEYS_Y;
    for (int8_t dy = -1; dy <= 1; dy++)
      for (int8_t dx = -1; dx <= 1; dx++) {
        if (!dx && !dy) continue;
        gfx::textF(x + dx, y + dy, s, KEY_TEXT, true, gfx::WHITE);
        downArrow(x + w - 7 + dx, arrowY(y) + dy, gfx::WHITE);
      }
    gfx::textF(x, y, s, KEY_TEXT, true, gfx::BLACK);
    downArrow(x + w - 7, arrowY(y));
  }
}

void alert(const char* line1, const char* line2, const char* btn) {
  const int16_t w = 330, h = 160;
  const int16_t x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2;

  shadow(x, y, w, h);
  gfx::fillRect(x, y, w, h, gfx::WHITE);
  gfx::frame(x, y, w, h, 2, gfx::BLACK);

  gfx::textBCenter(x + w / 2, y + 24, line1, 3, gfx::BLACK);
  if (line2 && *line2) gfx::textCenter(x + w / 2, y + 62, line2, 2, gfx::BLACK);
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

RowFx rowFx;

enum : uint8_t { FX_NONE, FX_VALUE, FX_CHECK };

// The band as two edges. The leading one, the side it is moving toward, runs
// on settle() and so carries a few px past the row and springs back. The
// trailing one follows a beat behind and never overshoots, so the band
// stretches as it goes and the edge it settles on stays on its line. When the
// rows themselves overshoot (a scroll), the trailing edge reaches to stay on
// the selected row rather than leave a gap above (or below) it.
void List::bandSpan(uint32_t now, int16_t& t0, int16_t& t1) const {
  const int16_t bh = ROW_H - RULE_H;
  uint32_t ms = now - bandAt;
  float lead = settle(ms), trail = settle(ms * 3 / 4);
  if (trail < 0) trail = 0;
  float rest = rowY(sel), top, bot;
  if (dir > 0) { top = rest + bandOff * trail; bot = rest + bh + bandOff * lead; }
  else         { top = rest + bandOff * lead;  bot = rest + bh + bandOff * trail; }
  float row = rest + scrollNow(now);
  if (dir > 0 && row < top) top = row;
  if (dir < 0 && row + bh > bot) bot = row + bh;
  t0 = (int16_t)lroundf(top);
  t1 = (int16_t)lroundf(bot);
}

int16_t List::scrollNow(uint32_t now) const {
  return (int16_t)lroundf(scrollOff * settle(now - scrollAt));
}

bool List::moving(uint32_t now) const {
  return (bandOff != 0 && now - bandAt < MOTION_MS) ||
         (scrollOff != 0 && now - scrollAt < MOTION_MS) ||
         (fxKind != FX_NONE && now - fxAt < MOTION_MS);
}

void List::stop() {
  bandOff = scrollOff = 0;
  fxKind = FX_NONE;
  settling = false;
}

void List::setCount(uint8_t n) {
  count = n;
  if (sel >= n) sel = n ? (uint8_t)(n - 1) : 0;
  if (top + visible > n) top = n > visible ? (uint8_t)(n - visible) : 0;
  if (sel < top) top = sel;
}

void List::select(uint8_t idx) {
  stop();
  sel = idx < count ? idx : (count ? (uint8_t)(count - 1) : 0);
  if (sel < top) top = sel;
  if (sel >= top + visible) top = (uint8_t)(sel - visible + 1);
}

bool List::move(int16_t d) {
  if (count == 0) return false;
  int16_t n = sel + d;
  if (n < 0) n = 0;
  if (n >= count) n = count - 1;
  if (n == sel) return false;
  uint32_t now = millis();
  // Everything starts from where it is on screen now, so a turn that lands
  // mid-motion carries on from there instead of jumping.
  int16_t band, bandEnd, scroll = scrollNow(now);
  bandSpan(now, band, bandEnd);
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
  bandOff = band - rowY(sel);
  bandAt = now;
  if (fxKind != FX_NONE && fxIdx != sel) fxKind = FX_NONE;
  settling = true;
  return true;
}

void List::changed(int8_t dir) {
  fxKind = FX_VALUE; fxIdx = sel; fxDir = dir; fxAt = millis();
  settling = true;
}

void List::toggled() {
  fxKind = FX_CHECK; fxIdx = sel; fxAt = millis();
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
  gfx::fillRect(0, a, SCREEN_W, b - a, gfx::WHITE);
  int16_t scroll = scrollNow(now);
  bool fx = fxKind != FX_NONE && now - fxAt < MOTION_MS;
  for (uint8_t i = 0; i < count; i++) {
    int16_t y = rowY(i) + scroll;
    if (y + ROW_H <= a || y >= b) continue;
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
  if (count) {
    const int16_t bh = bandEnd - band;
    gfx::invertRect(0, band, SCREEN_W, bh);
    // Mid-slide the band crosses a rule, and XOR would cut it white across
    // the bar. Put the rule's rows back to solid black inside the band.
    for (uint8_t i = 0; i < count; i++) {
      int16_t r0 = rowY(i) + scroll + ROW_H - RULE_H, r1 = r0 + RULE_H;
      if (r0 < band) r0 = band;
      if (r1 > bandEnd) r1 = bandEnd;
      if (r1 > r0) gfx::fillRect(0, r0, SCREEN_W, r1 - r0, gfx::BLACK);
    }
  }
  shownTop = band; shownBot = bandEnd;
  gfx::clipRows(c0, c1);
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
  if (!live && !settling) return;
  if (!live) stop();                              // the frame at rest
  if (scrollOff != 0 || !live) { paint(); return; }
  // Only the band moves (or one row plays): redraw the rows it crossed since
  // the last frame and the row playing.
  int16_t t0, t1;
  bandSpan(now, t0, t1);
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

void row(int16_t y, const char* label, const char* value, bool selected, bool editing) {
  gfx::fillRect(0, y, SCREEN_W, ROW_H, gfx::WHITE);
  rowText(PAD_X, y, label);
  if (value && *value) {
    int16_t vw = rowTextW(value);
    int16_t vx = SCREEN_W - PAD_X - vw;
    if (rowFx.valueDy) {
      // Rolling in: shown only inside its own row, like a drum in a window.
      int16_t c0, c1;
      gfx::getClip(c0, c1);
      int16_t r0 = y > c0 ? y : c0, r1 = y + ROW_H - RULE_H < c1 ? y + ROW_H - RULE_H : c1;
      gfx::clipRows(r0, r1 > r0 ? r1 : r0);
      rowText(vx, y + rowFx.valueDy, value);
      gfx::clipRows(c0, c1);
    } else {
      rowText(vx, y, value);
    }
    // Editing shows as an inverted value, so the wheel's target is obvious
    // without a second selection idiom.
    if (editing) gfx::invertRect(vx - 6, y + 4, vw + 12, ROW_H - 8);
  }
  rowEnd(y, selected);
}

void rowCheck(int16_t y, const char* label, bool on, bool selected) {
  gfx::fillRect(0, y, SCREEN_W, ROW_H, gfx::WHITE);
  rowText(PAD_X, y, label);
  onOff(SCREEN_W - PAD_X - SWITCH_W, y + (ROW_H - RULE_H - SWITCH_H) / 2, on, rowFx.checkMs);
  rowEnd(y, selected);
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
constexpr int16_t ASK_H = 2 * ROW_H;          // the open row: its line, then the buttons;
                                              // two rows, so the rest stay whole
constexpr int16_t ASK_BTN_W = 92, ASK_BTN_H = 30;
void askButton(int16_t cx, int16_t y, const char* label) {
  gfx::fillRect(cx - ASK_BTN_W / 2, y, ASK_BTN_W, ASK_BTN_H, gfx::WHITE);   // square, like the rows
  gfx::textBCenter(cx, y + (ASK_BTN_H - 16) / 2, label, 2, gfx::BLACK);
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
  if (to + ASK_H > KEYS_SLIM) to = KEYS_SLIM - ASK_H;   // as it fits
  if (to < CONTENT_Y) to = CONTENT_Y;
  int16_t y = (int16_t)lroundf(rest + (to - rest) * k);
  int16_t h = (int16_t)lroundf(ROW_H + (ASK_H - ROW_H) * k);

  gfx::clipRows(CONTENT_Y, KEYS_SLIM);
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, KEYS_SLIM - CONTENT_Y, gfx::WHITE);
  int16_t yy = y - ROW_H;
  for (int16_t i = (int16_t)sel - 1; i >= 0 && yy + ROW_H > CONTENT_Y; i--, yy -= ROW_H)
    l.row((uint8_t)i, yy);
  yy = y + h;
  for (uint8_t i = (uint8_t)(sel + 1); i < l.count && yy < KEYS_SLIM; i++, yy += ROW_H)
    l.row(i, yy);

  // The open row, still highlighted; the buttons come into view as it grows.
  gfx::fillRect(0, y, SCREEN_W, h, gfx::BLACK);
  gfx::textF(PAD_X, y + ROW_TEXT_DY, line, ROW_S, true, gfx::WHITE);
  int16_t c0 = y > CONTENT_Y ? y : CONTENT_Y, c1 = y + h < KEYS_SLIM ? y + h : KEYS_SLIM;
  gfx::clipRows(c0, c1);
  int16_t by = y + ROW_H + (ASK_H - ROW_H - ASK_BTN_H) / 2 - 3;
  askButton(KEY_COL + KEY_COL / 2, by, yes);
  askButton(2 * KEY_COL + KEY_COL / 2, by, "Cancel");
  gfx::noClip();
}

bool RowAsk::tick(const List& l, uint32_t now) {
  if (!up()) return false;
  float t = (float)(now - at) / MS;
  if (t > 1) t = 1;
  float k = 1 - (1 - t) * (1 - t) * (1 - t);   // ease out
  if (closing) k = 1 - k;
  if (k != shown) draw(l, k);
  if (closing && k <= 0) { shut(); return true; }
  return false;
}

}  // namespace ui
