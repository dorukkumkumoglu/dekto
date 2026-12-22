// app_perfset.cpp - Settings > Performance (2026-12-16): how animations run.
// Reached from Settings like Sound, so switch 2 comes back to the control
// panel.
//
// Frame rate caps the frames of an animation (60, 30 or none); CPU clock is
// what the CPU runs at while anything is busy (Power::boost), 80 MHz being
// what it idles at anyway; Screen overclock runs the panel at ANIM_SPI_HZ
// for animations instead of its rated LCD_SPI_HZ. Without the overclock a
// whole frame takes ~50 ms to send, so no cap is ever reached: the frame
// rate row is dimmed and cannot be chosen.
//
// No cap lets frames go out as fast as they are drawn, and VCOM flips once
// a frame, so past 60 fps the panel is driven past its 60 Hz VCOM rating.
#include "resetrow.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "settings.h"
#include "display.h"
#include "power.h"

namespace {

enum : uint8_t { R_FPS, R_CPU, R_OC, R_RESET, NROWS };

bool    editing = false;
ui::List list;
ResetRow resetRow;

const char* fpsName(uint8_t f) {
  return f == FPS_30 ? "30 fps" : f == FPS_UNLIMITED ? "Unlimited" : "60 fps";
}

void drawRow(uint8_t i, int16_t y) {
  const bool edit = editing && i == list.sel;
  char v[16];
  switch (i) {
    case R_RESET: ui::row(y, "Reset to defaults", "", false, false); break;
    case R_FPS:
      ui::row(y, "Frame rate", fpsName(perfFps), false, edit);
      if (!perfPanelOc) ui::rowDim(y);
      break;
    case R_CPU:
      snprintf(v, sizeof(v), "%u MHz", (unsigned)PERF_CPU_MHZ[perfCpu]);
      ui::row(y, "CPU clock", v, false, edit);
      break;
    default: ui::rowCheck(y, "Screen overclock", perfPanelOc, false); break;
  }
}

void apply() {
  Display::setAnimPerf(perfPanelOc, perfFrameMs());
  Power::setBoostMhz(PERF_CPU_MHZ[perfCpu]);
  settingsMarkDirty();
}

void enter() {
  resetRow.ask.shut();
  gfx::clear(gfx::WHITE);
  ui::topBar("Performance");
  editing = false;
  list.visible = NROWS;
  list.row = drawRow;
  list.setCount(NROWS);
  list.stop();
  list.paint();
  ui::keys("Select", "Back", "Desktop");
}

void tick(uint32_t now) { resetRow.tick(list, now, enter); }

void leave() { settingsSaveNow(); }

// Both values clamp rather than wrap, as Sound's do.
bool adjust(uint8_t row, int8_t d) {
  if (row == R_FPS) {
    int16_t f = perfFps + d;
    if (f < 0 || f >= FPS_COUNT) return false;
    perfFps = (uint8_t)f;
    return true;
  }
  int16_t c = perfCpu + d;
  if (c < 0 || c >= PERF_CPU_COUNT) return false;
  perfCpu = (uint8_t)c;
  return true;
}

void resetDefaults() {
  perfFps = FPS_60;
  perfCpu = PERF_CPU_COUNT - 1;
  perfPanelOc = true;
  apply();
}

bool event(const Event& e) {
  if (resetRow.handle(e, list, resetDefaults, enter)) return true;
  switch (e.type) {
    case EV_ENC:
      if (editing) {
        const int8_t d = e.v > 0 ? 1 : -1;
        if (adjust(list.sel, d)) { apply(); Buzzer::sfx(SFX_TICK); list.changed(d); }
        else Buzzer::sfx(SFX_DENY);
      } else if (list.move(e.v)) {
        Buzzer::sfx(SFX_TICK);
      }
      return true;

    case EV_SELECT:
      switch (list.sel) {
        case R_FPS:
          if (!perfPanelOc) { Buzzer::sfx(SFX_DENY); return true; }
          editing = !editing;
          break;
        case R_CPU:
          editing = !editing;
          break;
        default:
          perfPanelOc = !perfPanelOc;
          apply();
          list.toggled();
          list.refresh(R_FPS);          // dimmed or not
          break;
      }
      Buzzer::sfx(SFX_SELECT);
      list.refresh(list.sel);
      return true;

    case EV_BACK:
      if (editing) { editing = false; list.refresh(list.sel); return true; }
      return false;                       // let the kernel pop back to Settings

    default:
      return false;
  }
}

}  // namespace

const App app_perfset = { "Performance", iconSettings, enter, leave, event, tick, 15,
    nullptr, nullptr, APP_SLIDES | APP_REVEALS };
