// launch.cpp - the Assistant's open_app, carried out. See launch.h.
#include "launch.h"
#include "apps.h"
#include "keysetup.h"
#include "weather.h"
#include "buzzer.h"

namespace Launch {

void open(uint8_t i, const char* city) {
  if (i >= COUNT) return;
  const char* id = TARGETS[i].id;
  auto is = [id](const char* s) { return !strcmp(id, s); };
  Buzzer::sfx(SFX_SELECT);
  if (is("desktop"))         { OS::home(); return; }
  if (is("notes"))           { OS::open(&app_notes); return; }
  if (is("tetris"))          { OS::open(&app_tetris); return; }
  if (is("the_moon"))        { OS::open(&app_moon); return; }
  if (is("clock"))           { clockShowPage(CLOCK_FACE); OS::open(&app_clock); return; }
  if (is("alarm"))           { clockShowPage(CLOCK_ALARM); OS::open(&app_clock); return; }
  if (is("stopwatch"))       { clockShowPage(CLOCK_WATCH); OS::open(&app_clock); return; }
  if (is("timer"))           { clockShowPage(CLOCK_TIMER); OS::open(&app_clock); return; }
  if (is("reminders"))       { OS::open(&app_notes); return; }   // reminders are notes since 2026-12-16
  if (is("metronome"))       { OS::open(&app_metronome); return; }
  if (is("weather")) {
    int8_t c = city && city[0] ? Wx::findCity(city) : -1;
    if (c >= 0) Wx::setCity((uint8_t)c);
    OS::open(&app_weather);
    return;
  }
  if (is("news"))            { OS::open(&app_news); return; }
  if (is("settings"))        { settingsFocus(SettingsRow::NETWORK); OS::open(&app_settings); return; }
  if (is("network"))         { OS::open(&app_wifi); return; }
  if (is("wifi_networks"))   { OS::open(&app_wifiscan); return; }
  if (is("hotspot_setup"))   { KeySetup::firstTab(KeySetup::TAB_WIFI); OS::open(&app_keysetup); return; }
  if (is("ai_settings"))     { OS::open(&app_aisettings); return; }
  if (is("sound_settings"))  { OS::open(&app_soundset); return; }
  if (is("interface_settings")) { OS::open(&app_uiset); return; }
  if (TARGETS[i].interfaceRow < InterfaceRow::COUNT) {
    interfaceFocus(TARGETS[i].interfaceRow);
    OS::open(&app_uiset);
    return;
  }
  if (is("microphone_test")) { OS::open(&app_sound); return; }
  if (is("about"))           { OS::open(&app_system); return; }
  settingsFocus(is("sleep_timeout") ? SettingsRow::SLEEP : SettingsRow::SCORES);
  OS::open(&app_settings);
}

}  // namespace Launch
