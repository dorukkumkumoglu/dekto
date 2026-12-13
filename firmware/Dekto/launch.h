// launch.h - what the Assistant can open: every app on the desk, the screens
// under Settings, and the Settings rows that are a value rather than a screen
// (those open Settings with the row picked out).
//
// The ids are what the model is offered (an enum in the open_app tool), so
// they are words a request would use. The titles are for the confirmation.
#pragma once
#include <stdint.h>
#include <string.h>

namespace Launch {

struct Target { const char* id; const char* title; };

inline constexpr Target TARGETS[] = {
  { "desktop",           "the desktop" },
  { "notes",             "Notes" },
  { "tetris",            "Tetris" },
  { "the_moon",          "The Moon" },
  { "clock",             "Clock" },
  { "alarm",             "the alarm" },
  { "stopwatch",         "the stopwatch" },
  { "timer",             "the timer" },
  { "reminders",         "Reminders" },
  { "metronome",         "Metronome" },
  { "weather",           "Weather" },
  { "news",              "News" },
  { "settings",          "Settings" },
  { "network",           "Network" },
  { "wifi_networks",     "Networks" },
  { "hotspot_setup",     "Hotspot setup" },
  { "ai_settings",       "AI settings" },
  { "sound_settings",    "Sound" },
  { "microphone_test",   "Microphone test" },
  { "about",             "About" },
  { "font",              "Font in Settings" },
  { "invert_screen",     "Invert screen in Settings" },
  { "reverse_wheel",     "Reverse wheel in Settings" },
  { "sleep_timeout",     "Sleep in Settings" },
  { "clear_high_scores", "Clear high scores in Settings" },
};
inline constexpr uint8_t COUNT = sizeof(TARGETS) / sizeof(TARGETS[0]);

inline int8_t find(const char* id) {
  if (!id) return -1;
  for (uint8_t i = 0; i < COUNT; i++) if (!strcmp(TARGETS[i].id, id)) return (int8_t)i;
  return -1;
}

// Loop task only. `city` picks the Weather city first, when it names one.
void open(uint8_t i, const char* city);

}  // namespace Launch
