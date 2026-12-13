#include "apps.h"

// Launcher order: the startup assistant and its notes, games, tools, then
// Settings, which holds everything about the machine itself.
const App* const kApps[] = {
  &app_assistant,
  &app_notes,       // beside the Assistant, which writes to it
  &app_tetris,
  &app_moon,
  &app_clock,
  &app_metronome,
  &app_weather,
  &app_news,
  &app_settings,    // Network, the mic test and About live in here
};

const uint8_t kAppCount = sizeof(kApps) / sizeof(kApps[0]);
