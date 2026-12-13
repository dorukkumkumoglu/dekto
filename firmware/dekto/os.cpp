#include "os.h"
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "buzzer.h"
#include "power.h"
#include "settings.h"
#include "net.h"
#include "wallclock.h"
#include "weather.h"
#include "news.h"
#include "assistant.h"
#include "ring.h"

namespace OS {

// Desktop, Settings, Network, the chooser, the keyboard: five deep at most.
constexpr uint8_t MAX_DEPTH = 5;
static const App* stack[MAX_DEPTH];
static uint8_t    sp = 0;
static uint32_t   nextTick = 0;
static uint32_t   nextAlarmCheck = 0;


uint8_t depth() { return sp; }
static const App* cur() { return stack[sp - 1]; }

static void enterCurrent() {
  gfx::clear(gfx::WHITE);
  if (cur()->enter) cur()->enter();
  nextTick = millis();

  Display::flushNow();
}

void open(const App* a) {
  if (sp >= MAX_DEPTH || a == nullptr) { Buzzer::sfx(SFX_DENY); return; }
  if (cur()->leave) cur()->leave();
  stack[sp++] = a;
  Buzzer::sfx(SFX_SELECT);
  enterCurrent();
}

void back() {
  if (sp <= 1) { Buzzer::sfx(SFX_DENY); return; }
  if (cur()->leave) cur()->leave();
  sp--;
  Buzzer::sfx(SFX_BACK);
  enterCurrent();
}

void home() {
  if (sp <= 1) return;
  if (cur()->leave) cur()->leave();
  while (sp > 1) sp--;
  Buzzer::sfx(SFX_BACK);
  enterCurrent();
}

// Over whatever is on screen, which leaves as it would for open(). A full
// stack gives up its top screen (already left) to make room: the alarm cannot
// be refused for want of a slot, and back() then lands one level higher.
void interrupt(const App* a) {
  if (a == nullptr || cur() == a) return;
  if (cur()->leave) cur()->leave();
  if (sp >= MAX_DEPTH) sp--;
  stack[sp++] = a;
  enterCurrent();
}

static void dispatch(const Event& e) {
  if (e.type == EV_HOME_LONG) { Power::sleepNow(); return; }
  if (cur() == &app_menu && e.type == EV_SELECT_LONG) {
    open(&app_assistant);
    // The original down edge belonged to the desktop. Start recording now;
    // the physical release will be delivered to the assistant normally.
    if (cur() == &app_assistant && cur()->event)
      cur()->event({EV_SELECT_DOWN, 0});
    return;
  }
  if (cur()->event && cur()->event(e)) return;
  switch (e.type) {
    case EV_BACK: back(); break;    // switch 2: one level up
    case EV_HOME: home(); break;    // switch 3: straight to the desktop
    default: break;
  }
}

static void pollAndDispatch() {
  Input::poll(millis());
  Event e;
  while (Input::pop(e)) dispatch(e);
}

void begin() {
  sp = 0;
  stack[sp++] = &app_menu;
  // Boot lands on the launcher. The Assistant is first in kApps, so it is the
  // icon already under the selection, and a long press on 1 from here opens it
  // listening - but the device should still come up showing what it can do.
  enterCurrent();
}

void loop() {
  uint32_t now = millis();

  pollAndDispatch();
  now = millis(); // App entry/drawing may advance time and start timers.

  if ((int32_t)(now - nextAlarmCheck) >= 0) {
    nextAlarmCheck = now + 250;
    Ring::poll();                 // the alarm, the timer or a reminder
    now = millis();
  }

  const App* a = cur();
  if (a->tick && (int32_t)(now - nextTick) >= 0) {
    nextTick = now + (a->period ? a->period : 33);
    a->tick(now);
  }

  Assistant::tick(millis());
  now = millis(); // Assistant may refresh activity; never subtract a newer timestamp
  Buzzer::tick(now);
  Power::tick(now);
  Net::tick(now);
  Clock::tick(now);
  Wx::tick(now);
  News::poll();
  settingsTick(now);
  // Process presses received during rendering/work before another panel write.
  pollAndDispatch();
  now = millis();
  Display::flush(now);
  Display::keepAlive(millis()); // flush may have advanced lastWrite.

  // Nothing to do: hand the core back to FreeRTOS rather than spinning. The
  // idle task is what lets the CPU clock-gate between events.
  delay(2);
}

}  // namespace OS
