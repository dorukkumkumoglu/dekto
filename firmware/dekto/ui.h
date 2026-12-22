// ui.h — what is left of the chrome once the menu bar and the window frames
// are gone.
//
// The System 1-6 character has to survive without a frame to hang it on, so it
// lives in four things instead: heavy Chicago-weight type, the 50%/25% fill
// patterns, XOR inversion for anything selected, and modal alerts: one 2 px
// border and the bar's dithered shadow, on the box and its button alike
// (the doubled border and ringed button went on 2026-12-12). Everything else is the
// app's, all 400x240 of it.
#pragma once
#include "gfx.h"
#include "settings.h"

namespace ui {

struct Rect { int16_t x, y, w, h; };

// The heading: a white bar, the title centred, a 2 px rule with a dithered
// shadow under it, in the same place as the home screen's. `right` is optional and set in the same weight, for a score
// or a state word. Content starts at CONTENT_Y.
void topBar(const char* title, const char* right = nullptr);
// While on, topBar, topBarRight and keys only set their words, straight on
// what is there: no white behind them and no rule (an open note's squared
// page, 2026-12-16).
void bareChrome(bool on);
void topBarRight(const char* right);          // repaint just that half
void topBarLeft(const char* left);            // a short word at the left, the time say; repaints it
// The bar's rule and shadow alone, for a screen that fills the bar itself
// (the home screen). The rule is the bar's last two rows and the shadow runs
// from TOPBAR_H to CONTENT_Y; BAR_TEXT_Y centres 14 px type or pips in the
// white above the rule.
constexpr int16_t BAR_RULE_Y = TOPBAR_H - 2;
constexpr int16_t BAR_TEXT_Y = TOPBAR_TEXT_Y;
void barRule();
// Just the shadow under the rule: dithered, or solid over a highlighted row.
void barShadow(bool dark);

void battery(int16_t x, int16_t y);           // 30x14 pip, home screen only
constexpr int16_t BELL_W = 15, BELL_H = 17;
void bell(int16_t x, int16_t y);              // BELL_W x BELL_H: the alarm is on, home screen only

// Signal strength, 0..4 ascending bars in 22x14. Unlit bars keep their outline
// rather than vanishing, so "one bar" and "out of range" are told apart by ink
// and not by counting empty space.
void signal(int16_t x, int16_t y, uint8_t bars);

// A name in a bold line that must not be cut short (a network name: two
// that differ only at the end are different networks). Drawn at the largest
// of the row size, the menu size, 2, 1.75, 1.5, 1.25 and 1x bold that fits in `w`, centred
// on the 14 px line whose top is `y`. 32 characters, a WiFi name's limit, fit at 1x in
// 224 px; only a name wider than `w` even at 1x is cut, with "..".
// `center`: centred in the box rather than starting at x.
void fitName(int16_t x, int16_t y, int16_t w, const char* name, uint8_t fg, bool center = false);

// 11x14 padlock: this network wants a passphrase. Drawn, not a glyph — there
// is no lock in a 5x7 ASCII table and a '#' would mean nothing.
void padlock(int16_t x, int16_t y);

// 30x14 radio pip (WIFI_W), home screen only. Sits beside the battery and reads the
// radio state for itself, the way battery() reads the gauge. `phase` is a
// free-running counter the caller bumps; it drives the sweep shown while the
// radio is scanning or joining and is ignored the rest of the time.
constexpr int16_t WIFI_W = 30;
void wifi(int16_t x, int16_t y, uint8_t phase = 0);

void button(int16_t x, int16_t y, int16_t w, int16_t h, const char* label,
            bool isDefault, bool pressed);

// The key bar along the foot of the screen. Labels sit over the switches they
// name: 1, 2 and 3 under the right three quarters; the left quarter is empty.
// Any label may be null for "does nothing here". `hold1` is what holding
// switch 1 does: in the empty left quarter, or in 1's place when 1 has no tap.
// Always one row: clears only from KEYS_SLIM, so a screen can run down to it.
void keys(const char* one, const char* two, const char* three,
          const char* hold1 = nullptr);
// The same labels for a screen drawn edge to edge (the desk): no band is
// cleared and there is no box; each label and arrow has a 2 px white outline
// so it reads over the art.
void keyTags(const char* one, const char* two, const char* three, const char* hint = nullptr);
// Where key `i`'s tag (0..2) for `label` starts, its white outline included:
// a long one is pulled left of its column to clear the bezel.
int16_t keyTagLeft(uint8_t i, const char* label);

// Modal alert, sized for the hand: 330x160, 3x title, 2x line, one big button.
void alert(const char* line1, const char* line2, const char* btn);
// The top bar's shadow (2 px of 50%, 2 of 25%) down and right of a box, for
// anything drawn over the screen. Clears its 4 px band first.
void shadow(int16_t x, int16_t y, int16_t w, int16_t h);
// The same, more prominent, for things standing on the desk: 2 px each of
// 75%, 50% and 25%, laid as ink only, so it darkens the art under it.
void deepShadow(int16_t x, int16_t y, int16_t w, int16_t h);

// A full-width list row, the shape every settings screen uses. Its type is
// the 23 px row size (gfx scale ROW_S), caps ROW_TEXT_DY below the row top.
// Bar titles and the launcher's names are a step smaller, MENU_S (22 px).
constexpr int16_t ROW_H = 35;   // 5 rows fit between the bar's shadow and the key bar
inline int16_t contentBottom() { return hideKeyHints ? SCREEN_H : KEYS_SLIM; }
inline uint8_t listRows() { return hideKeyHints ? 6 : 5; }
inline int16_t extraHeight() { return contentBottom() - KEYS_SLIM; }
constexpr float   MENU_S = 2.4f;
constexpr float   ROW_S = 2.7f;
constexpr int16_t RULE_H = 2, ROW_GAP = 12;
constexpr int16_t ROW_TEXT_DY = (ROW_H - RULE_H - 19) / 2;
// A label or value in the menu size, its caps ROW_TEXT_DY into the row at y.
void rowText(int16_t x, int16_t y, const char* s);
int16_t rowTextW(const char* s);
void row(int16_t y, const char* label, const char* value, bool selected, bool editing);
void rowCheck(int16_t y, const char* label, bool on, bool selected);   // label + onOff()
// A row that opens a screen of its own: a right-pointing arrow at its end in
// place of a value, with `value` (may be empty) set just left of it.
void rowMore(int16_t y, const char* label, const char* value, bool selected);
// A row that cannot be chosen just now: its ink broken up by a 50% screen,
// as System 6 dims a menu item. Call after drawing the row.
void rowDim(int16_t y);
// The end of every list row, for screens that draw their own content: inverts
// the band if selected, then rules it off with a full-width 2 px line.

void rowEnd(int16_t y, bool selected);
// An on/off switch, 45x25: a 2 px frame with a square knob, off at the
// left on white, on at the right on black. `ms` is how long ago it was
// flipped, for the slide; -1 for a switch at rest. rowCheck() sets it at the
// row's right end, where a row's value goes.
constexpr int16_t SWITCH_W = 45, SWITCH_H = 25;
void onOff(int16_t x, int16_t y, bool on, int16_t ms = -1);

// A thin scroll thumb, SCROLL_W px wide at column `x`, for text taller than
// its window: `h` px of track from `y0`, `shown` of `total` lines visible
// from `first`. Nothing when it all fits. XORed, so it shows on white and on
// black alike: repaint what is under it first. Respects the current clip.
constexpr int16_t SCROLL_W = 5;
void scrollMark(int16_t x, int16_t y0, int16_t h, float first, float shown, float total);

// ------------------------------------------------------------------ motion
// The launcher's feel, for everything else: a move arrives quickly, carries
// a few percent past and springs back once. settle() is how much of a move is
// still to go `ms` after it started: 1 at the start, a little below 0 at the
// overshoot, exactly 0 from MOTION_MS on.
constexpr uint32_t MOTION_MS = 280;
float settle(uint32_t ms);

// What the row being drawn is doing, set by List around each row it draws so
// row() and rowCheck() can play it without the app knowing: a value rolling
// in `valueDy` px from where it rests, a switch `checkMs` into its slide.
struct RowFx { int16_t valueDy = 0; int16_t checkMs = -1; };
extern RowFx rowFx;

// A scrolling list of ROW_H rows with the selection as a sliding band.
//
// The app owns what a row says: `row(idx, y)` draws row idx with its top at
// y, unselected (ui::row / rowCheck with selected = false). The list owns
// where rows are and which is selected, and moves both on a spring: the band
// stretches to the new row (its leading edge out front and a little past,
// the trailing edge following without overshoot, so it never comes away
// from the line it is leaving toward), and when the selection leaves the window the rows
// slide under it. A changed value rolls in from the side the wheel turned,
// and a flipped switch slides over. Call tick() every frame; it draws only while
// something moves, and only the rows the motion crosses.
// Each control owns its cadence. A reversal always starts with one detent.
struct Wheel {
  uint32_t last = 0;
  int8_t direction = 0;
  uint8_t speed = 0;
  void reset() { direction = 0; speed = 0; }
  int16_t turn(int16_t d, uint32_t now, bool longList = false) {
    int8_t sign = d > 0 ? 1 : -1;
    if (direction == sign && now-last < wheelSpinMs()) {
      if (speed < 3) ++speed;
    } else speed = 0;
    last = now;
    direction = sign;
    if (d != sign) return d;  // already coalesced
    if (longList && speed >= 2) return d * (speed == 3 ? 3 : 2);
    return wheelSpeed == WHEEL_QUICK && speed ? 2*d : d;
  }
  uint32_t time(uint32_t ms) const { return ms * (10 + 3*speed) / 10; }
  float curl() const { return 1.f - .08f*speed; }
};

struct List {
  Wheel wheel;
  uint8_t pace = 0;
  float tailOff = 0, bandVelocity = 0, scrollVelocity = 0;
  uint32_t travel(uint32_t ms) const { return ms * (10 + 3*pace) / 10; }
  int16_t y0 = CONTENT_Y;         // top of the first visible row
  uint8_t visible = 5;
  uint8_t count = 0;
  void  (*row)(uint8_t idx, int16_t y) = nullptr;
  uint8_t sel = 0, top = 0;
  // A list may dress its rows itself (Notes' stack of sheets, 2026-12-16):
  // `backdrop` paints behind them in place of white, `overhang` is how far a
  // row draws past its foot (under the next row, drawn after it), and with
  // `band` off there is no inverted band: the rows show the selection
  // themselves, from bandSpan.
  void  (*backdrop)(int16_t top, int16_t bottom) = nullptr;
  int16_t overhang = 0;
  bool    band = true;

  void setCount(uint8_t n);       // clamps sel and top; no motion
  void stop();                    // drop any motion in flight
  bool move(int16_t d);           // false at an end (nothing moved)
  void select(uint8_t idx);       // jump, no motion (a fresh list)
  void changed(int8_t dir);       // sel's value changed: roll it in
  void toggled();                 // sel's check box flipped: pop it, and the band with it
  void paint();                   // the whole window, as things stand now
  void refresh(uint8_t idx);      // one row's content changed: redraw it
  void tick(uint32_t now);
  bool moving(uint32_t now) const;
  int16_t rowY(uint8_t idx) const { return y0 + (idx - top) * ROW_H; }

  // Motion, as offsets from where things will come to rest.
  float    bandOff = 0, scrollOff = 0;
  uint32_t bandAt = 0, scrollAt = 0, fxAt = 0, popAt = 0;
  bool     popping = false;       // the band's pop on a click that changed something
  uint8_t  fxIdx = 0xFF, fxKind = 0;
  int8_t   fxDir = 0;
  int8_t   dir = 1;               // the last move: +1 down the list, -1 up
  int16_t  shownTop = 0, shownBot = 0;   // the band as last drawn
  bool     settling = false;      // a frame at rest is still owed
  bool     animOn = false;        // this list holds Display::animate on (tick)
  void     bandSpan(uint32_t now, int16_t& top, int16_t& bot) const;
  int16_t  scrollNow(uint32_t now) const;
  void     paintSpan(int16_t a, int16_t b, uint32_t now);
  int16_t  popGrow(uint32_t now) const;   // px the band reaches out each end, popping
};

// Asking before something is undone, in place in a list (Notes' Delete, AI's
// Remove API key): the highlighted row grows to two rows, pushing the rows under
// it down (or the ones over it up, near the bottom), and shows the action and
// Cancel as buttons over switches 1 and 2. close() shrinks it back. The screen
// puts up the matching key bar itself.
struct RowAsk {
  static constexpr uint32_t MS = 200;         // shrinking back
  // Growing (2026-12-16): the row opens a little past its size and settles;
  // its buttons do not move, they come into view as it opens.
  static constexpr uint32_t OPEN_MS = 230;
  const char* line = "";                      // the open row's own text (kept, not copied)
  const char* yes = "";                       // the button over switch 1
  uint32_t at = 0;
  bool  closing = false;
  float shown = -1;                           // as last drawn, 0..1; -1 is not up

  void open(const char* line, const char* yes, const List& l);   // draws the first frame
  void close();                               // starts shrinking back
  void shut() { shown = -1; closing = false; }   // gone at once (the action was taken)
  bool up() const { return shown >= 0; }
  void draw(const List& l, float k);
  void redraw(const List& l) { draw(l, shown < 0 ? 1 : shown); }
  // Animates. True once it has shrunk all the way: the screen repaints its list.
  bool tick(const List& l, uint32_t now);
};

// The page slide (2026-12-15; the Clock's pages first, then Weather's
// cities): the new page comes in from the side the wheel turned, the old one
// a screen's width ahead of it, ease-out with one overshoot and back, over
// SLIDE_MS. A caller keeps both screens whole (SCREEN_H * SCREEN_W/8 bytes
// each, as takeScreen copies them) and, each frame, puts slideRows at
// slideX's offset. It runs under Display::animate(true).
constexpr uint32_t SLIDE_MS = 420;
void takeScreen(uint8_t* to);
// Both screens have the top bar's rule (a solid black row): it can stay put.
bool bothBarred(const uint8_t* a, const uint8_t* b);
// Where the new page is, `ms` in: px from home, on the `dir` side (+1: it
// comes in from the right).
int16_t slideX(uint32_t ms, int8_t dir);
// A SectionSlide's offset for `order`, without the slide's frame: for a part
// that moves on its own, a beat behind, over a whole-screen slide.
int16_t sectionOffset(uint32_t ms, int8_t dir, float order);
// The cascade's easing (os.cpp's lists as they open, the Metronome's parts):
// how much of the way is left at `t`, 0..1. 1 to 0, eased out, dipping a
// little below once.
inline float cascade(float t) {
  if (t >= 1) return 0;
  constexpr float C1 = 0.6f, C3 = C1 + 1;
  const float u = t - 1;
  return -(C3 * u * u * u + C1 * u * u);
}
constexpr float CASCADE_TRAVEL = 0.4f;     // of the screen's width: from where a part starts
// The ink of a rectangle of a kept screen, drawn `dx` px to the side.
void shiftedInk(const uint8_t* src, int dx, int top, int bottom, int left, int right);
// In-app pages leave together and enter one element at a time.
struct SectionSlide {
  const uint8_t* page;
  int8_t dir;
  uint32_t ms;
  SectionSlide(const uint8_t* from, const uint8_t* to, int8_t direction, uint32_t elapsed);
  // `order` may be fractional: a smaller step between parts (Weather's).
  int16_t offset(float order) const;
  void part(float order, int top, int bottom, int left=0, int right=SCREEN_W) const;
  // Rows top..bottom are the new page's at once, as the key bar is: the top
  // bar's words and rule do not slide (2026-12-16).
  void hold(int top, int bottom) const;
};
// The frame: each row the two screens side by side, white past both ends,
// the screen a byte-shifted window on them. With `keepBar` the rule and its
// shadow rows are the new screen's, unmoved. A row solid black on both
// screens (a rule edge to edge) never moves.
void slideRows(const uint8_t* from, const uint8_t* to, int8_t dir, int16_t x, bool keepBar);

// The Finder's zoom-rects. Six XOR outlines expanding from one rect to the
// other; XOR means whatever was underneath comes back exactly.
void zoomRects(Rect from, Rect to);

}  // namespace ui
