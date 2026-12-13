// pd_gfx.h — the 1-bit raster core behind playdate.graphics. No Lua here.
//
// Every bitmap, the screen included, is stored the way the panel wants it on
// the wire: one bit per pixel, LSB = leftmost, set = white. An optional mask
// plane in the same layout marks opaque pixels. The screen therefore ships to
// Display::fb as a straight copy.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace pdg {

constexpr int16_t SCREEN_W = 400;
constexpr int16_t SCREEN_H = 240;

enum Color : uint8_t { BLACK = 0, WHITE = 1, CLEAR = 2, XOR = 3 };

// Playdate's values, so Lua constants pass straight through.
enum DrawMode : uint8_t {
  MODE_COPY = 0, MODE_WHITE_TRANSPARENT, MODE_BLACK_TRANSPARENT, MODE_FILL_WHITE,
  MODE_FILL_BLACK, MODE_XOR, MODE_NXOR, MODE_INVERTED,
};
enum Flip : uint8_t { UNFLIPPED = 0, FLIP_X = 1, FLIP_Y = 2, FLIP_XY = 3 };
enum Stroke : uint8_t { STROKE_CENTERED = 0, STROKE_OUTSIDE = 1, STROKE_INSIDE = 2 };

struct Bitmap {
  int16_t  w = 0, h = 0;
  uint16_t stride = 0;        // bytes per row
  uint8_t* px = nullptr;      // set = white
  uint8_t* mask = nullptr;    // set = opaque; null = fully opaque
  bool     inverted = false;  // image:setInverted — applied when drawn
};

// Allocation goes through the host (PSRAM on the device).
void* alloc(size_t n);
void  release(void* p);

bool bitmapInit(Bitmap& b, int16_t w, int16_t h, uint8_t bg);   // bg: BLACK/WHITE/CLEAR
void bitmapFree(Bitmap& b);
bool bitmapAddMask(Bitmap& b, bool opaque);
bool bitmapCopy(Bitmap& dst, const Bitmap& src);
// Loads the .pdi layout written by tools/pdpack.py.
bool bitmapFromPdi(Bitmap& b, const uint8_t* data, uint32_t len);
void bitmapFill(Bitmap& b, uint8_t c);

inline bool getPx(const Bitmap& b, int x, int y) {
  return (b.px[y * b.stride + (x >> 3)] >> (x & 7)) & 1;
}
inline bool isOpaque(const Bitmap& b, int x, int y) {
  return !b.mask || ((b.mask[y * b.stride + (x >> 3)] >> (x & 7)) & 1);
}

// --------------------------------------------------------------- the context
// What the drawing calls draw with. Lua's pushContext/popContext copy this.
struct Ink {
  uint8_t color = BLACK;          // BLACK, WHITE, CLEAR, XOR
  bool    patterned = false;
  uint8_t bits[8] = {};           // per row: set = white  (only when patterned)
  uint8_t cover[8] = {};          // per row: set = drawn  (only when patterned)
};

struct Rect { int16_t x, y, w, h; };

struct Ctx {
  Bitmap*  target = nullptr;      // never null once begin() ran
  Ink      ink;
  int16_t  lineWidth = 1;
  uint8_t  stroke = STROKE_CENTERED;
  uint8_t  mode = MODE_COPY;
  Rect     clip{0, 0, SCREEN_W, SCREEN_H};
  int16_t  offX = 0, offY = 0;    // setDrawOffset
};

extern Ctx ctx;

void setSolid(uint8_t color);
// alpha as Playdate means it: transparency, 0 opaque .. 1 invisible.
void setDither(float alpha, uint8_t type);
// Playdate pattern rows (MSB = leftmost, set = white), optional mask rows.
void setPattern(const uint8_t rows[8], const uint8_t* maskRows);
void resetClip();

// Primitives: drawn with ctx.ink, offset by the draw offset, clipped.
void clear(uint8_t color);
void fillRect(float x, float y, float w, float h);
void drawRect(float x, float y, float w, float h);
void fillRoundRect(float x, float y, float w, float h, float r);
void drawRoundRect(float x, float y, float w, float h, float r);
void fillEllipse(float x, float y, float w, float h);
void drawEllipse(float x, float y, float w, float h);
void drawLine(float x0, float y0, float x1, float y1);
void drawPixel(float x, float y);
void fillPolygon(const float* xy, int n);   // n points, even-odd
void drawPolygon(const float* xy, int n, bool closed);

// Images: drawn with ctx.mode. Source rect in source pixels.
void drawBitmap(const Bitmap& src, int x, int y, uint8_t flip, int sx, int sy, int sw, int sh);
void drawBitmapScaled(const Bitmap& src, int x, int y, float xs, float ys);
// Only the pixels where the dither pattern for `alpha` is set — drawFaded.
void drawBitmapFaded(const Bitmap& src, int x, int y, float alpha, uint8_t type);
bool rotated(Bitmap& out, const Bitmap& src, float degrees, float xs, float ys);

float perlin(float x, float y, float z, int repeat);

}  // namespace pdg
