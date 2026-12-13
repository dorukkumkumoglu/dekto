// pd_font.cpp — .fnt parsing, glyph lookup, kerning, markup and wrapping.
#include "pd_font.h"
#include <stdlib.h>
#include <string.h>

namespace pdg {

static const uint32_t VS16 = 0xFE0F;   // emoji presentation selector: "➡️" is two code points

static uint32_t utf8(const char*& p, const char* end) {
  const uint8_t* s = (const uint8_t*)p;
  uint32_t c = s[0];
  int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
  if (p + n > end) { p = end; return 0xFFFD; }
  if (n == 2) c = (c & 0x1F) << 6 | (s[1] & 0x3F);
  else if (n == 3) c = (c & 0x0F) << 12 | (s[1] & 0x3F) << 6 | (s[2] & 0x3F);
  else if (n == 4) c = (c & 0x07) << 18 | (s[1] & 0x3F) << 12 | (s[2] & 0x3F) << 6 | (s[3] & 0x3F);
  p += n;
  return c;
}

static int cmpGlyph(const void* a, const void* b) {
  const Glyph *x = (const Glyph*)a, *y = (const Glyph*)b;
  if (x->cp != y->cp) return x->cp < y->cp ? -1 : 1;
  return x->cp2 < y->cp2 ? -1 : x->cp2 > y->cp2;
}
static int cmpKern(const void* a, const void* b) {
  const Kern *x = (const Kern*)a, *y = (const Kern*)b;
  if (x->a != y->a) return x->a < y->a ? -1 : 1;
  return x->b < y->b ? -1 : x->b > y->b;
}

bool fontLoad(Font& f, const char* fnt, const uint8_t* pdi, uint32_t pdiLen, int16_t cw, int16_t ch) {
  f = Font();
  if (!bitmapFromPdi(f.table, pdi, pdiLen)) return false;
  f.cellW = cw; f.cellH = ch;
  f.cols = cw > 0 ? f.table.w / cw : 1;
  if (f.cols < 1) f.cols = 1;
  // Two passes: count, then fill. Lines are "key<TAB...>value".
  uint16_t ng = 0, nk = 0;
  for (int pass = 0; pass < 2; pass++) {
    if (pass == 1) {
      f.glyphs = (Glyph*)alloc(sizeof(Glyph) * (ng ? ng : 1));
      f.kerns = (Kern*)alloc(sizeof(Kern) * (nk ? nk : 1));
      if (!f.glyphs || !f.kerns) { fontFree(f); return false; }
      ng = nk = 0;
    }
    uint16_t cell = 0;
    for (const char* line = fnt; *line;) {
      const char* eol = strchr(line, '\n');
      if (!eol) eol = line + strlen(line);
      const char* tab = (const char*)memchr(line, '\t', eol - line);
      if (!strncmp(line, "tracking=", 9)) {
        if (pass == 1) f.tracking = (int16_t)atoi(line + 9);
      } else if (tab && tab > line && strncmp(line, "--", 2) != 0) {   // "--metrics=" is not a glyph
        int value = atoi(tab + strspn(tab, "\t "));
        const char* p = line;
        uint32_t cps[3] = {0, 0, 0};
        int n = 0;
        if (tab - line == 5 && !strncmp(line, "space", 5)) { cps[0] = ' '; n = 1; }
        else while (p < tab && n < 3) cps[n++] = utf8(p, tab);
        bool glyph = n == 1 || (n == 2 && cps[1] == VS16);
        if (glyph) {
          if (pass == 1) f.glyphs[ng] = Glyph{cps[0], n == 2 ? VS16 : 0, (int16_t)value, cell};
          ng++; cell++;
        } else if (n == 2) {
          if (pass == 1) f.kerns[nk] = Kern{cps[0], cps[1], (int8_t)value};
          nk++;
        }
      }
      line = *eol ? eol + 1 : eol;
    }
  }
  f.nGlyphs = ng; f.nKerns = nk;
  qsort(f.glyphs, ng, sizeof(Glyph), cmpGlyph);
  qsort(f.kerns, nk, sizeof(Kern), cmpKern);
  return true;
}

void fontFree(Font& f) {
  bitmapFree(f.table);
  if (f.glyphs) release(f.glyphs);
  if (f.kerns) release(f.kerns);
  f = Font();
}

static const Glyph* findGlyph(const Font& f, uint32_t cp, uint32_t cp2) {
  Glyph key{cp, cp2, 0, 0};
  return (const Glyph*)bsearch(&key, f.glyphs, f.nGlyphs, sizeof(Glyph), cmpGlyph);
}

static int kern(const Font& f, uint32_t a, uint32_t b) {
  if (!f.nKerns) return 0;
  Kern key{a, b, 0};
  const Kern* k = (const Kern*)bsearch(&key, f.kerns, f.nKerns, sizeof(Kern), cmpKern);
  return k ? k->adj : 0;
}

// Walks visible characters: '*' and '_' toggle bold/italic (both ignored —
// one face per font here), doubled they are literal.
struct Cursor {
  const char* p;
  const char* end;
  bool next(const Font& f, const Glyph*& g, uint32_t& cp) {
    while (p < end) {
      char c = *p;
      if (c == '*' || c == '_') {
        if (p + 1 < end && p[1] == c) { p += 2; cp = (uint8_t)c; g = findGlyph(f, cp, 0); return true; }
        p++;
        continue;
      }
      cp = utf8(p, end);
      if (cp == VS16) continue;
      g = nullptr;
      if (p < end) {
        const char* q = p;
        if (utf8(q, end) == VS16 && (g = findGlyph(f, cp, VS16))) p = q;
      }
      if (!g) g = findGlyph(f, cp, 0);
      if (!g) g = findGlyph(f, cp, VS16);
      return true;
    }
    return false;
  }
};

int textWidth(const Font& f, const char* s, int len) {
  const char* end = s + (len < 0 ? (int)strlen(s) : len);
  Cursor c{s, end};
  const Glyph* g;
  uint32_t cp, prev = 0;
  int w = 0, n = 0;
  while (c.next(f, g, cp)) {
    if (cp == '\n') break;
    if (n) w += f.tracking + kern(f, prev, cp);
    w += g ? g->adv : 0;
    prev = cp; n++;
  }
  return w;
}

static void drawLine(const Font& f, const char* s, const char* end, int x, int y) {
  Cursor c{s, end};
  const Glyph* g;
  uint32_t cp, prev = 0;
  int n = 0;
  while (c.next(f, g, cp)) {
    if (n) x += f.tracking + kern(f, prev, cp);
    if (g) {
      int sx = (g->cell % f.cols) * f.cellW, sy = (g->cell / f.cols) * f.cellH;
      if (cp != ' ') drawBitmap(f.table, x, y, UNFLIPPED, sx, sy, f.cellW, f.cellH);
      x += g->adv;
    }
    prev = cp; n++;
  }
}

int drawTextAligned(const Font& f, const char* s, int x, int y, uint8_t align, int* outH) {
  int maxW = 0, lines = 0;
  for (const char* line = s;; lines++) {
    const char* eol = strchr(line, '\n');
    int len = eol ? (int)(eol - line) : (int)strlen(line);
    int w = textWidth(f, line, len);
    int lx = align == ALIGN_CENTER ? x - w / 2 : align == ALIGN_RIGHT ? x - w : x;
    drawLine(f, line, line + len, lx, y + lines * (f.cellH + f.leading));
    if (w > maxW) maxW = w;
    if (!eol) break;
    line = eol + 1;
  }
  if (outH) *outH = (lines + 1) * f.cellH + lines * f.leading;
  return maxW;
}

int drawText(const Font& f, const char* s, int x, int y, int* outH) {
  return drawTextAligned(f, s, x, y, ALIGN_LEFT, outH);
}

void textSize(const Font& f, const char* s, int* w, int* h) {
  int maxW = 0, lines = 0;
  for (const char* line = s;; lines++) {
    const char* eol = strchr(line, '\n');
    int len = eol ? (int)(eol - line) : (int)strlen(line);
    int lw = textWidth(f, line, len);
    if (lw > maxW) maxW = lw;
    if (!eol) break;
    line = eol + 1;
  }
  if (w) *w = maxW;
  if (h) *h = (lines + 1) * f.cellH + lines * f.leading;
}

bool drawTextInRect(const Font& f, const char* s, int x, int y, int w, int h,
                    uint8_t align, int extra, int* usedW, int* usedH) {
  int lineH = f.cellH + f.leading + extra;
  int row = 0, maxW = 0;
  bool cut = false;
  const char* p = s;
  const char* end = s + strlen(s);
  while (p < end) {
    if ((row + 1) * lineH - (f.leading + extra) > h && row > 0) { cut = true; break; }
    // Greedy: take words while they fit; a word longer than the box is split.
    const char* lineEnd = p;
    const char* q = p;
    while (q < end && *q != '\n') {
      const char* wordEnd = q;
      while (wordEnd < end && *wordEnd == ' ') wordEnd++;
      while (wordEnd < end && *wordEnd != ' ' && *wordEnd != '\n') wordEnd++;
      if (textWidth(f, p, (int)(wordEnd - p)) <= w) { lineEnd = q = wordEnd; continue; }
      if (lineEnd == p) {   // the first word alone is too wide: cut it
        const char* c = p;
        while (c < wordEnd) {
          const char* nx = c;
          utf8(nx, wordEnd);
          if (textWidth(f, p, (int)(nx - p)) > w && c > p) break;
          c = nx;
        }
        lineEnd = c;
      }
      break;
    }
    int lw = textWidth(f, p, (int)(lineEnd - p));
    int lx = align == ALIGN_CENTER ? x + (w - lw) / 2 : align == ALIGN_RIGHT ? x + w - lw : x;
    drawLine(f, p, lineEnd, lx, y + row * lineH);
    if (lw > maxW) maxW = lw;
    row++;
    p = lineEnd;
    if (p < end && *p == '\n') p++;
    while (p < end && *p == ' ') p++;
  }
  if (usedW) *usedW = maxW;
  if (usedH) *usedH = row ? row * lineH - (f.leading + extra) : 0;
  return cut;
}

}  // namespace pdg
