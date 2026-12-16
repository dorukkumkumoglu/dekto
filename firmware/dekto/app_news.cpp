// app_news.cpp - BBC News set as a newspaper: a story a page, two to a
// spread, and the wheel turns the page. The story screen has the photo, the
// summary and how long ago it was posted, then the story's own text.
// The data and the radio work are news.cpp's; this file only draws.
//
// There is no top bar (taken off 2026-12-16): the paper has the whole panel
// down to the keys. The spread is a sheet of newsprint lying on the desk (the
// 50% grey shows a few rows above and below it), folded down the middle. A
// page is a folio (the page number, the date on the left page and the section
// on the right) over a hairline, up to five bold headline lines, and a photo
// with space for a left-aligned summary only when the headline leaves room.
// The page a click opens is marked by a black bar under it, on the desk
// below the sheet (the whole page was inverted, then an edge bar, until later
// 2026-12-16); it jumps to the other page, it does not slide. Turning past the right-hand page turns
// the page; past the left-hand one turns it back.
//
// The turn. Each page is drawn once into a buffer of its own (4 KB), so a
// frame of the turn is copies and arithmetic, not type. The leaf that turns is
// a strip of paper hinged at the fold, modelled in 3D: its free edge leads and
// the part near the fold follows, so it curls over; every column of it is
// projected with a little perspective (the leaf grows as it rises, and its
// corners come up off the sheet over the desk), shaded by how far it is turned
// away, and shows the front or the back according to which side faces the
// screen. The page under it gets a soft shadow, dark and narrow while the leaf
// is close and wider and paler as it lifts. A turn takes TURN_MS; while more
// turns are waiting they go at TURN_FAST_MS. The CPU and the panel clock go up
// only while something moves.
//
// The story screen opens on a 400 x 108 photo strip, then the source and age,
// the headline and the summary; once the story's page has arrived its
// paragraphs replace the summary. The wheel scrolls, a line a detent and five
// when turned fast. The layouts were settled on the Mac first
// (firmware/previews/news).
//
// Power follows Weather: what is cached draws at once; the radio comes up only
// when the stories are stale (or a picture is still missing), and goes back
// down on the way out if this screen was what brought it up.
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "power.h"
#include "net.h"
#include "news.h"
#include "news_parse.h"
#include "wallclock.h"
#include "assistant_text.h"
#include <math.h>
#include <time.h>
#if __has_include(<esp_heap_caps.h>)
#include <esp_heap_caps.h>
#define NEWS_PSRAM 1
#endif

namespace {

constexpr int16_t TOP = 0;                      // no top bar
constexpr int16_t VIEW_H = KEYS_SLIM - TOP;
constexpr uint32_t GIVE_UP_MS = 25000;

// The story screen.
constexpr int16_t PITCH = 20;                   // the 2x face's line
constexpr int16_t TEXT_W = SCREEN_W - PAD_X - (SAFE_X + ui::SCROLL_W + 6);   // clear of the thumb
constexpr int16_t SCROLL_STEP = PITCH;
constexpr int16_t PARA_GAP = 10;                // between the story's paragraphs

// The paper.
constexpr int16_t DESK = 4;                     // desk rows above and below the sheet
constexpr int16_t SHEET_Y = TOP + DESK;
constexpr int16_t SHEET_H = VIEW_H - 2 * DESK;
constexpr int16_t PAGE_W = SCREEN_W / 2, SPINE = PAGE_W;
constexpr int16_t PAGE_B = PAGE_W / 8;          // a page's bytes of a framebuffer row
constexpr size_t  PAGE_BYTES = (size_t)PAGE_B * SHEET_H;
constexpr int16_t OUT_M = 12, IN_M = 10;        // margins: the outer edge, the fold
constexpr int16_t COL_W = PAGE_W - OUT_M - IN_M;
constexpr int16_t THUMB_STRIDE = (News::THUMB_W + 7) / 8;
constexpr int16_t HEAD_PITCH = 19, BODY_PITCH = 14;
constexpr int     HEAD_LINES = 5;              // a longer headline is cut; the story has it whole
constexpr int16_t PIC_MIN = 36;                 // a picture any shorter is left out
constexpr int16_t FOOT = 5;                     // white under the last line
static_assert(COL_W == News::THUMB_W, "a picture is the column's width");
static_assert(PAGE_W % 8 == 0, "a page is whole bytes of a row");

// The turn.
// 640 and 300 until 2026-12-16, when the turn felt like it lagged.
constexpr uint32_t TURN_MS = 420, TURN_FAST_MS = 220;
constexpr uint32_t OPEN_MS = 520;               // the folded paper opening (760 until 2026-12-16: not snappy)
constexpr float    CAM = 1500;                  // eye to sheet, px: how much the leaf grows as it rises
constexpr float    LEAD = 0.35f;                // how far the free edge runs ahead of the fold
constexpr float    CURL = 1.7f;                 // >1 puts the bend out toward the free edge
constexpr int      LEAF_SHADE = 11;             // of 16: the leaf turned right away from the light
constexpr float    LIGHT_X = -0.35f, LIGHT_Z = 0.94f;   // the lamp: in front, over the left shoulder

enum Screen : uint8_t { LIST, STORY };
Screen   screen = LIST;
uint8_t  sel = 0;                    // the story picked on the spread
uint8_t  story = 0;                  // the story open
int16_t  scroll = 0, docH = 0;
bool     busy = false;               // waiting on the feed
bool     asked = false;              // News::refresh() has been called for it
bool     owned = false;              // this screen turned the radio on
uint32_t deadline = 0, shownRev = 0;

// The spread. buf[0] and buf[1] are the left and right pages on show,
// buf[2] and buf[3] the spread a turn is bringing in.
uint8_t* buf[4] = {};
int16_t  shown = -1;                 // the spread in buf[0..1]; -1 when none is
uint8_t  hl = 0;                     // the page the selection rests on, 0 left
bool     turning = false, stale = false, moving = false;
bool     opening = false;            // the turn is the paper opening: eased out, off at once
int8_t   turnDir = 0;
uint32_t turnAt = 0, turnMs = TURN_MS;
// The paper goes round (2026-12-16, as everything paged sideways does): past
// the last story is the first again. So which way to turn is the wheel's last
// direction, not which spread number is bigger, and spreads count modulo.
int8_t   wheelDir = 1;
int16_t  spreads() { return (int16_t)((News::count() + 1) / 2); }
int16_t  spreadAt(int16_t s) { const int16_t n = spreads(); return n ? (int16_t)(((s % n) + n) % n) : 0; }

// Up to `maxLines` lines of `t` in the face of size `s`, `pitch` apart; the
// last one ends "..." when more is left. `justify` spreads the words of every
// line but a paragraph's last to the full measure, as a column of newsprint is
// set. Only lines whose top is in [lo, hi) are drawn, and none when `draw` is
// false (measuring). Returns the lines used.
void justified(const char* line, int16_t x, int16_t y, int16_t w, float s) {
  char tmp[120];
  strlcpy(tmp, line, sizeof(tmp));
  char* word[24]; int n = 0; int16_t inked = 0;
  for (char* p = strtok(tmp, " "); p && n < 24; p = strtok(nullptr, " ")) {
    word[n++] = p;
    inked += gfx::textFW(p, s, false);
  }
  int16_t gaps = (int16_t)(n - 1), room = (int16_t)(w - inked);
  // A line with one word, or that would open rivers, stays ragged.
  if (gaps < 1 || room < gaps || room > gaps * 2 * gfx::charW(' ', s, false) + 2) { gfx::textF(x, y, line, s, false, gfx::BLACK); return; }
  int16_t at = x;
  for (int i = 0; i < n; i++) {
    gfx::textF(at, y, word[i], s, false, gfx::BLACK);
    if (i == n - 1) break;
    at += gfx::textFW(word[i], s, false) + room / gaps + (i < room % gaps ? 1 : 0);
  }
}

int setText(const char* t, int16_t x, int16_t y, int16_t w, int maxLines, float s, bool bold,
            int16_t pitch, bool justify, bool draw, int16_t lo, int16_t hi) {
  auto adv = [s, bold](char c) { return gfx::charW(c, s, bold); };
  char line[120]; size_t pos = 0; int n = 0;
  while (t[pos] == ' ') ++pos;
  while (t[pos] && n < maxLines) {
    size_t next = AssistantText::lineW(t, pos, line, sizeof(line) - 1, w, adv);
    if (next == pos) break;
    bool cut = n == maxLines - 1 && t[next];
    if (cut) {
      int16_t dots = gfx::textFW("...", s, bold);
      AssistantText::lineW(t, pos, line, sizeof(line) - 4, w - dots, adv);
      size_t k = strlen(line);
      while (k && (line[k - 1] == ' ' || line[k - 1] == ',' || line[k - 1] == ';' || line[k - 1] == ':')) line[--k] = 0;
      strlcat(line, "...", sizeof(line));
    }
    int16_t ly = (int16_t)(y + n * pitch);
    if (draw && ly >= lo && ly < hi) {
      bool last = !t[next] || t[next - 1] == '\n';
      if (justify && !bold && !cut && !last) justified(line, x, ly, w, s);
      else gfx::textF(x, ly, line, s, bold, gfx::BLACK);
    }
    pos = next; n++;
    while (t[pos] == ' ' || t[pos] == '\n') ++pos;
  }
  return n;
}

// The story screen's 2x text.
int wrap(const char* t, int16_t x, int16_t y, int16_t w, int maxLines, bool bold) {
  return setText(t, x, y, w, maxLines, 2, bold, PITCH, false, true, TOP - PITCH + 1, KEYS_SLIM);
}

// A 1-bit picture packed like the framebuffer, at any x, inside the clip.
void blit(const uint8_t* bits, int16_t x, int16_t y, int16_t w, int16_t h, int16_t stride) {
  int16_t c0, c1;
  gfx::getClip(c0, c1);
  if (x == 0 && w == SCREEN_W) {             // the photo: whole rows, copied
    for (int16_t r = 0; r < h; r++) {
      int16_t yy = y + r;
      if (yy < c0 || yy >= c1 || yy < 0 || yy >= SCREEN_H) continue;
      memcpy(Display::fb[yy], bits + r * stride, Display::STRIDE);
      Display::markRows(yy, yy);
    }
    return;
  }
  for (int16_t r = 0; r < h; r++)
    for (int16_t c = 0; c < w; c++)
      gfx::pixel(x + c, y + r, (bits[r * stride + (c >> 3)] >> (c & 7)) & 1 ? gfx::WHITE : gfx::BLACK);
}

// Waiting for a picture: the 25% grey in a hairline frame.
void placeholder(int16_t x, int16_t y, int16_t w, int16_t h) {
  gfx::fillRect(x, y, w, h, gfx::WHITE);
  gfx::gray25(x, y, w, h);
  gfx::rect(x, y, w, h, gfx::BLACK);
}

// ------------------------------------------------------------------ radio
// Brings the radio up for this screen if nothing else has it up.
void needNet() {
  if (Net::access() != Net::DISCONNECTED) return;
  owned = owned || !Net::radioUp();
  Net::joinBest();
}

void startRefresh() {
  if (busy || Net::needsSetup()) return;
  busy = true; asked = false;
  deadline = millis() + GIVE_UP_MS;
  needNet();
}

// ------------------------------------------------------------------ pages
bool havePages() {
  if (buf[0]) return true;
  for (auto& b : buf) {
#ifdef NEWS_PSRAM
    b = (uint8_t*)heap_caps_malloc(PAGE_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    if (!b) b = (uint8_t*)malloc(PAGE_BYTES);
    if (!b) return false;
  }
  return true;
}

void grabPage(uint8_t side, uint8_t* b) {
  for (int16_t r = 0; r < SHEET_H; r++) memcpy(b + r * PAGE_B, &Display::fb[SHEET_Y + r][side * PAGE_B], PAGE_B);
}
void putPage(uint8_t side, const uint8_t* b) {
  for (int16_t r = 0; r < SHEET_H; r++) memcpy(&Display::fb[SHEET_Y + r][side * PAGE_B], b + r * PAGE_B, PAGE_B);
}

// Page i of the paper (story i) on `side`, into `out`. Past the last story is
// the back page.
void drawPage(uint8_t i, uint8_t side, uint8_t* out, const uint8_t* thumbnail) {
  const int16_t x0 = side * PAGE_W, tx = x0 + (side ? IN_M : OUT_M);
  const int16_t foot = SHEET_Y + SHEET_H - FOOT;
  gfx::clipRows(SHEET_Y, SHEET_Y + SHEET_H);
  gfx::fillRect(x0, SHEET_Y, PAGE_W, SHEET_H, gfx::WHITE);
  int16_t y = SHEET_Y + 5;
  char num[6], left[20];
  snprintf(num, sizeof(num), "%u", (unsigned)(i + 1));
  Clock::dateStr(left, sizeof(left));
  if (!left[0]) strlcpy(left, "BBC News", sizeof(left));
  if (side == 0) { gfx::text(tx, y, num, 1, gfx::BLACK); gfx::textRight(tx + COL_W, y, left, 1, gfx::BLACK); }
  else           { gfx::text(tx, y, "World", 1, gfx::BLACK); gfx::textRight(tx + COL_W, y, num, 1, gfx::BLACK); }
  gfx::hline(tx, y + 12, COL_W, gfx::BLACK);
  y += 18;
  if (i >= News::count()) {
    gfx::textBCenter(tx + COL_W / 2, SHEET_Y + SHEET_H / 2 - 7, "That's all", 2, gfx::BLACK);
    gfx::textCenter(tx + COL_W / 2, SHEET_Y + SHEET_H / 2 + 16, "Hold Open for the latest", 1, gfx::BLACK);
  } else {
    // Headline first. Spend spare space on a photo and only then a summary.
    const char* sum = News::summary(i);
    int n = setText(News::title(i), tx, 0, COL_W, HEAD_LINES, 2, true, HEAD_PITCH, false, false, 0, 0);
    int16_t head = (int16_t)((n - 1) * HEAD_PITCH + 14);
    int16_t keep = sum[0] && n <= 3 ? (int16_t)(BODY_PITCH + 10 + 6) : 0;
    if (News::hasPicture(i)) {
      int16_t h = (int16_t)(foot - y - 7 - head - keep);
      if (h > News::THUMB_H) h = News::THUMB_H;
      if (h >= PIC_MIN) {
        if (thumbnail) blit(thumbnail + (News::THUMB_H - h) / 2 * THUMB_STRIDE, tx, y, News::THUMB_W, h, THUMB_STRIDE);
        else placeholder(tx, y, COL_W, h);
        y += h + 7;
      }
    }
    setText(News::title(i), tx, y, COL_W, HEAD_LINES, 2, true, HEAD_PITCH, false, true, SHEET_Y, foot);
    y += head + 6;
    int lines = (foot - 10 - y) / BODY_PITCH + 1;
    if (sum[0] && lines >= 2 && n < HEAD_LINES) setText(sum, tx, y, COL_W, lines, 1, false, BODY_PITCH, false, true, SHEET_Y, foot);
  }
  gfx::noClip();
  grabPage(side, out);
}

// Spread `sp` into buffers `at` and `at + 1`.
const uint8_t* drawnThumb[4] = {};
uint32_t spreadGen = 0;
void drawSpread(int16_t sp, uint8_t at) {
  spreadGen = News::generation();
  for (uint8_t side=0; side<2; ++side) {
    uint8_t i=(uint8_t)(sp*2+side), slot=at+side;
    drawnThumb[slot] = News::thumb(i);
    drawPage(i, side, buf[slot], drawnThumb[slot]);
  }
}
bool spreadChanged() {
  return spreadGen!=News::generation() || drawnThumb[0]!=News::thumb(shown*2) ||
         drawnThumb[1]!=News::thumb(shown*2+1);
}

// The desk around the sheet, and the fold.
void desk() {
  gfx::gray50(0, TOP, SCREEN_W, DESK);
  gfx::gray50(0, SHEET_Y + SHEET_H, SCREEN_W, DESK);
}
void fold() {
  gfx::darken(SPINE - 4, SHEET_Y, 4, SHEET_H, 25);
  gfx::darken(SPINE + 1, SHEET_Y, 3, SHEET_H, 25);
  gfx::vline(SPINE, SHEET_Y, SHEET_H, gfx::BLACK);
}

// The spread at rest, with the selection on it.
void present() {
  desk();
  putPage(0, buf[0]);
  putPage(1, buf[1]);
  fold();
  // The selection: a black bar under its page, filling the desk's rows there,
  // stopping a pixel short of the fold.
  gfx::fillRect(hl ? SPINE + 1 : 0, SHEET_Y + SHEET_H, PAGE_W - 1, DESK, gfx::BLACK);
  Display::markRows(TOP, KEYS_SLIM - 1);
}

// ------------------------------------------------------------------ the turn
// A 4x4 ordered dither: shade in 16 steps, steady from frame to frame.
constexpr uint8_t BAYER[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };

inline void ink(int16_t x, int16_t y, bool white) {
  uint8_t& b = Display::fb[y][x >> 3];
  uint8_t m = (uint8_t)(1u << (x & 7));
  if (white) b |= m; else b &= (uint8_t)~m;
}

// Shadow on the page under the leaf: columns [x0, x1), darkest at `from`.
void shadow(int16_t from, int16_t to, float level) {
  int16_t a = from < to ? from : to, b = from < to ? to : from;
  float w = (float)(b - a);
  if (w < 1 || level < 0.5f) return;
  for (int16_t x = a; x < b; x++) {
    if (x < 0 || x >= SCREEN_W) continue;
    float q = 1 - fabsf((float)(x - from)) / w;
    int lv = (int)(level * q * q + 0.5f);
    if (lv <= 0) continue;
    for (int16_t y = SHEET_Y; y < SHEET_Y + SHEET_H; y++)
      if (BAYER[y & 3][x & 3] < lv) ink(x, y, false);
  }
}

float smooth01(float x) { x = x < 0 ? 0 : x > 1 ? 1 : x; return x * x * (3 - 2 * x); }
// The opening's: moving from the first frame, settling gently (as Notes' turn).
float easeOut01(float x) { x = x < 0 ? 0 : x > 1 ? 1 : x; const float u = 1 - x; return 1 - u * u; }

// One frame of the turn, `t` from 0 to 1.
void drawTurn(float t) {
  // `front` is the face that is up while the leaf lies on the right, `back`
  // the one up once it lies on the left.
  const uint8_t *baseL, *baseR, *front, *back;
  if (turnDir > 0) { baseL = buf[0]; baseR = buf[3]; front = buf[1]; back = buf[2]; }
  else             { baseL = buf[2]; baseR = buf[1]; front = buf[3]; back = buf[0]; }

  // The leaf's angle off the right-hand page: the free edge's and the fold's.
  float (*ease)(float) = opening ? easeOut01 : smooth01;
  float e = ease(t * (1 + LEAD)), f = ease(t * (1 + LEAD) - LEAD);
  if (turnDir < 0) { e = 1 - e; f = 1 - f; }
  const float aE = (float)M_PI * e, aF = (float)M_PI * f;

  // Walk the leaf out from the fold, half a pixel at a time, to where each
  // step lands on the screen.
  constexpr int SS = 2, N = PAGE_W * SS;
  static float sx[N + 1], sz[N + 1], sa[N];
  float X = 0, Z = 0, xmin = SPINE, xmax = SPINE, zmax = 0;
  sx[0] = SPINE; sz[0] = 0;
  for (int i = 1; i <= N; i++) {
    float a = aF + (aE - aF) * powf((i - 0.5f) / N, CURL);
    sa[i - 1] = a;
    X += cosf(a) / SS; Z += sinf(a) / SS;
    sx[i] = SPINE + X * CAM / (CAM - Z); sz[i] = Z;
    if (sx[i] < xmin) xmin = sx[i];
    if (sx[i] > xmax) xmax = sx[i];
    if (Z > zmax) zmax = Z;
  }

  desk();
  putPage(0, baseL);
  putPage(1, baseR);
  fold();
  // The shadow falls just past the leaf: tight and dark while it is near the
  // page, wide and soft once it stands up.
  float lift = zmax < 8 ? zmax / 8 : 1;
  float sw = 3 + zmax * 0.22f, sl = lift * (11 - zmax * 0.03f);
  if (xmax > SPINE + 1) shadow((int16_t)xmax, (int16_t)(xmax + sw), sl);
  if (xmin < SPINE - 1) shadow((int16_t)xmin, (int16_t)(xmin - sw), sl);

  // The leaf, a column at a time. Where it curls over itself the nearer part
  // wins: every column keeps the height of what it drew last.
  static float zb[SCREEN_W];
  for (auto& z : zb) z = -1;
  const float cy = SHEET_H * 0.5f;
  for (int i = 0; i < N; i++) {
    float x0 = sx[i], x1 = sx[i + 1], dx = x1 - x0;
    float z = (sz[i] + sz[i + 1]) * 0.5f, k = CAM / (CAM - z);
    bool up = dx >= 0;                        // the front faces the screen
    const uint8_t* src = up ? front : back;
    int16_t s = (int16_t)(i / SS);
    int16_t u = up ? s : (int16_t)(PAGE_W - 1 - s);
    // Lit by how squarely the face that shows meets the lamp.
    float nx = -sinf(sa[i]), nz = cosf(sa[i]);
    if (!up) { nx = -nx; nz = -nz; }
    float lit = nx * LIGHT_X + nz * LIGHT_Z;
    if (lit < 0) lit = 0;
    if (lit > LIGHT_Z) lit = LIGHT_Z;
    int lv = (int)(LEAF_SHADE * powf(1 - lit / LIGHT_Z, 1.4f) + 0.5f);
    bool edge = i >= N - SS;                  // its free edge, drawn as a line
    float half = cy * k;
    int16_t top = (int16_t)ceilf(cy - half), bot = (int16_t)floorf(cy + half - 0.01f);
    bool topEdge = top >= -DESK, botEdge = bot < SHEET_H + DESK;
    if (top < -DESK) top = -DESK;
    if (bot > SHEET_H + DESK - 1) bot = SHEET_H + DESK - 1;
    int16_t a = (int16_t)floorf(x0 < x1 ? x0 : x1), b = (int16_t)floorf(x0 < x1 ? x1 : x0);
    for (int16_t x = a; x <= b; x++) {
      if (x < 0 || x >= SCREEN_W || z < zb[x]) continue;
      zb[x] = z;
      // The page row under each screen row, a step of 1/k at a time: no
      // divide per pixel.
      const float ik = 1 / k;
      float vf = cy + (top + 0.5f - cy) * ik;
      for (int16_t y = top; y <= bot; y++, vf += ik) {
        int16_t v = (int16_t)vf;
        if (v < 0) v = 0;
        if (v >= SHEET_H) v = SHEET_H - 1;
        bool w = (src[v * PAGE_B + (u >> 3)] >> (u & 7)) & 1;
        int16_t sy = (int16_t)(SHEET_Y + y);
        if (w && BAYER[sy & 3][x & 3] < lv) w = false;
        if (edge || (y == top && topEdge) || (y == bot && botEdge)) w = false;
        ink(x, sy, w);
      }
    }
  }
  Display::markRows(TOP, KEYS_SLIM - 1);
}

// Full speed while the paper moves; back down the moment it rests: the
// animations' fast mode (it was 240 MHz and the panel at 4 MHz until
// 2026-12-15).
void motionPower(bool on) {
  if (on == moving) return;
  moving = on;
  Display::animate(on);
}

// The paper's front (2026-12-16): what shows while it lies folded shut on the
// right, before it opens. A masthead between rules, the date, and the lead
// story's picture and headline.
void drawCover(uint8_t* out) {
  const int16_t tx = PAGE_W + IN_M, cx = tx + COL_W / 2;
  gfx::clipRows(SHEET_Y, SHEET_Y + SHEET_H);
  gfx::fillRect(PAGE_W, SHEET_Y, PAGE_W, SHEET_H, gfx::WHITE);
  int16_t y = SHEET_Y + 7;
  const char* mast = "The World";
  const uint8_t ms = gfx::textBW(mast, 3) <= COL_W ? 3 : 2;
  gfx::fillRect(tx, y, COL_W, 2, gfx::BLACK);
  gfx::hline(tx, y + 4, COL_W, gfx::BLACK);
  y += 10;
  gfx::textBCenter(cx, y, mast, ms, gfx::BLACK);
  y += ms * 7 + 10;
  gfx::hline(tx, y, COL_W, gfx::BLACK);
  char date[20];
  Clock::dateStr(date, sizeof(date));
  gfx::textCenter(cx, y + 4, date[0] ? date : "BBC News", 1, gfx::BLACK);
  y += 17;
  gfx::fillRect(tx, y, COL_W, 2, gfx::BLACK);
  y += 7;
  if (News::count()) {
    const uint8_t* th = News::thumb(0);
    int16_t h = (int16_t)(SHEET_Y + SHEET_H - FOOT - y - 2 * PITCH - 2);
    if (h > News::THUMB_H) h = News::THUMB_H;
    if (News::hasPicture(0) && h >= PIC_MIN) {
      if (th) blit(th + (News::THUMB_H - h) / 2 * THUMB_STRIDE, tx, y, News::THUMB_W, h, THUMB_STRIDE);
      else placeholder(tx, y, COL_W, h);
      y += h + 6;
    }
    wrap(News::title(0), tx, y, COL_W, 2, true);
  }
  gfx::noClip();
  grabPage(1, out);
}

// Whenever the pages first show on a visit (opening News, or the news coming
// in on an empty screen), the paper opens (2026-12-16): it lies folded shut
// on the right, its front up and the desk bare on the left, and its front
// swings over to the left the way a turn forward does, page 1 landing there
// and page 2 open under it. (It lay on the left and opened rightward at
// first; the user wanted it this way round.)
void openPaper() {
  sel = 0; hl = 0;
  drawSpread(0, 2);                           // where it opens to
  gfx::gray50(0, SHEET_Y, PAGE_W, SHEET_H);
  grabPage(0, buf[0]);                        // bare desk on the left
  drawCover(buf[1]);                          // the front, on the right
  drawnThumb[0] = drawnThumb[1] = nullptr;
  shown = spreadAt(-1);                       // a turn forward from the last lands on 0
  wheelDir = 1;
  News::focus(0);
  motionPower(true);
  turning = true; opening = true; turnDir = 1; turnAt = millis(); turnMs = OPEN_MS;
  drawTurn(0);
}

// The turn's end: the spread it brought in is the one on show.
void land() {
  if (!turning) return;
  for (uint8_t k = 0; k < 2; k++) {
    uint8_t* t = buf[k]; buf[k] = buf[k + 2]; buf[k + 2] = t;
    const uint8_t* thumb = drawnThumb[k];
    drawnThumb[k] = drawnThumb[k+2]; drawnThumb[k+2] = thumb;
  }
  shown = spreadAt((int16_t)(shown + turnDir));
  turning = opening = false;
}

void stopMotion() {
  land();                                     // land it where it was going
  motionPower(false);
}

// Moves the paper toward the selection, a frame at a time: turns until the
// selection's spread is open, then puts the selection on its page.
void motion(uint32_t now) {
  if (screen != LIST || shown < 0 || !News::have()) return;
  bool redraw = false;
  if (turning) {
    // `now` can be older than turnAt: a turn started earlier in this same
    // tick (the news coming in opens the paper) stamps millis() after its
    // pages are drawn. Unsigned, that read as a turn long over, and the
    // opening landed at once on the device (2026-12-16).
    const int32_t since = (int32_t)(now - turnAt);
    const uint32_t ms = since > 0 ? (uint32_t)since : 0;
    if (ms < turnMs) { drawTurn((float)ms / (float)turnMs); return; }
    land();                                   // still fast: another turn may follow at once
    hl = turnDir > 0 ? 0 : 1;
    if (stale) { stale = false; drawSpread(shown, 0); }
    redraw = true;
  }
  int16_t want = sel / 2;
  if (want != shown) {
    const int8_t dir = wheelDir;
    const int16_t steps = spreadAt((int16_t)((want - shown) * dir));   // turns to go, this way
    // Fast before the new pages are set: their type is most of a turn's first
    // frame, and it used to be set at the idle clock, which read as lag.
    motionPower(true);
    drawSpread(spreadAt((int16_t)(shown + dir)), 2);
    turning = true; turnDir = dir; turnAt = millis();
    turnMs = steps > 1 ? TURN_FAST_MS : TURN_MS;
    drawTurn(0);
    return;
  }
  uint8_t side = sel & 1;
  if (side != hl) { hl = side; redraw = true; }
  if (redraw) present();
  motionPower(false);
}

void drawEmpty() {
  gfx::fillRect(0, TOP, SCREEN_W, VIEW_H, gfx::WHITE);
  const char* line = Net::state()!=Net::ONLINE ? Net::offlineMessage() : busy ? "Getting the news"
                   : News::failed() ? "Could not get the news"
                   : "No news yet";
  gfx::textBCenter(SCREEN_W / 2, TOP + VIEW_H / 2 - 7, line, 2, gfx::BLACK);
}

// The spread with the selection on it, from scratch.
void drawList() {
  stopMotion();
  const bool wasEmpty = shown < 0;
  if (!News::have() || !havePages()) { shown = -1; drawEmpty(); return; }
  if (wasEmpty) { openPaper(); return; }
  if (sel >= News::count()) sel = (uint8_t)(News::count() - 1);
  shown = sel / 2;
  hl = sel & 1;
  drawSpread(shown, 0);
  News::focus((uint8_t)(shown * 2));
  present();
}

void listKeys() {
  const char* action = News::have() ? "Open" : Net::needsSetup() ? "Network" : busy ? nullptr : "Retry";
  ui::keys(action, "Back", "Desktop", News::have() ? "Refresh" : nullptr);
}
void enterList() {
  screen = LIST;
  gfx::clear(gfx::WHITE);
  drawList();
  listKeys();
}

// ------------------------------------------------------------------ story
// Lays the story out from `scroll` and returns the height of all of it.
int16_t drawStoryBody() {
  gfx::clipRows(TOP, KEYS_SLIM);
  gfx::fillRect(0, TOP, SCREEN_W, VIEW_H, gfx::WHITE);
  int16_t y = TOP - scroll;
  News::Photo ph = News::photoState(story);
  if (News::hasPicture(story) && ph != News::PHOTO_FAILED) {
    const uint8_t* p = News::photo(story);
    if (p) blit(p, 0, y, News::PHOTO_W, News::PHOTO_H, Display::STRIDE);
    else placeholder(-1, y, SCREEN_W + 2, News::PHOTO_H);
    y += News::PHOTO_H;
    gfx::fillRect(0, y, SCREEN_W, 2, gfx::BLACK);
    y += 2;
  }
  y += 7;
  char meta[48] = "BBC News", when[24];
  NewsParse::ago(Clock::valid() ? (uint32_t)time(nullptr) : 0, News::published(story), when, sizeof(when));
  if (when[0]) { strlcat(meta, ", ", sizeof(meta)); strlcat(meta, when, sizeof(meta)); }
  gfx::text(PAD_X, y, meta, 1, gfx::BLACK);
  y += 16;
  y += (int16_t)(wrap(News::title(story), PAD_X, y, TEXT_W, 5, true) * PITCH + 8);
  const char* body = News::text(story);
  if (body) {
    // A paragraph at a time; the ones far below the view are measured, not drawn.
    static char para[2048];
    for (const char* p = body; *p; ) {
      const char* nl = strchr(p, '\n');
      size_t k = nl ? (size_t)(nl - p) : strlen(p);
      if (k >= sizeof(para)) k = sizeof(para) - 1;
      memcpy(para, p, k); para[k] = 0;
      y += (int16_t)(wrap(para, PAD_X, y, TEXT_W, 99, false) * PITCH + PARA_GAP);
      p = nl ? nl + 1 : p + k;
    }
    y -= PARA_GAP;
  } else {
    y += (int16_t)(wrap(News::summary(story), PAD_X, y, TEXT_W, 14, false) * PITCH);
    if (News::textState(story) == News::TEXT_LOADING) {
      y += 8;
      gfx::text(PAD_X, y, "Getting the whole story...", 1, gfx::BLACK);
      y += 10;
    }
  }
  int16_t h = (int16_t)(y + scroll - TOP + 8);
  gfx::noClip();
  gfx::fillRect(SCREEN_W - SAFE_X - ui::SCROLL_W - 3, TOP, SAFE_X + ui::SCROLL_W + 3, VIEW_H, gfx::WHITE);
  ui::scrollMark(SCREEN_W - SAFE_X - ui::SCROLL_W, TOP, VIEW_H, (float)scroll, (float)VIEW_H, (float)h);
  return h;
}

uint32_t storyGen = 0;
char storyLink[NewsParse::URL_CAP] = {};
News::Photo seenPhoto = News::PHOTO_NONE;
News::Text seenText = News::TEXT_NONE;
void drawStory() {
  seenPhoto = News::photoState(story);
  seenText = News::textState(story);
  docH = drawStoryBody();
  if (scroll && scroll + VIEW_H > docH) {
    scroll = docH > VIEW_H ? docH - VIEW_H : 0;
    docH = drawStoryBody();
  }
}

void openStory(uint8_t i) {
  stopMotion();
  screen = STORY;
  story = i; scroll = 0;
  storyGen = News::generation();
  strlcpy(storyLink, News::link(i), sizeof(storyLink));
  News::wantPhoto(i);
  News::wantText(i);
  if ((News::photoState(i) != News::PHOTO_READY && News::hasPicture(i)) ||
      News::textState(i) == News::TEXT_LOADING) needNet();
  gfx::clear(gfx::WHITE);
  drawStory();
  ui::keys("Next", "List", "Desktop");
}

// ------------------------------------------------------------------ app
void enter() {
  busy = false; asked = false;
  // Whether a refresh is under way is settled first, so the first frame
  // already says "Getting the news" rather than "No news yet".
  if (News::fetching()) { busy = true; asked = true; deadline = millis() + GIVE_UP_MS; }
  else if (!News::fresh()) startRefresh();
  if (screen == STORY && storyGen == News::generation() && story < News::count()) {
    int16_t previous = scroll;
    openStory(story);
    if (previous) { scroll=previous; drawStory(); }
  }
  else {
    shown = -1;                               // nothing on show yet: the paper opens again
    enterList();
  }
  shownRev = News::revision();
}

void leave() {
  stopMotion();
  News::stop();
  busy = false;
  if (owned) Net::radioOff();               // ours, and nothing else was using it
  owned = false;
}

bool event(const Event& e) {
  if (screen == STORY) {
    switch (e.type) {
      case EV_ENC: {
        int16_t maxScroll = docH > VIEW_H ? (int16_t)(docH - VIEW_H) : 0;
        // A whole story is a few thousand pixels: a fast turn moves by
        // five lines a detent, so the end is a few flicks away.
        int16_t v = e.v, step = (int16_t)(SCROLL_STEP * (v > 2 || v < -2 ? 5 : 1));
        int16_t next = (int16_t)(scroll + v * step);
        if (next < 0) next = 0;
        if (next > maxScroll) next = maxScroll;
        if (next == scroll) return true;
        scroll = next;
        Buzzer::sfx(SFX_TICK);
        drawStory();
        return true;
      }
      case EV_SELECT: case EV_SELECT_LONG: {
        uint8_t n = News::count();
        if (!n) return true;
        Buzzer::sfx(SFX_SELECT);
        sel = (uint8_t)((story + 1) % n);
        openStory(sel);
        return true;
      }
      case EV_BACK:
        Buzzer::sfx(SFX_BACK);
        sel = story;
        enterList();
        return true;
      default: return false;
    }
  }
  switch (e.type) {
    case EV_ENC: {
      uint8_t n = News::count();
      if (!n || shown < 0) return true;
      const int16_t to = (int16_t)(((sel + e.v) % n + n) % n);
      if (to == sel) { Buzzer::sfx(SFX_DENY); return true; }   // one story: nowhere to go
      sel = (uint8_t)to;
      wheelDir = e.v > 0 ? 1 : -1;
      News::focus((uint8_t)(sel & ~1u));
      Buzzer::sfx(SFX_TICK);
      motion(millis());
      return true;
    }
    case EV_SELECT:
      if (!News::have()) {
        if (Net::needsSetup()) OS::open(&app_wifi);
        else { startRefresh(); drawList(); listKeys(); }
        return true;
      }
      Buzzer::sfx(SFX_SELECT);
      openStory(sel);
      return true;
    case EV_SELECT_LONG:
      if (busy) return true;
      if (Net::needsSetup()) { OS::open(&app_wifi); return true; }
      Buzzer::sfx(SFX_SELECT);
      startRefresh();
      if (!News::have()) drawList();
      return true;
    default: return false;
  }
}

void tick(uint32_t now) {
  if (busy) {
    if (!asked && Net::state() == Net::ONLINE) {
      asked = News::refresh();
      if (!asked) { busy=false; Buzzer::sfx(SFX_DENY, CAT_ALERT); if (screen==LIST) { drawList(); listKeys(); } }
    }
    else if (asked && !News::fetching()) {
      busy = false;
      if (!News::have() || News::failed()) Buzzer::sfx(SFX_DENY, CAT_ALERT);
      if (screen == LIST) {
        if (News::have() && !News::failed()) sel = 0;
        listKeys();
        drawList();
        shownRev = News::revision();
      }
    } else if (!asked && (Net::needsSetup() || Net::state()==Net::FAILED || (int32_t)(now - deadline) >= 0)) {   // no network, or it never came
      busy = false;
      Buzzer::sfx(SFX_DENY, CAT_ALERT);
      if (screen == LIST) { drawList(); listKeys(); }
    }
  }
  if (News::revision() != shownRev) {
    shownRev = News::revision();
    if (screen == STORY) {
      if (storyGen != News::generation()) {
        uint8_t i=0;
        while (i<News::count() && (!storyLink[0] || strcmp(News::link(i),storyLink))) ++i;
        if (i==News::count()) { sel=0; enterList(); }
        else { sel=i; openStory(i); }
      } else if (seenPhoto!=News::photoState(story) || seenText!=News::textState(story)) drawStory();
    }
    else if (turning) stale = true;           // redrawn when it lands
    else if (shown < 0) drawList();
    else if (spreadChanged()) { drawSpread(shown, 0); present(); }
  }
  if (screen == LIST) motion(now);
}

}  // namespace

// Every 20 ms: the turn's frames come from tick, and between them it costs a compare.
const App app_news = { "News", iconNews, enter, leave, event, tick, 20 };
