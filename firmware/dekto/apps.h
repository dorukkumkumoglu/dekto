#pragma once
#include "os.h"

extern const App app_menu;
extern const App app_assistant;
extern const App app_notes;
extern const App app_tetris;
extern const App app_moon;       // The Moon is Our Friend, a Playdate game on pdrt
extern const App app_clock;      // analog, digital, and a stopwatch
extern const App app_metronome;
extern const App app_sound;      // the mic test, reached from Settings
extern const App app_settings;
extern const App app_wifi;       // Network, reached from Settings
extern const App app_weather;
extern const App app_news;       // BBC News, with a picture for each story
extern const App app_soundset;   // reached from Settings, not the launcher
extern const App app_perfset;    // Settings > Performance
extern const App app_uiset;      // Settings > Interface: font, invert, wheel
extern const App app_wifiscan;   // reached from Network
extern const App app_textentry;  // the keyboard; opened by whoever wants a string
extern const App app_system;     // About device, reached from Settings
extern const App app_aisettings; // Settings > AI: model, search, transcription, key
extern const App app_keysetup;   // Settings > AI > Set up key: the setup hotspot
extern const App app_alarm;      // the alarm ringing; opened by the OS, never the launcher

// Launcher order. Everything reachable from the home screen is here and
// nowhere else — adding an app is one line plus its .cpp.
// For Launch (the Assistant's open_app): a page or a row to arrive on.
namespace SettingsRow {
enum : uint8_t { NETWORK, AI, INTERFACE, SOUND, SLEEP, PERF, MIC, SCORES, ABOUT };
}
void settingsFocus(uint8_t row);   // the next Settings visit starts on this row
namespace InterfaceRow {
enum : uint8_t { FONT, INVERT, WHEEL, CALM, CLOCK, FULL, ALWAYS_ON, SPEED, KEYS, COUNT };
}
void interfaceFocus(uint8_t row);  // the next Interface visit starts on this row
enum : uint8_t { CLOCK_FACE, CLOCK_ALARM, CLOCK_WATCH, CLOCK_TIMER };
void clockShowPage(uint8_t page);   // the next Clock visit opens on this page

extern const App* const kApps[];
extern const uint8_t     kAppCount;
