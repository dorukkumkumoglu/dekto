// app_aisettings.cpp — Settings > AI: which model answers, whether it may
// search the web, how the voice is transcribed, whether the Assistant screen
// keeps its connections open, whether the API key is valid, and how to set or
// remove it (setting it is the setup hotspot, app_keysetup.cpp).
//
// The same idiom as the Control Panel: the wheel walks the rows, switch 1
// toggles a check or enters a value, and in a value the wheel changes it and
// switch 1 (or 2) commits. Everything is saved as it changes and applies from
// the next question. The key is checked against OpenAI when the screen opens,
// on switch 1 on its row, and again by itself when WiFi comes back after a
// check that found it offline (or a key that was just set). Remove API key
// sits under API key and is there only while a key is saved. Removing it
// asks first, and so does Reset to defaults (model, web search, transcription
// and keep connected; the key stays): the row opens in place with the action
// and Cancel over switches 1 and 2, the way Notes asks before a delete.
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "net.h"
#include "assistant.h"
#include "assistant_config.h"
#include "keysetup.h"

namespace {

enum : uint8_t { R_MODEL, R_SEARCH, R_LISTEN, R_KEEP, R_KEY, R_REMOVE, R_SETUP, R_RESET, NROWS };
// The rows shown, in order: all of them, less Remove API key with no key to
// remove. Everything above it never moves, so R_KEY is also its own index.
uint8_t rows[NROWS], nrows = 0;
static_assert(R_KEY < R_REMOVE, "the rows above Remove API key keep their places");
void buildRows() {
  nrows = 0;
  for (uint8_t r = 0; r < NROWS; ++r)
    if (r != R_REMOVE || Assistant::configured()) rows[nrows++] = r;
}
uint8_t selRow();

bool    editing = false;
enum Confirm : uint8_t { C_NONE, C_REMOVE, C_RESET };
Confirm confirming = C_NONE;             // which question is up
ui::RowAsk ask;
constexpr uint8_t VISIBLE = 5;           // down to the key bar, which keeps its own band
static_assert(CONTENT_Y + VISIBLE * ui::ROW_H <= KEYS_SLIM, "rows run into the key bar");
Assistant::KeyStatus shownKey = Assistant::KEY_UNCHECKED;
uint32_t recheckAt = 0;
ui::List list;

void drawRow(uint8_t idx, int16_t y) {
  bool edit = editing && idx == list.sel;
  switch (rows[idx]) {
    case R_MODEL:  ui::row(y, "Model", Assistant::model(), false, edit); break;
    case R_SEARCH: ui::rowCheck(y, "Web search", Assistant::webSearch(), false); break;
    case R_LISTEN:
    {
      // The API's words, capitalised like every other value on the screen.
      static const char* const SHOWN[] = { "Minimal", "Low", "Medium" };
      static_assert(sizeof(SHOWN) / sizeof(SHOWN[0]) == AssistantConfig::LIVE_DELAY_COUNT, "one per delay");
      ui::row(y, "Transcription", SHOWN[Assistant::transcription()], false, edit);
    }
      break;
    case R_KEEP:   ui::rowCheck(y, "Keep connected", Assistant::keepConnected(), false); break;
    case R_KEY:
      shownKey = Assistant::keyStatus();
      ui::row(y, "API key", Assistant::keyStatusWord(shownKey), false, false);
      break;
    case R_REMOVE: ui::row(y, "Remove API key", "", false, false); break;
    case R_SETUP:  ui::rowMore(y, "Hotspot API setup", "", false); break;
    default:       ui::row(y, "Reset to defaults", "", false, false); break;
  }
}

uint8_t selRow() { return rows[list.sel < nrows ? list.sel : 0]; }

// Rebuilds the rows and keeps the selection on the same row, or, when that
// row has gone (the key was just removed), on the one that took its place.
void paintList() {
  uint8_t was = nrows ? selRow() : (uint8_t)R_MODEL;
  buildRows();
  list.setCount(nrows);
  uint8_t at = (uint8_t)(nrows - 1);
  for (uint8_t i = 0; i < nrows; ++i) if (rows[i] >= was) { at = i; break; }
  if (at != list.sel) list.select(at);
  gfx::clear(gfx::WHITE);
  ui::topBar("AI");
  list.stop();
  list.paint();
  ui::keys("Select", "Back", "Desktop");
}

void openConfirm(Confirm c) {
  confirming = c;
  list.stop();
  const char* yes = c == C_RESET ? "Reset" : "Remove";
  ui::keys(yes, "Cancel", "Desktop");
  ask.open(c == C_RESET ? "Reset to defaults" : "Remove API key", yes, list);
}

void closeConfirm() {
  confirming = C_NONE;
  ask.close();                           // shrinks back; tick repaints the list
}

void enter() {
  editing = false;
  confirming = C_NONE;
  ask.shut();
  Assistant::checkKey();
  list.visible = VISIBLE;
  list.row = drawRow;
  paintList();
}

// Model and Transcription step through their lists, ends included, no wrap:
// the same feel as Sleep in the Control Panel.
void adjust(int8_t d) {
  if (selRow() == R_MODEL) {
    int16_t n = Assistant::modelIndex() + d;
    if (n < 0 || n >= AssistantConfig::MODEL_COUNT) { Buzzer::sfx(SFX_DENY); return; }
    Assistant::setModel((uint8_t)n);
    Assistant::checkKey();               // the check is per model
  } else {
    int16_t n = Assistant::transcription() + d;
    if (n < 0 || n >= AssistantConfig::LIVE_DELAY_COUNT) { Buzzer::sfx(SFX_DENY); return; }
    Assistant::setTranscription((uint8_t)n);
  }
  Buzzer::sfx(SFX_TICK);
  list.changed(d);
  list.refresh(R_KEY);
}

bool event(const Event& e) {
  if (ask.closing && ask.up()) return e.type != EV_HOME;   // still shrinking back
  if (confirming) {
    switch (e.type) {
      case EV_SELECT:
      {
        // Either refuses while a question is running; try again after it.
        bool ok = confirming == C_RESET ? Assistant::resetSettings() : Assistant::clearKey();
        Buzzer::sfx(ok ? (confirming == C_RESET ? SFX_SELECT : SFX_BACK) : SFX_DENY);
        if (ok && confirming == C_RESET) Assistant::checkKey();   // the check is per model
        confirming = C_NONE;
        ask.shut();
        paintList();
        return true;
      }
      case EV_BACK:
      case EV_ENC:                       // turning away from it keeps things, as in Notes
        Buzzer::sfx(SFX_BACK);
        closeConfirm();
        return true;
      default:
        return e.type != EV_HOME;        // home still goes home
    }
  }
  switch (e.type) {
    case EV_ENC:
      if (editing) { adjust(e.v > 0 ? 1 : -1); return true; }
      if (list.move(e.v)) Buzzer::sfx(SFX_TICK);
      return true;

    case EV_SELECT:
      switch (selRow()) {
        case R_MODEL:
        case R_LISTEN: editing = !editing; break;
        case R_SEARCH: Assistant::setWebSearch(!Assistant::webSearch()); list.toggled(); break;
        case R_KEEP:   Assistant::setKeepConnected(!Assistant::keepConnected()); list.toggled(); break;
        case R_KEY:    Assistant::checkKey(); break;
        case R_SETUP:
          Buzzer::sfx(SFX_SELECT);
          KeySetup::firstTab(KeySetup::TAB_KEY);
          OS::open(&app_keysetup);
          return true;
        case R_REMOVE:
          if (!Assistant::configured()) { Buzzer::sfx(SFX_DENY); return true; }   // nothing to remove
          Buzzer::sfx(SFX_SELECT);
          openConfirm(C_REMOVE);
          return true;
        default:
          if (Assistant::settingsDefault()) { Buzzer::sfx(SFX_DENY); return true; }   // nothing to reset
          Buzzer::sfx(SFX_SELECT);
          openConfirm(C_RESET);
          return true;
      }
      Buzzer::sfx(SFX_SELECT);
      list.refresh(list.sel);
      return true;

    case EV_BACK:
      if (editing) { editing = false; list.refresh(list.sel); return true; }
      return false;                      // let the kernel pop the screen

    default:
      return false;
  }
}

// Only the key's status changes by itself; its row is redrawn when it does.
// A status that waits on the network (Offline, or a key just set and not yet
// checked) is checked again once WiFi is up, at most every few seconds.
void tick(uint32_t now) {
  if (ask.up()) {
    if (ask.tick(list, now)) paintList();
    return;
  }
  list.tick(now);
  Assistant::KeyStatus k = Assistant::keyStatus();
  if ((k == Assistant::KEY_OFFLINE || k == Assistant::KEY_UNCHECKED) &&
      Net::state() == Net::ONLINE && (int32_t)(now - recheckAt) >= 0) {
    recheckAt = now + 5000;
    Assistant::checkKey();
    k = Assistant::keyStatus();
  }
  if (k != shownKey) list.refresh(R_KEY);
}

}  // namespace

const App app_aisettings = { "AI", iconAssistant, enter, nullptr, event, tick, 15 };
