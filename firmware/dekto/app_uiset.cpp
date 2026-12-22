// app_uiset.cpp - Settings > Interface (2026-12-16): how the screen looks and
// moves and how the wheel turns. Font, Invert screen and Reverse wheel lived
// in the Settings list itself until then; Limit animations, Clock opens on,
// Full-screen clock, Wheel speed and Hide key hints came with the page, each
// starting as the device behaved before. A value row steps on switch 1, as
// Font always has. Reached from Settings, so switch 2 comes back there.
#include "resetrow.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "settings.h"
#include "display.h"
#include "input.h"

namespace {

using namespace InterfaceRow;

const char* const CLOCK_NAMES[CLOCK_OPEN_COUNT] = { "Flip", "Analog", "Bands" };
const char* const SPEED_NAMES[WHEEL_COUNT] = { "Steady", "Normal", "Quick" };
void fullText(char* v, size_t n) {
  const uint16_t s = FULL_AFTER_S[clockFullAfter];
  if (!s) snprintf(v, n, "Never");
  else if (s < 60) snprintf(v, n, "After %u s", (unsigned)s);
  else snprintf(v, n, "After %u min", (unsigned)(s / 60));
}

ui::List list;
ResetRow resetRow;
uint8_t focusRow = 0xFF;          // interfaceFocus(): where the next visit starts

void drawRow(uint8_t i, int16_t y) {
  char v[20];
  switch (i) {
    case InterfaceRow::COUNT: ui::row(y, "Reset to defaults", "", false, false); break;
    case FONT:   ui::row(y, "Font", gfx::fontName(uiFont), false, false); break;
    case INVERT: ui::rowCheck(y, "Invert screen", cfg.invert, false); break;
    case WHEEL:  ui::rowCheck(y, "Reverse wheel", cfg.encInvert, false); break;
    case CALM:   ui::rowCheck(y, "Limit animations", calmMotion, false); break;
    case CLOCK:  ui::row(y, "Clock opens on", CLOCK_NAMES[clockOpenFace], false, false); break;
    case FULL:   fullText(v, sizeof(v)); ui::row(y, "Full-screen clock", v, false, false); break;
    case ALWAYS_ON: ui::rowCheck(y, "Always-on clock", alwaysOnClock, false); break;
    case SPEED:  ui::row(y, "Wheel speed", SPEED_NAMES[wheelSpeed], false, false); break;
    default:       ui::rowCheck(y, "Hide key hints", hideKeyHints, false); break;
  }
}

// The whole screen, as the list stands. Also what a font change calls: every
// label on it has a new width.
void paintAll() {
  gfx::clear(gfx::WHITE);
  ui::topBar("Interface");
  list.stop();
  list.paint();
  ui::keys("Select", "Back", "Desktop");
}

void enter() {
  resetRow.ask.shut();
  list.wheel.reset();
  list.visible = ui::listRows();
  list.row = drawRow;
  list.setCount(InterfaceRow::COUNT + 1);
  if (focusRow < InterfaceRow::COUNT) { list.select(focusRow); focusRow = 0xFF; }
  paintAll();
}

void tick(uint32_t now) { resetRow.tick(list, now, enter); }

void leave() { settingsSaveNow(); }

void resetDefaults() {
  uiFont = 0;
  cfg.invert = cfg.encInvert = calmMotion = hideKeyHints = false;
  clockOpenFace = CLOCK_OPEN_FLIP;
  clockFullAfter = 1;
  alwaysOnClock = false;
  wheelSpeed = WHEEL_NORMAL;
  gfx::setFont(uiFont);
  Display::setInverted(false);
  Input::setEncoderInverted(false);
  settingsMarkDirty();
}

bool event(const Event& e) {
  if (resetRow.handle(e, list, resetDefaults, enter)) return true;
  switch (e.type) {
    case EV_ENC:
      if (list.move(e.v)) Buzzer::sfx(SFX_TICK);
      return true;

    case EV_SELECT:
      switch (list.sel) {
        case FONT:
          uiFont = (uint8_t)((uiFont + 1) % gfx::fontCount());
          gfx::setFont(uiFont);
          settingsMarkDirty();
          Buzzer::sfx(SFX_SELECT);
          paintAll();
          return true;
        case INVERT:
          cfg.invert = !cfg.invert;
          Display::setInverted(cfg.invert);   // applied during transmit, free
          list.toggled();
          break;
        case WHEEL:
          cfg.encInvert = !cfg.encInvert;
          Input::setEncoderInverted(cfg.encInvert);
          list.toggled();
          break;
        case CALM:
          calmMotion = !calmMotion;
          list.toggled();
          break;
        case CLOCK:
          clockOpenFace = (uint8_t)((clockOpenFace + 1) % CLOCK_OPEN_COUNT);
          list.changed(1);
          break;
        case FULL:
          clockFullAfter = (uint8_t)((clockFullAfter + 1) % FULL_AFTER_COUNT);
          list.changed(1);
          break;
        case ALWAYS_ON:
          alwaysOnClock = !alwaysOnClock;
          list.toggled();
          break;
        case SPEED:
          wheelSpeed = (uint8_t)((wheelSpeed + 1) % WHEEL_COUNT);
          list.changed(1);
          break;
        default:
          hideKeyHints = !hideKeyHints;
          settingsMarkDirty();
          Buzzer::sfx(SFX_SELECT);
          enter();
          return true;
      }
      settingsMarkDirty();
      Buzzer::sfx(SFX_SELECT);
      list.refresh(list.sel);
      return true;

    default:
      return false;                       // Back: the kernel pops back to Settings
  }
}

}  // namespace

void interfaceFocus(uint8_t row) { focusRow = row; }

const App app_uiset = { "Interface", iconSettings, enter, leave, event, tick, 15,
    nullptr, nullptr, APP_SLIDES | APP_REVEALS };
