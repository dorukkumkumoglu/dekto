// pd_gfx.cpp — the 1-bit raster core. Shapes become horizontal spans and a
// span is a few masked byte writes, so a full-screen dithered circle costs
// about 240 short loops rather than 96,000 pixel calls.
#include "pd_gfx.h"
#include <math.h>
#include <string.h>

namespace pdg {

Ctx ctx;

// ---------------------------------------------------------------- bitmaps
bool bitmapInit(Bitmap& b, int16_t w, int16_t h, uint8_t bg) {
  b = Bitmap();
  if (w < 0) w = 0;
  if (h < 0) h = 0;
  b.w = w; b.h = h;
  b.stride = (uint16_t)((w + 7) / 8);
  size_t n = (size_t)b.stride * h;
  b.px = (uint8_t*)alloc(n ? n : 1);
  if (!b.px) return false;
  memset(b.px, bg == WHITE ? 0xFF : 0x00, n);
  if (bg == CLEAR) {
    b.mask = (uint8_t*)alloc(n ? n : 1);
    if (!b.mask) { bitmapFree(b); return false; }
    memset(b.mask, 0, n);
  }
  return true;
}

void bitmapFree(Bitmap& b) {
  if (b.px) release(b.px);
  if (b.mask) release(b.mask);
  b = Bitmap();
}

bool bitmapAddMask(Bitmap& b, bool opaque) {
  if (b.mask) return true;
  size_t n = (size_t)b.stride * b.h;
  b.mask = (uint8_t*)alloc(n ? n : 1);
  if (!b.mask) return false;
  memset(b.mask, opaque ? 0xFF : 0x00, n);
  return true;
}

bool bitmapCopy(Bitmap& dst, const Bitmap& src) {
  if (!bitmapInit(dst, src.w, src.h, BLACK)) return false;
  size_t n = (size_t)src.stride * src.h;
  memcpy(dst.px, src.px, n);
  if (src.mask) {
    if (!bitmapAddMask(dst, true)) return false;
    memcpy(dst.mask, src.mask, n);
  }
  dst.inverted = src.inverted;
  return true;
}

bool bitmapFromPdi(Bitmap& b, const uint8_t* d, uint32_t len) {
  if (len < 10 || memcmp(d, "PDI1", 4) != 0) return false;
  int16_t w = (int16_t)(d[4] | d[5] << 8), h = (int16_t)(d[6] | d[7] << 8);
  bool hasMask = d[8];
  if (!bitmapInit(b, w, h, BLACK)) return false;
  size_t n = (size_t)b.stride * h;
  if (len < 10 + n * (hasMask ? 2 : 1)) { bitmapFree(b); return false; }
  memcpy(b.px, d + 10, n);
  if (hasMask) {
    if (!bitmapAddMask(b, true)) { bitmapFree(b); return false; }
    memcpy(b.mask, d + 10 + n, n);
  }
  return true;
}

void bitmapFill(Bitmap& b, uint8_t c) {
  size_t n = (size_t)b.stride * b.h;
  if (c == CLEAR) {
    if (bitmapAddMask(b, false)) memset(b.mask, 0, n);
    return;
  }
  memset(b.px, c == WHITE ? 0xFF : 0x00, n);
  if (b.mask) memset(b.mask, 0xFF, n);
}

static inline void putPx(Bitmap& b, int x, int y, bool white) {
  uint8_t bit = (uint8_t)(1u << (x & 7));
  size_t k = (size_t)y * b.stride + (x >> 3);
  if (white) b.px[k] |= bit; else b.px[k] &= (uint8_t)~bit;
  if (b.mask) b.mask[k] |= bit;
}

// ---------------------------------------------------------------- ink
// Ordered-dither thresholds, 0..63. A pixel is covered when its threshold is
// below coverage * 64.
static const uint8_t BAYER8[8][8] = {
  { 0, 32,  8, 40,  2, 34, 10, 42}, {48, 16, 56, 24, 50, 18, 58, 26},
  {12, 44,  4, 36, 14, 46,  6, 38}, {60, 28, 52, 20, 62, 30, 54, 22},
  { 3, 35, 11, 43,  1, 33,  9, 41}, {51, 19, 59, 27, 49, 17, 57, 25},
  {15, 47,  7, 39, 13, 45,  5, 37}, {63, 31, 55, 23, 61, 29, 53, 21},
};

// Playdate's kDitherType* values.
enum : uint8_t {
  DT_NONE = 0, DT_DIAGONAL, DT_VERTICAL, DT_HORIZONTAL, DT_SCREEN,
  DT_BAYER2, DT_BAYER4, DT_BAYER8, DT_FLOYD, DT_BURKES, DT_ATKINSON,
};

static uint8_t threshold(uint8_t type, int x, int y) {
  x &= 7; y &= 7;
  switch (type) {
    case DT_DIAGONAL:   return (uint8_t)(((x + y) & 3) * 16 + 8);
    case DT_VERTICAL:   return (uint8_t)((x & 1) * 32 + 16);
    case DT_HORIZONTAL: return (uint8_t)((y & 1) * 32 + 16);
    case DT_BAYER2:     return (uint8_t)(BAYER8[y & 1][x & 1] + 8);
    case DT_BAYER4:     return (uint8_t)(BAYER8[y & 3][x & 3] + 2);
    default:            return BAYER8[y][x];   // screen and error-diffusion types too
  }
}

static uint8_t coverRow(float coverage, uint8_t type, int y) {
  int lim = (int)lrintf(coverage * 64.0f);
  uint8_t row = 0;
  for (int x = 0; x < 8; x++)
    if (threshold(type, x, y) < lim) row |= (uint8_t)(1u << x);
  return row;
}

void setSolid(uint8_t color) {
  ctx.ink = Ink();
  ctx.ink.color = color;
}

void setDither(float alpha, uint8_t type) {
  if (alpha < 0) alpha = 0;
  if (alpha > 1) alpha = 1;
  // Alpha is transparency, whatever the colour: 0 is solid, 1 draws nothing.
  // Checked against the game's own screenshots (eye rings at black 0.25 are
  // dense; the Moon's white layers brighten as alpha falls).
  float coverage = 1.0f - alpha;
  uint8_t bits = ctx.ink.color == WHITE ? 0xFF : 0x00;
  ctx.ink.patterned = true;
  for (int y = 0; y < 8; y++) {
    ctx.ink.cover[y] = coverRow(coverage, type, y);
    ctx.ink.bits[y] = bits;
  }
}

static uint8_t reverse8(uint8_t v) {
  v = (uint8_t)((v & 0xF0) >> 4 | (v & 0x0F) << 4);
  v = (uint8_t)((v & 0xCC) >> 2 | (v & 0x33) << 2);
  return (uint8_t)((v & 0xAA) >> 1 | (v & 0x55) << 1);
}

void setPattern(const uint8_t rows[8], const uint8_t* maskRows) {
  ctx.ink.color = WHITE;   // the bits carry the colour
  ctx.ink.patterned = true;
  for (int y = 0; y < 8; y++) {
    ctx.ink.bits[y] = reverse8(rows[y]);
    ctx.ink.cover[y] = maskRows ? reverse8(maskRows[y]) : 0xFF;
  }
}

void resetClip() {
  ctx.clip = Rect{0, 0, ctx.target->w, ctx.target->h};
}

// One horizontal run, inclusive, in target pixels. Everything ends up here.
static void span(int y, int x0, int x1) {
  Bitmap& b = *ctx.target;
  const Rect& c = ctx.clip;
  if (y < c.y || y >= c.y + c.h || y < 0 || y >= b.h) return;
  if (x0 < c.x) x0 = c.x;
  if (x0 < 0) x0 = 0;
  if (x1 >= c.x + c.w) x1 = c.x + c.w - 1;
  if (x1 >= b.w) x1 = b.w - 1;
  if (x0 > x1) return;
  const Ink& k = ctx.ink;
  uint8_t cover = k.patterned ? k.cover[y & 7] : 0xFF;
  uint8_t bits = k.patterned ? k.bits[y & 7] : (k.color == WHITE ? 0xFF : 0x00);
  if (!cover) return;
  uint8_t* row = b.px + (size_t)y * b.stride;
  uint8_t* mrow = b.mask ? b.mask + (size_t)y * b.stride : nullptr;
  int b0 = x0 >> 3, b1 = x1 >> 3;
  auto put = [&](int i, uint8_t em) {
    switch (k.color) {
      case XOR:   row[i] ^= em; break;
      case CLEAR: if (mrow) mrow[i] &= (uint8_t)~em; break;
      default:
        row[i] = (uint8_t)((row[i] & ~em) | (bits & em));
        if (mrow) mrow[i] |= em;
    }
  };
  uint8_t head = (uint8_t)(0xFF << (x0 & 7)), tail = (uint8_t)(0xFF >> (7 - (x1 & 7)));
  if (b0 == b1) { put(b0, (uint8_t)(head & tail & cover)); return; }
  put(b0, (uint8_t)(head & cover));
  put(b1, (uint8_t)(tail & cover));
  // The interior is whole bytes with one value: big fills are a run, not a
  // decision per byte. These are most of the title screen's six moon discs.
  int i0 = b0 + 1, n = b1 - i0;
  if (n <= 0) return;
  if (k.color == XOR) {
    for (int i = i0; i < b1; i++) row[i] ^= cover;
  } else if (k.color == CLEAR) {
    if (mrow) for (int i = i0; i < b1; i++) mrow[i] &= (uint8_t)~cover;
  } else {
    if (cover == 0xFF) memset(row + i0, bits, n);
    else {
      uint8_t keep = (uint8_t)~cover, put8 = (uint8_t)(bits & cover);
      for (int i = i0; i < b1; i++) row[i] = (uint8_t)((row[i] & keep) | put8);
    }
    if (mrow) {
      if (cover == 0xFF) memset(mrow + i0, 0xFF, n);
      else for (int i = i0; i < b1; i++) mrow[i] |= cover;
    }
  }
}

static inline int fl(float v) { return (int)floorf(v); }

// ---------------------------------------------------------------- shapes
void clear(uint8_t color) {
  Ink saved = ctx.ink;
  Rect clip = ctx.clip;
  ctx.clip = Rect{0, 0, ctx.target->w, ctx.target->h};
  if (color == CLEAR) bitmapFill(*ctx.target, CLEAR);
  else bitmapFill(*ctx.target, color);
  ctx.clip = clip;
  ctx.ink = saved;
}

static void rectSpans(int x, int y, int w, int h) {
  for (int j = 0; j < h; j++) span(y + j, x, x + w - 1);
}

void fillRect(float fx, float fy, float fw, float fh) {
  int x = fl(fx) + ctx.offX, y = fl(fy) + ctx.offY, w = fl(fw), h = fl(fh);
  if (w < 0) { x += w; w = -w; }
  if (h < 0) { y += h; h = -h; }
  rectSpans(x, y, w, h);
}

void drawRect(float fx, float fy, float fw, float fh) {
  int x = fl(fx) + ctx.offX, y = fl(fy) + ctx.offY, w = fl(fw), h = fl(fh);
  int t = ctx.lineWidth;
  if (ctx.stroke == STROKE_CENTERED) { x -= t / 2; y -= t / 2; w += t / 2 * 2; h += t / 2 * 2; }
  else if (ctx.stroke == STROKE_OUTSIDE) { x -= t; y -= t; w += 2 * t; h += 2 * t; }
  if (w <= 2 * t || h <= 2 * t) { rectSpans(x, y, w, h); return; }
  rectSpans(x, y, w, t);
  rectSpans(x, y + h - t, w, t);
  rectSpans(x, y + t, t, h - 2 * t);
  rectSpans(x + w - t, y + t, t, h - 2 * t);
}

// The covered columns [*a, *b] of a rounded rect on pixel row `j` (0-based
// inside the rect). False when the row is empty. r = 0 is a plain rect.
static bool roundRow(float w, float h, float r, int j, float* a, float* b) {
  float py = j + 0.5f;
  if (py < 0 || py > h) return false;
  if (r > w / 2) r = w / 2;
  if (r > h / 2) r = h / 2;
  float inset = 0;
  if (r > 0) {
    float d = 0;
    if (py < r) d = r - py;
    else if (py > h - r) d = py - (h - r);
    if (d > 0) {
      float q = r * r - d * d;
      inset = r - (q > 0 ? sqrtf(q) : 0);
    }
  }
  *a = inset;
  *b = w - inset;
  return *b > *a;
}

static inline void runCenters(int y, float x, float a, float b) {
  // Pixel columns whose centres fall in [x + a, x + b).
  int c0 = (int)ceilf(x + a - 0.5f), c1 = (int)ceilf(x + b - 0.5f) - 1;
  if (c1 >= c0) span(y, c0, c1);
}

void fillRoundRect(float x, float y, float w, float h, float r) {
  int x0 = fl(x) + ctx.offX, y0 = fl(y) + ctx.offY;
  w = floorf(w); h = floorf(h);
  for (int j = 0; j < (int)h; j++) {
    float a, b;
    if (roundRow(w, h, r, j, &a, &b)) runCenters(y0 + j, (float)x0, a, b);
  }
}

// Ring between an outer and an inner rounded rect, row by row.
static void ringRound(float x, float y, float w, float h, float r, float t) {
  float ox = x, oy = y, ow = w, oh = h, orr = r;
  if (ctx.stroke == STROKE_CENTERED) { float e = t / 2; ox -= e; oy -= e; ow += 2 * e; oh += 2 * e; orr += e; }
  else if (ctx.stroke == STROKE_OUTSIDE) { ox -= t; oy -= t; ow += 2 * t; oh += 2 * t; orr += t; }
  float ix = ox + t, iy = oy + t, iw = ow - 2 * t, ih = oh - 2 * t, ir = orr - t;
  if (ir < 0) ir = 0;
  int y0 = fl(oy);
  for (int yy = y0; yy < (int)ceilf(oy + oh); yy++) {
    float a, b;
    if (!roundRow(ow, oh, orr, yy - y0, &a, &b)) continue;
    float ia = 0, ib = 0;
    bool inner = iw > 0 && ih > 0 && roundRow(iw, ih, ir, yy - (int)floorf(iy), &ia, &ib);
    if (!inner) { runCenters(yy, ox, a, b); continue; }
    runCenters(yy, ox, a, (ix - ox) + ia);
    runCenters(yy, ix, ib, (ox + b) - ix);
  }
}

void drawRoundRect(float x, float y, float w, float h, float r) {
  ringRound(floorf(x) + ctx.offX, floorf(y) + ctx.offY, floorf(w), floorf(h), r, (float)ctx.lineWidth);
}

static bool ellipseRow(float w, float h, float py, float* a, float* b) {
  float ry = h / 2, rx = w / 2;
  if (ry <= 0 || rx <= 0) return false;
  float dy = (py - ry) / ry;
  if (dy <= -1 || dy >= 1) return false;
  float half = rx * sqrtf(1 - dy * dy);
  *a = rx - half;
  *b = rx + half;
  return true;
}

void fillEllipse(float x, float y, float w, float h) {
  x = floorf(x) + ctx.offX; y = floorf(y) + ctx.offY; w = floorf(w); h = floorf(h);
  for (int j = 0; j < (int)h; j++) {
    float a, b;
    if (ellipseRow(w, h, j + 0.5f, &a, &b)) runCenters((int)y + j, x, a, b);
  }
}

void drawEllipse(float x, float y, float w, float h) {
  x = floorf(x) + ctx.offX; y = floorf(y) + ctx.offY; w = floorf(w); h = floorf(h);
  float t = (float)ctx.lineWidth;
  float ox = x, oy = y, ow = w, oh = h;
  if (ctx.stroke == STROKE_CENTERED) { float e = t / 2; ox -= e; oy -= e; ow += 2 * e; oh += 2 * e; }
  else if (ctx.stroke == STROKE_OUTSIDE) { ox -= t; oy -= t; ow += 2 * t; oh += 2 * t; }
  float ix = ox + t, iy = oy + t, iw = ow - 2 * t, ih = oh - 2 * t;
  for (int yy = fl(oy); yy < (int)ceilf(oy + oh); yy++) {
    float a, b, ia, ib;
    if (!ellipseRow(ow, oh, yy + 0.5f - oy, &a, &b)) continue;
    if (!(iw > 0 && ih > 0 && ellipseRow(iw, ih, yy + 0.5f - iy, &ia, &ib))) {
      runCenters(yy, ox, a, b);
      continue;
    }
    runCenters(yy, ox, a, (ix - ox) + ia);
    runCenters(yy, ix, ib, (ox + b) - ix);
  }
}

void drawPixel(float x, float y) {
  int px = fl(x) + ctx.offX, py = fl(y) + ctx.offY;
  span(py, px, px);
}

void fillPolygon(const float* xy, int n) {
  if (n < 3) return;
  float ymin = xy[1], ymax = xy[1];
  for (int i = 1; i < n; i++) {
    if (xy[2 * i + 1] < ymin) ymin = xy[2 * i + 1];
    if (xy[2 * i + 1] > ymax) ymax = xy[2 * i + 1];
  }
  float xs[64];
  for (int y = fl(ymin); y <= (int)ceilf(ymax); y++) {
    float py = y + 0.5f;
    int m = 0;
    for (int i = 0; i < n && m < 64; i++) {
      float x0 = xy[2 * i], y0 = xy[2 * i + 1];
      float x1 = xy[2 * ((i + 1) % n)], y1 = xy[2 * ((i + 1) % n) + 1];
      if ((y0 <= py && y1 > py) || (y1 <= py && y0 > py))
        xs[m++] = x0 + (py - y0) * (x1 - x0) / (y1 - y0);
    }
    for (int i = 1; i < m; i++)   // insertion sort: m is tiny
      for (int k = i; k > 0 && xs[k] < xs[k - 1]; k--) { float t = xs[k]; xs[k] = xs[k - 1]; xs[k - 1] = t; }
    for (int i = 0; i + 1 < m; i += 2) {
      int c0 = (int)ceilf(xs[i] - 0.5f), c1 = (int)ceilf(xs[i + 1] - 0.5f) - 1;
      if (c1 >= c0) span(y + ctx.offY, c0 + ctx.offX, c1 + ctx.offX);
    }
  }
}

static void thinLine(int x0, int y0, int x1, int y1) {
  int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
  int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
  int err = dx + dy;
  for (;;) {
    span(y0, x0, x0);
    if (x0 == x1 && y0 == y1) break;
    int e2 = 2 * err;
    if (e2 >= dy) { err += dy; x0 += sx; }
    if (e2 <= dx) { err += dx; y0 += sy; }
  }
}

void drawLine(float x0, float y0, float x1, float y1) {
  int t = ctx.lineWidth;
  if (t <= 1) {
    thinLine(fl(x0) + ctx.offX, fl(y0) + ctx.offY, fl(x1) + ctx.offX, fl(y1) + ctx.offY);
    return;
  }
  // A wide line is the quad around it, butt-ended, centred on the pixel grid.
  float ax = x0 + 0.5f, ay = y0 + 0.5f, bx = x1 + 0.5f, by = y1 + 0.5f;
  float dx = bx - ax, dy = by - ay, len = sqrtf(dx * dx + dy * dy);
  if (len < 1e-3f) { fillRect(x0 - t / 2, y0 - t / 2, (float)t, (float)t); return; }
  float nx = -dy / len * t / 2, ny = dx / len * t / 2;
  float q[8] = {ax + nx, ay + ny, bx + nx, by + ny, bx - nx, by - ny, ax - nx, ay - ny};
  fillPolygon(q, 4);
}

void drawPolygon(const float* xy, int n, bool closed) {
  for (int i = 0; i + 1 < n; i++) drawLine(xy[2 * i], xy[2 * i + 1], xy[2 * i + 2], xy[2 * i + 3]);
  if (closed && n > 2) drawLine(xy[2 * n - 2], xy[2 * n - 1], xy[0], xy[1]);
}

// ---------------------------------------------------------------- images
// Eight source pixels starting at column sx, LSB = leftmost. Bits past the
// row's end are garbage; callers mask them off.
static inline uint8_t fetch8(const uint8_t* row, int stride, int sx) {
  int i = sx >> 3, sh = sx & 7;
  uint16_t v = row[i];
  if (sh && i + 1 < stride) v |= (uint16_t)row[i + 1] << 8;
  return (uint8_t)(v >> sh);
}

// One source pixel `v` lands on (x, y) of the target under ctx.mode.
static inline void plot(Bitmap& b, int x, int y, bool v) {
  switch (ctx.mode) {
    case MODE_COPY:              putPx(b, x, y, v); break;
    case MODE_INVERTED:          putPx(b, x, y, !v); break;
    case MODE_WHITE_TRANSPARENT: if (!v) putPx(b, x, y, false); break;
    case MODE_BLACK_TRANSPARENT: if (v) putPx(b, x, y, true); break;
    case MODE_FILL_WHITE:        putPx(b, x, y, true); break;
    case MODE_FILL_BLACK:        putPx(b, x, y, false); break;
    case MODE_XOR:               putPx(b, x, y, getPx(b, x, y) != v); break;
    case MODE_NXOR:              putPx(b, x, y, getPx(b, x, y) == v); break;
  }
}

struct BlitArgs {
  const Bitmap* src; Bitmap* dst;
  int x, y, sx, sy, dx0, dx1, dy0, dy1;
  bool inv;
};

// The mode is a template argument so the per-byte loop carries no decision.
template <uint8_t M>
static void blitRows(const BlitArgs& a) {
  const Bitmap& src = *a.src;
  Bitmap& b = *a.dst;
  for (int dy = a.dy0; dy < a.dy1; dy++) {
    int syy = a.sy + (dy - a.y);
    const uint8_t* srow = src.px + (size_t)syy * src.stride;
    const uint8_t* smrow = src.mask ? src.mask + (size_t)syy * src.stride : nullptr;
    uint8_t* drow = b.px + (size_t)dy * b.stride;
    uint8_t* dmrow = b.mask ? b.mask + (size_t)dy * b.stride : nullptr;
    for (int dx = a.dx0; dx < a.dx1;) {
      int bit0 = dx & 7, n = 8 - bit0;
      if (n > a.dx1 - dx) n = a.dx1 - dx;
      uint8_t em = (uint8_t)(((1u << n) - 1) << bit0);
      int sxx = a.sx + (dx - a.x);
      uint8_t v = (uint8_t)(fetch8(srow, src.stride, sxx) << bit0);
      uint8_t m = smrow ? (uint8_t)((fetch8(smrow, src.stride, sxx) << bit0) & em) : em;
      if (a.inv) v = (uint8_t)~v;
      uint8_t& d = drow[dx >> 3];
      if (M == MODE_COPY)              d = (uint8_t)((d & ~m) | (v & m));
      if (M == MODE_INVERTED)          d = (uint8_t)((d & ~m) | (~v & m));
      if (M == MODE_WHITE_TRANSPARENT) { m &= (uint8_t)~v; d &= (uint8_t)~m; }
      if (M == MODE_BLACK_TRANSPARENT) { m &= v; d |= m; }
      if (M == MODE_FILL_WHITE)        d |= m;
      if (M == MODE_FILL_BLACK)        d &= (uint8_t)~m;
      if (M == MODE_XOR)               d ^= (uint8_t)(v & m);
      if (M == MODE_NXOR)              d ^= (uint8_t)(~v & m);
      if (dmrow) dmrow[dx >> 3] |= m;
      dx += n;
    }
  }
}

void drawBitmap(const Bitmap& src, int x, int y, uint8_t flip, int sx, int sy, int sw, int sh) {
  Bitmap& b = *ctx.target;
  if (sx < 0) { x -= sx; sw += sx; sx = 0; }
  if (sy < 0) { y -= sy; sh += sy; sy = 0; }
  if (sx + sw > src.w) sw = src.w - sx;
  if (sy + sh > src.h) sh = src.h - sy;
  if (sw <= 0 || sh <= 0) return;
  x += ctx.offX; y += ctx.offY;
  const Rect& c = ctx.clip;
  int cx0 = c.x > 0 ? c.x : 0, cy0 = c.y > 0 ? c.y : 0;
  int cx1 = c.x + c.w < b.w ? c.x + c.w : b.w, cy1 = c.y + c.h < b.h ? c.y + c.h : b.h;
  int dx0 = x > cx0 ? x : cx0, dx1 = x + sw < cx1 ? x + sw : cx1;
  int dy0 = y > cy0 ? y : cy0, dy1 = y + sh < cy1 ? y + sh : cy1;
  if (dx0 >= dx1 || dy0 >= dy1) return;
  bool fx = flip & FLIP_X, fy = flip & FLIP_Y;
  bool inv = src.inverted;
  // Unflipped, every mode is a masked byte operation: eight pixels a step,
  // mask and all. The starfield behind every frame of this game is a
  // full-screen masked image, so this is most of the drawing time.
  if (!fx && !fy) {
    BlitArgs a{&src, &b, x, y, sx, sy, dx0, dx1, dy0, dy1, inv};
    switch (ctx.mode) {
      case MODE_COPY:              blitRows<MODE_COPY>(a); break;
      case MODE_INVERTED:          blitRows<MODE_INVERTED>(a); break;
      case MODE_WHITE_TRANSPARENT: blitRows<MODE_WHITE_TRANSPARENT>(a); break;
      case MODE_BLACK_TRANSPARENT: blitRows<MODE_BLACK_TRANSPARENT>(a); break;
      case MODE_FILL_WHITE:        blitRows<MODE_FILL_WHITE>(a); break;
      case MODE_FILL_BLACK:        blitRows<MODE_FILL_BLACK>(a); break;
      case MODE_XOR:               blitRows<MODE_XOR>(a); break;
      case MODE_NXOR:              blitRows<MODE_NXOR>(a); break;
    }
    return;
  }
  for (int dy = dy0; dy < dy1; dy++) {
    int oy = dy - y;
    int syy = sy + (fy ? sh - 1 - oy : oy);
    for (int dx = dx0; dx < dx1; dx++) {
      int ox = dx - x;
      int sxx = sx + (fx ? sw - 1 - ox : ox);
      if (!isOpaque(src, sxx, syy)) continue;
      plot(b, dx, dy, getPx(src, sxx, syy) != inv);
    }
  }
}

void drawBitmapScaled(const Bitmap& src, int x, int y, float xs, float ys) {
  if (xs == 1 && ys == 1) { drawBitmap(src, x, y, UNFLIPPED, 0, 0, src.w, src.h); return; }
  Bitmap& b = *ctx.target;
  int dw = (int)lrintf(fabsf(xs) * src.w), dh = (int)lrintf(fabsf(ys) * src.h);
  if (dw <= 0 || dh <= 0) return;
  x += ctx.offX; y += ctx.offY;
  const Rect& c = ctx.clip;
  for (int j = 0; j < dh; j++) {
    int dy = y + j;
    if (dy < c.y || dy >= c.y + c.h || dy < 0 || dy >= b.h) continue;
    int syy = (int)(j * src.h / dh);
    if (ys < 0) syy = src.h - 1 - syy;
    for (int i = 0; i < dw; i++) {
      int dx = x + i;
      if (dx < c.x || dx >= c.x + c.w || dx < 0 || dx >= b.w) continue;
      int sxx = (int)(i * src.w / dw);
      if (xs < 0) sxx = src.w - 1 - sxx;
      if (!isOpaque(src, sxx, syy)) continue;
      plot(b, dx, dy, getPx(src, sxx, syy) != src.inverted);
    }
  }
}

void drawBitmapFaded(const Bitmap& src, int x, int y, float alpha, uint8_t type) {
  Bitmap& b = *ctx.target;
  int lim = (int)lrintf(alpha * 64.0f);
  x += ctx.offX; y += ctx.offY;
  const Rect& c = ctx.clip;
  for (int j = 0; j < src.h; j++) {
    int dy = y + j;
    if (dy < c.y || dy >= c.y + c.h || dy < 0 || dy >= b.h) continue;
    for (int i = 0; i < src.w; i++) {
      int dx = x + i;
      if (dx < c.x || dx >= c.x + c.w || dx < 0 || dx >= b.w) continue;
      if (threshold(type, dx, dy) >= lim || !isOpaque(src, i, j)) continue;
      plot(b, dx, dy, getPx(src, i, j) != src.inverted);
    }
  }
}

bool rotated(Bitmap& out, const Bitmap& src, float deg, float xs, float ys) {
  float r = deg * 3.14159265f / 180.0f, cs = cosf(r), sn = sinf(r);
  float hw = src.w * fabsf(xs) / 2, hh = src.h * fabsf(ys) / 2;
  int ow = (int)ceilf(fabsf(hw * cs) + fabsf(hh * sn)) * 2;
  int oh = (int)ceilf(fabsf(hw * sn) + fabsf(hh * cs)) * 2;
  int quarter = (int)lrintf(deg / 90.0f);
  bool exact = fabsf(deg - quarter * 90.0f) < 0.01f && xs == 1 && ys == 1;
  if (exact) {
    cs = (float)lrintf(cs); sn = (float)lrintf(sn);
    ow = (quarter & 1) ? src.h : src.w;
    oh = (quarter & 1) ? src.w : src.h;
  }
  if (!bitmapInit(out, (int16_t)ow, (int16_t)oh, CLEAR)) return false;
  float ocx = ow / 2.0f, ocy = oh / 2.0f, scx = src.w / 2.0f, scy = src.h / 2.0f;
  for (int y = 0; y < oh; y++) {
    for (int x = 0; x < ow; x++) {
      // Inverse map the destination pixel centre into the source.
      float dx = x + 0.5f - ocx, dy = y + 0.5f - ocy;
      float u = (dx * cs + dy * sn) / xs + scx, v = (-dx * sn + dy * cs) / ys + scy;
      int sx = (int)floorf(u), sy = (int)floorf(v);
      if (sx < 0 || sy < 0 || sx >= src.w || sy >= src.h || !isOpaque(src, sx, sy)) continue;
      putPx(out, x, y, getPx(src, sx, sy) != src.inverted);
    }
  }
  return true;
}

// ---------------------------------------------------------------- perlin
// Ken Perlin's improved noise, with the period Playdate's `repeat` asks for,
// mapped to 0..1.
static const uint8_t PERM[256] = {
  151,160,137,91,90,15,131,13,201,95,96,53,194,233,7,225,140,36,103,30,69,142,8,99,37,240,21,10,23,
  190,6,148,247,120,234,75,0,26,197,62,94,252,219,203,117,35,11,32,57,177,33,88,237,149,56,87,174,20,
  125,136,171,168,68,175,74,165,71,134,139,48,27,166,77,146,158,231,83,111,229,122,60,211,133,230,220,
  105,92,41,55,46,245,40,244,102,143,54,65,25,63,161,1,216,80,73,209,76,132,187,208,89,18,169,200,196,
  135,130,116,188,159,86,164,100,109,198,173,186,3,64,52,217,226,250,124,123,5,202,38,147,118,126,255,
  82,85,212,207,206,59,227,47,16,58,17,182,189,28,42,223,183,170,213,119,248,152,2,44,154,163,70,221,
  153,101,155,167,43,172,9,129,22,39,253,19,98,108,110,79,113,224,232,178,185,112,104,218,246,97,228,
  251,34,242,193,238,210,144,12,191,179,162,241,81,51,145,235,249,14,239,107,49,192,214,31,181,199,106,
  157,184,84,204,176,115,121,50,45,127,4,150,254,138,236,205,93,222,114,67,29,24,72,243,141,128,195,78,
  66,215,61,156,180,
};
static inline int P(int i) { return PERM[i & 255]; }
static inline float fade(float t) { return t * t * t * (t * (t * 6 - 15) + 10); }
static inline float lerp(float t, float a, float b) { return a + t * (b - a); }
static float grad(int h, float x, float y, float z) {
  h &= 15;
  float u = h < 8 ? x : y, v = h < 4 ? y : (h == 12 || h == 14 ? x : z);
  return ((h & 1) ? -u : u) + ((h & 2) ? -v : v);
}

float perlin(float x, float y, float z, int repeat) {
  auto wrap = [&](int v) { return repeat > 0 ? ((v % repeat) + repeat) % repeat : v; };
  int xi = (int)floorf(x), yi = (int)floorf(y), zi = (int)floorf(z);
  float xf = x - xi, yf = y - yi, zf = z - zi;
  int x0 = wrap(xi), x1 = wrap(xi + 1), y0 = wrap(yi), y1 = wrap(yi + 1), z0 = wrap(zi), z1 = wrap(zi + 1);
  float u = fade(xf), v = fade(yf), w = fade(zf);
  auto h = [&](int a, int b, int c) { return P(P(P(a) + b) + c); };
  float r = lerp(w,
    lerp(v, lerp(u, grad(h(x0, y0, z0), xf, yf, zf), grad(h(x1, y0, z0), xf - 1, yf, zf)),
            lerp(u, grad(h(x0, y1, z0), xf, yf - 1, zf), grad(h(x1, y1, z0), xf - 1, yf - 1, zf))),
    lerp(v, lerp(u, grad(h(x0, y0, z1), xf, yf, zf - 1), grad(h(x1, y0, z1), xf - 1, yf, zf - 1)),
            lerp(u, grad(h(x0, y1, z1), xf, yf - 1, zf - 1), grad(h(x1, y1, z1), xf - 1, yf - 1, zf - 1))));
  return (r + 1) / 2;
}

}  // namespace pdg
