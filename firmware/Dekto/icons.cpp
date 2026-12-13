#include "icons.h"

// All coordinates below are on the icon's own 32x32 grid. IS is pixels per
// grid unit, set on entry to each icon; the macros do the multiplication, so
// the artwork reads as graph paper at any size.
static int16_t IX, IY, IS;

#define BEGIN(a, b, sc)  IX = (a); IY = (b); IS = (sc); \
                         gfx::fillRect(IX, IY, ICON_UNITS * IS, ICON_UNITS * IS, gfx::WHITE)
#define R(a,b,w,h)     gfx::fillRect(IX+(a)*IS, IY+(b)*IS, (w)*IS, (h)*IS, gfx::BLACK)
#define W(a,b,w,h)     gfx::fillRect(IX+(a)*IS, IY+(b)*IS, (w)*IS, (h)*IS, gfx::WHITE)
#define O(a,b,w,h)     gfx::frame(IX+(a)*IS, IY+(b)*IS, (w)*IS, (h)*IS, IS, gfx::BLACK)
#define RO(a,b,w,h,r)  gfx::roundRect(IX+(a)*IS, IY+(b)*IS, (w)*IS, (h)*IS, (r)*IS, gfx::BLACK); \
                       gfx::roundRect(IX+(a)*IS+1, IY+(b)*IS+1, (w)*IS-2, (h)*IS-2, (r)*IS-1, gfx::BLACK)
#define RF(a,b,w,h,r)  gfx::fillRoundRect(IX+(a)*IS, IY+(b)*IS, (w)*IS, (h)*IS, (r)*IS, gfx::BLACK)
#define G50(a,b,w,h)   gfx::gray50(IX+(a)*IS, IY+(b)*IS, (w)*IS, (h)*IS, (uint8_t)IS)
#define G25(a,b,w,h)   gfx::gray25(IX+(a)*IS, IY+(b)*IS, (w)*IS, (h)*IS, (uint8_t)IS)
#define P(a,b)         R(a,b,1,1)
#define CIR(a,b,r)     gfx::circle(IX+(a)*IS, IY+(b)*IS, (r)*IS, gfx::BLACK); \
                       gfx::circle(IX+(a)*IS, IY+(b)*IS, (r)*IS-1, gfx::BLACK)
#define DISC(a,b,r)    gfx::fillCircle(IX+(a)*IS, IY+(b)*IS, (r)*IS, gfx::BLACK)
#define WDISC(a,b,r)   gfx::fillCircle(IX+(a)*IS, IY+(b)*IS, (r)*IS, gfx::WHITE)

// A thick line on the unit grid: Bresenham would give a one-pixel hairline
// that disappears at 2x, so segments are drawn as a run of unit blocks.
static void thick(int16_t x0, int16_t y0, int16_t x1, int16_t y1) {
  int16_t dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
  int16_t dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
  int16_t err = dx + dy;
  for (;;) {
    gfx::fillRect(IX + x0 * IS, IY + y0 * IS, IS, IS, gfx::BLACK);
    if (x0 == x1 && y0 == y1) break;
    int32_t e2 = (int32_t)err * 2;
    if (e2 >= dy) { err += dy; x0 += sx; }
    if (e2 <= dx) { err += dx; y0 += sy; }
  }
}
#define L(a,b,c,d) thick((a),(b),(c),(d))

// The Macintosh itself, for the machine's own about box. If one icon has to be
// quoted directly from 1984, it is this one.
// A speech balloon, drawn as the object Balloon Help used rather than the
// three-dot glyph a modern chat app would use. The old icon was raw gfx calls
// on the pixel grid, skipped BEGIN, and so neither cleared its cell nor scaled
// on the 32x32 unit grid the rest of the set is drawn on.
void iconAssistant(int16_t x, int16_t y, int16_t s) {
  BEGIN(x, y, s);
  RO(2, 2, 28, 20, 4);          // double-stroked outline, same weight as System
  // The tail is part of the balloon's outline, not a separate mark.
  L(9, 21, 7, 29); L(7, 29, 16, 21);
  W(9, 20, 7, 2);               // open the seam where the tail meets the body
  R(7, 10, 4, 4); R(14, 10, 4, 4); R(21, 10, 4, 4);   // the pause before it answers
}

// A pad of paper bound across the top, the way the Note Pad desk accessory
// drew its page, with a second sheet behind and the bottom corner turned up.
void iconNotes(int16_t x, int16_t y, int16_t s) {
  BEGIN(x, y, s);
  O(8, 5, 20, 25);              // the sheet underneath
  W(5, 2, 20, 26);
  O(5, 2, 20, 26);
  R(5, 2, 20, 5);               // binding
  W(8, 4, 2, 2); W(12, 4, 2, 2); W(16, 4, 2, 2); W(20, 4, 2, 2);
  R(8, 11, 14, 1); R(8, 15, 14, 1); R(8, 19, 14, 1); R(8, 23, 8, 1);
  W(21, 24, 4, 4);              // the dog-ear: cut the corner, then fold it
  L(20, 27, 24, 23);
  L(20, 23, 24, 23); L(20, 23, 20, 27);
}

void iconSystem(int16_t x, int16_t y, int16_t s) {
  BEGIN(x, y, s);
  RO(3, 0, 26, 29, 3);
  O(6, 3, 20, 16);            // screen bezel
  G25(7, 4, 18, 14);
  W(8, 5, 16, 12);
  R(11, 8, 2, 2); R(19, 8, 2, 2);                 // eyes
  L(11, 12, 13, 14); L(13, 14, 18, 14); L(18, 14, 20, 12);   // smile
  R(9, 22, 14, 2);            // floppy slot
  R(7, 26, 18, 1);
  R(2, 29, 28, 2);            // foot
}

// An S-piece and a square, the two shapes that read as Tetris at any size.
void iconTetris(int16_t x, int16_t y, int16_t s) {
  BEGIN(x, y, s);
  static const int8_t CELLS[][2] = {
    {8,1},{15,1},{1,8},{8,8},{18,10},{25,10},{18,17},{25,17},{8,22},{15,22},{22,22}
  };
  for (uint8_t i = 0; i < sizeof(CELLS)/sizeof(CELLS[0]); i++) {
    int8_t a = CELLS[i][0], b = CELLS[i][1];
    O(a, b, 7, 7);
    if (i & 1) G50(a + 1, b + 1, 5, 5);
    else       R(a + 1, b + 1, 5, 5);
  }
}

// A twin-bell alarm clock: the hammer between the bells, ten past ten on
// the face, and the two feet it stands on.
void iconClock(int16_t x, int16_t y, int16_t s) {
  BEGIN(x, y, s);
  DISC(7, 7, 5); DISC(25, 7, 5);       // bells
  R(15, 1, 3, 3);                      // hammer
  L(8, 27, 5, 31); L(24, 27, 27, 31);  // feet
  WDISC(16, 17, 12);
  CIR(16, 17, 12);
  P(16, 8); P(16, 26); P(7, 17); P(25, 17);
  L(16, 17, 11, 13);                   // hour
  L(16, 17, 22, 12);                   // minute
  DISC(16, 17, 1);
}

void iconMetronome(int16_t x, int16_t y, int16_t s) {
  BEGIN(x, y, s);
  L(16, 1, 4, 26);
  L(16, 1, 27, 26);
  L(4, 26, 27, 26);
  O(2, 26, 28, 5);
  G25(6, 20, 19, 5);
  L(16, 25, 24, 4);           // pendulum
  O(21, 9, 6, 4);
  W(22, 10, 4, 2);
  for (uint8_t i = 0; i < 4; i++) P(13 - i, 22 - i * 4);
}

void iconSound(int16_t x, int16_t y, int16_t s) {
  BEGIN(x, y, s);
  R(3, 13, 5, 7);             // throat
  for (int16_t d = 0; d <= 7; d++) R(8 + d, 13 - d, 1, 7 + d * 2);   // flare
  L(21, 11, 23, 14); L(23, 14, 23, 18); L(23, 18, 21, 21);
  L(26, 7, 29, 13);  L(29, 13, 29, 19); L(29, 19, 26, 25);
}

// A broadcast mast, not the three-arc glyph every modern OS uses. The glyph is
// a symbol and reads as nothing at 32x32 in one bit; a lattice tower with the
// signal coming off it is an object, which is what a System icon was.
void iconWiFi(int16_t x, int16_t y, int16_t s) {
  BEGIN(x, y, s);
  DISC(16, 7, 2);                             // the emitter
  L(13, 11, 10, 27); L(19, 11, 22, 27);       // legs
  L(13, 15, 19, 15); L(12, 20, 20, 20); L(11, 25, 21, 25);   // rungs
  R(9, 27, 15, 2);
  O(7, 29, 19, 2);                            // base plate
  G25(10, 29, 13, 1);
  L(11, 4, 9, 7);   L(9, 7, 11, 10);          // near arcs
  L(21, 4, 23, 7);  L(23, 7, 21, 10);
  L(7, 1, 4, 7);    L(4, 7, 7, 13);           // far arcs
  L(25, 1, 28, 7);  L(28, 7, 25, 13);
}

// ------------------------------------------------------------------ weather
// The cloud is a solid silhouette rather than an outline. An outlined cloud is
// three overlapping circles whose outlines cross each other's bodies, which at
// 32 units is a smudge; filled, it reads instantly at any size and is closer to
// what a System icon actually did with a shape this small.
static void cloudSolid() {
  DISC(12, 18, 5);
  DISC(19, 16, 6);
  DISC(25, 19, 4);
  R(12, 18, 14, 6);
}

// Same shape one unit larger in white, so anything drawn behind the cloud gets
// a keyline instead of merging into it.
static void cloudHalo() {
  WDISC(12, 18, 6);
  WDISC(19, 16, 7);
  WDISC(25, 19, 5);
  W(11, 17, 16, 8);
}

static void sunAt(int8_t cx, int8_t cy, int8_t r) {
  DISC(cx, cy, r);
  L(cx, cy - r - 4, cx, cy - r - 2);
  L(cx, cy + r + 2, cx, cy + r + 4);
  L(cx - r - 4, cy, cx - r - 2, cy);
  L(cx + r + 2, cy, cx + r + 4, cy);
  L(cx - r - 3, cy - r - 3, cx - r - 2, cy - r - 2);
  L(cx + r + 2, cy + r + 2, cx + r + 3, cy + r + 3);
  L(cx + r + 2, cy - r - 2, cx + r + 3, cy - r - 3);
  L(cx - r - 3, cy + r + 3, cx - r - 2, cy + r + 2);
}

static void drops(bool slanted) {
  for (int8_t i = 0; i < 3; i++) {
    int8_t dx = (int8_t)(11 + i * 6);
    if (slanted) L(dx + 1, 26, dx - 1, 30);
    else { R(dx, 26, 1, 2); R(dx, 29, 1, 2); }
  }
}

void iconWeather(int16_t x, int16_t y, int16_t s) {
  BEGIN(x, y, s);
  sunAt(11, 10, 5);
  cloudHalo();
  cloudSolid();
}

// A newspaper, a second page showing behind it: the masthead in black, a
// photo in the 50% grey, and columns of type ruled in.
void iconNews(int16_t x, int16_t y, int16_t s) {
  BEGIN(x, y, s);
  O(6, 2, 24, 26);              // the page behind
  W(2, 5, 24, 26);
  O(2, 5, 24, 26);
  R(5, 8, 18, 3);               // masthead
  R(5, 13, 18, 1);
  O(5, 15, 9, 8);               // the photo
  G50(6, 16, 7, 6);
  R(16, 15, 7, 1); R(16, 18, 7, 1); R(16, 21, 7, 1);
  R(5, 25, 7, 1); R(16, 25, 7, 1);
  R(5, 28, 7, 1); R(16, 28, 7, 1);
}

void wxIcon(uint8_t cond, int16_t x, int16_t y, int16_t s) {
  BEGIN(x, y, s);
  switch (cond) {
    case 0:                                   // CLEAR
      sunAt(16, 16, 8);
      break;
    case 1:                                   // PARTLY
      sunAt(10, 9, 5);
      cloudHalo();
      cloudSolid();
      break;
    case 3:                                   // FOG
      for (int8_t i = 0; i < 4; i++) R(4 + (i & 1) * 3, 9 + i * 5, 22, 3);
      break;
    case 4:                                   // DRIZZLE
      cloudSolid();
      drops(false);
      break;
    case 5:                                   // RAIN
      cloudSolid();
      drops(true);
      break;
    case 6:                                   // SHOWER
      // Sun behind it. Without this a shower is pixel-identical to rain, and
      // the difference is the one a person actually acts on.
      sunAt(10, 9, 5);
      cloudHalo();
      cloudSolid();
      drops(true);
      break;
    case 7:                                   // SNOW
      cloudSolid();
      for (int8_t i = 0; i < 3; i++) {
        int8_t dx = (int8_t)(11 + i * 6);
        L(dx - 2, 28, dx + 2, 28);
        L(dx, 26, dx, 30);
        L(dx - 1, 27, dx + 1, 29);
        L(dx - 1, 29, dx + 1, 27);
      }
      break;
    case 8:                                   // STORM
      cloudSolid();
      // Drawn a unit row at a time. A bolt made of thick() strokes closes up
      // into a blob at this size; stacking rows keeps the zigzag legible.
      R(18, 25, 3, 1);
      R(17, 26, 3, 1);
      R(16, 27, 3, 1);
      R(15, 28, 6, 1);                        // the flash
      R(17, 29, 3, 1);
      R(16, 30, 3, 1);
      R(15, 31, 3, 1);
      break;
    default:                                  // CLOUD
      cloudSolid();
      break;
  }
}

void iconSettings(int16_t x, int16_t y, int16_t s) {
  BEGIN(x, y, s);
  RO(2, 2, 28, 28, 3);
  O(6, 6, 20, 9);
  G50(7, 7, 18, 7);
  R(6, 20, 20, 1);            // slider track
  O(12, 17, 6, 8);            // knob
  W(13, 18, 4, 6);
  R(14, 19, 2, 4);
  for (uint8_t i = 0; i < 3; i++) O(6 + i * 7, 25, 4, 3);
  R(6, 25, 4, 3);
}

// The Moon is Our Friend: the Earth with the game's googly eyes, and the Moon
// as a crescent out on its orbit, the dots showing the way round.
void iconMoon(int16_t x, int16_t y, int16_t s) {
  BEGIN(x, y, s);
  CIR(13, 19, 11);
  G50(5, 23, 4, 3); G50(14, 25, 6, 3); G50(19, 21, 3, 2);   // continents
  CIR(8, 16, 4); R(8, 16, 2, 2);                            // googly eyes
  CIR(18, 16, 4); R(18, 16, 2, 2);
  DISC(25, 7, 5);
  WDISC(23, 6, 4);                                          // crescent
  P(29, 14); P(30, 18); P(29, 22); P(27, 26); P(24, 29);    // orbit
  P(17, 3); P(13, 4);
}

#undef R
#undef W
#undef O
#undef RO
#undef RF
#undef G50
#undef G25
#undef P
#undef CIR
#undef DISC
#undef WDISC
#undef L
#undef BEGIN
