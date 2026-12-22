// Dekto — a small operating system for the XIAO ESP32-S3 handheld.
//
// Hardware and rationale live in ../../README.md and ../../PINOUT.md. This
// sketch is the whole system: display driver, input, sound, power, a screen
// stack and launcher apps. Assistant allocates bounded audio/request buffers.
// HTTPS runs in a worker task; screen and input remain on the loop task.
//
// Controls, everywhere in the OS:
//   wheel      move between items
//   switch 1   select
//   switch 2   back one level
//   switch 3   straight to the home screen   (hold: sleep; hold again: wake)
//
// The keyboard screen bends two of those, and only there: switch 2 deletes a
// character until the field is empty and only then means back, and holding
// switch 1 accepts. See app_textentry.cpp.
//
// Build: Arduino IDE or arduino-cli, board "XIAO_ESP32S3" with OPI PSRAM
// enabled (without it the firmware builds and boots but the Assistant cannot
// run), ESP32 core 3.x.
//   arduino-cli compile -b esp32:esp32:XIAO_ESP32S3:PSRAM=opi firmware/dekto

#include "config.h"
#include "display.h"
#include "gfx.h"
#include "ui.h"
#include "input.h"
#include "buzzer.h"
#include "power.h"
#include "settings.h"
#include "os.h"
#include "net.h"
#include "wallclock.h"
#include "weather.h"
#include "assistant.h"
#include "notes.h"
#include "splash.h"
#include "alarm.h"
#include "crash.h"
#include "timer.h"
#include "remind.h"
#include "esp_sleep.h"
#include "esp_bt.h"
#include <WiFi.h>

// The Moon (app_moon.cpp) runs Lua on this task, and Lua's parser and VM
// recurse on the C stack. The runtime fits in 16 KB on the Mac; the Xtensa
// windowed ABI spends more per call, so twice that. The 8 KB default is not enough.
SET_LOOP_TASK_STACK_SIZE(32 * 1024);

void setup() {
  Power::confirmWake(); // a bumped key goes back to sleep before anything starts
  Serial.begin(115200); // USB CDC; never wait for a host
  Crash::begin();       // why this start happened, before anything can add another
  Assistant::begin();
  // Bluetooth is never used and WiFi is off until a screen asks for it, which
  // is the single largest power saving in the build. 80 MHz costs nothing on a
  // workload whose hot loop is a 2 MHz SPI write, and it is also the floor the
  // S3's WiFi needs, so the radio can come up without touching the clock.
  WiFi.mode(WIFI_OFF);
  esp_bt_controller_disable();
  setCpuFrequencyMhz(CPU_MHZ);

  Display::begin();
  Input::begin();
  Buzzer::begin();
  Power::begin();
  Net::begin();            // loads saved networks; leaves the radio down
  Clock::begin();          // reads back the RTC-retained clock; syncs only when online
  Wx::begin();             // the forecast cache survives deep sleep in RTC memory
  settingsLoad();
  Alarm::begin();          // after the settings, which hold its time
  Timer::begin();          // after the settings, which hold its length
  Notes::begin();          // its own NVS blob, read once
  Remind::begin();         // reminders are notes now: after Notes, to carry old ones over

  // Woken by the sleep timer: no splash, no chime. The first OS loop sees the
  // alarm, the timer or a reminder due and rings it over the desktop.
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER) {
    Net::autoJoin();
    OS::begin();
    return;
  }

  // The mascot wakes up and jumps down onto its spot on the desk inside the
  // wait the splash always had: the boot is no longer than it was. Only its
  // stage is redrawn, bar the one frame the desk appears.
  uint32_t t0 = millis();
  Splash::draw(t0);
  Display::flushNow();
  Buzzer::sfx(SFX_BOOT);
  // Deep sleep reboots the chip, so waking runs setup() again and this one call
  // covers both "turned on" and "woke up". It starts here, under the splash,
  // not after it: the join runs in the background (Net::tick drives it), so
  // the 0.9 s the mascot takes is 0.9 s less waiting for WiFi. The radio's own
  // start-up blocks briefly, on the first frame, while the mascot's screen is
  // still dark.
  Net::autoJoin();
  while (millis() - t0 < Splash::SPLASH_MS) {
    uint32_t now = millis();
    Splash::tick(now);
    Display::flush(now);
    Buzzer::tick(millis());
    Power::tick(millis());
    Net::tick(millis());
    delay(5);
  }
  Input::flushQueue();          // ignore anything pressed during the splash

  OS::begin();
}

void loop() {
  OS::loop();
}
