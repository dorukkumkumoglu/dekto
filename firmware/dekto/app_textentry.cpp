// app_textentry.cpp — a character palette for a wheel and three keys.
//
// The problem is that the only continuous control is one-dimensional and a
// keyboard is not. Three ways out were available and two were rejected:
//
//   Paged (shift/alt pages, 30-odd keys each) — fewer detents per character,
//   but the page you want is never the page you are on, and a mode you cannot
//   see is exactly what System 1-6 did not do.
//   Two-axis (wheel picks the row, then the column) — halves the travel and
//   doubles the clicks, and it needs a mode indicator for the same reason.
//   Flat — every printable character on screen at once, the wheel walking them
//   in reading order. No modes, nothing hidden, and the whole thing is legible
//   at a glance. That is this.
//
// It fits exactly: ASCII 33..126 is 94 characters, plus Space and Accept makes
// 96, which is 6 rows of 16 at 25x21 px under a 400x240 panel's field. Not one
// spare cell, which is why the two keys that get used most are not on the grid
// at all:
//
//   switch 2   delete — and when the field is empty it is not consumed, so the
//              kernel pops the screen. Backspace *is* "back" in a text field,
//              and it costs no cell and no second idiom.
//   hold 1     accept, the same thing the Accept key does, without the trip.
//
// A wheel detent moves one cell and repaints two of them: 42 dirty rows, well
// under a millisecond of SPI. Spinning it stays ahead of the hand.
#include "textentry.h"
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "buzzer.h"
#include "input.h"

namespace {

// ------------------------------------------------------------------ layout
constexpr int16_t KB_COLS = 16, KB_ROWS = 6;
constexpr int16_t KEY_W = SCREEN_W / KB_COLS;      // 25
inline int16_t keyH() { return hideKeyHints ? 26 : 21; }
constexpr int16_t KB_Y  = 80;                      // 80 + 6*21 = 206, clear of the key bar
constexpr uint8_t NKEYS = KB_COLS * KB_ROWS;       // 96

constexpr int16_t FLD_X = SAFE_X, FLD_Y = 42;
constexpr int16_t FLD_W = SCREEN_W - 2 * SAFE_X, FLD_H = 32;
constexpr int16_t TXT_X = FLD_X + 8, TXT_Y = FLD_Y + (FLD_H - 16) / 2;
constexpr int16_t TXT_W = FLD_W - 16 - 4;          // text, then room for the caret

// Row 0-1 lower case, 2-3 upper, 4 digits, 5 the brackets — with the six
// punctuation marks that actually turn up in a passphrase (. - _ @ ! ?) parked
// at the end of the first row, where the wheel reaches them soonest.
const char KEYS[] =
  "abcdefghijklmnop"
  "qrstuvwxyz.-_@!?"
  "ABCDEFGHIJKLMNOP"
  "QRSTUVWXYZ#$%&*+"
  "0123456789,:;'\"/"
  "()[]{}<>=^~`|\\";                               // 94 characters
constexpr uint8_t K_SPACE = 94, K_DONE = 95;

// One dropped character in that table silently shifts every key after it and
// leaves the last cell unreachable. Let the compiler count instead.
static_assert(sizeof(KEYS) - 1 == K_SPACE, "key table must fill the grid exactly");
static_assert(K_DONE + 1 == NKEYS, "Space and Accept take the last two cells");

// ------------------------------------------------------------------ state
const char* title = "Text";
const char* right = "";
char*   buf = nullptr;
uint8_t cap = 0;
uint8_t sel = 0;
bool    pending = false, accepted = false;
bool    caretOn = true;

// The wheel is stiff and the grid is 96 keys, so a turn is worth more keys the
// faster it is made: one key a detent while picking, up to five while
// travelling. The speed is detents a second, smoothed over the last few
// events; a pause or a change of direction drops back to one key a detent, so
// the last few keys before the target are always exact.
constexpr uint32_t ACCEL_IDLE_MS = 220;      // longer than this between turns: start slow
uint32_t turnedAt = 0;
float    turnRate = 0;                        // detents per second
int8_t   turnDir = 0;
int16_t accelerated(int8_t v) {
  uint32_t now = millis(), dt = now - turnedAt;
  int8_t dir = v > 0 ? 1 : -1;
  int16_t n = v > 0 ? v : -v;
  if (dt > ACCEL_IDLE_MS || dir != turnDir) turnRate = 0;
  else turnRate = turnRate * 0.5f + (n * 1000.0f / (dt ? dt : 1)) * 0.5f;
  turnedAt = now;
  turnDir = dir;
  int16_t gear = turnRate < 9 ? 1 : turnRate < 16 ? 2 : turnRate < 26 ? 3 : 5;
  return (int16_t)(dir * n * gear);
}

int16_t keyX(uint8_t i) { return (int16_t)(i % KB_COLS) * KEY_W; }
int16_t keyY(uint8_t i) { return KB_Y + (int16_t)(i / KB_COLS) * keyH(); }

// ------------------------------------------------------------------ field
void drawField() {
  gfx::fillRect(FLD_X, FLD_Y, FLD_W, FLD_H, gfx::WHITE);
  gfx::rect(FLD_X, FLD_Y, FLD_W, FLD_H, gfx::BLACK);
  gfx::rect(FLD_X + 1, FLD_Y + 1, FLD_W - 2, FLD_H - 2, gfx::BLACK);

  // Entry is append-and-delete only, so the interesting end is always the
  // right one: show the tail when it has outgrown the field.
  const char* s = buf ? buf : "";
  size_t from = strlen(s);
  int16_t w = 0;
  while (from > 0 && w + gfx::charW(s[from - 1], 2, false) <= TXT_W)
    w += gfx::charW(s[--from], 2, false);

  // The passphrase is shown in clear. On a 2.7 inch reflective panel held in
  // one hand there is no shoulder to surf, and a passphrase you cannot read
  // back is the likeliest reason a join fails after two minutes of dialling.
  // Bullets instead are one line: draw '*' rather than s[i].
  gfx::text(TXT_X, TXT_Y, s + from, 2, gfx::BLACK);

  if (caretOn) gfx::fillRect(TXT_X + w, TXT_Y - 1, 2, 20, gfx::BLACK);
}

// ------------------------------------------------------------------ keys
// The regular weight, not the bold the chrome uses: in a 25 px cell bold closes
// up 'm', 'w' and '%', and the one thing a key must be is unambiguous.
void drawKey(uint8_t i) {
  int16_t cx = keyX(i), cy = keyY(i);
  gfx::fillRect(cx, cy, KEY_W, keyH(), gfx::WHITE);

  if (i == K_SPACE) {                       // a space bar, drawn as one
    gfx::vline(cx + 6,  cy + 9, 7, gfx::BLACK);
    gfx::hline(cx + 6,  cy + 15, 14, gfx::BLACK);
    gfx::vline(cx + 19, cy + 9, 7, gfx::BLACK);
  } else if (i == K_DONE) {
    // Knocked out of a filled cell rather than drawn as ink: an outline
    // arrowhead would read as one more character ('>' sits in the same row);
    // a solid key reads as the emphasised one, which is what the ringed
    // default button does everywhere else in the OS.
    gfx::fillRect(cx + 1, cy + 1, KEY_W - 2, keyH() - 3, gfx::BLACK);
    for (int16_t k = 0; k < 6; k++) gfx::hline(cx + 9, cy + 4 + k,  k + 1, gfx::WHITE);
    for (int16_t k = 0; k < 6; k++) gfx::hline(cx + 9, cy + 10 + k, 6 - k, gfx::WHITE);
  } else {
    const char k[2] = { KEYS[i], 0 };
    gfx::text(cx + (KEY_W - gfx::charW(KEYS[i], 2, false)) / 2, cy + 1, k, 2, gfx::BLACK);
  }

  // Selection is XOR of the whole cell, as it is everywhere else in the OS.
  // Inset by one so two adjacent cells never look like one long bar, and short
  // of the rule so the lattice survives.
  if (i == sel) gfx::invertRect(cx + 1, cy + 1, KEY_W - 2, keyH() - 3);
  gfx::hline(cx, cy + keyH() - 1, KEY_W, gfx::BLACK);
}

void drawKeys() { for (uint8_t i = 0; i < NKEYS; i++) drawKey(i); }

// ------------------------------------------------------------------ screen
void enter() {
  gfx::clear(gfx::WHITE);
  ui::topBar(title, (right && *right) ? right : nullptr);
  caretOn = true;
  drawField();
  drawKeys();
  ui::keys("Type", "Delete", "Desktop", "Accept");
}

void commit(bool ok) {
  accepted = ok;
  pending  = true;      // set before the pop: the caller reads it in its enter()
  OS::back();
}

void typeKey() {
  if (!buf) return;
  uint8_t n = (uint8_t)strlen(buf);
  if (n + 1 >= cap) { Buzzer::sfx(SFX_DENY); return; }
  buf[n] = (sel == K_SPACE) ? ' ' : KEYS[sel];
  buf[n + 1] = 0;
  caretOn = true;
  drawField();
  Buzzer::sfx(SFX_TICK);
}

bool event(const Event& e) {
  switch (e.type) {
    case EV_ENC: {
      int16_t n = sel + accelerated(e.v);
      if (n < 0) n = 0;
      if (n >= NKEYS) n = NKEYS - 1;
      if (n == sel) { Buzzer::sfx(SFX_DENY); return true; }
      uint8_t old = sel;
      sel = (uint8_t)n;
      Buzzer::sfx(SFX_TICK);
      drawKey(old);
      drawKey(sel);
      return true;
    }

    case EV_SELECT:
      if (sel == K_DONE) commit(true);
      else               typeKey();
      return true;

    case EV_SELECT_LONG:
      commit(true);
      return true;

    case EV_BACK: {
      // Delete, until there is nothing left to delete — then this is a plain
      // "back" again and the kernel pops the screen. One key, two jobs, no
      // mode: the field's emptiness is the state and it is on screen.
      uint8_t n = buf ? (uint8_t)strlen(buf) : 0;
      if (n == 0) { accepted = false; pending = true; return false; }
      buf[n - 1] = 0;
      caretOn = true;
      drawField();
      Buzzer::sfx(SFX_BACK);
      return true;
    }

    case EV_HOME:
      accepted = false;
      pending  = true;
      return false;            // the kernel goes home; the caller sees a refusal

    default:
      return false;
  }
}

void tick(uint32_t now) {
  (void)now;
  caretOn = !caretOn;
  drawField();                 // 32 dirty rows twice a second
}

}  // namespace

namespace TextEntry {

void request(const char* t, const char* r, char* b, uint8_t c) {
  title = t;
  right = r;
  buf   = b;
  cap   = c;
  sel   = 0;
  turnRate = 0; turnDir = 0;
  pending = false;
  accepted = false;
}

bool take(bool* ok) {
  if (!pending) return false;
  pending = false;
  if (ok) *ok = accepted;
  return true;
}

}  // namespace TextEntry

const App app_textentry = { "Keyboard", nullptr, enter, nullptr, event, tick, 500 };
