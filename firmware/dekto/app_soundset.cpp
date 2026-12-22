// app_soundset.cpp — sound settings. Reached from Settings, so it sits one
// level deeper on the stack and switch 2 comes back here to the control panel
// rather than all the way out.
//
// Volume is duty cycle on the LEDC channel: a piezo is loudest at 50% and
// falls away either side, so lowering duty makes it quieter. Every change is
// auditioned immediately — a volume control you cannot hear while setting it
// is no use, and the same argument is the whole design of the pack row.
//
#include "resetrow.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "settings.h"

namespace {

enum : uint8_t { R_MASTER, R_VOLUME, R_PACK, R_UI, R_APP, R_RESET, NROWS };


bool    editing = false;
ui::List list;
ResetRow resetRow;

void drawRow(uint8_t i, int16_t y) {
  bool edit = editing && i == list.sel;
  switch (i) {
    case R_RESET: ui::row(y, "Reset to defaults", "", false, false); break;
    case R_MASTER: ui::rowCheck(y, "Sound", cfg.sound, false); break;
    case R_VOLUME: ui::row(y, "Volume", Buzzer::volumeName(cfg.volume), false, edit); break;
    case R_PACK:   ui::row(y, "Sound pack", Buzzer::packName(cfg.sndPack), false, edit); break;
    case R_UI:     ui::rowCheck(y, "Interface clicks", cfg.uiSounds, false); break;
    default:       ui::rowCheck(y, "Game and app sounds", cfg.appSounds, false); break;
  }
}

void enter() {
  resetRow.ask.shut();
  gfx::clear(gfx::WHITE);
  ui::topBar("Sound");
  editing = false;
  list.visible = ui::listRows();
  list.row = drawRow;
  list.setCount(NROWS);
  list.stop();
  list.paint();
  ui::keys("Select", "Back", "Desktop");   // as on every other list screen
}

void tick(uint32_t now) { resetRow.tick(list, now, enter); }

void leave() { settingsSaveNow(); }

// Both editable rows clamp rather than wrap. The launcher wraps because a
// wheel is a loop and a launcher has no ends; a value with a top and a bottom
// does, and running past the loudest setting back to silence is a surprise.
bool adjust(uint8_t row, int16_t d) {
  if (row == R_VOLUME) {
    int16_t v = cfg.volume + d;
    if (v < 0) v = 0;
    if (v > VOL_MAX) v = VOL_MAX;
    if ((uint8_t)v == cfg.volume) return false;
    cfg.volume = (uint8_t)v;
    Buzzer::setVolume(cfg.volume);
    return true;
  }
  int16_t p = cfg.sndPack + d;
  if (p < 0) p = 0;
  if (p >= Buzzer::packCount()) p = Buzzer::packCount() - 1;
  if ((uint8_t)p == cfg.sndPack) return false;
  cfg.sndPack = (uint8_t)p;
  Buzzer::setPack(cfg.sndPack);
  return true;
}

void resetDefaults() {
  cfg.sound = cfg.uiSounds = cfg.appSounds = true;
  cfg.volume = VOL_MAX;
  cfg.sndPack = 0;
  Buzzer::setEnabled(true);
  Buzzer::setVolume(cfg.volume);
  Buzzer::setPack(cfg.sndPack);
  Buzzer::setCategories(CAT_UI | CAT_APP);
  settingsMarkDirty();
}

bool event(const Event& e) {
  if (resetRow.handle(e, list, resetDefaults, enter)) return true;
  switch (e.type) {
    case EV_ENC:
      if (editing) {                       // wheel changes the value in place
        if (adjust(list.sel, e.v)) {
          settingsMarkDirty();
          list.changed(e.v > 0 ? 1 : -1);
          // Audition at CAT_ALERT so it is still audible with interface
          // clicks switched off — you cannot choose a pack you cannot hear.
          // SFX_SELECT is the sound this pack will make most often, so it is
          // the one worth judging it by; volume keeps its plain tone because
          // what is being set there is loudness, not character.
          if (list.sel == R_PACK) Buzzer::sfx(SFX_SELECT, CAT_ALERT);
          else                    Buzzer::sfx(SFX_TICK, CAT_ALERT);
        }
      } else if (list.move(e.v)) {
        Buzzer::sfx(SFX_TICK);
      }
      return true;

    case EV_SELECT: {
      uint8_t sel = list.sel;
      switch (sel) {
        case R_MASTER:
          cfg.sound = !cfg.sound;
          Buzzer::setEnabled(cfg.sound);
          list.toggled();
          break;
        case R_VOLUME:
        case R_PACK:
          editing = !editing;
          break;
        case R_UI:
          cfg.uiSounds = !cfg.uiSounds;
          list.toggled();
          break;
        default:
          cfg.appSounds = !cfg.appSounds;
          list.toggled();
          break;
      }
      if (sel == R_UI || sel == R_APP) {
        Buzzer::setCategories((uint8_t)((cfg.uiSounds ? CAT_UI : 0) |
                                        (cfg.appSounds ? CAT_APP : 0)));
      }
      settingsMarkDirty();
      // Audition the same short boot pulse used by this pack at startup.
      if (sel == R_PACK && !editing) Buzzer::sfx(SFX_BOOT, CAT_ALERT);
      else                           Buzzer::sfx(SFX_SELECT, CAT_ALERT);
      list.refresh(sel);
      return true;
    }

    case EV_BACK:
      if (editing) { editing = false; list.refresh(list.sel); return true; }
      return false;                       // let the kernel pop back to Settings

    default:
      return false;
  }
}

}  // namespace

const App app_soundset = { "Sound", iconSound, enter, leave, event, tick, 15,
    nullptr, nullptr, APP_SLIDES | APP_REVEALS };
