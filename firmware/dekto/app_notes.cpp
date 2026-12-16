// app_notes.cpp — Notes: a list, one note at a time, and a voice to fill them.
//
// The list leads with "New note...", the way the chooser leads with networks
// and ends with "Other...": the one thing you can always do is a row you can
// point at, not a gesture you have to remember. A note opens full screen in
// 3x type when it is short enough, 2x bold when it is not, so up to a hundred
// characters always fit one screen read at arm's length.
//
// There is no keyboard here. A note is said, not typed: New Note and "say it
// again" both open the talk view, which is push-to-talk with the Assistant's
// mascot listening. What you said is the note when it fits; when it does not,
// the model condenses it (Assistant NOTE mode). The Assistant's chat writes
// notes too ("note: buy milk"), through the same Notes::add() and limits.
#include "apps.h"
#include "assistant.h"
#include "assistant_text.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "display.h"
#include "net.h"
#include "notes.h"
#include "mascot.h"
#include "wallclock.h"
#include <math.h>
#if __has_include(<esp_heap_caps.h>)
#include <esp_heap_caps.h>
#define NOTES_PSRAM 1
#endif

namespace {

enum : uint8_t { V_LIST, V_NOTE, V_CONFIRM, V_ALERT, V_TALK };
// The talk view follows the Assistant until a result arrives, then holds its
// own outcome: the Assistant is dismissed the moment the note is taken.
enum : uint8_t { TK_LIVE, TK_SAVED, TK_FAILED };

constexpr uint8_t VISIBLE   = 5;               // the key bar is one row, so five fit
static_assert(CONTENT_Y + VISIBLE * ui::ROW_H <= KEYS_SLIM, "rows run into the key bar");
// Text is cut and wrapped by measured width (the face is proportional);
// LINE_CAP only bounds the buffers.
constexpr int16_t LINE_W    = SCREEN_W - 2 * PAD_X;   // 368 px between margins
constexpr uint8_t LINE_CAP  = 80;
constexpr uint8_t BIG_ROWS  = 5;
constexpr int16_t BIG_Y     = CONTENT_Y + 12;
constexpr int16_t BIG_LINE  = 26;
constexpr uint8_t MID_ROWS  = 7;               // a hundred characters wraps to five or six
constexpr int16_t MID_LINE  = 20;
constexpr float   STAMP_S   = 1.5f;            // the date under a note

// Turning the wheel on an open note turns the page (2026-12-16; it slid
// sideways, as Weather's cities do, before): the notebook is bound down the
// left edge, so the next note is found by lifting this page from its right
// edge and turning it over to the left, and the one before comes back down
// over it. The screens before and after are kept while it moves and given
// back when the note closes. The leaf is News' (app_news.cpp drawTurn): a
// strip of paper hinged at the binding, its free edge leading so it curls,
// each column put on screen with a little perspective and shaded by how far
// it is turned from the lamp; the back of the page is blank paper.
constexpr size_t SCREEN_BYTES = (size_t)SCREEN_H * (SCREEN_W / 8);
constexpr int16_t STRIDE = SCREEN_W / 8;
uint8_t* shotA = nullptr;
uint8_t* shotB = nullptr;
bool     sliding = false;                       // a turn is under way
int8_t   slideDir = 1;                          // +1: to the next note
uint32_t slideAt = 0;

// The leaf's working arrays, taken with the screens and given back with them:
// in PSRAM where there is any, so the ~11 KB never comes out of the internal
// RAM the Assistant's TLS needs.
constexpr int FLIP_SS = 2, FLIP_N = SCREEN_W * FLIP_SS;
constexpr size_t FLIP_FLOATS = 2 * (FLIP_N + 1) + FLIP_N + SCREEN_W;
float*   flipMem = nullptr;
void* bigAlloc(size_t n) {
#ifdef NOTES_PSRAM
  if (void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) return p;
#endif
  return malloc(n);
}

constexpr uint32_t FLIP_MS = 440;               // 420 at first: too quick; 700 then dragged (2026-12-16)
constexpr float    FLIP_CAM = 3000;             // eye to page, px: how much the leaf grows as it rises
constexpr float    FLIP_LEAD = 0.7f;            // how far the free edge runs ahead of the binding (0.35 at first)
constexpr float    FLIP_CURL = 1.0f;            // >1 puts the bend out toward the free edge; 1 is one even
                                                // arc down the page, the rounder curl asked for (1.7 at first)
// Only the part of the turn with paper on screen is played: forward, from
// lying flat until the page has gone past the binding (68% of the way over,
// simulated); back, from where it first comes over the binding (50%). The
// rest was time spent with the page off the left edge, which made the turn
// look over in half its time.
constexpr float    FLIP_FWD_END = 0.68f, FLIP_BACK_FROM = 0.5f;
// Back plays less of the turn than forward, so it gets less time: the paper
// moves at the same speed both ways (it took FLIP_MS too, and dragged).
constexpr uint32_t FLIP_BACK_MS = (uint32_t)(FLIP_MS * (1 - FLIP_BACK_FROM) / FLIP_FWD_END + 0.5f);
constexpr int      FLIP_SHADE = 11;             // of 16: the leaf turned right away from the light
constexpr float    LAMP_X = -0.35f, LAMP_Z = 0.94f;   // in front, over the left shoulder
constexpr uint8_t  BAYER[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };

inline void ink(int16_t x, int16_t y, bool white) {
  uint8_t& b = Display::fb[y][x >> 3];
  uint8_t m = (uint8_t)(1u << (x & 7));
  if (white) b |= m; else b &= (uint8_t)~m;
}
inline bool white(const uint8_t* shot, int16_t x, int16_t y) {
  return (shot[y * STRIDE + (x >> 3)] >> (x & 7)) & 1;
}
// Off at once and settling gently (2026-12-16: it eased in as well, which
// read as lag before the page moved): ease-out, quadratic (cubic threw the
// page over in 120 ms and then left a sliver at the binding).
float ease01(float x) { x = x < 0 ? 0 : x > 1 ? 1 : x; const float u = 1 - x; return 1 - u * u; }

// The page under the leaf darkened just past its edge: dark and narrow while
// the leaf is close, paler and wider as it stands up.
void flipShadow(int16_t from, int16_t width, float level) {
  if (width < 1 || level < 0.5f) return;
  for (int16_t x = from; x < from + width; x++) {
    if (x < 0 || x >= SCREEN_W) continue;
    float q = 1 - (float)(x - from) / width;
    int lv = (int)(level * q * q + 0.5f);
    if (lv <= 0) continue;
    for (int16_t y = 0; y < SCREEN_H; y++)
      if (BAYER[y & 3][x & 3] < lv) ink(x, y, false);
  }
}

void noteChrome();

// One frame, `t` from 0 to 1.
void flipFrame(float t) {
  // Forward, the old page is the leaf and the new one lies under it; back,
  // the new page is the leaf, coming down over the old.
  const uint8_t* base = slideDir > 0 ? shotB : shotA;
  const uint8_t* leaf = slideDir > 0 ? shotA : shotB;
  const float p = slideDir > 0 ? ease01(t) * FLIP_FWD_END : FLIP_BACK_FROM + ease01(t) * (1 - FLIP_BACK_FROM);
  float e = p * (1 + FLIP_LEAD), f = p * (1 + FLIP_LEAD) - FLIP_LEAD;
  e = e > 1 ? 1 : e; f = f < 0 ? 0 : f;
  if (slideDir < 0) { e = 1 - e; f = 1 - f; }
  const float aE = 3.1415927f * e, aF = 3.1415927f * f;

  // Walk the leaf out from the binding, half a pixel at a time.
  constexpr int SS = FLIP_SS, N = FLIP_N;
  float* sx = flipMem; float* sz = sx + N + 1; float* sa = sz + N + 1;
  float X = 0, Z = 0, xmax = 0, zmax = 0;
  sx[0] = 0; sz[0] = 0;
  for (int i = 1; i <= N; i++) {
    float a = aF + (aE - aF) * powf((i - 0.5f) / N, FLIP_CURL);
    sa[i - 1] = a;
    X += cosf(a) / SS; Z += sinf(a) / SS;
    sx[i] = X * FLIP_CAM / (FLIP_CAM - Z); sz[i] = Z;
    if (sx[i] > xmax) xmax = sx[i];
    if (Z > zmax) zmax = Z;
  }

  // The page underneath. Since 2026-12-16 the page is the whole screen
  // (title and keys written on it), so the whole of it turns.
  for (int16_t y = 0; y < SCREEN_H; y++) memcpy(Display::fb[y], base + y * STRIDE, STRIDE);
  float lift = zmax < 8 ? zmax / 8 : 1;
  flipShadow((int16_t)xmax, (int16_t)(3 + zmax * 0.12f), lift * (11 - zmax * 0.02f));

  // The leaf, a column at a time; where it curls over itself the nearer part
  // wins. It is the whole page, cut at the panel's edges as it rises.
  float* zb = sa + N;
  for (int16_t x = 0; x < SCREEN_W; x++) zb[x] = -1;
  const float y0 = 0, y1 = SCREEN_H, cy = (y0 + y1) * 0.5f;
  for (int i = 0; i < N; i++) {
    float x0 = sx[i], x1 = sx[i + 1];
    float z = (sz[i] + sz[i + 1]) * 0.5f, k = FLIP_CAM / (FLIP_CAM - z);
    bool up = x1 >= x0;                         // the written side faces the screen
    int16_t u = (int16_t)(i / SS);
    float nx = -sinf(sa[i]), nz = cosf(sa[i]);
    if (!up) { nx = -nx; nz = -nz; }
    float lit = nx * LAMP_X + nz * LAMP_Z;
    if (lit < 0) lit = 0;
    if (lit > LAMP_Z) lit = LAMP_Z;
    int lv = (int)(FLIP_SHADE * powf(1 - lit / LAMP_Z, 1.4f) + 0.5f);
    bool lifted = z > 1;
    bool edge = lifted && i >= N - SS;          // its free edge, drawn as a line
    int16_t top = (int16_t)ceilf(cy - (cy - y0) * k), bot = (int16_t)floorf(cy + (y1 - cy) * k - 0.01f);
    if (top < 0) top = 0;
    if (bot > SCREEN_H - 1) bot = SCREEN_H - 1;
    int16_t a = (int16_t)floorf(x0 < x1 ? x0 : x1), b = (int16_t)floorf(x0 < x1 ? x1 : x0);
    const float ik = 1 / k;
    for (int16_t x = a; x <= b; x++) {
      if (x < 0 || x >= SCREEN_W || z < zb[x]) continue;
      zb[x] = z;
      float vf = cy + (top + 0.5f - cy) * ik;
      for (int16_t y = top; y <= bot; y++, vf += ik) {
        int16_t v = (int16_t)vf;
        if (v < y0) v = (int16_t)y0;
        if (v >= y1) v = (int16_t)(y1 - 1);
        bool w = up ? white(leaf, u, v) : true;
        if (w && BAYER[y & 3][x & 3] < lv) w = false;
        if (edge) w = false;
        ink(x, y, w);
      }
    }
  }
  noteChrome();                               // the words stay where they are
  Display::markRows(0, SCREEN_H - 1);
}

// The turn put down where it ends: the new note as it is. `rest`: back to
// the idle clock; not when another turn follows at once.
void land(bool rest = true) {
  if (!sliding) return;
  sliding = false;
  if (rest) Display::animate(false);
  for (int16_t y = 0; y < SCREEN_H; y++) memcpy(Display::fb[y], shotB + y * STRIDE, STRIDE);
  noteChrome();
  Display::markRows(0, SCREEN_H - 1);
}

void slideFrame(uint32_t now) {
  const uint32_t ms = now - slideAt;
  const uint32_t len = slideDir > 0 ? FLIP_MS : FLIP_BACK_MS;
  if (ms >= len) { land(); return; }
  flipFrame((float)ms / len);
}

void freeShots() {
  land();
  free(shotA); free(shotB); free(flipMem);
  shotA = shotB = nullptr; flipMem = nullptr;
}

// The talk view is laid out exactly like the Assistant's screen, so the mascot
// does not jump between the two: the same stage, its floor midway between the
// bar and the key bar (it stood 35 px lower until 2026-12-15), and the text
// in the same place and the same 19 px body face.
constexpr int16_t TALK_W = 240;
constexpr int     ROWS = 7;
constexpr int16_t TALK_X = 14, TALK_Y = CONTENT_Y + 6, TALK_PITCH = 20;
constexpr float   TALK_S = 2.1f;
constexpr int16_t STAGE_X = SCREEN_W - SAFE_X - 128, STAGE_Y = CONTENT_Y + 2;
constexpr int16_t STAGE_FLOOR = (CONTENT_Y + KEYS_SLIM) / 2 + 36;
constexpr int16_t STAGE_W = 128, STAGE_H = STAGE_FLOOR + 8 - STAGE_Y;
constexpr uint32_t SAVED_HOLD_MS = 1200;       // long enough to see it land

uint8_t view = V_LIST, returnTo = V_LIST;
ui::List list;                                 // list rows: 0 is New Note, i+1 is note i
uint8_t& sel = list.sel;
uint8_t& top = list.top;
uint8_t cur = 0;                               // the note open in V_NOTE
const char* alertTitle = "";
const char* alertWhy = "";

bool     redo = false;                         // talk replaces note `cur` rather than adding
uint8_t  talk = TK_LIVE;
uint32_t talkDoneAt = 0, paintedRev = 0, lastPaint = 0;
uint8_t  shownState = 0xFF;
char     heard[Notes::TEXT_MAX + 1];
const char* failWhy = "";
char     talkText[400];

uint8_t rowCount() { return (uint8_t)(Notes::count() + 1); }
int16_t rowY(uint8_t slot) { return CONTENT_Y + slot * ui::ROW_H; }

// The corner (2026-12-16; it was the count out of the store's sixteen, which
// read as nonsense): on a note, which one out of how many, "2/5"; on New note,
// how many there are; nothing when there are none.
void drawCount() {
  char v[12] = "";
  const unsigned n = Notes::count();
  if (sel > 0 && sel <= n) snprintf(v, sizeof(v), "%u/%u", (unsigned)sel, n);
  else if (n) snprintf(v, sizeof(v), "%u note%s", n, n == 1 ? "" : "s");
  ui::topBarRight(v);
}

// A row's words: "New note..." or the note, cut to the row with "...".
void rowLine(uint8_t idx, char (&line)[LINE_CAP + 1]) {
  if (idx == 0) {
    strlcpy(line, "New note...", sizeof(line));
  } else {
    // A note that does not fit is cut on a character and marked, not wrapped:
    // the row is a handle on the note, and the note itself is one press away.
    const char* t = Notes::text((uint8_t)(idx - 1));
    if (ui::rowTextW(t) <= LINE_W && strlen(t) <= LINE_CAP) strlcpy(line, t, sizeof(line));
    else {
      size_t k = 0;
      int16_t w = ui::rowTextW("...");
      while (t[k] && k < LINE_CAP - 3 && w + gfx::charW(t[k], ui::ROW_S, true) <= LINE_W)
        w += gfx::charW(t[k++], ui::ROW_S, true);
      memcpy(line, t, k); strcpy(line + k, "...");
    }
  }
}

void drawRow(uint8_t idx, int16_t y) {
  gfx::fillRect(0, y, SCREEN_W, ui::ROW_H, gfx::WHITE);
  char line[LINE_CAP + 1];
  rowLine(idx, line);
  ui::rowText(PAD_X, y, line);
  ui::rowEnd(y, false);
}

// ------------------------------------------------------------------ delete
// Asking before a delete happens in the list itself: the highlighted note
// grows taller, pushing the rows under it down (or the ones over it up, near
// the bottom), and shows Delete and Cancel over switches 1 and 2. Cancel
// shrinks it back.
// (ui::RowAsk, shared with the AI settings' Remove API key.)
void drawView();
ui::RowAsk ask;
char askLine[LINE_CAP + 1];

void openConfirm(uint8_t from) {
  returnTo = from;
  view = V_CONFIRM;
  ui::topBar("Notes");
  drawCount();
  ui::keys("Delete", "Cancel", "Desktop");
  rowLine(sel, askLine);
  ask.open(askLine, "Delete", list);
}

void closeConfirm() {
  if (returnTo == V_NOTE) { ask.shut(); view = V_NOTE; drawView(); return; }   // nothing to shrink back into
  ask.close();
}

// What 1 does on the row picked: New Note makes one, a note opens.
void drawListKeys() {
  bool note = sel > 0;
  ui::keys(note ? "Open" : "New note", "Back", "Desktop", note ? "Delete" : nullptr);
}

void drawList() {
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, SCREEN_H - CONTENT_Y, gfx::WHITE);
  list.visible = VISIBLE;
  list.row = drawRow;
  list.setCount(rowCount());
  list.paint();
  if (!Notes::count()) {
    gfx::textCenter(SCREEN_W / 2, rowY(1) + 20, "No notes yet.", 2, gfx::BLACK);
    gfx::textCenter(SCREEN_W / 2, rowY(1) + 50, "Press 1 on New Note and say it,", 1, gfx::BLACK);
    gfx::textCenter(SCREEN_W / 2, rowY(1) + 64, "or tell the Assistant \"note: ...\".", 1, gfx::BLACK);
  }
  drawCount();
  drawListKeys();
}

// Squared paper, as a school notebook's page (2026-12-16): faint dotted rules
// GRID apart, laid so a line of the 3x type fills two squares and sits on a
// rule. The dots are the screen's own 25% dither, so where two rules cross
// the dots agree (50% was tried: it fought the thin date line).
constexpr int16_t GRID = BIG_LINE / 2;                       // 13 px
constexpr int16_t GRID_Y0 = BIG_Y + 7 * 3 + 2 - 2 * GRID;    // a rule just under the first line's type
constexpr int16_t GRID_X0 = (SCREEN_W - (SCREEN_W / GRID - 1) * GRID) / 2;
constexpr uint8_t GRID_PCT = 25;
// The whole screen since 2026-12-16: no bar, no rule, no key strip; the
// title, the count and the key labels are written on the page.
void squared() {
  int16_t y0 = GRID_Y0;
  while (y0 - GRID >= 0) y0 -= GRID;
  for (int16_t y = y0; y < SCREEN_H; y += GRID) gfx::darken(0, y, SCREEN_W, 1, GRID_PCT);
  for (int16_t x = GRID_X0; x < SCREEN_W; x += GRID) gfx::darken(x, 0, 1, SCREEN_H, GRID_PCT);
}

// The words that stay put while the pages turn under them (2026-12-16): the
// title, which note out of how many, and the keys, set on the page as it is.
void noteChrome() {
  char v[24];
  // Which note this is, out of how many (the characters used were here until
  // 2026-12-16: not worth the corner).
  snprintf(v, sizeof(v), "%u/%u", (unsigned)(cur + 1), (unsigned)Notes::count());
  ui::bareChrome(true);
  ui::topBar("Notes", v);
  ui::keys("Say again", "List", "Desktop", "Delete");
  ui::bareChrome(false);
}

// Note `idx`'s page alone: the paper, the note and its date.
void notePage(uint8_t idx) {
  gfx::fillRect(0, 0, SCREEN_W, SCREEN_H, gfx::WHITE);
  squared();
  const char* t = Notes::text(idx);
  // 3x when the whole note fits in five lines of it, otherwise 2x bold.
  char line[LINE_CAP + 1];
  size_t pos = 0;
  uint8_t lines = 0;
  auto adv3 = [](char c) { return gfx::charW(c, 3, true); };
  auto adv2 = [](char c) { return gfx::charW(c, 2, true); };
  while (t[pos]) { pos = AssistantText::lineW(t, pos, line, LINE_CAP, LINE_W, adv3); ++lines; }
  bool big = lines <= BIG_ROWS;
  uint8_t rows = big ? BIG_ROWS : MID_ROWS;
  int16_t pitch = big ? BIG_LINE : MID_LINE;
  pos = 0;
  uint8_t r = 0;
  for (; r < rows && t[pos]; r++) {
    pos = big ? AssistantText::lineW(t, pos, line, LINE_CAP, LINE_W, adv3)
              : AssistantText::lineW(t, pos, line, LINE_CAP, LINE_W, adv2);
    gfx::textB(PAD_X, BIG_Y + r * pitch, line, big ? 3 : 2, gfx::BLACK);
  }
  // The date sits under the last line rather than at a fixed foot, so a short
  // note does not float above a gap with its date stranded at the bottom.
  char stamp[24];
  Clock::stampStr(Notes::savedAt(idx), stamp, sizeof(stamp));
  // 1.5x since 2026-12-16 (it was the 1x face, hard to read at arm's length).
  if (stamp[0]) gfx::textF(PAD_X, BIG_Y + r * pitch + 8, stamp, STAMP_S, false, gfx::BLACK);
  Display::markRows(0, SCREEN_H - 1);
}

void drawNote() {
  notePage(cur);
  noteChrome();
}

// ------------------------------------------------------------------ talk
Net::Access shownNet=Net::DISCONNECTED;
bool shownReady=false;
bool ready() { return Assistant::configured() && Net::state() == Net::ONLINE && Clock::valid(); }

const char* talkWord() {
  if (talk == TK_SAVED) return "Saved";
  if (talk == TK_FAILED) return "Not saved";
  switch (Assistant::state()) {
    case Assistant::RECORDING:    return "Listening";
    case Assistant::TRANSCRIBING:
    case Assistant::THINKING:     return "Writing";
    case Assistant::CANCELLING:   return "Stopping";
    case Assistant::ERROR:        return "Try again";
    default:
      if (!Assistant::configured()) return "No key";
      if (Net::access()==Net::JOINING) return "Joining";
      if (Net::state()!=Net::ONLINE) return "Offline";
      return ready() ? "Ready" : "Syncing";
  }
}

Mascot::Mood talkMood() {
  if (talk == TK_SAVED) return Mascot::HAPPY;
  if (talk == TK_FAILED) return Mascot::SAD;
  switch (Assistant::state()) {
    case Assistant::RECORDING:    return Mascot::LISTEN;
    case Assistant::TRANSCRIBING:
    case Assistant::THINKING:     return Mascot::THINK;
    case Assistant::ERROR:        return Mascot::SAD;
    case Assistant::CANCELLING:   return Mascot::SLEEPY;
    default:                      return ready() ? Mascot::IDLE : Mascot::SLEEPY;
  }
}

void buildTalk() {
  char* t = talkText;
  size_t cap = sizeof(talkText);
  if (talk == TK_SAVED) { snprintf(t, cap, "Saved:\n\n%s", heard); return; }
  if (talk == TK_FAILED) { snprintf(t, cap, "Not saved.\n%s.\n\nHold 1 to try again.", failWhy); return; }
  const char* q = Assistant::question();
  char shown[300];
  AssistantText::displayText(q, shown, sizeof(shown));
  switch (Assistant::state()) {
    case Assistant::RECORDING:
      snprintf(t, cap, "%s", shown[0] ? shown : "Listening.\n\nRelease 1 when\nyou are done.");
      return;
    case Assistant::TRANSCRIBING:
    case Assistant::THINKING:
      // Long dictation goes through the model to be condensed, which is the
      // only wait here worth naming.
      snprintf(t, cap, "%s\n\nWriting it down...", shown);
      return;
    case Assistant::CANCELLING:
      snprintf(t, cap, "Stopping.");
      return;
    case Assistant::ERROR:
      snprintf(t, cap, "%s\n\nHold 1 to try again.", Assistant::error());
      return;
    default:
      if (!Assistant::configured()) snprintf(t, cap, "Set my OpenAI key first:\nSettings, AI, Hotspot\nAPI setup.");
      else if (Net::state() != Net::ONLINE) snprintf(t, cap, "%s", Net::offlineMessage());
      else if (!Clock::valid()) snprintf(t, cap, "Syncing the time.\n\nWait a few seconds.");
      else snprintf(t, cap, redo ? "Hold 1 and say the\nnote again.\n\nIt replaces this one."
                                  : "Hold 1 and say\nthe note.\n\nUp to %u\ncharacters.",
                    (unsigned)Notes::TEXT_MAX);
  }
}

void drawTalkText() {
  buildTalk();
  gfx::fillRect(TALK_X, TALK_Y, TALK_W, ROWS * TALK_PITCH, gfx::WHITE);
  char line[LINE_CAP + 1];
  size_t pos = 0;
  for (int r = 0; r < ROWS && talkText[pos]; ++r) {
    pos = AssistantText::lineW(talkText, pos, line, LINE_CAP, TALK_W,
                               [](char c) { return gfx::charW(c, TALK_S, false); });
    gfx::textF(TALK_X, TALK_Y + r * TALK_PITCH, line, TALK_S, false, gfx::BLACK);
  }
  ui::topBarRight(talkWord());
  paintedRev = Assistant::revision();
  shownState = Assistant::state();
  lastPaint = millis();
}

void drawTalk() {
  shownNet=Net::access(); shownReady=ready();
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, SCREEN_H - CONTENT_Y, gfx::WHITE);
  ui::topBar(redo ? "Say it again" : "New note", talkWord());
  drawTalkText();
  bool busy = Assistant::busy();
  bool setup = talk!=TK_SAVED && Assistant::configured() && Net::needsSetup();
  ui::keys(busy ? "Let go: save" : setup ? "Network" : nullptr, busy ? "Cancel" : "Back", "Desktop",
           !busy && ready() && talk!=TK_SAVED ? "Talk" : nullptr);
  Mascot::place(STAGE_X, STAGE_Y, STAGE_W, STAGE_H);
  Mascot::setMood(talkMood(), millis());
  Mascot::paint();
}

// ------------------------------------------------------------------ views
void drawView() {
  if (view == V_TALK) { drawTalk(); return; }
  ui::topBar("Notes");
  switch (view) {
    case V_NOTE: drawNote(); break;
    case V_CONFIRM:
      drawCount();
      ui::keys("Delete", "Cancel", "Desktop");
      ask.redraw(list);
      break;
    case V_ALERT:
      gfx::fillRect(0, CONTENT_Y, SCREEN_W, SCREEN_H - CONTENT_Y, gfx::WHITE);
      ui::alert(alertTitle, alertWhy, "OK");
      break;
    default: drawList(); break;
  }
}

void showList(uint8_t select) {
  view = V_LIST;
  list.setCount(rowCount());
  list.select(select);
  list.setCount(rowCount());                     // pulls `top` back if the list shrank
  drawView();
}

void showAlert(const char* title, const char* why) {
  alertTitle = title;
  alertWhy = why;
  view = V_ALERT;
  Buzzer::sfx(SFX_DENY, CAT_ALERT);
  drawView();
}

void openTalk(bool again) {
  if (Assistant::configured() && Net::access()==Net::DISCONNECTED) Net::joinBest();
  redo = again;
  talk = TK_LIVE;
  heard[0] = 0;
  Assistant::dismiss();                        // a stale result is not this note
  view = V_TALK;
  drawView();
}

// Leaving a dictation in flight abandons it; leaving a finished one forgets it.
void endTalk() {
  if (Assistant::mode() != Assistant::NOTE) return;
  if (Assistant::busy()) Assistant::cancel();
  else Assistant::dismiss();
}

void closeTalk() {
  endTalk();
  if (redo) { view = V_NOTE; drawView(); }
  else showList(talk == TK_SAVED ? 1 : 0);     // a new note is the newest
}

// The note comes out of the Assistant once, here, and goes where this view was
// opened for. Notes judges the limits; the Assistant only proposes.
void takeNote(uint32_t now) {
  const char* said = Assistant::note();
  Notes::Result r = redo ? Notes::edit(cur, said) : Notes::add(said, Clock::epoch());
  Notes::clean(said, heard, sizeof(heard));
  Assistant::dismiss();
  if (r == Notes::OK) {
    talk = TK_SAVED;
    Buzzer::sfx(SFX_SELECT, CAT_ALERT);
  } else {
    talk = TK_FAILED;
    failWhy = Notes::why(r);
    Buzzer::sfx(SFX_DENY, CAT_ALERT);
  }
  talkDoneAt = now;
  drawTalk();
}

bool talkEvent(const Event& e) {
  switch (e.type) {
    case EV_SELECT_DOWN:
      if (talk == TK_SAVED || Assistant::busy()) return true;
      if (!ready()) {
        if (Net::access()==Net::DISCONNECTED) Net::joinBest();
        drawTalk(); return true;
      }
      talk = TK_LIVE;
      // Paint and flush the listening face before the microphone starts, as
      // the Assistant does: I2S bring-up stalls the loop for a moment.
      Mascot::setMood(Mascot::LISTEN, millis());
      gfx::fillRect(TALK_X, TALK_Y, TALK_W, ROWS * TALK_PITCH, gfx::WHITE);
      gfx::textF(TALK_X, TALK_Y, "Listening.", TALK_S, false, gfx::BLACK);
      Mascot::paint();
      Display::flushNow();
      Assistant::startRecording(Assistant::NOTE);
      drawTalk();
      return true;
    case EV_SELECT:
      if (talk!=TK_SAVED && Assistant::configured() && Net::needsSetup()) OS::open(&app_wifi);
      return true;
    case EV_SELECT_UP:
      if (Assistant::state() == Assistant::RECORDING) { Assistant::finishRecording(); drawTalk(); }
      return true;
    case EV_BACK:
      if (Assistant::busy()) { Assistant::cancel(); drawTalk(); return true; }
      closeTalk();
      return true;
    case EV_HOME: case EV_HOME_LONG:
      return false;
    default:
      return true;                               // the wheel and taps do nothing here
  }
}

void tickTalk(uint32_t now) {
  if (talk == TK_SAVED) {
    if (now - talkDoneAt >= SAVED_HOLD_MS) closeTalk();
  } else if (talk == TK_LIVE && Assistant::mode() == Assistant::NOTE &&
             Assistant::state() == Assistant::READY) {
    takeNote(now);
  } else if (Assistant::state() != shownState || shownNet!=Net::access() || shownReady!=ready()) {
    drawTalk();
  } else if (Assistant::revision() != paintedRev && now - lastPaint >= 100) {
    drawTalkText();                              // live transcript, coalesced
  }
  if (view != V_TALK) return;
  Mascot::setMood(talkMood(), now);
  Mascot::tick(now, Assistant::level());
}

// ------------------------------------------------------------------ app
void enter() {
  gfx::clear(gfx::WHITE);
  if (OS::returningFrom(&app_wifi)) { openTalk(redo); return; }
  top = 0;
  showList(0);
}

void leave() {
  freeShots();
  if (view == V_TALK) endTalk();
  view = V_LIST;
}

void suspendNotes() {
  freeShots();
  list.stop();
  // Never restart a microphone after an interruption without a fresh press.
  if (view == V_TALK) endTalk();
  if (view == V_CONFIRM) { ask.shut(); view = returnTo; }
}
void resumeNotes() {
  if (view == V_LIST) showList(sel);
  else if (view == V_TALK) {
    if (talk == TK_SAVED) closeTalk();
    else openTalk(redo);
  } else drawView();
}

void deleteCurrent() {
  ask.shut();
  Notes::Result r = Notes::remove(cur);
  if (r != Notes::OK) { showAlert("Not deleted", Notes::why(r)); return; }
  Buzzer::sfx(SFX_BACK);
  showList((uint8_t)(cur + 1));                // the row that slid into its place
}

bool event(const Event& e) {
  if (view == V_TALK) return talkEvent(e);
  if (e.type == EV_HOME || e.type == EV_HOME_LONG) return false;

  if (view == V_CONFIRM) {
    if (ask.closing) return true;
    if (e.type == EV_SELECT) { deleteCurrent(); return true; }
    // Back, or turning the wheel away from it, keeps the note.
    if (e.type == EV_BACK || e.type == EV_ENC) { Buzzer::sfx(SFX_BACK); closeConfirm(); return true; }
    return true;
  }
  if (view == V_ALERT) {
    if (e.type == EV_SELECT || e.type == EV_BACK) { showList(sel); return true; }
    return true;
  }
  if (view == V_NOTE) {
    if (e.type != EV_ENC) freeShots();
    switch (e.type) {
      case EV_ENC: {
        // Turning through notes without going back to the list, oldest at the
        // far end, the same direction the list runs. The notes go round
        // (2026-12-16): past the last is the first again, and before the
        // first is the last; the page still turns the way the wheel went.
        const int16_t count = Notes::count();
        if (count < 2) { Buzzer::sfx(SFX_DENY); return true; }
        int16_t n = (int16_t)(((cur + e.v) % count + count) % count);
        Buzzer::sfx(SFX_TICK);
        land(false);
        if (!shotA) shotA = (uint8_t*)bigAlloc(SCREEN_BYTES);
        if (!shotB) shotB = (uint8_t*)bigAlloc(SCREEN_BYTES);
        if (!flipMem) flipMem = (float*)bigAlloc(FLIP_FLOATS * sizeof(float));
        // Fast before the new note is set, not after: its type is the turn's
        // first cost.
        const bool canTurn = shotA && shotB && flipMem;
        // Only the pages turn: both are kept bare, and the title and keys
        // are set over every frame.
        if (canTurn) { Display::animate(true); notePage(cur); ui::takeScreen(shotA); }
        cur = (uint8_t)n;
        if (!canTurn) { drawNote(); Display::animate(false); return true; }
        notePage(cur);
        ui::takeScreen(shotB);
        slideDir = e.v > 0 ? 1 : -1;
        slideAt = millis();
        sliding = true;
        slideFrame(slideAt);
        return true;
      }
      case EV_SELECT:      openTalk(true); return true;
      case EV_SELECT_LONG:
        // Asked in the list, on this note's row.
        gfx::fillRect(0, CONTENT_Y, SCREEN_W, SCREEN_H - CONTENT_Y, gfx::WHITE);
        list.setCount(rowCount());
        list.select((uint8_t)(cur + 1));
        list.setCount(rowCount());
        openConfirm(V_NOTE);
        return true;
      case EV_BACK:        showList((uint8_t)(cur + 1)); return true;
      default:             return true;
    }
  }

  switch (e.type) {
    case EV_ENC: {
      bool wasNote = sel > 0;
      if (!list.move(e.v)) { Buzzer::sfx(SFX_DENY); return true; }
      Buzzer::sfx(SFX_TICK);
      if ((sel > 0) != wasNote) drawListKeys();
      drawCount();
      return true;
    }
    case EV_SELECT:
      if (sel == 0) {
        if (Notes::count() >= Notes::MAX) showAlert("Notes full", "Delete one to add another.");
        else openTalk(false);
      } else {
        cur = (uint8_t)(sel - 1);
        view = V_NOTE;
        drawView();
      }
      return true;
    case EV_SELECT_LONG:
      if (sel == 0) { Buzzer::sfx(SFX_DENY); return true; }
      cur = (uint8_t)(sel - 1);
      list.stop();
      openConfirm(V_LIST);
      return true;
    default:
      return false;                            // 2 leaves the app
  }
}

uint32_t talkAt = 0;

void tick(uint32_t now) {
  if (sliding) { slideFrame(now); return; }
  if (view == V_LIST) list.tick(now);
  if (view == V_CONFIRM) {
    if (ask.tick(list, now)) showList(sel);
    return;
  }
  if (view != V_TALK || now - talkAt < 33) return;   // the talk view keeps its 30 Hz
  talkAt = now;
  tickTalk(now);
}

}  // namespace

const App app_notes = { "Notes", iconNotes, enter, leave, event, tick, 15, suspendNotes, resumeNotes };
