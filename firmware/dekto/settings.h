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
