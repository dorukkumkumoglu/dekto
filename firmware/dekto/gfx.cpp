#include "gfx.h"
#include "font_sans.h"
#include "assistant_text.h"
#include <math.h>

namespace gfx {

using Display::fb;

void clear(uint8_t c) {
  memset(fb, c ? 0xFF : 0x00, sizeof(Display::fb));
  Display::markAll();
}

// Rows outside [clipY0, clipY1) are never drawn: a list sliding under the
// heading's shadow or the key bar stops at their edge. Every primitive comes
// through pixel() or clipRect(), so this is the whole of it.
static int16_t clipY0 = 0, clipY1 = SCREEN_H;

void clipRows(int16_t y0, int16_t y1) {
  clipY0 = y0 < 0 ? 0 : y0;
  clipY1 = y1 > SCREEN_H ? SCREEN_H : y1;
}
void noClip() { clipY0 = 0; clipY1 = SCREEN_H; }
void getClip(int16_t& y0, int16_t& y1) { y0 = clipY0; y1 = clipY1; }

void pixel(int16_t x, int16_t y, uint8_t c) {
  if ((uint16_t)x >= SCREEN_W || y < clipY0 || y >= clipY1) return;
  uint8_t m = (uint8_t)(1u << (x & 7));
  if (c) fb[y][x >> 3] |= m; else fb[y][x >> 3] &= (uint8_t)~m;
  Display::markRows(y, y);
}

// Byte-masked span fill. The erase-then-redraw pattern every app uses runs
// through here, so it is worth not doing it a pixel at a time.
static void spanRaw(uint8_t* row, int16_t x, int16_t w, uint8_t c) {
  int16_t x1 = x + w - 1;
  uint16_t b0 = x >> 3, b1 = x1 >> 3;
  uint8_t m0 = (uint8_t)(0xFF << (x & 7));
  uint8_t m1 = (uint8_t)(0xFF >> (7 - (x1 & 7)));
  if (b0 == b1) {
    uint8_t m = m0 & m1;
    if (c) row[b0] |= m; else row[b0] &= (uint8_t)~m;
    return;
  }
  if (c) row[b0] |= m0; else row[b0] &= (uint8_t)~m0;
  if (b1 > b0 + 1) memset(row + b0 + 1, c ? 0xFF : 0x00, b1 - b0 - 1);
  if (c) row[b1] |= m1; else row[b1] &= (uint8_t)~m1;
}

static bool clipRect(int16_t& x, int16_t& y, int16_t& w, int16_t& h) {
  if (w <= 0 || h <= 0) return false;
  if (x < 0) { w += x; x = 0; }
  if (y < clipY0) { h += y - clipY0; y = clipY0; }
  if (x + w > SCREEN_W) w = SCREEN_W - x;
  if (y + h > clipY1) h = clipY1 - y;
  return w > 0 && h > 0;
}

void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t c) {
  if (!clipRect(x, y, w, h)) return;
  for (int16_t r = y; r < y + h; r++) spanRaw(fb[r], x, w, c);
  Display::markRows(y, y + h - 1);
}

void hline(int16_t x, int16_t y, int16_t w, uint8_t c) { fillRect(x, y, w, 1, c); }
void vline(int16_t x, int16_t y, int16_t h, uint8_t c) { fillRect(x, y, 1, h, c); }

void rect(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t c) {
  hline(x, y, w, c);
  hline(x, y + h - 1, w, c);
  vline(x, y, h, c);
  vline(x + w - 1, y, h, c);
}

void frame(int16_t x, int16_t y, int16_t w, int16_t h, int16_t t, uint8_t c) {
  fillRect(x, y, w, t, c);
  fillRect(x, y + h - t, w, t, c);
  fillRect(x, y + t, t, h - 2 * t, c);
  fillRect(x + w - t, y + t, t, h - 2 * t, c);
}

// Fill repeated pattern bytes, preserving the two clipped edge bytes.
static void patternSpan(uint8_t* row, int16_t x, int16_t w, uint8_t pattern) {
  int16_t end = x + w - 1, first = x >> 3, last = end >> 3;
  uint8_t left = (uint8_t)(0xFFu << (x & 7));
  uint8_t right = (uint8_t)(0xFFu >> (7 - (end & 7)));
  if (first == last) {
    uint8_t mask = left & right;
    row[first] = (row[first] & ~mask) | (pattern & mask);
    return;
  }
  row[first] = (row[first] & ~left) | (pattern & left);
  if (last > first + 1) memset(row + first + 1, pattern, last - first - 1);
  row[last] = (row[last] & ~right) | (pattern & right);
}

// Patterns are aligned to absolute screen coordinates, not to the rect, so
// adjacent fills tile seamlessly the way the System patterns did.
void gray50(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t cell) {
  if (!clipRect(x, y, w, h)) return;
  for (int16_t r = y; r < y + h; r++) {
    int16_t ry = r / cell;
    uint8_t* row = fb[r];
    if (cell == 1) {
      patternSpan(row, x, w, (r & 1) ? 0xAA : 0x55);
      continue;
    }
    for (int16_t cx = x; cx < x + w; cx++) {
      bool ink = (((cx / cell) + ry) & 1) != 0;
      uint8_t m = (uint8_t)(1u << (cx & 7));
      if (ink) row[cx >> 3] &= (uint8_t)~m; else row[cx >> 3] |= m;
    }
  }
  Display::markRows(y, y + h - 1);
}

void gray25(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t cell) {
  if (!clipRect(x, y, w, h)) return;
  for (int16_t r = y; r < y + h; r++) {
    int16_t ry = r / cell;
    uint8_t* row = fb[r];
    if (cell == 1) {
      uint8_t ink = (uint8_t)(0x11u << ((4 - (r & 3)) & 3));
      patternSpan(row, x, w, (uint8_t)~ink);
      continue;
    }
    for (int16_t cx = x; cx < x + w; cx++) {
      bool ink = ((((cx / cell) + (ry & 3)) & 3) == 0);   // one square in four
      uint8_t m = (uint8_t)(1u << (cx & 7));
      if (ink) row[cx >> 3] &= (uint8_t)~m; else row[cx >> 3] |= m;
    }
  }
  Display::markRows(y, y + h - 1);
}

// Shadow ink: only adds black, never clears, so a shadow laid over art or a
// pattern darkens it instead of punching a white hole. Same screen-aligned
// patterns as gray50/gray25; 75% is the 25% pattern's gaps.
void darken(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t percent) {
  if (!clipRect(x, y, w, h)) return;
  int16_t end = x + w - 1, first = x >> 3, last = end >> 3;
  for (int16_t r = y; r < y + h; r++) {
    uint8_t q = (uint8_t)(0x11u << ((4 - (r & 3)) & 3));   // the 25% dots
    uint8_t keep = percent >= 100 ? 0x00
                 : percent >= 75  ? q
                 : percent >= 50  ? ((r & 1) ? 0xAA : 0x55)
                 : (uint8_t)~q;                          // bits left white
    uint8_t* row = fb[r];
    for (int16_t b = first; b <= last; b++) {
      uint8_t m = 0xFF;
      if (b == first) m &= (uint8_t)(0xFFu << (x & 7));
      if (b == last)  m &= (uint8_t)(0xFFu >> (7 - (end & 7)));
      row[b] &= (uint8_t)(keep | ~m);
    }
  }
  Display::markRows(y, y + h - 1);
}

void rowBits(int16_t y, const uint8_t* bits) {
  if (y < clipY0 || y >= clipY1) return;
  memcpy(fb[y], bits, SCREEN_W / 8);
  Display::markRows(y, y);
}

void invertRect(int16_t x, int16_t y, int16_t w, int16_t h) {
  if (!clipRect(x, y, w, h)) return;
  int16_t x1 = x + w - 1;
  uint16_t b0 = x >> 3, b1 = x1 >> 3;
  uint8_t m0 = (uint8_t)(0xFF << (x & 7));
  uint8_t m1 = (uint8_t)(0xFF >> (7 - (x1 & 7)));
  for (int16_t r = y; r < y + h; r++) {
    uint8_t* row = fb[r];
    if (b0 == b1) { row[b0] ^= (uint8_t)(m0 & m1); continue; }
    row[b0] ^= m0;
    for (uint16_t b = b0 + 1; b < b1; b++) row[b] = (uint8_t)~row[b];
    row[b1] ^= m1;
  }
  Display::markRows(y, y + h - 1);
}

void line(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t c) {
  int16_t dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
  int16_t dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
  int16_t err = dx + dy;
  for (;;) {
    pixel(x0, y0, c);
    if (x0 == x1 && y0 == y1) break;
    int32_t e2 = (int32_t)err * 2;
    if (e2 >= dy) { err += dy; x0 += sx; }
    if (e2 <= dx) { err += dx; y0 += sy; }
  }
}

void circle(int16_t cx, int16_t cy, int16_t r, uint8_t c) {
  int16_t x = r, y = 0, err = 1 - r;
  while (x >= y) {
    pixel(cx + x, cy + y, c); pixel(cx + y, cy + x, c);
    pixel(cx - y, cy + x, c); pixel(cx - x, cy + y, c);
    pixel(cx - x, cy - y, c); pixel(cx - y, cy - x, c);
    pixel(cx + y, cy - x, c); pixel(cx + x, cy - y, c);
    y++;
    if (err < 0) err += 2 * y + 1;
    else { x--; err += 2 * (y - x) + 1; }
  }
}

void fillCircle(int16_t cx, int16_t cy, int16_t r, uint8_t c) {
  int16_t x = r, y = 0, err = 1 - r;
  while (x >= y) {
    hline(cx - x, cy + y, 2 * x + 1, c);
    hline(cx - x, cy - y, 2 * x + 1, c);
    hline(cx - y, cy + x, 2 * y + 1, c);
    hline(cx - y, cy - x, 2 * y + 1, c);
    y++;
    if (err < 0) err += 2 * y + 1;
    else { x--; err += 2 * (y - x) + 1; }
  }
}

void roundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint8_t c) {
  hline(x + r, y, w - 2 * r, c);
  hline(x + r, y + h - 1, w - 2 * r, c);
  vline(x, y + r, h - 2 * r, c);
  vline(x + w - 1, y + r, h - 2 * r, c);
  int16_t cx = r, cy = 0, err = 1 - r;
  while (cx >= cy) {
    pixel(x + w - 1 - r + cx, y + r - cy, c); pixel(x + w - 1 - r + cy, y + r - cx, c);
    pixel(x + r - cy, y + r - cx, c);         pixel(x + r - cx, y + r - cy, c);
    pixel(x + r - cx, y + h - 1 - r + cy, c); pixel(x + r - cy, y + h - 1 - r + cx, c);
    pixel(x + w - 1 - r + cy, y + h - 1 - r + cx, c);
    pixel(x + w - 1 - r + cx, y + h - 1 - r + cy, c);
    cy++;
    if (err < 0) err += 2 * cy + 1;
    else { cx--; err += 2 * (cy - cx) + 1; }
  }
}

void fillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint8_t c) {
  fillRect(x + r, y, w - 2 * r, h, c);
  fillRect(x, y + r, w, h - 2 * r, c); // bridge the full-width middle between the caps
  int16_t cx = r, cy = 0, err = 1 - r;
  while (cx >= cy) {
    hline(x + r - cx, y + r - cy, w - 2 * r + 2 * cx, c);
    hline(x + r - cy, y + r - cx, w - 2 * r + 2 * cy, c);
    hline(x + r - cx, y + h - 1 - r + cy, w - 2 * r + 2 * cx, c);
    hline(x + r - cy, y + h - 1 - r + cx, w - 2 * r + 2 * cy, c);
    cy++;
    if (err < 0) err += 2 * cy + 1;
    else { cx--; err += 2 * (cy - cx) + 1; }
  }
}

// ------------------------------------------------------------------- type
// UI text is a proportional sans (font_sans.h), hinted to whole pixels by
// FreeType at eight sizes, in two families: Allo at full roundness and one
// derived from IBM Plex Sans. setFont picks the family; nothing else in the
// firmware knows there is more than one. The `s` every caller already passes
// picks the size, so the 5x7's scales map onto it (Allo's px / Plex's):
//   s < 1.5 -> 13, 2 -> 18, 2.1 -> 19 (the Assistant), 2.4 -> 21/22 (titles),
//   2.7 -> 22/23 (rows), 3 -> 28, 4 -> 36/37, 5 and up -> 54/56.
// The cap height is centred on the 7*s box the 5x7 filled, so layouts written
// for the old face keep their vertical rhythm; descenders hang below it.
// Widths are per glyph: measure with textW/textBW/textFW, never strlen.
// The big readouts (textDiff) have numeral-only faces of their own.
static const SFamily* fam = &SANS_FAMILIES[0];

void setFont(uint8_t i) { fam = &SANS_FAMILIES[i < SANS_FAMILY_COUNT ? i : 0]; }
uint8_t font() { return (uint8_t)(fam - SANS_FAMILIES); }
uint8_t fontCount() { return SANS_FAMILY_COUNT; }
const char* fontName(uint8_t i) { return SANS_FAMILIES[i < SANS_FAMILY_COUNT ? i : 0].name; }

static const SFace& sface(float s, bool bold) {
  uint8_t i = s < 1.5f ? 0 : s < 2.05f ? 1 : s < 2.2f ? 2 : s < 2.6f ? 3
            : s < 2.85f ? 4 : s < 3.5f ? 5 : s < 5.0f ? 6 : 7;
  return fam->text[i][bold];
}

// The Turkish letters ride on control codes ASCII text never uses (see
// AssistantText::EXT_FIRST); their glyphs follow '~' in every face.
static_assert(SANS_EXT_FIRST == AssistantText::EXT_FIRST && SANS_EXT_COUNT == AssistantText::EXT_COUNT,
              "font_sans.h and assistant_text.h disagree about the Turkish letters");
static inline const SGlyph& sglyph(const SFace& f, char ch) {
  uint8_t ext = (uint8_t)((uint8_t)ch - SANS_EXT_FIRST);
  if (ext < SANS_EXT_COUNT) return f.g[('~' - ' ' + 1) + ext];
  if (ch < ' ' || ch > '~') ch = '?';
  return f.g[(uint8_t)ch - (uint8_t)' '];
}

// A character with the high bit set (AssistantText::HEAVY, which ASCII never
// uses) is emphasis inside bold text: it comes from the size's heavy face,
// where there is one, and from its bold face otherwise. Only the Assistant's
// 19 px has one.
static const SFace& sface(float s, bool bold);
static inline const SFace& sfaceFor(const SFace& f, float s, char ch) {
  if (!((uint8_t)ch & 0x80)) return f;
  return (s >= 2.05f && s < 2.2f) ? fam->heavy : sface(s, true);
}
static inline const SGlyph& sglyphAt(const SFace& f, float s, char ch) {
  return sglyph(sfaceFor(f, s, ch), (char)(ch & 0x7F));
}

// Rows from `y` down to the baseline.
static int16_t sbase(const SFace& f, float s) {
  return (int16_t)lroundf((7.0f * s - f.cap) / 2.0f) + f.cap;
}

static int16_t swidth(const char* str, const SFace& f, float s = 0) {
  int16_t w = 0;
  for (; *str; str++) w += (s > 0 ? sglyphAt(f, s, *str) : sglyph(f, *str)).adv;
  return w;
}

// One glyph through `fill`, as runs of set pixels: a row of a stem is one
// fillRect, not a pixel write per column.
template <class Fill>
static void sdraw(int16_t penX, int16_t baseY, const SFace& f, const SGlyph& g, Fill fill) {
  const uint8_t* p = f.bits + g.off;
  const uint8_t bpr = (uint8_t)((g.w + 7) >> 3);
  const int16_t x = penX + g.left, y = baseY - g.top;
  for (uint8_t r = 0; r < g.h; r++, p += bpr) {
    int16_t run = -1;
    for (uint8_t c = 0; c <= g.w; c++) {
      bool on = c < g.w && (p[c >> 3] & (0x80 >> (c & 7)));
      if (on && run < 0) run = c;
      else if (!on && run >= 0) { fill(x + run, y + r, c - run, 1); run = -1; }
    }
  }
}

static void xtext(int16_t x, int16_t y, const char* str, float s, bool bold,
                  uint8_t fg, uint8_t bg) {
  const SFace& f = sface(s, bold);
  int16_t base = y + sbase(f, s);
  int16_t y0 = base - f.asc, y1 = base + f.desc;
  if (y0 > y) y0 = y;
  if (y1 < y + (int16_t)lroundf(8 * s)) y1 = y + (int16_t)lroundf(8 * s);
  for (; *str; str++) {
    if (x >= SCREEN_W) break;
    const SFace& gf = sfaceFor(f, s, *str);
    const SGlyph& g = sglyph(gf, (char)(*str & 0x7F));
    if (bg != NONE) fillRect(x, y0, g.adv, y1 - y0, bg);
    sdraw(x, base, gf, g, [fg](int16_t a, int16_t b, int16_t w, int16_t h) { fillRect(a, b, w, h, fg); });
    x += g.adv;
  }
}

void text(int16_t x, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg) {
  xtext(x, y, str, s, false, fg, bg);
}

int16_t textW(const char* str, uint8_t s) { return swidth(str, sface(s, false)); }

void textCenter(int16_t cx, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg) {
  text(cx - textW(str, s) / 2, y, str, s, fg, bg);
}

void textRight(int16_t rx, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg) {
  text(rx - textW(str, s), y, str, s, fg, bg);
}

void textB(int16_t x, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg) {
  xtext(x, y, str, s, true, fg, bg);
}

void textF(int16_t x, int16_t y, const char* str, float s, bool bold, uint8_t fg) {
  xtext(x, y, str, s, bold, fg, NONE);
}

int16_t textFW(const char* str, float s, bool bold) {
  return swidth(str, sface(s, bold), s);
}

int16_t charW(char c, float s, bool bold) { return sglyphAt(sface(s, bold), s, c).adv; }
int16_t textFMid2(float s, bool bold) {
  const SFace& f = sface(s, bold);
  return (int16_t)(2 * sbase(f, s) - sglyph(f, 'x').top);
}

int16_t textBW(const char* str, uint8_t s) {
  return swidth(str, sface(s, true));
}

void textBCenter(int16_t cx, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg) {
  textB(cx - textBW(str, s) / 2, y, str, s, fg, bg);
}

// Readouts. Scales 7, 8, 9, 12 and 14 have numeral-only faces (about 70, 80,
// 90, 120 and 140 px), and 5 the dial face (32 px figures); smaller ones use the
// bold text face. In all of those the colon sits centred on the figures. Figures — digits, space and '-' — all
// take the width of a '0', so "--:--" and " 9:05" line up with "12:34" and a
// changing digit never moves its neighbours; ':' and '.' keep their own width.
static const SFace& nface(uint8_t s) {
  if (s >= 14) return fam->num[3];
  if (s >= 11) return fam->num[2];
  if (s >= 9)  return fam->num[1];
  if (s == 8)  return fam->num[4];
  if (s >= 7)  return fam->num[0];
  if (s == 5)  return fam->dial;
  return sface(s, true);
}

static bool figure(char c) { return (c >= '0' && c <= '9') || c == ' ' || c == '-'; }

// `colonPad` widens a colon's cell by that much each side (the clock's
// tracking); the colon stays centred in it.
static int16_t cellW(const SFace& f, char c, int16_t colonPad = 0) {
  return figure(c) ? sglyph(f, '0').adv : sglyph(f, c).adv + (c == ':' ? 2 * colonPad : 0);
}

int16_t textDiffInset(uint8_t s, bool right) {
  // Each figure sits centred in its cell (textDiff), so the ink's distance
  // from the cell's edge differs by figure; the median of the ten is what
  // nearly every reading shows (only a narrow 1 falls far from it).
  const SFace& f = nface(s);
  const int16_t w = cellW(f, '0');
  int16_t v[10];
  for (uint8_t d = 0; d < 10; d++) {
    const SGlyph& g = sglyph(f, (char)('0' + d));
    int16_t ink0 = (w - g.adv) / 2 + g.left;
    v[d] = right ? w - (ink0 + g.w) : ink0;
  }
  for (uint8_t i = 1; i < 10; i++)
    for (uint8_t j = i; j > 0 && v[j] < v[j - 1]; j--) { int16_t t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
  return (v[4] + v[5]) / 2;
}

int16_t textDiffW(const char* str, uint8_t s, int16_t colonPad) {
  const SFace& f = nface(s);
  int16_t w = 0;
  for (; *str; str++) w += cellW(f, *str, colonPad);
  return w;
}

// A numeral face set by the top of its figures, proportionally.
static void faceText(const SFace& f, int16_t x, int16_t capTop, const char* str, uint8_t fg) {
  for (; *str; str++) {
    const SGlyph& g = sglyph(f, *str);
    sdraw(x, capTop + f.cap, f, g, [fg](int16_t a, int16_t b, int16_t w, int16_t h) { fillRect(a, b, w, h, fg); });
    x += g.adv;
  }
}
static int16_t faceW(const SFace& f, const char* str) {
  int16_t w = 0;
  for (; *str; str++) w += sglyph(f, *str).adv;
  return w;
}
void textLight(int16_t x, int16_t capTop, const char* str, uint8_t fg) { faceText(fam->light, x, capTop, str, fg); }
int16_t textLightW(const char* str) { return faceW(fam->light, str); }
int16_t textLightCap() { return fam->light.cap; }
int16_t textLightLeft(const char* str) { return *str ? sglyph(fam->light, *str).left : 0; }
void textDial(int16_t x, int16_t capTop, const char* str, uint8_t fg) { faceText(fam->hours, x, capTop, str, fg); }
int16_t textDialW(const char* str) { return faceW(fam->hours, str); }
int16_t textDialCap() { return fam->hours.cap; }

void textDiff(int16_t x, int16_t y, const char* str, char* prev, uint8_t n,
              uint8_t s, uint8_t fg, uint8_t bg, int16_t colonPad) {
  const SFace& f = nface(s);
  const int16_t base = y + sbase(f, s);
  // One band, tall enough for any figure's ink, is what a cell repaint clears.
  int16_t top = 0, bot = 0;
  for (char c = '0'; c <= ':'; c++) {
    const SGlyph& g = sglyph(f, c);
    if (g.top > top) top = g.top;
    if (g.h - g.top > bot) bot = g.h - g.top;
  }
  auto ink = [fg](int16_t a, int16_t b, int16_t w, int16_t h) { fillRect(a, b, w, h, fg); };
  bool ended = false, shifted = false;
  for (uint8_t i = 0; i < n; i++) {
    if (!str[i]) ended = true;
    char c = ended ? ' ' : str[i];
    int16_t w = cellW(f, c, colonPad);
    if (c == prev[i] && !shifted) { x += w; continue; }
    // A cell that changes width moves everything after it: clear the old run
    // once and redraw the rest. (prev of 0 means nothing is on screen yet.)
    if (!shifted && prev[i] && cellW(f, prev[i], colonPad) != w) {
      int16_t old = 0;
      for (uint8_t j = i; j < n && prev[j]; j++) old += cellW(f, prev[j], colonPad);
      if (bg != NONE) fillRect(x, base - top, old, top + bot, bg);
      shifted = true;
    }
    prev[i] = c;
    if (bg != NONE) fillRect(x, base - top, w, top + bot, bg);
    const SGlyph& g = sglyph(f, c);
    int16_t px = (c == '-') ? x + (w - g.w) / 2 - g.left : x + (w - g.adv) / 2;
    sdraw(px, base, f, g, ink);
    x += w;
  }
}

// --------------------------------------------------------------- portrait
namespace p90 {

// A logical rect maps to a physical one with the axes swapped. Doing it at
// rect granularity, rather than per pixel, means portrait drawing runs through
// exactly the same byte-masked span fill as everything else.
static inline void map(int16_t x, int16_t y, int16_t w, int16_t h,
                       int16_t& px, int16_t& py, int16_t& pw, int16_t& ph) {
  px = (int16_t)(SCREEN_W - y - h);
  py = x;
  pw = h;
  ph = w;
}

void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t c) {
  int16_t px, py, pw, ph;
  map(x, y, w, h, px, py, pw, ph);
  gfx::fillRect(px, py, pw, ph, c);
}

void rect(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t c) {
  fillRect(x, y, w, 1, c);
  fillRect(x, y + h - 1, w, 1, c);
  fillRect(x, y, 1, h, c);
  fillRect(x + w - 1, y, 1, h, c);
}

void frame(int16_t x, int16_t y, int16_t w, int16_t h, int16_t t, uint8_t c) {
  fillRect(x, y, w, t, c);
  fillRect(x, y + h - t, w, t, c);
  fillRect(x, y + t, t, h - 2 * t, c);
  fillRect(x + w - t, y + t, t, h - 2 * t, c);
}

void gray50(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t cell) {
  int16_t px, py, pw, ph;
  map(x, y, w, h, px, py, pw, ph);
  gfx::gray50(px, py, pw, ph, cell);
}

void gray25(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t cell) {
  int16_t px, py, pw, ph;
  map(x, y, w, h, px, py, pw, ph);
  gfx::gray25(px, py, pw, ph, cell);
}

void invertRect(int16_t x, int16_t y, int16_t w, int16_t h) {
  int16_t px, py, pw, ph;
  map(x, y, w, h, px, py, pw, ph);
  gfx::invertRect(px, py, pw, ph);
}

// The same glyphs, each run handed to the portrait fillRect.
static void textR(int16_t x, int16_t y, const char* str, uint8_t s, bool bold,
                  uint8_t fg, uint8_t bg) {
  const SFace& f = sface(s, bold);
  int16_t base = y + sbase(f, s);
  for (; *str; str++) {
    const SGlyph& g = sglyph(f, *str);
    if (bg != NONE) fillRect(x, base - f.asc, g.adv, f.asc + f.desc, bg);
    sdraw(x, base, f, g, [fg](int16_t a, int16_t b, int16_t w, int16_t h) { fillRect(a, b, w, h, fg); });
    x += g.adv;
  }
}

void text(int16_t x, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg) {
  textR(x, y, str, s, false, fg, bg);
}

void textB(int16_t x, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg) {
  textR(x, y, str, s, true, fg, bg);
}

void textCenter(int16_t cx, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg) {
  text(cx - gfx::textW(str, s) / 2, y, str, s, fg, bg);
}

void textBCenter(int16_t cx, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg) {
  textB(cx - gfx::textBW(str, s) / 2, y, str, s, fg, bg);
}

}  // namespace p90
}  // namespace gfx
