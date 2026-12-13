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

// The talk view is laid out exactly like the Assistant's screen, so the mascot
// does not jump between the two.
constexpr int16_t TALK_W = 240;
constexpr int     ROWS = 7;
constexpr int16_t STAGE_X = SCREEN_W - SAFE_X - 128, STAGE_Y = CONTENT_Y + 2;
constexpr int16_t STAGE_W = 128, STAGE_H = KEYS_TOP - 2 - STAGE_Y;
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

void drawCount() {
  char v[12];
  snprintf(v, sizeof(v), "%u/%u", (unsigned)Notes::count(), (unsigned)Notes::MAX);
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

void drawNote() {
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, SCREEN_H - CONTENT_Y, gfx::WHITE);
  const char* t = Notes::text(cur);
  char v[24];
  snprintf(v, sizeof(v), "%u/%u", (unsigned)strlen(t), (unsigned)Notes::TEXT_MAX);
  ui::topBarRight(v);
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
  Clock::stampStr(Notes::savedAt(cur), stamp, sizeof(stamp));
  if (stamp[0]) gfx::text(PAD_X, BIG_Y + r * pitch + 8, stamp, 1, gfx::BLACK);
  ui::keys("Say again", "List", "Desktop", "Delete");
}

// ------------------------------------------------------------------ talk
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
    default:                      return "Ready";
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
      else if (Net::state() != Net::ONLINE) snprintf(t, cap, "Connect to WiFi in Settings, then come back.");
      else if (!Clock::valid()) snprintf(t, cap, "Syncing the time.\n\nWait a few seconds.");
      else snprintf(t, cap, redo ? "Hold 1 and say the\nnote again.\n\nIt replaces this one."
                                  : "Hold 1 and say\nthe note.\n\nUp to %u\ncharacters.",
                    (unsigned)Notes::TEXT_MAX);
  }
}

void drawTalkText() {
  buildTalk();
  gfx::fillRect(PAD_X, CONTENT_Y + 6, TALK_W, ROWS * 20, gfx::WHITE);
  char line[LINE_CAP + 1];
  size_t pos = 0;
  for (int r = 0; r < ROWS && talkText[pos]; ++r) {
    pos = AssistantText::lineW(talkText, pos, line, LINE_CAP, TALK_W,
                               [](char c) { return gfx::charW(c, 2, false); });
    gfx::text(PAD_X, CONTENT_Y + 6 + r * 20, line, 2, gfx::BLACK);
  }
  ui::topBarRight(talkWord());
  paintedRev = Assistant::revision();
  shownState = Assistant::state();
  lastPaint = millis();
}

void drawTalk() {
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, SCREEN_H - CONTENT_Y, gfx::WHITE);
  ui::topBar(redo ? "Say it again" : "New note", talkWord());
  drawTalkText();
  bool busy = Assistant::busy();
  ui::keys(busy ? "Let go: save" : nullptr, busy ? "Cancel" : "Back", "Desktop",
           busy ? nullptr : "Talk");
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
      talk = TK_LIVE;
      // Paint and flush the listening face before the microphone starts, as
      // the Assistant does: I2S bring-up stalls the loop for a moment.
      Mascot::setMood(Mascot::LISTEN, millis());
      gfx::fillRect(PAD_X, CONTENT_Y + 6, TALK_W, ROWS * 20, gfx::WHITE);
      gfx::text(PAD_X, CONTENT_Y + 6, "Listening.", 2, gfx::BLACK);
      Mascot::paint();
      Display::flushNow();
      Assistant::startRecording(Assistant::NOTE);
      drawTalk();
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
  } else if (Assistant::state() != shownState) {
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
  top = 0;
  showList(0);
}

void leave() {
  if (view == V_TALK) endTalk();
  view = V_LIST;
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
    switch (e.type) {
      case EV_ENC: {
        // Turning through notes without going back to the list, oldest at the
        // far end, the same direction the list runs.
        int16_t n = cur + e.v;
        if (n < 0 || n >= Notes::count()) { Buzzer::sfx(SFX_DENY); return true; }
        cur = (uint8_t)n;
        Buzzer::sfx(SFX_TICK);
        drawNote();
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

const App app_notes = { "Notes", iconNotes, enter, leave, event, tick, 15 };
