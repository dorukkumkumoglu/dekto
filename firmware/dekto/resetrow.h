#pragma once
#include "apps.h"
#include "ui.h"
#include "buzzer.h"

// Shared in-place confirmation for the last row of a settings page.
struct ResetRow {
  ui::RowAsk ask;
  void tick(ui::List& list, uint32_t now, void (*paint)()) {
    if (!ask.up()) list.tick(now);
    else if (ask.tick(list, now)) paint();
  }
  bool handle(const Event& e, ui::List& list, void (*reset)(), void (*paint)()) {
    if (!ask.up()) {
      if (list.sel + 1 != list.count || e.type != EV_SELECT) return false;
      list.stop();
      ui::keys("Reset", "Cancel", "Desktop");
      ask.open("Reset to defaults?", "Reset", list);
      Buzzer::sfx(SFX_SELECT);
    } else if (!ask.closing) {
      if (e.type == EV_SELECT) {
        ask.shut();
        reset();
        paint();
        Buzzer::sfx(SFX_SELECT);
      } else if (e.type == EV_BACK || e.type == EV_ENC) {
        ask.close();
        Buzzer::sfx(SFX_BACK);
      }
    }
    return e.type != EV_HOME;
  }
};
