// pd_font.h — Playdate bitmap fonts: a .fnt text file of advances and kerning
// pairs beside a "<name>-table-W-H" image of fixed cells in the same order.
#pragma once
#include "pd_gfx.h"

namespace pdg {

struct Glyph { uint32_t cp, cp2; int16_t adv; uint16_t cell; };  // cp2: 0, or U+FE0F
struct Kern  { uint32_t a, b; int8_t adj; };

struct Font {
  Bitmap   table;
  int16_t  cellW = 0, cellH = 0, cols = 1;
  int16_t  tracking = 0, leading = 0;
  Glyph*   glyphs = nullptr; uint16_t nGlyphs = 0;   // sorted by (cp, cp2)
  Kern*    kerns = nullptr;  uint16_t nKerns = 0;    // sorted by (a, b)
};

enum Align : uint8_t { ALIGN_LEFT = 0, ALIGN_RIGHT = 1, ALIGN_CENTER = 2 };

// `fnt` is the .fnt text, `tablePdi` the converted table image.
bool fontLoad(Font& f, const char* fnt, const uint8_t* tablePdi, uint32_t tableLen,
              int16_t cellW, int16_t cellH);
void fontFree(Font& f);

// Single line, markup stripped. `len` < 0 means up to the NUL.
int  textWidth(const Font& f, const char* s, int len = -1);
// Draws with ctx.mode; '\n' starts a new line `cellH + leading` lower.
// Returns the width of the widest line; *outH gets the total height.
int  drawText(const Font& f, const char* s, int x, int y, int* outH = nullptr);
int  drawTextAligned(const Font& f, const char* s, int x, int y, uint8_t align, int* outH = nullptr);
// Word-wrapped into a box; returns true when text had to be cut.
bool drawTextInRect(const Font& f, const char* s, int x, int y, int w, int h,
                    uint8_t align, int extraLeading, int* usedW, int* usedH);
void textSize(const Font& f, const char* s, int* w, int* h);

}  // namespace pdg
