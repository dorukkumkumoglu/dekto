// app_settings.cpp — a System control panel with the panel taken away. Wheel
// walks the rows, switch 1 toggles or enters a value; in a value the wheel
// changes it and switch 1 commits. Network, AI, Sound, the mic test and About
// each have enough in them to be their own screen, one level deeper.
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "settings.h"
#include "display.h"
#include "input.h"
#include "power.h"
#include "net.h"
#include "assistant.h"

namespace {

// The mic test is a check, not a setting: it sits low, after Clear high scores.
enum : uint8_t { R_NETWORK, R_AI, R_SOUND, R_FONT, R_INVERT, R_WHEEL, R_SLEEP, R_SCORES, R_MIC, R_ABOUT, NROWS };
static_assert(+R_FONT == +SettingsRow::FONT && +R_INVERT == +SettingsRow::INVERT && +R_WHEEL == +SettingsRow::WHEEL &&
              +R_SLEEP == +SettingsRow::SLEEP && +R_SCORES == +SettingsRow::SCORES && +R_ABOUT == +SettingsRow::ABOUT,
              "apps.h's SettingsRow follows the rows");
uint8_t focusRow = 0xFF;          // settingsFocus(): where the next visit starts

// 0 disables sleep; the rest are the values worth having on a handheld.
const uint16_t SLEEP_OPTS[] = { 30, 60, 120, 300, 600, 0 };
constexpr uint8_t NSLEEP = sizeof(SLEEP_OPTS) / sizeof(SLEEP_OPTS[0]);

bool    editing = false;
constexpr uint8_t VISIBLE = 5;           // down to the key bar, which keeps its own band
static_assert(CONTENT_Y + VISIBLE * ui::ROW_H <= KEYS_SLIM, "rows run into the key bar");
ui::List list;

void sleepText(char* out, size_t n) {
  if (cfg.idleSec == 0)      snprintf(out, n, "Never");
  else if (cfg.idleSec < 60) snprintf(out, n, "%u sec", cfg.idleSec);
  else                       snprintf(out, n, "%u min", cfg.idleSec / 60);
}

void drawRow(uint8_t i, int16_t y) {
  char v[24];
  switch (i) {
    case R_NETWORK: ui::row(y, "Network", Net::statusWord(), false, false); break;
    case R_AI:      ui::row(y, "AI", Assistant::model(), false, false); break;
    case R_MIC:     ui::row(y, "Microphone test", "", false, false); break;
    case R_SOUND:
      ui::row(y, "Sound", cfg.sound ? Buzzer::volumeName(cfg.volume) : "Off", false, false);
      break;
    case R_FONT:   ui::row(y, "Font", gfx::fontName(uiFont), false, false); break;
    case R_INVERT: ui::rowCheck(y, "Invert screen", cfg.invert, false); break;
    case R_WHEEL:  ui::rowCheck(y, "Reverse wheel", cfg.encInvert, false); break;
    case R_SLEEP:
      sleepText(v, sizeof(v));
      ui::row(y, "Sleep after", v, false, editing && i == list.sel);
      break;
    case R_SCORES:
      ui::row(y, "Clear high scores", "", false, false);
      break;
    default:
      // The battery is what people open About for, so it is on the row.
      snprintf(v, sizeof(v), "%u%%", (unsigned)Power::percent());
      ui::row(y, "About This Dekto", v, false, false);
      break;
  }
}

// The whole screen, as the list stands. Also what a font change calls: every
// label on it has a new width.
void paintAll() {
  gfx::clear(gfx::WHITE);
  ui::topBar("Settings");
  list.stop();
  list.paint();
  ui::keys("Select", "Back", "Desktop");
}

void enter() {
  editing = false;
  list.visible = VISIBLE;
  list.row = drawRow;
  list.setCount(NROWS);
  if (focusRow < NROWS) { list.select(focusRow); focusRow = 0xFF; }
  paintAll();
}

void tick(uint32_t now) { list.tick(now); }

void leave() { settingsSaveNow(); }

bool adjustSleep(int8_t d) {
  uint8_t idx = 0;
  for (uint8_t i = 0; i < NSLEEP; i++) if (SLEEP_OPTS[i] == cfg.idleSec) { idx = i; break; }
  int16_t n = idx + d;
  if (n < 0) n = 0;
  if (n >= NSLEEP) n = NSLEEP - 1;
  if (n == idx) return false;
  cfg.idleSec = SLEEP_OPTS[n];
  Power::setIdleTimeout(cfg.idleSec);
  settingsMarkDirty();
  return true;
}

bool event(const Event& e) {
  switch (e.type) {
    case EV_ENC:
      if (editing) {
        int8_t d = e.v > 0 ? 1 : -1;
        if (adjustSleep(d)) { Buzzer::sfx(SFX_TICK); list.changed(d); }
        else Buzzer::sfx(SFX_DENY);
      } else if (list.move(e.v)) {
        Buzzer::sfx(SFX_TICK);
      }
      return true;

    case EV_SELECT:
      switch (list.sel) {
        case R_NETWORK:
          OS::open(&app_wifi);
          return true;
        case R_AI:
          OS::open(&app_aisettings);
          return true;
        case R_SOUND:
          OS::open(&app_soundset);      // its own screen, one level deeper
          return true;
        case R_MIC:
          OS::open(&app_sound);
          return true;
        case R_ABOUT:
          OS::open(&app_system);
          return true;
        case R_FONT:
          uiFont = (uint8_t)((uiFont + 1) % gfx::fontCount());
          gfx::setFont(uiFont);
          settingsMarkDirty();
          Buzzer::sfx(SFX_SELECT);
          paintAll();
          return true;
        case R_INVERT:
          cfg.invert = !cfg.invert;
          Display::setInverted(cfg.invert);   // applied during transmit, free
          list.toggled();
          break;
        case R_WHEEL:
          cfg.encInvert = !cfg.encInvert;
          Input::setEncoderInverted(cfg.encInvert);
          list.toggled();
          break;
        case R_SLEEP:
          editing = !editing;
          break;
        case R_SCORES:
          cfg.hsSnake = cfg.hsBreakout = 0;  // retired games; the fields keep the layout
          cfg.reservedSimon = 0;
          cfg.hsTetris = 0;
          Buzzer::sfx(SFX_BACK);
          break;
      }
      settingsMarkDirty();
      if (list.sel != R_SCORES) Buzzer::sfx(SFX_SELECT);
      list.refresh(list.sel);
      return true;

    case EV_BACK:
      if (editing) { editing = false; list.refresh(list.sel); return true; }
      return false;         // let the kernel pop the screen

    default:
      return false;
  }
}

}  // namespace

void settingsFocus(uint8_t row) { focusRow = row; }

const App app_settings = { "Settings", iconSettings, enter, leave, event, tick, 15 };
