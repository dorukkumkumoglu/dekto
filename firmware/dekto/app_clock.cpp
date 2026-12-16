// app_clock.cpp - the time, as big as the panel allows, the alarm, a
// stopwatch, a timer and reminders.
//
// Five pages, and the wheel turns between them: the clock, the alarm, the
// stopwatch, the timer, then reminders. The app always opens on the digital
// clock (or the page the Assistant asked for, or the one it was on when a ring
// screen came over it); switch 1 flips the face to analog and back while you
// are in it.
//
// The alarm page shows the one daily alarm (alarm.h). Switch 1 turns it on
// and off; hold 1 sets the time: the wheel sets the hours, 1 moves on to the
// minutes, 1 again saves and turns it on, 2 cancels. The minutes go by one a
// detent, and by five, on the fives, when the wheel is spun. The stopwatch is the old Stopwatch app, moved in:
// switch 1 runs and stops it, hold 1 takes a lap while it runs and zeroes it
// when stopped. The wheel used to do that last job, but here it turns pages.
//
// A stopwatch left running keeps running when you turn back to the clock or
// leave the app; it counts from millis(), so only deep sleep stops it.
//
// The timer page is set like the alarm: hold 1, the wheel sets the minutes
// (0 to 99), 1, the wheel sets the seconds, 1 starts it. 1 pauses and
// resumes; hold 1 resets it. It counts on the RTC timer (timer.h), so it keeps
// going through deep sleep and wakes the device to ring.
//
// The reminders page shows one reminder at a time, soonest first: when, and
// what. 1 goes to the next, hold 1 deletes the one shown (asked first: 1
// deletes, 2 or the wheel keeps it). They are set by asking the Assistant;
// with none, hold 1 opens it listening.
//
// The analog face repaints once a second for its second hand, over its dial
// kept from the first paint; the digital one is a flip clock whose changed
// cards flip each second. Left untouched for 20 s
// the clock goes full screen: the key bar goes, and the first touch brings it
// back without doing anything else.
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "settings.h"
#include "input.h"
#include "wallclock.h"
#include "alarm.h"
#include "timer.h"
#include "remind.h"
#include "ring.h"
#include "assistant_text.h"
#include <math.h>

namespace {

enum : uint8_t { P_CLOCK = CLOCK_FACE, P_ALARM = CLOCK_ALARM, P_WATCH = CLOCK_WATCH, P_TIMER = CLOCK_TIMER,
                 P_REMIND = CLOCK_REMIND, NPAGES };

// ------------------------------------------------------------------ analog
// A rectangular station clock, after the double-sided platform clocks, with
// the case taken away: the face is the whole panel above the key bar, or the
// whole panel once the clock goes full screen. Numerals in the bold hours face
// (gfx::textDial, 39 px figures) sit on their hour's ray where it meets an
// inner rounded rectangle (toOval), close to the panel's edge; nothing else marks the face. On
// a rectangle that wide the rays for 11, 12 and 1 (and 5, 6, 7) land within
// about 50 px of each other, and numerals there crowd the 12 and the 6 and
// tip the face off balance, so 1, 5, 7 and 11 are block batons along the ray.
// The hands are Swiss station-clock blocks, slightly tapered, with a short
// tail. The hour hand is plain grey and the minute hand solid black, so the two read apart where they cross, and it lies on top of the
// minute hand (both 2026-12-15). Over both, a thin second hand; the minute
// hand steps once a minute, as on the platform.
// Numerals, in from the panel edge. For part of 2026-12-15 the face had an
// oval border (an outline, then a black dial) and they sat at 38 and 15.
constexpr int16_t NUM_IN_X = 26, NUM_IN_Y = 6;
constexpr int16_t FULL_PAD_B = 3;                            // full screen: 3 px more under the 6 (2026-12-13)
constexpr float   BATON_L = 24, BATON_HALF = 3.5f;           // the 1, 5, 7, 11 blocks
constexpr uint32_t FULL_MS = 20000;                          // untouched this long: full screen
// Every big readout here sets its colon this much further from the figures
// either side than the face does.
constexpr int16_t COLON = 4;

// ------------------------------------------------------------------ digital
// A flip clock (2026-12-15): the hours and the minutes each on a black card,
// white figures split across the middle by the hinge, the seconds on a small
// card under the minutes and the date beside it (a rounded case and grey
// cards were tried on 2026-12-15 and taken out). Under each card the plates
// stacked behind it show, and the cards are shaded as if lit from above. Each card centres its own
// number by its ink, as a printed flap does: there is no colon to line up
// with. A clock nobody set shows blank cards.
// A card that changes flips:
// the old top half folds down over the hinge, showing the new top behind it,
// then the new bottom half drops over the old one, quicker as it goes, the
// way a flap falls. The flap greys as it turns edge-on.
constexpr uint8_t FLIP_S = 12;                // the big cards' 84 px figures
constexpr uint8_t FLIP_SEC_S = 5;             // the seconds card's 35 px figures
constexpr float   DATE = 4;                   // the date, in the 36 px regular
constexpr int16_t CARD_PAD_X = 12, CARD_PAD_Y = 14, CARD_R = 10, CARD_GAP = 14;
constexpr int16_t SEC_PAD_X = 7, SEC_PAD_Y = 8, SEC_R = 6;
constexpr int16_t HINGE = 2, HINGE_SEC = 1;   // the white split across a card (up to 4 and back, 2026-12-15)
constexpr int16_t ROW_GAP = 8;                // the big cards' last plate to the line under them
// The plates behind a card: three, each showing PLATE px under the one in
// front (a 1 px white gap and the rest black), PLATE_SEC under the seconds.
constexpr int16_t PLATES = 3, PLATE = 5, PLATE_SEC = 3;
// The cards' shading: the top half goes from black at its top edge to
// SHADE_TOP of white at the hinge; the bottom half is plain black (lit from
// above and the other way round for part of 2026-12-15). 4x4 ordered
// dither; black stays round the figures.
constexpr float SHADE_TOP = 0.30f;
constexpr uint32_t FLIP_MS = 300;
// The way in, analog (and bands): each hand starts a short way behind its
// time and comes round eased in and out, each at its own speed: turns back
// and ms. SWEEP_MS is the longest.
constexpr float    SW_HR_TURN = 1.0f / 12, SW_MN_TURN = 0.25f, SW_SC_TURN = 1.0f / 3;
constexpr uint32_t SW_HR_MS = 900, SW_MN_MS = 700, SW_SC_MS = 500;
constexpr uint32_t SWEEP_MS = 900;
// The flip clock's way in (2026-12-15): every card flips over twice, from
// two numbers before its own through the one before to the time, one flip
// running straight into the next, on the hands' own curve and times: one in-out cubic per
// card, the hours over SW_HR_MS, the minutes SW_MN_MS, the seconds SW_SC_MS,
// all starting together. The ease is on what the eye follows, the flap's
// edge, which travels from the card's top to its bottom at the eased pace.
// (Eased on the flap's angle instead, the edge, at the cosine of it, barely
// moved at the start and end of a flip: two eased flips of 300 ms stood
// still between them, and one curve over both sat still for its first
// quarter. It has also counted down, been 3 to 10 quick flaps, flipped
// twice through any numbers, and flipped once.) Each face between needs a
// buffer of its own (bufC); without it, it flips once.
constexpr uint8_t  REVEAL_FLIPS = 2;
constexpr uint32_t REVEAL_MS[3] = { SW_HR_MS, SW_MN_MS, SW_SC_MS };
// The ways in and the page slide redraw much of the screen every frame: they
// run under Display::animate (a boosted CPU, a faster panel, faster ticks).

// ------------------------------------------------------------------ stopwatch
constexpr uint8_t DIGITS = 8;         // MM:SS.CC
constexpr uint8_t SCALE  = 8;         // the 80 px numerals, 56 px figures
constexpr uint8_t LAPS   = 8;         // the latest eight, in two columns of four
constexpr uint8_t LAP_ROWS = 4;
constexpr int16_t LAP_H  = 21;
constexpr int16_t LAP_COL_GAP = 40;  // between the two columns of laps
constexpr int16_t TIME_Y = CONTENT_Y + 12;
constexpr int16_t LAP_Y  = TIME_Y + 7 * SCALE + 12;
static_assert(LAP_Y + LAP_ROWS * LAP_H <= KEYS_TOP - 2, "the laps clear the key bar");

uint8_t  page = P_CLOCK;
uint8_t  nextPage = P_CLOCK;          // where the next visit opens (clockShowPage)
int32_t  shownSec = -2;
bool     full = false;                // clock page with the key bar hidden
uint32_t touchedAt;
char     shownCards[3][3];            // hours, minutes, seconds as on the cards
bool     flipping = false;
uint32_t flipAt = 0;
uint8_t  flipMask = 0;                // which cards are flipping
// The way in (2026-12-15): each time a clock face is opened (the app, a
// switch of face, or the wheel onto it) the flip clock's cards flip over
// from blank and the analog hands sweep round from twelve. `intro` asks for
// it on the next drawClock; a repaint (full screen, midnight) has none.
bool     intro = false;
// The wheel's page change slides the whole screen sideways, the new page in
// after the old, carrying a little past and back once (2026-12-15). bufA holds the old screen, bufB the new.
bool     sliding = false;
uint32_t slideAt = 0;
int8_t   slideDir = 1;
bool     slideBar = false;            // both pages have the top bar: its rule and shadow stay put
bool     bandsFace = false;           // the third face (not clockDigital): the turning bands
bool     sweeping = false;
uint32_t sweepAt = 0;
float    sweepMs = 1e9f;              // ms into the way in (large: done)
bool     revealing = false;           // the flip clock's way in is on (revealFrame)
uint32_t revealAt = 0;
uint8_t  revealFlips = 0;
uint8_t* revealFaces[REVEAL_FLIPS + 1];   // the numbers before, then the time
uint32_t flipDur = 300;               // this flip's length

char     shownWatch[DIGITS + 1];
uint32_t startedAt, elapsed;          // ms
bool     running;
uint32_t laps[LAPS];
uint8_t  lapCount;

// ------------------------------------------------------------------ alarm
constexpr uint8_t AL_SCALE = 12;      // the 120 px numerals, 84 px figures
constexpr int16_t AL_TIME_Y = CONTENT_Y + 22;
constexpr int16_t AL_LINE_Y = AL_TIME_Y + 7 * AL_SCALE + 26;
constexpr uint32_t AL_FAST_MS = 90;   // detents closer than this are a spin
constexpr int16_t AL_MARGIN = 10;     // the setting highlight, out from the figures' ink
enum : uint8_t { E_NONE, E_HOURS, E_MINUTES };
uint8_t  editing = E_NONE;
uint16_t editMin;                     // the time being set
uint32_t lastDetentAt;
char     shownStatus[40];
uint16_t shownBarMin = 0xFFFE;        // the time in the bar's left corner

// ------------------------------------------------------------------ timer
// Set with the alarm's `editing`: E_HOURS is the minutes field here, E_MINUTES
// the seconds.
uint16_t tmMin, tmSec;                // the length being set
char     shownTimer[6];               // the figures as drawn, for textDiff
uint8_t  shownTmState = 0xFF;

// ------------------------------------------------------------------ reminders
constexpr uint8_t RM_SCALE = 8;       // the stopwatch's 56 px figures
constexpr int16_t RM_TIME_Y = CONTENT_Y + 12;
constexpr int16_t RM_TEXT_Y = RM_TIME_Y + 7 * RM_SCALE + 18;
constexpr uint8_t RM_LINE_CAP = 80;
uint8_t  rmSel = 0;                   // the one shown
bool     rmAsk = false;               // "delete it?" is up

// ------------------------------------------------------------------ clock
int16_t faceH() { return full ? SCREEN_H : KEYS_SLIM - 2; }

// How far along a ray from the centre a superellipse of half-size w x h lies:
// |x/w|^4 + |y/h|^4 = 1, a rectangle with well rounded corners. The numerals
// sit on it, so on the taller full-screen face the 10, 2, 4 and 8 stay in
// from the corners, as on the windowed one.
float toOval(float s, float c, float w, float h) {
  float a = s / w, b = c / h;
  a *= a; b *= b;
  return 1.0f / sqrtf(sqrtf(a * a + b * b));
}

// A convex polygon, filled by scanline at pixel centres. GREY fills with the
// 50% pattern; SHADE adds the 50% pattern's ink and clears nothing, so it
// darkens what is under it (a shadow).
// SHADE_LIGHT adds 25%: the plain grey hour hand's shadow, which at 50%
// could not be told from the hand.
constexpr uint8_t GREY = 3, SHADE = 4, SHADE_LIGHT = 5;
void fillPoly(const float* xs, const float* ys, uint8_t n, uint8_t col) {
  float y0 = ys[0], y1 = ys[0];
  for (uint8_t i = 1; i < n; i++) { if (ys[i] < y0) y0 = ys[i]; if (ys[i] > y1) y1 = ys[i]; }
  for (int16_t y = (int16_t)ceilf(y0 - 0.5f); y <= (int16_t)floorf(y1 - 0.5f); y++) {
    float yc = y + 0.5f, lo = 1e9f, hi = -1e9f;
    for (uint8_t i = 0; i < n; i++) {
      uint8_t j = (uint8_t)((i + 1) % n);
      if ((ys[i] <= yc) == (ys[j] <= yc)) continue;
      float x = xs[i] + (yc - ys[i]) * (xs[j] - xs[i]) / (ys[j] - ys[i]);
      if (x < lo) lo = x;
      if (x > hi) hi = x;
    }
    // No edge crossed (a corner exactly on this row's centre): nothing here.
    // Without this the 1e9 sentinels overflow int16 and draw a full-width line.
    if (hi < lo) continue;
    int16_t a = (int16_t)ceilf(lo - 0.5f), b = (int16_t)floorf(hi - 0.5f);
    if (b < a) continue;
    if (col == GREY) gfx::gray50(a, y, b - a + 1, 1);
    else if (col == SHADE) gfx::darken(a, y, b - a + 1, 1, 50);
    else if (col == SHADE_LIGHT) gfx::darken(a, y, b - a + 1, 1, 25);
    else gfx::hline(a, y, b - a + 1, col);
  }
}

// A block along a ray from (cx, cy): from u0 to u1 along it, `h0` px either
// side at u0 narrowing to `h1` at u1. `grow` widens it every way (the halo).
// Solid and sampled at pixel centres: a 1-bit edge cannot be smoothed (a
// dithered fringe only roughens it), but a solid block keeps a steady width
// at every angle, where an outlined hand's thin walls break up.
// `round` rounds its corners, as a share of the block's half-width there
// (grown or shrunk with it, so a halo stays parallel to the edge):
// ROUND_ENDS (1) makes each end a half circle, 0 leaves them square. Each
// corner is a quarter circle of ARC points, 2026-12-15.
constexpr uint8_t ARC = 7;
constexpr float ROUND_ENDS = 1.0f;
// The two big hands' corners: half their half-width (they were half circles
// for part of 2026-12-15).
constexpr float HAND_ROUND = 0.5f;
void block(float cx, float cy, float dx, float dy, float u0, float u1, float h0, float h1, float grow,
           uint8_t col, float round = 0) {
  const float a0 = u0 - grow, a1 = u1 + grow, w0 = h0 + grow, w1 = h1 + grow;
  float r0 = round * w0, r1 = round * w1;
  if (r0 + r1 > a1 - a0) { float k = (a1 - a0) / (r0 + r1); r0 *= k; r1 *= k; }
  float U[4 * ARC], V[4 * ARC];
  uint8_t n = 0;
  if (r0 < 0.5f || r1 < 0.5f) {
    const float CU[4] = { a0, a1, a1, a0 }, CV[4] = { -w0, -w1, w1, w0 };
    for (; n < 4; n++) { U[n] = CU[n]; V[n] = CV[n]; }
  } else {
    // Corner centres, inset by their radius, in order round the block; each
    // arc turns a quarter from where the last one ended. At full radius the
    // two corners of an end share a centre on the axis: a half circle.
    const float R[4] = { r0, r1, r1, r0 };
    const float CU[4] = { a0 + r0, a1 - r1, a1 - r1, a0 + r0 };
    const float CV[4] = { -w0 + r0, -w1 + r1, w1 - r1, w0 - r0 };
    for (uint8_t c = 0; c < 4; c++)
      for (uint8_t k = 0; k < ARC; k++) {
        float t = 3.1415927f * (1.0f + 0.5f * c + 0.5f * k / (ARC - 1));
        U[n] = CU[c] + R[c] * cosf(t);
        V[n] = CV[c] + R[c] * sinf(t);
        n++;
      }
  }
  float xs[4 * ARC], ys[4 * ARC];
  for (uint8_t i = 0; i < n; i++) {
    xs[i] = cx + U[i] * dx - V[i] * dy;
    ys[i] = cy + U[i] * dy + V[i] * dx;
  }
  fillPoly(xs, ys, n, col);
}

// The dial's colour and its numerals' and hands' (white and black; reversed
// for part of 2026-12-15).
constexpr uint8_t DIAL = gfx::WHITE, INK = gfx::BLACK;

// A hand: cut out of a 2 px halo in the dial's colour first, so it reads over
// the numerals and the other hand, then the block itself, from `tail` behind
// the pivot.
// The halo starts HALO_FROM out: at the pivot the two hands simply merge, so
// the minute hand's halo never cuts the hour hand's tail off.
constexpr float HALO_FROM = 14;
// `round`: how round its corners are (see block). `body`: its colour, INK or
// GREY (the hour hand, plain grey with no outline since later 2026-12-15).
// `halo` and `haloFrom` default to the two big hands'.
void hand(float cx, float cy, float turns, float len, float tail, float hBase, float hTip,
          float round, uint8_t body = INK, float halo = 2, float haloFrom = HALO_FROM) {
  float a = turns * 6.2831853f, dx = sinf(a), dy = -cosf(a);
  float hFrom = hBase + (hTip - hBase) * (haloFrom + tail) / (len + tail);
  block(cx, cy, dx, dy, haloFrom, len, hFrom, hTip, halo, DIAL, round);
  block(cx, cy, dx, dy, -tail, len, hBase, hTip, 0, body, round);
}
// The big hands' shadow: the hand's shape, HAND_SHADOW px down and to the
// right like the numerals' sides, in 50% that only darkens (2026-12-15).
constexpr float HAND_SHADOW = 4;
void handShadow(float cx, float cy, float turns, float len, float tail, float hBase, float hTip,
                uint8_t col = SHADE) {
  float a = turns * 6.2831853f, dx = sinf(a), dy = -cosf(a);
  block(cx + HAND_SHADOW, cy + HAND_SHADOW, dx, dy, -tail, len, hBase, hTip, 0, col, HAND_ROUND);
}
// The second hand: 2 px, long enough to reach into the numerals like the
// minute hand, and a longer tail. Its 1 px halo starts where the big hands'
// do, so at the pivot all three simply merge.
constexpr float SEC_HALF = 1.0f, SEC_TAIL = 26;

void corners() { ui::keys("Bands", "Back", "Desktop"); }

// Two whole-face buffers, taken while Clock is open and given back when it
// leaves: the analog face keeps its dial in `bufA` so the second hand's
// repaint does not draw the numerals again, and the flip clock keeps
// the face before (`bufA`) and after (`bufB`) a flip. Without them (no
// memory) the dial is drawn every second and the cards change without
// flipping.
constexpr size_t FACE_BYTES = (size_t)SCREEN_H * (SCREEN_W / 8);
uint8_t* bufA = nullptr;
uint8_t* bufB = nullptr;
uint8_t* bufC = nullptr;   // the flip clock's way in: its middle face
bool haveDial = false;
void takeFace(uint8_t* to) { for (int16_t y = 0; y < faceH(); y++) memcpy(to + y * (SCREEN_W / 8), Display::fb[y], SCREEN_W / 8); }
void putFace(const uint8_t* from) {
  for (int16_t y = 0; y < faceH(); y++) memcpy(Display::fb[y], from + y * (SCREEN_W / 8), SCREEN_W / 8);
  Display::markRows(0, faceH() - 1);
}

// How far along a part of the way in that takes `ms` is, eased in and out
// (cubic): 0 at the start, 1 done.
// In and out, cubic: the ways in all run on this.
float inOutCubic(float p) {
  if (p < 0.5f) return 4 * p * p * p;
  const float q = -2 * p + 2;
  return 1 - q * q * q / 2;
}
float sweepEase(uint32_t ms) { return inOutCubic(fminf(1.0f, sweepMs / ms)); }

void paintFace(int32_t sec, bool fresh) {
  // Full screen, the face stops FULL_PAD_B short of the panel's foot. The
  // numerals hang from the top, so only the bottom half moves up.
  const int16_t H = full ? (int16_t)(SCREEN_H - FULL_PAD_B) : faceH(), CX = SCREEN_W / 2, CY = H / 2;
  // The centre as a fraction: an odd height puts it between two rows, and
  // rounding it to one would move the bottom numerals a pixel too far.
  const float CYF = H / 2.0f;
  const int16_t CAP = gfx::textDialCap();
  const float RW = SCREEN_W / 2.0f - NUM_IN_X, RH = H / 2.0f - NUM_IN_Y - CAP / 2.0f;   // numeral centres
  if (!fresh && haveDial && bufA) putFace(bufA);
  else {
    gfx::fillRect(0, 0, SCREEN_W, faceH(), DIAL);

    for (uint8_t h = 0; h < 12; h++) {
      float a = h * 0.5235988f, s = sinf(a), c = -cosf(a), t = toOval(s, c, RW, RH);
      char num[3];
      snprintf(num, sizeof(num), "%u", (unsigned)(h ? h : 12));
      int16_t w = gfx::textDialW(num);
      int16_t nx = CX + (int16_t)lroundf(s * t), ny = CY + (int16_t)lroundf(c * t + (CYF - CY));
      if (h == 1 || h == 5 || h == 7 || h == 11) {
        // A block on the ray, its middle where the numeral's would be.
        block(CX + s * t, CYF + c * t, s, c, -BATON_L / 2, BATON_L / 2, BATON_HALF, BATON_HALF, 0, INK,
              ROUND_ENDS);
        continue;
      }
      // Plain (they stood up off the face for part of 2026-12-15).
      gfx::textDial(nx - w / 2, ny - CAP / 2, num, INK);
    }
    if (bufA) { takeFace(bufA); haveDial = true; }
  }

  if (sec < 0) {
    // A clock nobody set should say so rather than show a confident 12:00.
    // NOT_SET_DY lower than the face's middle (5 px, 2026-12-15).
    constexpr int16_t NOT_SET_DY = 5;
    const int16_t ny = CY + NOT_SET_DY;
    gfx::fillRect(CX - 90, ny - 30, 180, 56, DIAL);
    gfx::textBCenter(CX, ny - 24, "Not set", 3, INK);
    gfx::textCenter(CX, ny + 6, "Connect WiFi for time", 1, INK);
    return;
  }
  // The hour hand moves on with each minute, the minute hand steps on the
  // minute, the second hand on the second.
  int32_t m = sec / 60;
  float hr = (m % 720) / 720.0f, mn = (m % 60) / 60.0f, sc = (sec % 60) / 60.0f;
  // On the way in each comes round to the time from a little behind it.
  hr -= (1 - sweepEase(SW_HR_MS)) * SW_HR_TURN;
  mn -= (1 - sweepEase(SW_MN_MS)) * SW_MN_TURN;
  sc -= (1 - sweepEase(SW_SC_MS)) * SW_SC_TURN;
  // Swiss proportions: the hour hand short and broad, the minute hand long,
  // reaching into the numerals at 12 and 6 over its halo; both a little
  // narrower at the tip.
  // The hour hand lies over the minute hand, its halo cutting it where they
  // cross (2026-12-15); the second hand over both.
  // Each big hand over its shadow; the hour hand's falls on the minute hand.
  handShadow(CX, CYF, mn, RH - 6, 20, 5.5f, 4.5f);
  hand(CX, CYF, mn, RH - 6, 20, 5.5f, 4.5f, HAND_ROUND);
  handShadow(CX, CYF, hr, RH * 0.66f, 16, 7.5f, 6, SHADE_LIGHT);
  hand(CX, CYF, hr, RH * 0.66f, 16, 7.5f, 6, HAND_ROUND, GREY);
  hand(CX, CYF, sc, RH - 2, SEC_TAIL, SEC_HALF, SEC_HALF, 0, INK, 1);
}

// ------------------------------------------------------------------ bands
// The third face (2026-12-15): two concentric bands of a wheel far bigger
// than the panel, its centre BAND_CY below it, so only their tops show,
// arching down at the sides. The outer one carries the hours 00-23 in white
// on black, the inner, touching it, the minutes 00-59 in black on white with
// a figure every 5 minutes and a tick every minute (and the half minute,
// for a while: ten to a figure was too many); the
// figures lie along the bands, turned with them. The bands turn under a fixed
// BAND_LINE px line at the middle, the hours with the minute and the minutes
// with the second. The wheel is small enough to curve hard and its bands
// wide, its centre far enough down that only its top shows. (At first the
// centre was above the panel, then the wheel was larger with narrow bands;
// the figures were upright and the index a pair of pointers.)
constexpr float   MN_R = 285, MN_W = 35;                    // minutes: centre radius, half width
constexpr float   HR_W = 45, HR_R = MN_R + MN_W + HR_W;     // hours, on the minutes' outer edge
constexpr float   BAND_CY = 24 + HR_R + HR_W;               // the hours' top 24 px down at the middle
constexpr uint8_t HR_S = 6, MN_S = 5;                       // their figures, 42 and 35 px
constexpr uint8_t MN_EVERY = 5;                             // a minute figure every 5
// The line was 6 px and ran 18 px past both edges until 2026-12-16; now 4 px,
// and 2 px less above the hours.
constexpr int16_t BAND_LINE = 4, BAND_OVERHANG = 18, BAND_OVERHANG_TOP = 16;
constexpr float   SPIN_HR = 2, SPIN_MN = 6;                 // labels each turns through on the way in
constexpr int16_t LABEL_W = 88, LABEL_H = 52;               // the most a figure pair takes, upright
constexpr size_t  LABEL_BYTES = (LABEL_W / 8) * LABEL_H;
constexpr uint8_t LABEL_MAX = FACE_BYTES / LABEL_BYTES;     // masks bufB holds (20)
static_assert(LABEL_MAX >= 20, "room for every label on screen");

// A ring between radii r0 and r1 about (cx, cy), by rows at pixel centres.
void ring(float cx, float cy, float r0, float r1, uint8_t col) {
  const int16_t yEnd = faceH();
  for (int16_t y = 0; y < yEnd; y++) {
    const float dy = y + 0.5f - cy;
    if (fabsf(dy) >= r1) continue;
    const float wo = sqrtf(r1 * r1 - dy * dy);
    const int16_t l0 = (int16_t)lroundf(cx - wo), r1x = (int16_t)lroundf(cx + wo);
    if (fabsf(dy) >= r0) { gfx::hline(l0, y, r1x - l0, col); continue; }
    const float wi = sqrtf(r0 * r0 - dy * dy);
    const int16_t l1 = (int16_t)lroundf(cx - wi), r0x = (int16_t)lroundf(cx + wi);
    gfx::hline(l0, y, l1 - l0, col);
    gfx::hline(r0x, y, r1x - r0x, col);
  }
}

// The figures' masks, kept in bufB between frames (set = ink): which label
// each slot holds (hours 0-23, minutes 100-159; 0xFF empty) and its size.
// A label is drawn upright in the panel's corner and read back once, when it
// first comes on; after that only its place and angle change.
uint8_t  slotId[LABEL_MAX];
uint8_t  slotW[LABEL_MAX], slotH[LABEL_MAX];
bool     slotUsed[LABEL_MAX];
bool     slotsValid = false;

// Where the masks are: bufB, or bufA while a slide holds the new page in
// bufB (see slideFrame).
uint8_t* slotBase = nullptr;
uint8_t* masksAt() { return slotBase ? slotBase : bufB; }
uint8_t* slotMask(uint8_t i) { return masksAt() + i * LABEL_BYTES; }
// The face drawn this many px off centre: the slide's overshoot.
int16_t  bandsDX = 0;

// The slot holding label `id`, read in now if it is not held (into a slot
// nobody has used this frame). 0xFF without one.
uint8_t labelSlot(uint8_t id, const char* t, uint8_t s) {
  for (uint8_t i = 0; i < LABEL_MAX; i++)
    if (slotId[i] == id) { slotUsed[i] = true; return i; }
  uint8_t i = 0;
  while (i < LABEL_MAX && slotUsed[i]) i++;
  if (i == LABEL_MAX) return 0xFF;
  int16_t w = gfx::textDiffW(t, s), h = 7 * s;
  if (w > LABEL_W) w = LABEL_W;
  if (h > LABEL_H) h = LABEL_H;
  gfx::fillRect(0, 0, LABEL_W, LABEL_H, gfx::WHITE);
  char prev[3] = { 0, 0, 0 };
  gfx::textDiff(0, 0, t, prev, 2, s, gfx::BLACK, gfx::NONE);
  uint8_t* m = slotMask(i);
  memset(m, 0, LABEL_BYTES);
  for (int16_t y = 0; y < h; y++)
    for (int16_t x = 0; x < w; x++)
      if (!((Display::fb[y][x >> 3] >> (x & 7)) & 1)) m[y * (LABEL_W / 8) + (x >> 3)] |= (uint8_t)(1u << (x & 7));
  slotId[i] = id; slotW[i] = (uint8_t)w; slotH[i] = (uint8_t)h; slotUsed[i] = true;
  return i;
}

struct Label { float x, y, a; uint8_t slot, ink; };

// A held label drawn turned: lying along the band, its top away from the
// wheel's centre. Each screen pixel near it looks back into the mask, the
// look-up stepped along in 16.16 fixed point.
void drawLabel(const Label& l) {
  const uint8_t* m = slotMask(l.slot);
  const int16_t w = slotW[l.slot], h = slotH[l.slot];
  const float rx = -sinf(l.a), ry = cosf(l.a);      // the label's right, on screen
  const float dx = -cosf(l.a), dy = -sinf(l.a);     // its down: toward the centre
  const int16_t e = (int16_t)ceilf(sqrtf((float)(w * w + h * h)) / 2) + 1;
  const int16_t cx = (int16_t)floorf(l.x), cy = (int16_t)floorf(l.y);
  const int16_t H = faceH();
  const int32_t sU = (int32_t)lroundf(rx * 65536), sV = (int32_t)lroundf(dx * 65536);
  for (int16_t py = cy - e; py <= cy + e; py++) {
    if (py < 0 || py >= H) continue;
    int16_t px = cx - e;
    if (px < 0) px = 0;
    int16_t pEnd = cx + e;
    if (pEnd >= SCREEN_W) pEnd = SCREEN_W - 1;
    const float ox = px + 0.5f - l.x, oy = py + 0.5f - l.y;
    int32_t u = (int32_t)lroundf((ox * rx + oy * ry + w / 2.0f) * 65536);
    int32_t v = (int32_t)lroundf((ox * dx + oy * dy + h / 2.0f) * 65536);
    uint8_t* row = Display::fb[py];
    for (; px <= pEnd; px++, u += sU, v += sV) {
      if (u < 0 || v < 0) continue;
      const int32_t iu = u >> 16, iv = v >> 16;
      if (iu >= w || iv >= h) continue;
      if (!((m[iv * (LABEL_W / 8) + (iu >> 3)] >> (iu & 7)) & 1)) continue;
      const uint8_t bit = (uint8_t)(1u << (px & 7));
      if (l.ink == gfx::WHITE) row[px >> 3] |= bit; else row[px >> 3] &= (uint8_t)~bit;
    }
  }
}

// One band's labels, queued (`n` units round, a figure every `every`, unit
// `v` (fractional) under the line, higher ones to its right), or with
// `ticks` its ticks drawn instead, `div` to a unit, from the edge `tickR`
// inward or outward (`tickIn`): a figure's unit longest, a unit's next, a
// half next, the rest short (the hours: quarters). Every figure also has a
// NUM_TICK px tick at `numR`, inward or out (`numIn`), on its side of
// the band away from the other ticks or on the same edge (2026-12-15).
constexpr float NUM_TICK = 12;                              // 6 at first
void bandPass(float cx, float cy, float r, float tickR, bool tickIn, float numR, bool numIn, uint8_t n, uint8_t every,
              uint8_t div, float v, uint8_t s, uint8_t ink, uint8_t idBase, bool ticks, Label* q, uint8_t& nq) {
  const float step = 6.2831853f / n;
  const int16_t span = (int16_t)ceilf(asinf(fminf(1.0f, (SCREEN_W / 2.0f + LABEL_W / 2) / r)) / step);
  const int16_t base = (int16_t)floorf(v);
  for (int16_t d = -span; d <= span + 1; d++) {
    const int16_t k = base + d;
    const uint8_t num = (uint8_t)(((k % n) + n) % n);
    if (ticks) {
      if (num % every == 0) {
        const float a = -1.5707963f + (k - v) * step;
        const float u0 = numIn ? numR - NUM_TICK : numR, u1 = numIn ? numR : numR + NUM_TICK;
        block(cx, cy, cosf(a), sinf(a), u0, u1, 1, 1, 0, ink);
      }
      for (uint8_t j = 0; j < div; j++) {
        float len = 4;
        if (j == 0) len = every == 1 ? 0 : (num % every == 0 ? 14 : 9);
        else if (2 * j == div) len = 7;
        if (len <= 0) continue;
        const float a = -1.5707963f + (k + (float)j / div - v) * step;
        const float u0 = tickIn ? tickR - len : tickR, u1 = tickIn ? tickR : tickR + len;
        block(cx, cy, cosf(a), sinf(a), u0, u1, 1, 1, 0, ink);
      }
      continue;
    }
    if (num % every) continue;
    char t[4];
    snprintf(t, sizeof(t), "%02u", (unsigned)num);
    const uint8_t slot = labelSlot((uint8_t)(idBase + num), t, s);
    if (slot == 0xFF) continue;
    const float a = -1.5707963f + (k - v) * step;
    q[nq++] = { cx + r * cosf(a), cy + r * sinf(a), a, slot, ink };
  }
}

void paintBands(int32_t sec) {
  const int16_t CX = SCREEN_W / 2 + bandsDX, H = faceH();
  // The clip's end is exclusive. It was H - 1 until 2026-12-16, which kept the
  // fill off the face's last row while the labels (drawn straight into the
  // frame) still reached it: smears of figures built up there on the way in.
  gfx::clipRows(0, H);
  float hv = 0, mv = 0;
  if (sec >= 0) { hv = (sec / 60) / 60.0f; mv = (sec % 3600) / 60.0f; }
  hv -= (1 - sweepEase(SW_HR_MS)) * SPIN_HR;
  mv -= (1 - sweepEase(SW_MN_MS)) * SPIN_MN;
  // The labels first: any new to the screen are read in through the
  // panel's corner, so this comes before the face is drawn.
  Label q[2 * LABEL_MAX];
  uint8_t nq = 0;
  if (sec >= 0 && masksAt()) {
    if (!slotsValid) { memset(slotId, 0xFF, sizeof(slotId)); slotsValid = true; }
    memset(slotUsed, 0, sizeof(slotUsed));
    // Mark what stays on screen first, so a new label never takes its slot.
    for (uint8_t pass = 0; pass < 2; pass++) {
      nq = 0;
      bandPass(CX, BAND_CY, HR_R, 0, false, 0, false, 24, 1, 4, hv, HR_S, gfx::WHITE, 0, false, q, nq);
      bandPass(CX, BAND_CY, MN_R, 0, false, 0, false, 60, MN_EVERY, 1, mv, MN_S, gfx::BLACK, 100, false, q, nq);
    }
  }
  // The hours: black, white figures, ticks down from its top edge. The
  // minutes: white with a 2 px foot, black figures, ticks up from the foot.
  gfx::fillRect(0, 0, SCREEN_W, H, gfx::WHITE);
  ring(CX, BAND_CY, HR_R - HR_W, HR_R + HR_W, gfx::BLACK);
  ring(CX, BAND_CY, MN_R - MN_W, MN_R - MN_W + 2, gfx::BLACK);
  uint8_t none = 0;
  // The hours' figure ticks on its top edge with the rest; the minutes' on
  // its top edge, over each figure, away from its ticks at the foot.
  bandPass(CX, BAND_CY, HR_R, HR_R + HR_W - 2, true, HR_R + HR_W - 2, true, 24, 1, 4, hv, HR_S, gfx::WHITE, 0,
           true, q, none);
  bandPass(CX, BAND_CY, MN_R, MN_R - MN_W + 2, false, MN_R + MN_W - 2, true, 60, MN_EVERY, 1, mv, MN_S,
           gfx::BLACK, 100, true, q, none);
  for (uint8_t i = 0; i < nq; i++) drawLabel(q[i]);
  // Invert one continuous line across the tracks and into both margins.
  const int16_t top = (int16_t)(BAND_CY - HR_R - HR_W) - BAND_OVERHANG_TOP;
  const int16_t bot = (int16_t)(BAND_CY - MN_R + MN_W) + BAND_OVERHANG;
  // Its shadow first, as the analog hands cast theirs: the line's shape
  // HAND_SHADOW px down and to the right, 50% that only darkens, so it shows
  // on the white and is lost in the black hours (2026-12-16).
  gfx::darken(CX - BAND_LINE / 2 + (int16_t)HAND_SHADOW, top + (int16_t)HAND_SHADOW, BAND_LINE, bot - top, 50);
  gfx::invertRect(CX - BAND_LINE / 2, top, BAND_LINE, bot - top);
  // Not set: said in the middle of the empty minutes, clear of the keys.
  if (sec < 0) gfx::textBCenter(CX + 50, (int16_t)(BAND_CY - MN_R) - 7, "Not set", 2, gfx::BLACK);
  gfx::noClip();
  Display::markRows(0, H - 1);
}

struct Card { int16_t x, y, w, h; bool small; };
// [0] hours, [1] minutes, [2] seconds; the whole block centred in the face.
void cards(Card* c) {
  const int16_t bw = gfx::textDiffW("00", FLIP_S) + 2 * CARD_PAD_X, bh = 7 * FLIP_S + 2 * CARD_PAD_Y;
  const int16_t sw = gfx::textDiffW("00", FLIP_SEC_S) + 2 * SEC_PAD_X, sh = 7 * FLIP_SEC_S + 2 * SEC_PAD_Y;
  const int16_t x0 = (SCREEN_W - 2 * bw - CARD_GAP) / 2;
  const int16_t pb = PLATES * PLATE, ps = PLATES * PLATE_SEC;
  const int16_t y0 = (faceH() - (bh + pb + ROW_GAP + sh + ps)) / 2;
  c[0] = { x0, y0, bw, bh, false };
  c[1] = { (int16_t)(x0 + bw + CARD_GAP), y0, bw, bh, false };
  c[2] = { (int16_t)(c[1].x + bw - sw), (int16_t)(y0 + bh + pb + ROW_GAP), sw, sh, true };
}
int16_t hingeH(const Card& c) { return c.small ? HINGE_SEC : HINGE; }
int16_t hingeY(const Card& c) { return c.y + (c.h - hingeH(c)) / 2; }

void cardTexts(int32_t sec, char (*t)[3]) {
  if (sec < 0) { for (uint8_t i = 0; i < 3; i++) t[i][0] = 0; return; }   // blank cards
  snprintf(t[0], 3, "%02u", (unsigned)(sec / 3600 % 24));
  snprintf(t[1], 3, "%02u", (unsigned)(sec / 60 % 60));
  snprintf(t[2], 3, "%02u", (unsigned)(sec % 60));
}

// The card's shading (SHADE_TOP, top half only): a black pixel turns white where
// the row's level beats the 4x4 ordered dither, unless there is white within
// SHADE_EDGE px of it as it stood, so the card's edge and its figures keep a
// black rim and stay crisp.
constexpr int16_t SHADE_EDGE = 2;
void shadeCard(const Card& c) {
  static const uint8_t B4[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
  constexpr int16_t RB = SCREEN_W / 8, N = 2 * SHADE_EDGE + 1;
  const int16_t hy = hingeY(c);
  uint8_t rows[N][RB];                      // the rows y-SHADE_EDGE..y+SHADE_EDGE, as they stood
  auto load = [](uint8_t* to, int16_t y) {
    if (y >= 0 && y < SCREEN_H) memcpy(to, Display::fb[y], RB); else memset(to, 0xFF, RB);
  };
  auto white = [](const uint8_t* r, int16_t x) { return x < 0 || x >= SCREEN_W || ((r[x >> 3] >> (x & 7)) & 1); };
  for (int16_t k = 0; k < N; k++) load(rows[k], c.y - SHADE_EDGE + k);
  for (int16_t y = c.y; y < hy; y++) {
    float lv = 0;
    if (y < hy) { float t = (float)(y - c.y + 1) / (hy - c.y); lv = SHADE_TOP * t * t; }
    const float th = lv * 16;
    for (int16_t x = c.x; lv > 0 && x < c.x + c.w; x++) {
      if (B4[y & 3][x & 3] >= th || white(rows[SHADE_EDGE], x)) continue;
      bool edge = false;
      for (int16_t k = 0; k < N && !edge; k++)
        for (int16_t dx = -SHADE_EDGE; dx <= SHADE_EDGE && !edge; dx++) {
          const int16_t dy = k - SHADE_EDGE;
          if (dx * dx + dy * dy <= SHADE_EDGE * SHADE_EDGE + 1) edge = white(rows[k], x + dx);
        }
      if (!edge) Display::fb[y][x >> 3] |= (uint8_t)(1u << (x & 7));
    }
    for (int16_t k = 0; k + 1 < N; k++) memcpy(rows[k], rows[k + 1], RB);
    load(rows[N - 1], y + SHADE_EDGE + 1);
  }
  Display::markRows(c.y, hy - 1);
}

// The first and last columns in the box with any white in them; false if none.
bool inkCols(int16_t x0, int16_t y0, int16_t w, int16_t h, int16_t& l, int16_t& r) {
  l = SCREEN_W; r = -1;
  for (int16_t y = y0; y < y0 + h; y++) {
    const uint8_t* row = Display::fb[y];
    for (int16_t x = x0; x < x0 + w; x++)
      if ((row[x >> 3] >> (x & 7)) & 1) { if (x < l) l = x; if (x > r) r = x; }
  }
  return r >= l;
}

void drawCard(const Card& c, const char* two) {
  const uint8_t s = c.small ? FLIP_SEC_S : FLIP_S;
  const int16_t padX = c.small ? SEC_PAD_X : CARD_PAD_X, padY = c.small ? SEC_PAD_Y : CARD_PAD_Y;
  const int16_t R = c.small ? SEC_R : CARD_R, step = c.small ? PLATE_SEC : PLATE;
  // Back to front: each plate in a 1 px white gap, so the one in front of it
  // leaves a strip of it showing, rounded at its corners.
  for (int16_t k = PLATES; k >= 0; k--) {
    gfx::fillRoundRect(c.x - 1, c.y + k * step - 1, c.w + 2, c.h + 2, R + 1, gfx::WHITE);
    gfx::fillRoundRect(c.x, c.y + k * step, c.w, c.h, R, gfx::BLACK);
  }
  char prev[3] = { 0, 0, 0 };
  gfx::textDiff(c.x + padX, c.y + padY, two, prev, 2, s, gfx::WHITE, gfx::BLACK);
  // Then centred by its ink: the figure cells are one width for a readout
  // that never jiggles, which leaves a 1 or a 7 off to one side of a card.
  int16_t l, r;
  if (inkCols(c.x, c.y, c.w, c.h, l, r)) {
    const int16_t dx = ((c.x + c.w - 1 - r) - (l - c.x)) / 2;
    if (dx) {
      gfx::fillRoundRect(c.x, c.y, c.w, c.h, R, gfx::BLACK);
      memset(prev, 0, sizeof(prev));
      gfx::textDiff(c.x + padX + dx, c.y + padY, two, prev, 2, s, gfx::WHITE, gfx::BLACK);
    }
  }
  shadeCard(c);
  gfx::fillRect(c.x, hingeY(c), c.w, hingeH(c), gfx::WHITE);
}

// The whole face as it stands at `sec`.
// `blank`: the cards with nothing on them (the way in flips over from that).
void paintCards(char (*t)[3]) {
  gfx::fillRect(0, 0, SCREEN_W, faceH(), gfx::WHITE);
  Card c[3];
  cards(c);
  for (uint8_t i = 0; i < 3; i++) drawCard(c[i], t[i]);
  char d[16];
  Clock::dateStr(d, sizeof(d));
  // From the hours card's left edge, on the seconds' baseline (it was centred
  // on the card, which read high once the plates hung under it).
  gfx::textF(c[0].x + 4, c[2].y + SEC_PAD_Y + 7 * FLIP_SEC_S - (int16_t)(7 * DATE), d[0] ? d : "Not set", DATE, false, gfx::BLACK);
}
void paintDigital(int32_t sec, bool blank = false) {
  char t[3][3];
  cardTexts(blank ? -1 : sec, t);
  paintCards(t);
}

// Bits x..x+w-1 of a row from a saved face, into the screen's row y.
void spanRow(int16_t y, const uint8_t* src, int16_t x, int16_t w) {
  uint8_t* d = Display::fb[y];
  const int16_t end = x + w - 1, b0 = x >> 3, b1 = end >> 3;
  for (int16_t b = b0; b <= b1; b++) {
    uint8_t m = 0xFF;
    if (b == b0) m &= (uint8_t)(0xFFu << (x & 7));
    if (b == b1) m &= (uint8_t)(0xFFu >> (7 - (end & 7)));
    d[b] = (uint8_t)((d[b] & ~m) | (src[b] & m));
  }
}
const uint8_t* savedRow(const uint8_t* buf, int16_t y) { return buf + y * (SCREEN_W / 8); }

// One frame of a card's flip, `p` from 0 (the old card) to 1 (the new),
// from the faces before (bufA) and after (bufB). Behind the flap: the new top
// and the old bottom. The flap is the half that is turning, squashed toward
// the hinge by the cosine of its angle.
// `k` is how much of the flap shows: 1 the old top upright, 0 edge-on, -1
// the new bottom down; the faces are `from` and `to`.
void flipFrameK(const Card& c, float k, const uint8_t* from, const uint8_t* to) {
  const int16_t hy = hingeY(c), topH = hy - c.y, bot = hy + hingeH(c), botH = c.y + c.h - bot;
  for (int16_t y = c.y; y < c.y + c.h; y++) spanRow(y, savedRow(y < hy ? to : from, y), c.x, c.w);
  if (k > 0) {                                   // the old top, folding down
    const int16_t fh = (int16_t)lroundf(topH * k);
    for (int16_t i = 0; i < fh; i++) spanRow(hy - fh + i, savedRow(from, c.y + i * topH / fh), c.x, c.w);
    if (fh > 0 && k < 0.5f) gfx::darken(c.x, hy - fh, c.w, fh, 50);
  } else {                                       // the new bottom, dropping
    const int16_t fh = (int16_t)lroundf(botH * -k);
    for (int16_t i = 0; i < fh; i++) spanRow(bot + i, savedRow(to, bot + i * botH / fh), c.x, c.w);
    if (fh > 0 && -k < 0.5f) gfx::darken(c.x, bot, c.w, fh, 50);
  }
  Display::markRows(c.y, c.y + c.h - 1);
}
void flipFrame(const Card& c, float p) { flipFrameK(c, cosf(p * 3.1415927f), bufA, bufB); }

// Every frame while a flip is under way: eased in, so the flap falls faster
// as it goes, but moving from the first frame (a plain t squared spent a
// third of the flip standing still). The last frame is the new card exactly.
void flipTick(uint32_t now) {
  if (!flipping) return;
  float t = (float)(now - flipAt) / flipDur;
  if (t >= 1) { t = 1; flipping = false; }
  Card c[3];
  cards(c);
  // A gentle acceleration through the hinge. Avoid the long pause and
  // sudden drop that came from applying two strong ease-in curves.
  const float p = t * (0.75f + 0.25f * t);
  for (uint8_t i = 0; i < 3; i++)
    if (flipMask & (1 << i)) flipFrame(c[i], p);
}

// The way in, from blank (on screen) to the time `sec`: the faces between
// are drawn now, then revealFrame() plays them.
void revealStart(int32_t sec, uint32_t now) {
  static_assert(REVEAL_FLIPS == 2, "a face buffer for each face between");
  revealFlips = bufC ? 2 : 1;
  uint8_t* faces[3] = { bufA, bufC, bufB };       // the time always ends in bufB
  if (revealFlips == 1) faces[1] = bufB;
  // Each card starts `back` numbers before its own, as a flip clock would
  // have shown them (blank cards at first, then the one before).
  const uint32_t h = (uint32_t)(sec / 3600 % 24), m = (uint32_t)(sec / 60 % 60), sc = (uint32_t)(sec % 60);
  char t[3][3];
  for (uint8_t f = 0; f <= revealFlips; f++) {
    const uint32_t back = revealFlips - f;
    snprintf(t[0], 3, "%02u", (unsigned)((h + 24 - back) % 24));
    snprintf(t[1], 3, "%02u", (unsigned)((m + 60 - back) % 60));
    snprintf(t[2], 3, "%02u", (unsigned)((sc + 60 - back) % 60));
    paintCards(t);
    takeFace(faces[f]);
    revealFaces[f] = faces[f];
  }
  revealing = true;
  revealAt = now;
  Display::animate(true);
}

void revealFrame(uint32_t now) {
  if (!revealing) return;
  Card c[3];
  cards(c);
  bool done = true;
  for (uint8_t i = 0; i < 3; i++) {
    float t = (float)(now - revealAt) / REVEAL_MS[i];
    if (t < 1) done = false; else t = 1;
    // How far through its flips, eased; which flip, and the edge's way
    // down this one: 0 at the card's top, 1 at its bottom.
    const float g = inOutCubic(t) * revealFlips;
    uint8_t f = (uint8_t)g;
    if (f >= revealFlips) f = (uint8_t)(revealFlips - 1);
    const float e = g - f;
    flipFrameK(c[i], 1 - 2 * e, revealFaces[f], revealFaces[f + 1]);
  }
  if (done) { revealing = false; Display::animate(false); }
}

// A new second on the digital face: flip the cards that changed, or just
// show them if there is no memory to flip with.
void nextDigital(int32_t sec, uint32_t now) {
  if (flipping) flipTick(flipAt + flipDur);       // finish the last one first
  char t[3][3];
  cardTexts(sec, t);
  if (!bufA || !bufB) {
    paintDigital(sec);
    memcpy(shownCards, t, sizeof(t));
    return;
  }
  flipMask = 0;
  for (uint8_t i = 0; i < 3; i++)
    if (strcmp(t[i], shownCards[i])) flipMask |= (uint8_t)(1 << i);
  memcpy(shownCards, t, sizeof(t));
  if (!flipMask) return;
  // Only the flipping cards are sampled. The date is handled at midnight.
  Card c[3]; cards(c);
  // Hours and minutes share rows, so save both before touching either.
  auto capture = [&](uint8_t* dst, const Card& card) {
    memcpy(dst + (size_t)card.y * Display::STRIDE, Display::fb[card.y],
           (size_t)card.h * Display::STRIDE);
  };
  if (flipMask & 3) capture(bufA, c[0]);
  if (flipMask & 4) capture(bufA, c[2]);
  for (uint8_t i=0; i<3; ++i) if (flipMask & (1 << i)) drawCard(c[i], t[i]);
  if (flipMask & 3) capture(bufB, c[0]);
  if (flipMask & 4) capture(bufB, c[2]);
  flipping = true;
  flipAt = now;
  flipDur = FLIP_MS;
  flipTick(now);
}

void drawClock() {
  gfx::clear(gfx::WHITE);
  int32_t sec = Clock::secondOfDay();
  const bool in = intro && sec >= 0 && bufA && bufB;
  intro = false;
  if (sweeping || revealing) Display::animate(false);   // a way in cut short
  flipping = sweeping = false;
  sweepMs = 1e9f;
  revealing = false;
  haveDial = false;
  if (clockDigital) {
    if (in) {
      // From two numbers before, over and over to the time.
      paintDigital(sec, true);
      revealStart(sec, millis());
      revealFrame(revealAt);
    } else paintDigital(sec);
    cardTexts(sec, shownCards);
    if (!full) ui::keys("Analog", "Back", "Desktop");
  } else {
    if (in) { sweeping = true; sweepAt = millis(); sweepMs = 0; Display::animate(true); }
    slotsValid = false;                         // bufB may hold anything now
    slotBase = nullptr;
    if (bandsFace) {
      paintBands(sec);
      if (!full) ui::keys("Digital", "Back", "Desktop");
    } else {
      paintFace(sec, true);
      if (!full) corners();
    }
  }
  shownSec = sec;
}

// A frame of the hands' way in.
void sweepTick(uint32_t now, int32_t sec) {
  sweepMs = (float)(now - sweepAt);
  if (sweepMs >= SWEEP_MS) { sweepMs = 1e9f; sweeping = false; Display::animate(false); }
  if (bandsFace) paintBands(sec); else paintFace(sec, false);
  shownSec = sec;
}

// ------------------------------------------------------------------ stopwatch
// Rolls over at 100 minutes rather than widening the field — the display is a
// fixed 8 characters and textDiff compares against exactly that.
void fmt(char* out, uint32_t ms) {
  uint32_t cs = ms / 10;
  snprintf(out, 16, "%02u:%02u.%02u",
           (unsigned)((cs / 6000) % 100), (unsigned)((cs / 100) % 60), (unsigned)(cs % 100));
}

uint32_t nowElapsed(uint32_t now) { return running ? elapsed + (now - startedAt) : elapsed; }

void paintTime(uint32_t ms) {
  char buf[16];
  fmt(buf, ms);
  gfx::textDiff((SCREEN_W - gfx::textDiffW("00:00.00", SCALE, COLON)) / 2, TIME_Y, buf, shownWatch,
                DIGITS, SCALE, gfx::BLACK, gfx::WHITE, COLON);
}

void paintLaps() {
  gfx::fillRect(0, LAP_Y, SCREEN_W, KEYS_TOP - 2 - LAP_Y, gfx::WHITE);
  char buf[32], t[16];
  // Newest first, down the left column and on down the right. The lap
  // number right-aligned in a column of its own, so the times line up; the
  // two columns together centred on the screen.
  uint8_t n = (lapCount < LAPS) ? lapCount : LAPS;
  const int16_t numW = gfx::textBW("88", 2), gap = 14;
  const int16_t entryW = numW + gap + gfx::textBW("00:00.00", 2);
  const int16_t colW = entryW + LAP_COL_GAP;
  const int16_t x0 = (SCREEN_W - (2 * entryW + LAP_COL_GAP)) / 2;
  for (uint8_t i = 0; i < n; i++) {
    int16_t x = x0 + (i / LAP_ROWS) * colW, y = LAP_Y + (i % LAP_ROWS) * LAP_H;
    snprintf(buf, sizeof(buf), "%u", (unsigned)(lapCount - i));
    gfx::textB(x + numW - gfx::textBW(buf, 2), y, buf, 2, gfx::BLACK);
    fmt(t, laps[i]);
    gfx::textB(x + numW + gap, y, t, 2, gfx::BLACK);
  }
}

void drawWatch() {
  gfx::clear(gfx::WHITE);
  ui::topBar("Stopwatch", running ? "Running" : "Stopped");
  memset(shownWatch, 0, sizeof(shownWatch));
  paintTime(nowElapsed(millis()));
  paintLaps();
  ui::keys(running ? "Stop" : "Start", "Back", "Desktop", running ? "Lap" : "Zero");
}

// ------------------------------------------------------------------ alarm
int16_t alX()     { return (SCREEN_W - gfx::textDiffW("00:00", AL_SCALE, COLON)) / 2; }

// The time big and centred; while it is being set, the field the wheel moves
// is inverted, as a selection is everywhere else.
void paintAlarmTime() {
  uint16_t m = editing ? editMin : Alarm::minute();
  char t[8];
  snprintf(t, sizeof(t), "%02u:%02u", (unsigned)(m / 60), (unsigned)(m % 60));
  int16_t x = alX(), y = AL_TIME_Y, h = 7 * AL_SCALE;
  gfx::fillRect(0, y - 8, SCREEN_W, h + 16, gfx::WHITE);
  char prev[6] = {};
  gfx::textDiff(x, y, t, prev, 5, AL_SCALE, gfx::BLACK, gfx::WHITE, COLON);
  if (editing) {
    // The same margin round the two figures' ink on both sides.
    int16_t cell = editing == E_HOURS ? x : x + gfx::textDiffW("00:", AL_SCALE, COLON);
    int16_t inkL = cell + gfx::textDiffInset(AL_SCALE, false);
    int16_t inkR = cell + gfx::textDiffW("00", AL_SCALE) - gfx::textDiffInset(AL_SCALE, true);
    gfx::invertRect(inkL - AL_MARGIN, y - 8, inkR - inkL + 2 * AL_MARGIN, h + 16);
  } else if (!Alarm::on()) {
    // Off: the time stays readable, greyed the System way, over the whole
    // band (round figures overshoot the 7*s box top and bottom).
    for (int16_t yy = y - 8; yy < y + h + 8; yy += 2)
      gfx::hline(x, yy, gfx::textDiffW("00:00", AL_SCALE, COLON), gfx::WHITE);
  }
}

void alarmLine(char* out, size_t cap) {
  if (editing == E_HOURS)        snprintf(out, cap, "Turn for the hour");
  else if (editing == E_MINUTES) snprintf(out, cap, "Turn for the minutes");
  else if (Alarm::on() && !Clock::localValid()) snprintf(out, cap, "Clock not set. Connect WiFi once.");
  else Alarm::status(out, cap);
}

void paintAlarmLine() {
  char l[40];
  alarmLine(l, sizeof(l));
  strlcpy(shownStatus, l, sizeof(shownStatus));
  gfx::fillRect(0, AL_LINE_Y - 2, SCREEN_W, 24, gfx::WHITE);
  gfx::textBCenter(SCREEN_W / 2, AL_LINE_Y, l, 2, gfx::BLACK);
}

void alarmKeys() {
  if (editing) ui::keys(editing == E_HOURS ? "Next" : "Done", "Cancel", "Desktop");
  else ui::keys(Alarm::on() ? "Turn off" : "Turn on", "Back", "Desktop", "Set time");
}

void paintBarTime() {
  char t[8];
  Clock::hhmm(t, sizeof(t));
  ui::topBarLeft(t);
  shownBarMin = Clock::minuteOfDay();
}

void drawAlarm() {
  gfx::clear(gfx::WHITE);
  ui::topBar("Alarm", Alarm::on() ? "On" : "Off");
  paintBarTime();
  paintAlarmTime();
  paintAlarmLine();
  alarmKeys();
}

// A field the wheel sets, 0..mod-1, wrapping: one a detent, or spun (detents
// closer than AL_FAST_MS), five on the fives.
uint16_t stepField(uint16_t x, uint16_t mod, int8_t v, bool fast) {
  if (!fast) return (uint16_t)(((int32_t)x + v % mod + mod) % mod);
  int32_t snapped = v > 0 ? (x / 5 + 1) * 5 : ((x + 4) / 5 - 1) * 5;
  snapped += v > 0 ? (v - 1) * 5 : (v + 1) * 5;
  return (uint16_t)(((snapped % mod) + mod) % mod);
}

// The wheel while setting: hours one a detent, minutes one a detent or, spun,
// five on the fives. Both wrap without carrying, like a bedside clock.
void nudge(int8_t v, uint32_t now) {
  uint16_t h = editMin / 60, m = editMin % 60;
  if (editing == E_HOURS) h = (uint16_t)((h + 24 + v % 24) % 24);
  else                    m = stepField(m, 60, v, now - lastDetentAt < AL_FAST_MS);
  lastDetentAt = now;
  editMin = (uint16_t)(h * 60 + m);
}

bool alarmEvent(const Event& e, uint32_t now) {
  if (!editing) {
    if (e.type == EV_SELECT) {
      Alarm::setOn(!Alarm::on());
      Buzzer::sfx(Alarm::on() ? SFX_SELECT : SFX_BACK);
      drawAlarm();
      return true;
    }
    if (e.type == EV_SELECT_LONG) {
      editing = E_HOURS;
      editMin = Alarm::minute();
      lastDetentAt = 0;
      Buzzer::sfx(SFX_SELECT);
      drawAlarm();
      return true;
    }
    return false;
  }
  switch (e.type) {
    case EV_ENC:
      nudge(e.v, now);
      Buzzer::sfx(SFX_TICK);
      paintAlarmTime();
      return true;
    case EV_SELECT:
      if (editing == E_HOURS) editing = E_MINUTES;
      else { editing = E_NONE; Alarm::set(editMin); }
      Buzzer::sfx(SFX_SELECT);
      drawAlarm();
      return true;
    case EV_SELECT_LONG:
      return true;
    case EV_BACK:
      editing = E_NONE;
      Buzzer::sfx(SFX_BACK);
      drawAlarm();
      return true;
    default:
      return false;
  }
}


// ------------------------------------------------------------------ timer
// Laid out as the alarm page: the figures big and centred, a line under them.
void paintTimerTime(bool whole) {
  char t[12];
  if (editing) snprintf(t, sizeof(t), "%02u:%02u", (unsigned)tmMin, (unsigned)tmSec);
  else Timer::figures(Timer::leftMs(), t, sizeof(t));
  int16_t x = alX(), y = AL_TIME_Y, h = 7 * AL_SCALE;
  if (whole) {
    gfx::fillRect(0, y - 8, SCREEN_W, h + 16, gfx::WHITE);
    memset(shownTimer, 0, sizeof(shownTimer));
  }
  gfx::textDiff(x, y, t, shownTimer, 5, AL_SCALE, gfx::BLACK, gfx::WHITE, COLON);
  if (editing) {
    int16_t cell = editing == E_HOURS ? x : x + gfx::textDiffW("00:", AL_SCALE, COLON);
    int16_t inkL = cell + gfx::textDiffInset(AL_SCALE, false);
    int16_t inkR = cell + gfx::textDiffW("00", AL_SCALE) - gfx::textDiffInset(AL_SCALE, true);
    gfx::invertRect(inkL - AL_MARGIN, y - 8, inkR - inkL + 2 * AL_MARGIN, h + 16);
    memset(shownTimer, 0, sizeof(shownTimer));   // inverted: never diffed against
  } else if (Timer::state() == Timer::PAUSED) {
    // Paused: greyed the System way, as the alarm is when off.
    for (int16_t yy = y - 8; yy < y + h + 8; yy += 2)
      gfx::hline(x, yy, gfx::textDiffW("00:00", AL_SCALE, COLON), gfx::WHITE);
    memset(shownTimer, 0, sizeof(shownTimer));
  }
}

void timerLine(char* out, size_t cap) {
  if (editing == E_HOURS)        { snprintf(out, cap, "Turn for the minutes"); return; }
  if (editing == E_MINUTES)      { snprintf(out, cap, "Turn for the seconds"); return; }
  switch (Timer::state()) {
    case Timer::RUNNING:
      if (Clock::localValid()) {
        char hm[8];
        uint32_t end = Clock::epoch() + (Timer::leftMs() + 999) / 1000;
        Remind::timeStr(end, Clock::utcOffset(), hm, sizeof(hm));
        snprintf(out, cap, "Rings at %s", hm);
      } else {
        snprintf(out, cap, "Running");
      }
      return;
    case Timer::PAUSED: snprintf(out, cap, "Paused"); return;
    default:            snprintf(out, cap, "Ready"); return;
  }
}

void paintTimerLine() {
  char l[40];
  timerLine(l, sizeof(l));
  strlcpy(shownStatus, l, sizeof(shownStatus));
  gfx::fillRect(0, AL_LINE_Y - 2, SCREEN_W, 24, gfx::WHITE);
  gfx::textBCenter(SCREEN_W / 2, AL_LINE_Y, l, 2, gfx::BLACK);
}

void timerKeys() {
  if (editing) { ui::keys(editing == E_HOURS ? "Next" : "Start", "Cancel", "Desktop"); return; }
  switch (Timer::state()) {
    case Timer::RUNNING: ui::keys("Pause", "Back", "Desktop", "Reset"); break;
    case Timer::PAUSED:  ui::keys("Resume", "Back", "Desktop", "Reset"); break;
    default:             ui::keys("Start", "Back", "Desktop", "Set time"); break;
  }
}

void drawTimer() {
  gfx::clear(gfx::WHITE);
  Timer::State st = Timer::state();
  ui::topBar("Timer", editing ? nullptr : st == Timer::RUNNING ? "Running" : st == Timer::PAUSED ? "Paused" : nullptr);
  paintBarTime();
  paintTimerTime(true);
  paintTimerLine();
  timerKeys();
  shownTmState = st;
}

bool timerEvent(const Event& e, uint32_t now) {
  if (!editing) {
    if (e.type == EV_SELECT) {
      switch (Timer::state()) {
        case Timer::RUNNING: Timer::pause(); break;
        case Timer::PAUSED:  Timer::resume(); break;
        default:             Timer::start(); break;
      }
      Buzzer::sfx(SFX_SELECT);
      drawTimer();
      return true;
    }
    if (e.type == EV_SELECT_LONG) {
      if (Timer::state() == Timer::IDLE) {
        editing = E_HOURS;
        tmMin = (uint16_t)(Timer::length() / 60);
        tmSec = (uint16_t)(Timer::length() % 60);
        lastDetentAt = 0;
        Buzzer::sfx(SFX_SELECT);
      } else {
        Timer::reset();
        Buzzer::sfx(SFX_BACK);
      }
      drawTimer();
      return true;
    }
    return false;
  }
  switch (e.type) {
    case EV_ENC: {
      bool fast = now - lastDetentAt < AL_FAST_MS;
      if (editing == E_HOURS) tmMin = stepField(tmMin, 100, e.v, fast);
      else                    tmSec = stepField(tmSec, 60, e.v, fast);
      lastDetentAt = now;
      Buzzer::sfx(SFX_TICK);
      paintTimerTime(true);
      return true;
    }
    case EV_SELECT:
      if (editing == E_HOURS) { editing = E_MINUTES; Buzzer::sfx(SFX_SELECT); drawTimer(); return true; }
      if (!tmMin && !tmSec) { Buzzer::sfx(SFX_DENY); return true; }   // nothing to count down
      editing = E_NONE;
      Timer::start((uint32_t)tmMin * 60 + tmSec);
      Buzzer::sfx(SFX_SELECT);
      drawTimer();
      return true;
    case EV_SELECT_LONG:
      return true;
    case EV_BACK:
      editing = E_NONE;
      Buzzer::sfx(SFX_BACK);
      drawTimer();
      return true;
    default:
      return false;
  }
}

void timerTick() {
  if (Clock::minuteOfDay() != shownBarMin) paintBarTime();
  if (editing) return;
  // Run out (and rung) or reset from elsewhere: the whole page.
  if (Timer::state() != shownTmState) { drawTimer(); return; }
  if (Timer::state() != Timer::RUNNING) return;
  paintTimerTime(false);
  char l[40];
  timerLine(l, sizeof(l));
  if (strcmp(l, shownStatus)) paintTimerLine();
}

// ------------------------------------------------------------------ reminders
// One at a time: the time big on the left, the day at its foot on the right,
// the text under them in 3x bold when it fits three lines, else 2x.
void drawRemind() {
  gfx::clear(gfx::WHITE);
  uint8_t n = Remind::count();
  if (rmSel >= n) rmSel = n ? (uint8_t)(n - 1) : 0;
  if (!n) rmAsk = false;
  char right[16];
  snprintf(right, sizeof(right), "%u of %u", (unsigned)(rmSel + 1), (unsigned)n);
  ui::topBar("Reminders", rmAsk ? "Delete it?" : n > 1 ? right : nullptr);
  paintBarTime();
  if (!n) {
    // Hold 1 here asks the Assistant, listening at once (2026-12-15).
    gfx::textBCenter(SCREEN_W / 2, CONTENT_Y + 34, "No reminders", 3, gfx::BLACK);
    gfx::textCenter(SCREEN_W / 2, CONTENT_Y + 84, "Hold 1 and say", 2, gfx::BLACK);
    gfx::textBCenter(SCREEN_W / 2, CONTENT_Y + 110, "\"Remind me at 5", 2, gfx::BLACK);
    gfx::textBCenter(SCREEN_W / 2, CONTENT_Y + 132, "to call Ali\"", 2, gfx::BLACK);
    ui::keys(nullptr, "Back", "Desktop", "Talk");
    return;
  }
  uint32_t at = Remind::at(rmSel);
  char hm[8], day[16], prev[6] = {};
  if (Clock::localValid()) {
    Remind::timeStr(at, Clock::utcOffset(), hm, sizeof(hm));
    Remind::dayStr(at, Clock::epoch(), Clock::utcOffset(), day, sizeof(day));
  } else {
    strlcpy(hm, "--:--", sizeof(hm));
    strlcpy(day, "Sync time", sizeof(day));
  }
  int16_t x = PAD_X - gfx::textDiffInset(RM_SCALE, false);
  gfx::textDiff(x, RM_TIME_Y, hm, prev, (uint8_t)strlen(hm), RM_SCALE, gfx::BLACK, gfx::WHITE, COLON);
  // The day's foot on the figures' foot.
  gfx::textB(SCREEN_W - PAD_X - gfx::textBW(day, 3), RM_TIME_Y + 7 * RM_SCALE - 21, day, 3, gfx::BLACK);

  const char* t = Remind::text(rmSel);
  char line[RM_LINE_CAP + 1];
  const int16_t w = SCREEN_W - 2 * PAD_X;
  auto adv3 = [](char c) { return gfx::charW(c, 3, true); };
  auto adv2 = [](char c) { return gfx::charW(c, 2, true); };
  size_t pos = 0;
  uint8_t lines = 0;
  while (t[pos]) { pos = AssistantText::lineW(t, pos, line, RM_LINE_CAP, w, adv3); ++lines; }
  bool big = lines <= 3;
  pos = 0;
  for (uint8_t r = 0; r < 4 && t[pos]; r++) {
    pos = big ? AssistantText::lineW(t, pos, line, RM_LINE_CAP, w, adv3)
              : AssistantText::lineW(t, pos, line, RM_LINE_CAP, w, adv2);
    gfx::textB(PAD_X, RM_TEXT_Y + r * (big ? 30 : 22), line, big ? 3 : 2, gfx::BLACK);
  }
  if (rmAsk) ui::keys("Delete", "Cancel", "Desktop");
  else       ui::keys(n > 1 ? "Next" : nullptr, "Back", "Desktop", "Delete");
}

bool remindEvent(const Event& e) {
  uint8_t n = Remind::count();
  if (rmAsk) {
    switch (e.type) {
      case EV_SELECT:
        if (Remind::remove(rmSel) != Remind::OK) {
          Buzzer::sfx(SFX_DENY);
          ui::topBar("Delete failed");
          return true;  // keep Delete / Cancel available
        }
        rmAsk = false;
        Buzzer::sfx(SFX_SELECT);
        drawRemind();
        return true;
      case EV_BACK:
      case EV_ENC:                    // the wheel keeps it too, and turns no page
        rmAsk = false;
        Buzzer::sfx(SFX_BACK);
        drawRemind();
        return true;
      case EV_SELECT_LONG:
        return true;
      default:
        return false;
    }
  }
  if (e.type == EV_SELECT) {
    if (n < 2) { Buzzer::sfx(SFX_DENY); return true; }
    rmSel = (uint8_t)((rmSel + 1) % n);
    Buzzer::sfx(SFX_TICK);
    drawRemind();
    return true;
  }
  if (e.type == EV_SELECT_LONG) {
    if (!n) {
      // Back from the Assistant lands here again, with what it added.
      OS::listen();
      return true;
    }
    rmAsk = true;
    Buzzer::sfx(SFX_SELECT);
    drawRemind();
    return true;
  }
  return false;
}

// ------------------------------------------------------------------ app
void draw() {
  if (page == P_WATCH) drawWatch();
  else if (page == P_ALARM) drawAlarm();
  else if (page == P_TIMER) drawTimer();
  else if (page == P_REMIND) drawRemind();
  else drawClock();
}

void enter() {
  // Back from a ring screen: the page it came over, as it was left.
  if (!Ring::returning()) {
    // Otherwise always the digital clock first (or the page the Assistant asked for).
    page = OS::returningFrom(&app_assistant) ? (uint8_t)P_REMIND : nextPage;
    clockDigital = true;
    bandsFace = false;
    rmSel = 0;
    // The face's way in plays on opening too (2026-12-16; it was kept for
    // face changes only). Only on the clock page: on another, the slide to
    // the clock is its way in, and the reveal's faces would land in the
    // slide's buffers.
    intro = page == P_CLOCK;
  }
  nextPage = P_CLOCK;
  full = false;
  editing = E_NONE;
  rmAsk = false;
  touchedAt = millis();
  if (!bufA) bufA = (uint8_t*)malloc(FACE_BYTES);
  if (!bufB) bufB = (uint8_t*)malloc(FACE_BYTES);
  if (!bufC) bufC = (uint8_t*)malloc(FACE_BYTES);
  draw();
}
void suspendClock() {
  // Hold the current face, page and any partially entered time. The list
  // of reminders may change during the alert, so cancel pending deletion.
  rmAsk = false;
  Display::animate(false);
  haveDial = flipping = sweeping = sliding = revealing = false;
  sweepMs = 1e9f;
}
void resumeClock() {
  Ring::returning();
  touchedAt = millis();
  draw();
}
void leave() {
  editing = E_NONE;
  suspendClock();
  // The face buffers are only for while the clock is up.
  free(bufA); free(bufB); free(bufC);
  bufA = bufB = bufC = nullptr;
}

// The whole screen, every row, into and out of a buffer.

// One frame of the slide (ui::slideRows: bufA the old page, bufB the new).
void slideFrame(uint32_t now) {
  const uint32_t ms = now - slideAt;
  if (ms >= ui::SLIDE_MS) { sliding = false; Display::animate(false); draw(); return; }
  const int16_t x = ui::slideX(ms, slideDir);
  ui::slideRows(bufA, bufB, slideDir, x, slideBar);
  // Coming onto the bands, the overshoot would show the white past their cut
  // ends: once the old page is gone, draw the face itself shifted, the bands
  // running on off the panel. Its masks go in bufA (the old page, done with).
  if (page == P_CLOCK && !clockDigital && bandsFace && x * slideDir < 0 && bufA) {
    if (slotBase != bufA) { slotBase = bufA; slotsValid = false; }
    bandsDX = x;
    paintBands(Clock::secondOfDay());
    bandsDX = 0;
  }
}

// Digital, then analog, then the bands, then round again.
void nextFace() {
  if (clockDigital) { clockDigital = false; bandsFace = false; }
  else if (!bandsFace) bandsFace = true;
  else { bandsFace = false; clockDigital = true; }
  intro = true;
}

bool event(const Event& e) {
  uint32_t now = millis();
  // Anything but another turn lands a slide first.
  if (sliding && e.type != EV_ENC) { sliding = false; Display::animate(false); draw(); }
  if (e.type == EV_ENC || e.type == EV_SELECT || e.type == EV_SELECT_LONG) {
    touchedAt = now;
    // The first touch on a full-screen clock only brings the key bar back,
    // so you can see what the next one will do.
    if (full) { full = false; drawClock(); return true; }
  }
  if (page == P_ALARM && alarmEvent(e, now)) return true;
  if (page == P_TIMER && timerEvent(e, now)) return true;
  if (page == P_REMIND && remindEvent(e)) return true;
  switch (e.type) {
    case EV_ENC: {
      // The pages go round (2026-12-16, as everything paged sideways does):
      // past the last is the first again, the slide still the wheel's way.
      int16_t n = (int16_t)((page + (e.v > 0 ? 1 : NPAGES - 1)) % NPAGES);
      Buzzer::sfx(SFX_TICK);
      if (!bufA || !bufB) { page = (uint8_t)n; draw(); return true; }
      // The screen as it stands, then the new page drawn whole, then the
      // slide between them. (No way-in animation: the slide is the way in.)
      if (sliding) { sliding = false; draw(); }
      ui::takeScreen(bufA);
      page = (uint8_t)n;
      draw();
      ui::takeScreen(bufB);
      slideBar = ui::bothBarred(bufA, bufB);
      flipping = sweeping = false;
      revealing = false;
      haveDial = false;
      sliding = true;
      Display::animate(true);
      slideAt = now;
      slideDir = e.v > 0 ? 1 : -1;
      slideFrame(now);
      return true;
    }
    case EV_SELECT:
      if (page == P_CLOCK) {
        nextFace();
      } else if (page != P_WATCH) {
        return true;
      } else if (running) { elapsed = nowElapsed(now); running = false; }
      else                { startedAt = now; running = true; }
      Buzzer::sfx(SFX_SELECT);
      draw();
      return true;
    case EV_SELECT_LONG:
      // The face has no hold of its own, so a slow press (past LONG_PRESS_MS
      // it arrives as a hold) still flips it rather than doing nothing.
      if (page == P_CLOCK) {
        nextFace();
        Buzzer::sfx(SFX_SELECT);
        draw();
        return true;
      }
      if (page != P_WATCH) return true;
      if (running) {
        for (uint8_t i = LAPS - 1; i > 0; i--) laps[i] = laps[i - 1];
        laps[0] = nowElapsed(now);
        if (lapCount < 255) lapCount++;
        Buzzer::sfx(SFX_TICK);
        paintLaps();
      } else {
        elapsed = 0;
        lapCount = 0;
        Buzzer::sfx(SFX_BACK);
        draw();
      }
      return true;
    default:
      return false;
  }
}

void tick(uint32_t now) {
  if (sliding) { slideFrame(now); return; }
  if (page == P_TIMER) { timerTick(); return; }
  if (page == P_REMIND) {
    // The day words and the bar's time move on with the minute.
    if (Clock::minuteOfDay() != shownBarMin && !rmAsk) drawRemind();
    return;
  }
  if (page == P_ALARM) {
    if (Clock::minuteOfDay() != shownBarMin) paintBarTime();
    // "Rings in ..." counts down a minute at a time; repaint when it changes.
    char l[40];
    alarmLine(l, sizeof(l));
    if (strcmp(l, shownStatus)) paintAlarmLine();
    return;
  }
  if (page == P_WATCH) {
    // A stopwatch on screen and counting keeps the device awake: sleep is a
    // reboot, and the time would be gone. Stopped, or with another screen in
    // front, the idle timer applies as usual.
    if (running) { Input::markActivity(); paintTime(nowElapsed(now)); }
    return;
  }
  if (!full && now - touchedAt >= FULL_MS) { full = true; drawClock(); return; }
  if (clockDigital && revealing) { revealFrame(now); return; }   // the way in first
  if (clockDigital) flipTick(now);
  int32_t sec = Clock::secondOfDay();
  if (sweeping && sec >= 0 && !clockDigital) { sweepTick(now, sec); return; }
  if (sec == shownSec) return;
  // Midnight changes the date in the corner, and a clock that just got set
  // changes everything; both are worth a full repaint.
  if ((sec >= 0) != (shownSec >= 0) || (sec >= 0 && sec < shownSec)) { drawClock(); return; }
  if (clockDigital) nextDigital(sec, now);
  else if (bandsFace) paintBands(sec);
  else paintFace(sec, false);
  shownSec = sec;
}

}  // namespace

void clockShowPage(uint8_t p) { nextPage = p < NPAGES ? p : (uint8_t)P_CLOCK; }

const App app_clock = { "Clock", iconClock, enter, leave, event, tick, 30, suspendClock, resumeClock };
