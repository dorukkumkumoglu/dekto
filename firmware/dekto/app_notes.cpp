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
#include "page_turn.h"
#include "settings.h"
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
#include "remind.h"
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
uint8_t* shotA = nullptr;
uint8_t* shotB = nullptr;
bool     sliding = false;                       // a turn is under way
int8_t   slideDir = 1;                          // +1: to the next note
uint32_t slideAt = 0;
ui::Wheel noteWheel;
uint32_t turnDuration = 300;
uint8_t sourceNote = 0;
constexpr uint32_t FAST_TURN_MS = 156;
int16_t pendingNote = -1;
void startTurn(uint8_t n, int8_t direction, bool fast);
bool rewinding = false;
float noteCurl = 1;

bool cachedPage = false;  // shotB holds the current bare note after a turn
void* bigAlloc(size_t n) {
#ifdef NOTES_PSRAM
  if (void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) return p;
#endif
  return malloc(n);
}

// A touch slower since 2026-12-16 (was 300 ms). Back turns at the same
// speed as forward since 2026-12-18 (it was 250 ms).
constexpr uint32_t FLIP_MS = 340;
constexpr uint32_t FIRST_FRAME_MS = 24;

void noteChrome();

// One frame, `t` from 0 to 1.
void flipFrame(float t) {
  // Forward, the old page is the leaf and the new one lies under it; back,
  // the new page is the leaf, coming down over the old.
  const uint8_t* base = slideDir > 0 ? shotB : shotA;
  const uint8_t* leaf = slideDir > 0 ? shotA : shotB;
  memcpy(Display::fb, base, SCREEN_BYTES);
  if (rewinding) t = 1-t;
  float progress = t * (1.25f + t * (.5f - .75f*t));
  PageTurn::draw<SCREEN_W, 0>(leaf, nullptr, 0, SCREEN_H, progress, (slideDir < 0) != rewinding, noteCurl);
  noteChrome();                               // the words stay where they are
  Display::markRows(0, SCREEN_H - 1);
}

// Land on the original bitmap so the last frame is pixel exact.
void land() {
  if (!sliding) return;
  sliding = false;
  Display::animate(false);
  memcpy(Display::fb, shotB, SCREEN_BYTES);
  noteChrome();
  Display::markRows(0, SCREEN_H - 1);
}

void slideFrame(uint32_t now) {
  const uint32_t ms = now - slideAt;
  const uint32_t len = turnDuration;
  if (ms >= len) {
    if (pendingNote < 0) land();
    else {
      uint8_t target = (uint8_t)pendingNote;
      pendingNote = -1;
      startTurn(target, slideDir, true);
    }
    return;
  }
  flipFrame((float)ms / len);
}

void commitPending();
void freeShots() {
  commitPending();
  land();
  free(shotA); free(shotB);
  shotA = shotB = nullptr; cachedPage = false;
}

// The talk view is laid out exactly like the Assistant's screen, so the mascot
// does not jump between the two: the same stage, its floor midway between the
// bar and the key bar (it stood 35 px lower until 2026-12-15), and the text
// in the same place and the same 19 px body face.
constexpr int16_t TALK_W = 240;
int talkRows() { return hideKeyHints ? 9 : 7; }
constexpr int16_t TALK_X = PAD_X, TALK_Y = CONTENT_Y + 6, TALK_PITCH = 20;
constexpr float   TALK_S = 2.1f;
constexpr int16_t STAGE_X = SCREEN_W - SAFE_X - 128, STAGE_Y = CONTENT_Y + 2;
constexpr int16_t STAGE_FLOOR = (CONTENT_Y + KEYS_SLIM) / 2 + 36;
constexpr int16_t STAGE_W = 128, STAGE_H = STAGE_FLOOR + 8 - STAGE_Y;
constexpr uint32_t SAVED_HOLD_MS = 1200;       // long enough to see it land

uint8_t view = V_LIST, returnTo = V_LIST;
// The list leads with one row that makes something: "New note or reminder..."
// (2026-12-16: reminders moved here from Clock, and a time said in the note
// makes it one; a separate New reminder row was tried and folded in). Note i
// is row i + NEW_ROWS.
constexpr uint8_t ROW_NEW = 0, NEW_ROWS = 1;
ui::List list;
uint8_t& sel = list.sel;

uint8_t cur = 0;                               // the note open in V_NOTE
const char* alertTitle = "";
const char* alertWhy = "";

bool     redo = false;                         // talk replaces note `cur` rather than adding
uint8_t  talk = TK_LIVE;
uint32_t talkDoneAt = 0, paintedRev = 0, lastPaint = 0;
uint8_t  shownState = 0xFF;
char     heard[Notes::TEXT_MAX + 1];
char     heardWhen[48];                        // a saved reminder's time, for the Saved view
const char* failWhy = "";
char     talkText[400];

uint8_t rowCount() { return (uint8_t)(Notes::count() + NEW_ROWS); }
bool    noteRow(uint8_t row) { return row >= NEW_ROWS; }
int16_t rowY(uint8_t slot) { return CONTENT_Y + slot * ui::ROW_H; }

// The corner (2026-12-16; it was the count out of the store's sixteen, which
// read as nonsense): on a note, which one out of how many, "2/5"; on New note,
// how many there are; nothing when there are none.
void drawCount() {
  char v[12] = "";
  const unsigned n = Notes::count();
  if (noteRow(sel) && sel < n + NEW_ROWS) snprintf(v, sizeof(v), "%u/%u", (unsigned)(sel - NEW_ROWS + 1), n);
  else if (n) snprintf(v, sizeof(v), "%u note%s", n, n == 1 ? "" : "s");
  ui::topBarRight(v);
}

// A note with a reminder wears a little clock (2026-12-16): a solid black
// face with two 2 px white hands (3 px was too thick) at three o'clock, read at arm's length. (An
// alarm clock's bells went: thin, they were a grey blob; round, they read as
// a mouse's ears. An outlined face came between.) CLOCK_W square, `x, y` its
// top left.
constexpr int16_t CLOCK_W = 17, CLOCK_GAP = 7;
void clockIcon(int16_t x, int16_t y) {
  const int16_t cx = x + 8, cy = y + 8;
  gfx::fillCircle(cx, cy, 8, gfx::BLACK);
  gfx::fillRect(cx - 1, cy - 6, 2, 7, gfx::WHITE);     // the minute hand, at twelve
  gfx::fillRect(cx - 1, cy - 1, 6, 2, gfx::WHITE);     // the hour hand, at three
}

// `t` cut to `w` px of row type with "...", on a character, not wrapped: the
// row is a handle on the note, and the note itself is one press away.
void fitRow(const char* t, int16_t w, char (&line)[LINE_CAP + 1]) {
  if (ui::rowTextW(t) <= w && strlen(t) <= LINE_CAP) { strlcpy(line, t, sizeof(line)); return; }
  size_t k = 0;
  int16_t used = ui::rowTextW("...");
  while (t[k] && k < LINE_CAP - 3 && used + gfx::charW(t[k], ui::ROW_S, true) <= w)
    used += gfx::charW(t[k++], ui::ROW_S, true);
  memcpy(line, t, k); strcpy(line + k, "...");
}

// A row's words: "New note or reminder..." or the note, cut to what is left
// of the row once a reminder's clock is in it. The list shows no time: the
// clock says there is one, and the note says when (2026-12-16).
void rowLine(uint8_t idx, char (&line)[LINE_CAP + 1]) {
  if (idx == ROW_NEW) { strlcpy(line, "New note or reminder...", sizeof(line)); return; }
  const uint8_t n = (uint8_t)(idx - NEW_ROWS);
  fitRow(Notes::text(n), Notes::remindAt(n) ? LINE_W - CLOCK_W - CLOCK_GAP : LINE_W, line);
}

// The squared paper's rules (the open note's, and the list's sheets').
constexpr int16_t GRID = 20;                                 // 1.5x the first 13 px (2026-12-16)
constexpr int16_t GRID_Y0 = BIG_Y + 7 * 3 + 2 - 2 * GRID;    // a rule just under the first line's type
constexpr int16_t GRID_X0 = (SCREEN_W - (SCREEN_W / GRID - 1) * GRID) / 2;
constexpr uint8_t GRID_PCT = 25;

// Plain rows, as every list. (A stack of squared-paper sheets was tried
// twice on 2026-12-16 and dropped at the user's request.)
void drawRow(uint8_t idx, int16_t y) {
  gfx::fillRect(0, y, SCREEN_W, ui::ROW_H, gfx::WHITE);
  char line[LINE_CAP + 1];
  rowLine(idx, line);
  int16_t x = PAD_X;
  if (noteRow(idx) && Notes::remindAt((uint8_t)(idx - NEW_ROWS))) {
    // The clock on the left of the words, its face on their caps.
    clockIcon(x, y + ui::ROW_TEXT_DY - 1);
    x += CLOCK_W + CLOCK_GAP;
  }
  ui::rowText(x, y, line);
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

// What 1 does on the row picked: the New row makes one, a note opens.
void drawListKeys() {
  bool note = noteRow(sel);
  ui::keys(note ? "Open" : "New", "Back", "Desktop", note ? "Delete" : nullptr);
}

void drawList() {
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, SCREEN_H - CONTENT_Y, gfx::WHITE);
  list.visible = ui::listRows();
  list.row = drawRow;
  list.setCount(rowCount());
  list.paint();
  if (!Notes::count()) {
    int16_t mid = (rowY(NEW_ROWS) + ui::contentBottom()) / 2;
    gfx::textBCenter(SCREEN_W / 2, mid-24, "No notes yet", 2, gfx::BLACK);
    gfx::textCenter(SCREEN_W / 2, mid+8, "Press 1 to dictate a note", 2, gfx::BLACK);
  }
  drawCount();
  drawListKeys();
}

// Squared paper, as a school notebook's page (2026-12-16): faint dotted rules
// GRID apart, laid so a line of the 3x type fills two squares and sits on a
// rule. The dots are the screen's own 25% dither, so where two rules cross
// the dots agree (50% was tried: it fought the thin date line).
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
  // Modify: say the note again, and it replaces this one in place.
  ui::keys("Modify", "List", "Desktop", "Delete");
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
  // A reminder's line takes a row of the page from the note.
  const uint32_t remind = Notes::remindAt(idx);
  const uint8_t spare = (hideKeyHints ? 1 : 0) - (remind ? 1 : 0) + 1;
  bool big = lines + 1 <= BIG_ROWS + spare;
  uint8_t rows = (big ? BIG_ROWS : MID_ROWS) + spare - 1;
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
  int16_t y = BIG_Y + r * pitch + 8;
  // Two times on one page read alike (2026-12-16), so each says what it is:
  // the reminder's, bold beside the list's clock, "Reminder set for ...", and
  // under it the date the note was written, "Written ...".
  if (remind) {
    char when[48] = "Reminder set for ", day[16], hm[8];
    if (Clock::localValid()) {
      Remind::dayStr(remind, Clock::epoch(), Clock::utcOffset(remind), day, sizeof(day));
      Remind::timeStr(remind, Clock::utcOffset(remind), hm, sizeof(hm));
      snprintf(when + strlen(when), sizeof(when) - strlen(when), "%s %s", day, hm);
    } else strlcat(when, "a time not known yet", sizeof(when));
    clockIcon(PAD_X, y - 2);
    gfx::textB(PAD_X + CLOCK_W + CLOCK_GAP, y, when, 2, gfx::BLACK);
    y += 26;
  }
  char stamp[32] = "Written ";
  Clock::stampStr(Notes::savedAt(idx), stamp + 8, sizeof(stamp) - 8);
  // 1.5x since 2026-12-16 (it was the 1x face, hard to read at arm's length).
  if (stamp[8]) gfx::textF(PAD_X, y, stamp, STAMP_S, false, gfx::BLACK);
  Display::markRows(0, SCREEN_H - 1);
}

void drawNote() {
  notePage(cur);
  noteChrome();
}

void commitPending() {
  if (pendingNote < 0) return;
  cur = (uint8_t)pendingNote;
  pendingNote = -1;
  sliding = cachedPage = false;
  Display::animate(false);
  drawNote();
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
  if (talk == TK_SAVED) { snprintf(t, cap, "Saved:\n\n%s%s%s", heard, heardWhen[0] ? "\n\n" : "", heardWhen); return; }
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
                                  : "Hold 1 and say\nthe note.\n\nSay when to remind\nyou, if you like:\ntomorrow at 5.");
  }
}

void drawTalkText() {
  buildTalk();
  gfx::fillRect(TALK_X, TALK_Y, TALK_W, talkRows() * TALK_PITCH, gfx::WHITE);
  char line[LINE_CAP + 1];
  size_t pos = 0;
  for (int r = 0; r < talkRows() && talkText[pos]; ++r) {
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
  ui::topBar(redo ? "Modify" : "New note", talkWord());
  drawTalkText();
  bool busy = Assistant::busy();
  bool setup = talk!=TK_SAVED && Assistant::configured() && Net::needsSetup();
  ui::keys(busy ? "Let go: save" : setup ? "Network" : nullptr, busy ? "Cancel" : "Back", "Desktop",
           !busy && ready() && talk!=TK_SAVED ? "Talk" : nullptr);
  Mascot::place(STAGE_X, STAGE_Y, STAGE_W, STAGE_H + ui::extraHeight() / 2);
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

// `again`: say note `cur` again (Modify).
void openTalk(bool again) {
  if (Assistant::configured() && Net::access()==Net::DISCONNECTED) Net::joinBest();
  redo = again;
  talk = TK_LIVE;
  heard[0] = heardWhen[0] = 0;
  Assistant::dismiss();                        // a stale result is not this note
  view = V_TALK;
  drawView();
}

// Leaving a dictation in flight abandons it; leaving a finished one forgets it.
void endTalk() {
  if (Assistant::mode() == Assistant::CHAT) return;
  if (Assistant::busy()) Assistant::cancel();
  else Assistant::dismiss();
}

void closeTalk() {
  endTalk();
  if (redo) { view = V_NOTE; drawView(); }
  else showList(talk == TK_SAVED ? NEW_ROWS : ROW_NEW);   // a new note is the newest
}

// The note comes out of the Assistant once, here, and goes where this view was
// opened for. Notes judges the limits; the Assistant only proposes.
// A time said makes it a reminder, checked before anything is saved: a time
// that cannot be set leaves the note as it was. Said again with no time, a
// note keeps the reminder it had.
void takeNote(uint32_t now) {
  const char* said = Assistant::note();
  const uint32_t when = Assistant::noteAt();
  Notes::clean(said, heard, sizeof(heard));
  heardWhen[0] = 0;
  const char* bad = nullptr;
  if (when) {
    Remind::Result c = Remind::check(when);
    if (c == Remind::PAST) bad = "That time has passed";
    else if (c == Remind::TOO_FAR) bad = "That is over a year away";
    else if (c != Remind::OK) bad = "The clock is not set yet";
  }
  Notes::Result r = Notes::OK;
  if (!bad) {
    r = redo ? Notes::edit(cur, said) : Notes::add(said, Clock::epoch(), when);
    if (r == Notes::OK && redo && when) r = Notes::setRemind(cur, when);
    if (r != Notes::OK) bad = Notes::why(r);
  }
  Assistant::dismiss();
  if (!bad) {
    talk = TK_SAVED;
    if (when) {
      char day[16], hm[8];
      Remind::dayStr(when, Clock::epoch(), Clock::utcOffset(when), day, sizeof(day));
      Remind::timeStr(when, Clock::utcOffset(when), hm, sizeof(hm));
      snprintf(heardWhen, sizeof(heardWhen), "Reminder set for %s %s", day, hm);
    }
    Buzzer::sfx(SFX_SELECT, CAT_ALERT);
  } else {
    talk = TK_FAILED;
    failWhy = bad;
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
      gfx::fillRect(TALK_X, TALK_Y, TALK_W, talkRows() * TALK_PITCH, gfx::WHITE);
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
  } else if (talk == TK_LIVE && Assistant::mode() != Assistant::CHAT &&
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
  noteWheel.reset();
  list.wheel.reset();
  showList(sel);
}

void leave() {
  freeShots();
  if (view == V_NOTE) list.select(cur + NEW_ROWS);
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
  showList((uint8_t)(cur + NEW_ROWS));         // the row that slid into its place
}

void startTurn(uint8_t n, int8_t direction, bool fast) {
  sourceNote = cur;
  rewinding = false;
  // An interrupted turn already has its destination in shotB.
  // Reuse it as the next source without landing or typesetting it again.
  sliding = false;
  if (!calmMotion) {
    Display::animate(true);
    if (!shotA) shotA = (uint8_t*)bigAlloc(SCREEN_BYTES);
    if (!shotB) shotB = (uint8_t*)bigAlloc(SCREEN_BYTES);
  }
  const bool canTurn = !calmMotion && shotA && shotB;
  if (canTurn && cachedPage) {
    uint8_t* tmp = shotA; shotA = shotB; shotB = tmp;
  } else if (canTurn) {
    notePage(cur);
    ui::takeScreen(shotA);
  }
  cur = (uint8_t)n;
  if (!canTurn) { cachedPage = false; drawNote(); Display::animate(false); return; }
  notePage(cur);
  ui::takeScreen(shotB);
  cachedPage = true;
  slideDir = direction;
  turnDuration = fast ? FAST_TURN_MS : FLIP_MS*10/(10+3*noteWheel.speed);
  noteCurl = fast ? .94f : noteWheel.curl();
  slideAt = millis() - FIRST_FRAME_MS;
  sliding = true;
  slideFrame(millis());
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
        if (!e.v) return true;
        const int8_t direction = e.v > 0 ? 1 : -1;
        const uint32_t now = millis();
        const bool rapid = direction == noteWheel.direction && now - noteWheel.last < 90;
        int16_t delta = noteWheel.turn(e.v, now, count > 6);
        // A fast detent must still advance on a short stack, even when
        // acceleration or the encoder combines a whole lap in one event.
        if (count <= 3 || delta % count == 0) delta = direction;
        int16_t origin = pendingNote >= 0 ? pendingNote : cur;
        pendingNote = -1;
        int16_t n = (int16_t)(((origin + delta) % count + count) % count);
        Buzzer::sfx(SFX_TICK);
        if (n == cur) return true;
        // Retrace the same physical leaf on reversal, including its curl.
        uint32_t elapsed = millis() - slideAt;
        if (sliding && direction != slideDir && n == sourceNote && elapsed < turnDuration) {
          uint8_t* tmp = shotA; shotA = shotB; shotB = tmp;
          sourceNote = cur; cur = (uint8_t)n;
          slideDir = -slideDir;
          rewinding = !rewinding;
          slideAt = millis() - (turnDuration-elapsed);
          return true;
        }
        // Keep one destination beyond the moving sheet. Each click updates
        // it without restarting the animation or building a queue of turns.
        if (sliding && direction == slideDir && elapsed < turnDuration) {
          pendingNote = n == cur ? -1 : n;
          if (turnDuration > FAST_TURN_MS) {
            slideAt = now - elapsed * FAST_TURN_MS / turnDuration;
            turnDuration = FAST_TURN_MS;
          }
          return true;
        }
        startTurn(n, direction, rapid || noteWheel.speed >= 2 || e.v > 1 || e.v < -1);
        return true;
      }
      case EV_SELECT:      openTalk(true); return true;
      case EV_SELECT_LONG:
        // Asked in the list, on this note's row.
        gfx::fillRect(0, CONTENT_Y, SCREEN_W, SCREEN_H - CONTENT_Y, gfx::WHITE);
        list.setCount(rowCount());
        list.select((uint8_t)(cur + NEW_ROWS));
        list.setCount(rowCount());
        openConfirm(V_NOTE);
        return true;
      case EV_BACK:        showList((uint8_t)(cur + NEW_ROWS)); return true;
      default:             return true;
    }
  }

  switch (e.type) {
    case EV_ENC: {
      uint8_t was = sel;
      if (!list.move(e.v)) { Buzzer::sfx(SFX_DENY); return true; }
      Buzzer::sfx(SFX_TICK);
      if (noteRow(sel) != noteRow(was) || !noteRow(sel)) drawListKeys();
      drawCount();
      return true;
    }
    case EV_SELECT:
      if (!noteRow(sel)) {
        if (Notes::count() >= Notes::MAX) showAlert("Notes full", "Delete one to add another.");
        else openTalk(false);
      } else {
        cur = (uint8_t)(sel - NEW_ROWS);
        view = V_NOTE;
        drawView();
      }
      return true;
    case EV_SELECT_LONG:
      if (!noteRow(sel)) { Buzzer::sfx(SFX_DENY); return true; }
      cur = (uint8_t)(sel - NEW_ROWS);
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

const App app_notes = { "Notes", iconNotes, enter, leave, event, tick, 15, suspendNotes, resumeNotes, APP_REVEALS };
