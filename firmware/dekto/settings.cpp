#include "settings.h"
#include "display.h"
#include "input.h"
#include "buzzer.h"
#include "power.h"
#include "weather.h"
#include "gfx.h"
#include <Preferences.h>

// Bump MAGIC whenever the struct layout changes: a blob from an older build is
// then simply ignored and the defaults below win, rather than being read back
// with the fields shifted.
constexpr uint8_t MAGIC = 0xA8;

Settings cfg = {
  MAGIC,
  /* sound     */ true,
  /* volume    */ VOL_MAX,
  /* sndPack   */ 0,
  /* uiSounds  */ true,
  /* appSounds */ true,
  /* invert    */ false,
  /* encInvert */ false,
  /* idleSec   */ 120,
  0, 0, 0, 0,
  /* metroBpm  */ 100,
  /* metroBeats*/ 4,
  /* city      */ 0,
};

bool clockDigital = false;
uint8_t uiFont = 0;
uint16_t alarmMinute = 7 * 60;
bool alarmOn = false;
uint16_t timerSec = 5 * 60;
uint8_t perfFps = FPS_60;
uint8_t perfCpu = PERF_CPU_COUNT - 1;      // 240 MHz, as before the setting
bool    perfPanelOc = true;

uint32_t perfFrameMs() {
  return perfFps == FPS_30 ? 33 : perfFps == FPS_UNLIMITED ? 0 : ANIM_FLUSH_MS;
}
static Preferences prefs;
static bool     dirty = false;
static uint32_t dirtyAt = 0;

void settingsLoad() {
  prefs.begin("hh", true);
  Settings tmp;
  size_t n = prefs.getBytes("cfg", &tmp, sizeof(tmp));
  clockDigital = prefs.getBool("clockdig", false);
  uiFont = prefs.getUChar("font", 0);
  alarmMinute = prefs.getUShort("alarmmin", 7 * 60);
  alarmOn = prefs.getBool("alarmon", false);
  timerSec = prefs.getUShort("timersec", 5 * 60);
  bool vol4 = prefs.getBool("vol4", false);
  perfFps = prefs.getUChar("fps", FPS_60);
  perfCpu = prefs.getUChar("cpu", PERF_CPU_COUNT - 1);
  perfPanelOc = prefs.getBool("paneloc", true);
  prefs.end();
  if (n == sizeof(tmp) && tmp.magic == MAGIC) {
    cfg = tmp;
    // Volume had six levels until 2026-12-13; it has four now. A blob saved
    // before then holds the old level: map it to the nearest new one, by
    // drive (Faint and Quiet kept theirs, Low and Medium became Medium, Loud
    // and Full became Loud), and save it on the new scale.
    if (!vol4) {
      static const uint8_t FROM6[7] = { 0, 1, 2, 3, 3, 4, 4 };
      cfg.volume = FROM6[cfg.volume > 6 ? 6 : cfg.volume];
      settingsMarkDirty();
    }
  }
  settingsApply();
}

void settingsSaveNow() {
  if (!dirty) return;
  prefs.begin("hh", false);
  bool saved = prefs.putBytes("cfg", &cfg, sizeof(cfg)) == sizeof(cfg);
  saved = saved && prefs.putBool("clockdig", clockDigital) == 1;
  saved = saved && prefs.putUChar("font", uiFont) == 1;
  saved = saved && prefs.putUShort("alarmmin", alarmMinute) == 2;
  saved = saved && prefs.putBool("alarmon", alarmOn) == 1;
  saved = saved && prefs.putUShort("timersec", timerSec) == 2;
  saved = saved && prefs.putBool("vol4", true) == 1;     // the volume is on the 0..4 scale
  saved = saved && prefs.putUChar("fps", perfFps) == 1;
  saved = saved && prefs.putUChar("cpu", perfCpu) == 1;
  saved = saved && prefs.putBool("paneloc", perfPanelOc) == 1;
  prefs.end();
  dirty = !saved;
  if (!saved) dirtyAt=millis(); // Back off instead of retrying every loop.
}

void settingsMarkDirty() { dirty = true; dirtyAt = millis(); }

// Flash writes stall the CPU for milliseconds. Batching them behind a quiet
// period keeps a high score or a settings toggle out of any frame budget.
void settingsTick(uint32_t now) {
  if (dirty && (int32_t)(now - dirtyAt) > 2000) settingsSaveNow();
}

void settingsApply() {
  // A valid blob size/magic is not proof that individual values are usable.
  // In particular, zero BPM/bar length would divide by zero in Metronome.
  if (cfg.volume > VOL_MAX) cfg.volume = VOL_MAX;
  if (cfg.sndPack >= Buzzer::packCount()) cfg.sndPack = 0;
  if (cfg.metroBpm < 30 || cfg.metroBpm > 300) cfg.metroBpm = 100;
  if (cfg.metroBeats < 2 || cfg.metroBeats > 6) cfg.metroBeats = 4;
  if (cfg.city >= Wx::CITY_MAX) cfg.city = 0;   // Wx clamps to its own count
  if (uiFont >= gfx::fontCount()) uiFont = 0;
  if (alarmMinute >= 1440) alarmMinute = 7 * 60;
  if (timerSec < 1 || timerSec > 99 * 60 + 59) timerSec = 5 * 60;
  if (perfFps >= FPS_COUNT) perfFps = FPS_60;
  if (perfCpu >= PERF_CPU_COUNT) perfCpu = PERF_CPU_COUNT - 1;
  if (cfg.idleSec != 0 && cfg.idleSec != 30 && cfg.idleSec != 60 &&
      cfg.idleSec != 120 && cfg.idleSec != 300 && cfg.idleSec != 600) cfg.idleSec = 120;

  Buzzer::setEnabled(cfg.sound);
  Buzzer::setVolume(cfg.volume);
  Buzzer::setPack(cfg.sndPack);
  Buzzer::setCategories((uint8_t)((cfg.uiSounds ? CAT_UI : 0) |
                                  (cfg.appSounds ? CAT_APP : 0)));
  gfx::setFont(uiFont);
  Display::setInverted(cfg.invert);
  Input::setEncoderInverted(cfg.encInvert);
  Power::setIdleTimeout(cfg.idleSec);
  Power::setBoostMhz(PERF_CPU_MHZ[perfCpu]);
  Display::setAnimPerf(perfPanelOc, perfFrameMs());
}
