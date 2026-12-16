// gfx.h — the whole drawing API. Writes straight into Display::fb and marks the
// rows it touched. No Adafruit_GFX: that pulls in virtuals, a Print subclass and
// dynamic fonts we do not use, and it cannot tell the driver what changed.
#pragma once
#include "display.h"

namespace gfx {

enum : uint8_t { BLACK = 0, WHITE = 1, NONE = 2 };   // NONE = transparent background

void clear(uint8_t c = WHITE);
// Draw only rows y0 <= y < y1 until noClip(). clear() ignores it.
void clipRows(int16_t y0, int16_t y1);
void noClip();
void getClip(int16_t& y0, int16_t& y1);
void pixel(int16_t x, int16_t y, uint8_t c);
void hline(int16_t x, int16_t y, int16_t w, uint8_t c);
void vline(int16_t x, int16_t y, int16_t h, uint8_t c);
void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t c);
void rect(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t c);
void frame(int16_t x, int16_t y, int16_t w, int16_t h, int16_t t, uint8_t c);
void roundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint8_t c);
void fillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint8_t c);
void line(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t c);
void circle(int16_t cx, int16_t cy, int16_t r, uint8_t c);
void fillCircle(int16_t cx, int16_t cy, int16_t r, uint8_t c);

// The two System-era shading patterns. `cell` is the size of one pattern
// square: 1 reads as a smooth grey, 2 and up keep the chunky texture when the
// art around it has been scaled up.
void gray50(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t cell = 1);
void gray25(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t cell = 1);

// Selection on a 1-bit Mac was never a highlight colour — it was XOR. Same
// here, and it costs one pass with no second buffer.
void invertRect(int16_t x, int16_t y, int16_t w, int16_t h);
// Shadow ink at 25, 50, 75 or 100 percent: adds black dots, never removes any,
// so it darkens whatever is under it. Screen-aligned like gray50/gray25.
void darken(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t percent);
// One whole row from a packed bitmap (SCREEN_W / 8 bytes, laid out like
// Display::fb: bit x & 7 of byte x >> 3, set = white). The bar's shadow.
void rowBits(int16_t y, const uint8_t* bits);

// The UI typeface: 0 Allo (round), 1 the Plex-derived sans. Every size exists
// in both, but widths differ, so repaint whatever is on screen after a change.
void        setFont(uint8_t i);
uint8_t     font();
uint8_t     fontCount();
const char* fontName(uint8_t i);

void     text(int16_t x, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg = NONE);
void     textCenter(int16_t cx, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg = NONE);
void     textRight(int16_t rx, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg = NONE);
int16_t  textW(const char* str, uint8_t s);

// Bold is the heading weight every chrome label uses. Text is proportional:
// measure with textW/textBW/textFW.
void     textB(int16_t x, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg = NONE);
void     textBCenter(int16_t cx, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg = NONE);
int16_t  textBW(const char* str, uint8_t s);
// Text at a fractional scale, plain or bold: picks the nearest face size
// (see gfx.cpp), so 1.15 and 1.25 are the 13 px face, 1.5..2 the 18 px.
void     textF(int16_t x, int16_t y, const char* str, float s, bool bold, uint8_t fg);
int16_t  textFW(const char* str, float s, bool bold);
// Twice the offset from a textF `y` to the middle of the face's x-height (the
// height of "x"), in rows: what something set beside a label centres on.
int16_t  textFMid2(float s, bool bold);
// One character's advance, for code that breaks or cuts lines by width.
int16_t  charW(char c, float s, bool bold);

// Big numerals: redraw only the cells that differ from `prev`, then update
// `prev`. A stopwatch running at 33 Hz changes one digit most frames: 1 cell
// dirty, not 8. Scale 7, 9, 12 and 14 are roughly 70, 90, 120 and 140 px
// numeral faces, and 5 the 32 px figures of the dial face (digits, space,
// - . : only, the colon centred on the figures); figures are all one width,
// so a readout never jiggles.
// The figures fill the 7*s box below `y`, as the other text does.
// `colonPad` adds that many px either side of a colon (the clock screens'
// tracking); pass the same to textDiffW when measuring.
void    textDiff(int16_t x, int16_t y, const char* str, char* prev, uint8_t n,
                 uint8_t s, uint8_t fg, uint8_t bg, int16_t colonPad = 0);
int16_t textDiffW(const char* str, uint8_t s, int16_t colonPad = 0);
// The usual gap between a figure cell's edge and its ink, left or right (the
// median over 0-9): what lines one readout's ink up with another's.
int16_t textDiffInset(uint8_t s, bool right);
// Large light numerals (digits, space, - . : only), proportional: the Weather
// app's temperature. `capTop` is the top of the figures.
void    textLight(int16_t x, int16_t capTop, const char* str, uint8_t fg);
int16_t textLightW(const char* str);
int16_t textLightLeft(const char* str);   // the first figure's blank before its ink
int16_t textLightCap();
// The same for the analog clock's bold dial numerals, about 32 px figures.
void    textDial(int16_t x, int16_t capTop, const char* str, uint8_t fg);
int16_t textDialW(const char* str);
int16_t textDialCap();

// --------------------------------------------------------------- portrait
// The same drawing calls in a 240x400 coordinate system, for apps meant to be
// played with the device turned a quarter turn. A logical point (x,y) lands at
// physical (SCREEN_W-1-y, x), so logical "down" runs along the panel's long
// axis. The framebuffer and the dirty-row machinery are untouched — this is
// only a coordinate map, so a portrait app costs exactly what a landscape one
// does.
namespace p90 {

constexpr int16_t W = SCREEN_H;    // 240 logical columns
constexpr int16_t H = SCREEN_W;    // 400 logical rows

void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t c);
void rect(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t c);
void frame(int16_t x, int16_t y, int16_t w, int16_t h, int16_t t, uint8_t c);
void gray50(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t cell = 1);
void gray25(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t cell = 1);
void invertRect(int16_t x, int16_t y, int16_t w, int16_t h);
void text(int16_t x, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg = NONE);
void textB(int16_t x, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg = NONE);
void textCenter(int16_t cx, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg = NONE);
void textBCenter(int16_t cx, int16_t y, const char* str, uint8_t s, uint8_t fg, uint8_t bg = NONE);

}  // namespace p90
}  // namespace gfx
