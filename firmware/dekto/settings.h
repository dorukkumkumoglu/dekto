// settings.h — one NVS blob, written lazily. Never written from a game loop.
#pragma once
#include "config.h"

struct Settings {
  uint8_t  magic;
  bool     sound;          // master
  uint8_t  volume;         // 0..VOL_MAX
  uint8_t  sndPack;        // index into Buzzer's pack table
  bool     uiSounds;       // wheel clicks, open/close
  bool     appSounds;      // games and metronome
  bool     invert;
  bool     encInvert;
  uint16_t idleSec;
  uint16_t hsSnake;
  uint16_t hsBreakout;
  uint8_t  reservedSimon;  // retained to preserve the saved-settings binary layout
  uint32_t hsTetris;
  uint16_t metroBpm;
  uint8_t  metroBeats;
  uint8_t  city;           // Wx location index
};

extern Settings cfg;

void settingsLoad();
void settingsMarkDirty();          // queues a save; commits after 2 s of quiet
void settingsTick(uint32_t now);
void settingsSaveNow();
void settingsApply();              // pushes the live values into the subsystems

// Stored separately so the existing settings blob remains compatible.
extern bool clockDigital;          // the Clock app's face
extern uint8_t uiFont;             // gfx::setFont's index: 0 Allo, 1 Plex
extern uint16_t alarmMinute;       // the daily alarm, local minute of the day (alarm.h)
extern bool alarmOn;
extern uint16_t timerSec;          // the Clock timer's last length, seconds (timer.h)

// Settings > Performance (2026-12-16). How animations run: their frame cap,
// the CPU clock while anything is busy (Power::boost), and whether the panel
// is overclocked for them (ANIM_SPI_HZ). Without the overclock the panel stays
// at its rated LCD_SPI_HZ, too slow for the frame cap to matter, so the cap
// is not offered then.
enum : uint8_t { FPS_60, FPS_30, FPS_UNLIMITED, FPS_COUNT };
constexpr uint16_t PERF_CPU_MHZ[] = { 80, 160, 240 };
constexpr uint8_t  PERF_CPU_COUNT = sizeof(PERF_CPU_MHZ) / sizeof(PERF_CPU_MHZ[0]);
extern uint8_t perfFps;            // FPS_*
extern uint8_t perfCpu;            // index into PERF_CPU_MHZ
extern bool    perfPanelOc;        // the panel overclocked while animating
uint32_t perfFrameMs();            // the frame cap perfFps stands for, ms (0: none)

// Settings > Interface (2026-12-16). Each starts as the device behaved
// before it was a setting.
extern bool    calmMotion;         // Limit animations: screens change at once
enum : uint8_t { CLOCK_OPEN_FLIP, CLOCK_OPEN_ANALOG, CLOCK_OPEN_BANDS, CLOCK_OPEN_COUNT };
extern uint8_t clockOpenFace;      // the face the Clock opens on
constexpr uint16_t FULL_AFTER_S[] = { 10, 20, 60, 0 };   // 0: never
constexpr uint8_t  FULL_AFTER_COUNT = sizeof(FULL_AFTER_S) / sizeof(FULL_AFTER_S[0]);
extern uint8_t clockFullAfter;     // index into FULL_AFTER_S
enum : uint8_t { WHEEL_STEADY, WHEEL_NORMAL, WHEEL_QUICK, WHEEL_COUNT };
extern uint8_t wheelSpeed;
uint32_t wheelSpinMs();            // detents closer than this are a spin (0: never)
inline bool alwaysOnClock = false;  // separate NVS key, preserves the Settings blob
extern bool    hideKeyHints;       // the key labels at the foot left off
