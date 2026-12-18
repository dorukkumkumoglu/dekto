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
#include <math.h>
#include <string.h>

namespace OS {

// Allow Settings to be opened by voice, and always reserve an alert slot.
constexpr uint8_t MAX_DEPTH = 8;
static const App* stack[MAX_DEPTH + 1];
static const App* suspended = nullptr;
static const App* returningChild = nullptr;
bool returningFrom(const App* child) { return returningChild == child; }
static uint8_t    sp = 0;
static uint32_t   nextTick = 0;
static uint32_t   nextAlarmCheck = 0;


uint8_t depth() { return sp; }
static const App* cur() { return stack[sp - 1]; }

// ------------------------------------------------------------ the slide
// Settings' own screens (Network, AI, Sound, Performance, the mic test and
// About) come in from the right over Settings, and Back takes them off to
// the right again (2026-12-16), as Weather's cities and the Clock's pages
// slide (ui::slideRows). The new screen is drawn whole first, then the two
// are moved across; nothing ticks until it lands, and any press lands it
// at once.
static bool settingsChild(const App* a) {
  return a == &app_wifi || a == &app_aisettings || a == &app_soundset || a == &app_perfset ||
         a == &app_uiset || a == &app_sound || a == &app_system;
}
static bool slides(const App* parent, const App* child) {
  return parent == &app_settings && settingsChild(child);
}
constexpr size_t SHOT_BYTES = (size_t)SCREEN_H * (SCREEN_W / 8);
static uint8_t* shotA = nullptr;          // the screen leaving
static uint8_t* shotB = nullptr;          // the screen arriving, as it drew itself
static bool     sliding = false, slideBar = false;
static int8_t   slideDir = 1;
static uint32_t slideAt = 0;

// Room for both screens (12 KB each: malloc puts them in PSRAM). Kept once had.
static bool haveShots() {
  if (!shotA) shotA = static_cast<uint8_t*>(malloc(SHOT_BYTES));
  if (!shotB) shotB = static_cast<uint8_t*>(malloc(SHOT_BYTES));
  return shotA && shotB;
}

// ------------------------------------------------------------ the reveal
// Every list as it opens (2026-12-16: Settings and its lists, Notes, the
// network lists), Back excepted: the screen
// is drawn whole, then its rows' words come in from the right one after
// another, each a touch behind and a touch slower than the one above, eased
// out with a small overshoot (as the Clock's hands come round). Kept quiet on
// purpose: short gaps, short travel. Lines that are the same all the way
// across (the rules between rows, a band's solid rows) never move, and a
// row's own ground fills in behind its words, so no rule or band ever shows
// an end. Back still slides (above); any press lands it at once.
constexpr int16_t  REV_Y0 = CONTENT_Y, REV_RB = SCREEN_W / 8;

constexpr uint32_t REV_GAP_MS = 22;       // each row starts this much after the one above
constexpr uint32_t REV_MS = 300, REV_MORE_MS = 14;   // the top row's time, and each next one's more
constexpr float    REV_TRAVEL = 0.4f;     // of the screen's width: from where the words start
static bool        revealing = false;

static bool reveals(const App* a) {
  return a == &app_settings || a == &app_wifi || a == &app_aisettings || a == &app_soundset ||
         a == &app_perfset || a == &app_uiset || a == &app_wifiscan || a == &app_notes;
}

// Out of the back of the overshoot: 1 to 0, dipping a little below once.
static float revLeft(float t) {
  if (t >= 1) return 0;
  constexpr float C1 = 0.6f, C3 = C1 + 1;
  const float u = t - 1;
  return -(C3 * u * u * u + C1 * u * u);
}

// Line `y` of the screen at rest, its words `off` px right (left when
// negative), its own ground (the byte at each edge) filling in behind them.
static void revealLine(int16_t y, int16_t off) {
  const uint8_t* src = shotB + y * REV_RB;
  uint8_t* d = Display::fb[y];
  bool flat = true;
  for (int16_t j = 1; j < REV_RB && flat; j++) flat = src[j] == src[0];
  if (flat || off == 0) { memcpy(d, src, REV_RB); return; }
  const uint8_t left = src[0], right = src[REV_RB - 1];
  auto at = [&](int16_t b) -> uint8_t { return b < 0 ? left : b >= REV_RB ? right : src[b]; };
  const int16_t start = (int16_t)-off, b0 = (int16_t)(start >> 3), sh = (int16_t)(start & 7);
  for (int16_t j = 0; j < REV_RB; j++)
    d[j] = sh ? (uint8_t)((at(b0 + j) >> sh) | (at(b0 + j + 1) << (8 - sh))) : at(b0 + j);
}

static void land();

static void revealFrame(uint32_t now) {
  const uint32_t ms = now - slideAt;
  bool moving = false;
  for (int16_t i = 0; i < ui::listRows(); i++) {
    const float t = ((float)ms - i * REV_GAP_MS) / (float)(REV_MS + i * REV_MORE_MS);
    if (t < 1) moving = true;
    const float k = t <= 0 ? 1.0f : revLeft(t);
    const int16_t off = (int16_t)lroundf(SCREEN_W * REV_TRAVEL * k);
    const int16_t y0 = REV_Y0 + i * ui::ROW_H, y1 = i + 1 == ui::listRows() ? ui::contentBottom() : y0 + ui::ROW_H;
    // Before its turn a row's words wait off to the right, out of sight.
    for (int16_t y = y0; y < y1; y++) revealLine(y, t <= 0 ? SCREEN_W : off);
  }
  Display::markRows(REV_Y0, ui::contentBottom() - 1);
  if (!moving) land();
}

static void land() {
  if (revealing) {
    revealing = false;
    Display::animate(false);
    for (int16_t y = REV_Y0; y < ui::contentBottom(); y++) memcpy(Display::fb[y], shotB + y * REV_RB, REV_RB);
    Display::markRows(REV_Y0, ui::contentBottom() - 1);
    nextTick = millis();
    return;
  }
  if (!sliding) return;
  sliding = false;
  Display::animate(false);
  for (int16_t y = 0; y < SCREEN_H; y++) memcpy(Display::fb[y], shotB + y * (SCREEN_W / 8), SCREEN_W / 8);
  Display::markRows(0, SCREEN_H - 1);
  nextTick = millis();
}

static void slideFrame(uint32_t now) {
  const uint32_t ms = now - slideAt;
  if (ms >= ui::SLIDE_MS) { land(); return; }
  ui::slideRows(shotA, shotB, slideDir, ui::slideX(ms, slideDir), slideBar);
}

// `dir`: 0 for none, +1 coming in from the right, -1 going back. shotA must
// already hold the screen being left. `reveal`: the rows come in instead.
static void enterCurrent(bool resume = false, int8_t dir = 0, bool reveal = false) {
  land();
  // Whatever the last screen left running, the next starts at the usual
  // pace: an animation's fast mode never outlives its screen.
  Display::animate(false);
  gfx::clear(gfx::WHITE);
  if (resume) cur()->resume();
  else if (cur()->enter) cur()->enter();
  nextTick = millis();
  if (dir) {
    ui::takeScreen(shotB);
    slideBar = ui::bothBarred(shotA, shotB);
    slideDir = dir;
    slideAt = millis();
    sliding = true;
    Display::animate(true);
    slideFrame(slideAt);
  } else if (reveal) {
    ui::takeScreen(shotB);
    slideAt = millis();
    revealing = true;
    Display::animate(true);
    revealFrame(slideAt);
  }

  Display::flushNow();
}

void open(const App* a) {
  if (sp >= MAX_DEPTH || a == nullptr) { Buzzer::sfx(SFX_DENY); return; }
  land();
  // Limit animations (Settings > Interface): the new screen, at once.
  const bool reveal = !calmMotion && reveals(a) && haveShots();
  const bool slide = !calmMotion && !reveal && slides(cur(), a) && haveShots();   // Settings' other screens
  if (slide) ui::takeScreen(shotA);
  if (cur()->leave) cur()->leave();
  stack[sp++] = a;
  Buzzer::sfx(SFX_SELECT);
  enterCurrent(false, slide ? 1 : 0, reveal);
}

void back() {
  if (sp <= 1) { Buzzer::sfx(SFX_DENY); return; }
  land();
  const bool slide = !calmMotion && slides(stack[sp - 2], cur()) && haveShots();
  if (slide) ui::takeScreen(shotA);
  if (cur()->leave) cur()->leave();
  returningChild = cur();
  sp--;
  bool resume = suspended == cur();
  suspended = nullptr;
  Buzzer::sfx(SFX_BACK);
  enterCurrent(resume, slide ? -1 : 0);
  returningChild = nullptr;
}

void home() {
  if (sp <= 1) return;
  land();
  if (cur()->leave) cur()->leave();
  if (suspended && suspended->leave) suspended->leave();
  suspended = nullptr;
  while (sp > 1) sp--;
  Buzzer::sfx(SFX_BACK);
  enterCurrent();
}

// An alert must never evict the current screen, even at maximum depth.
void interrupt(const App* a) {
  if (!a || cur() == a || sp > MAX_DEPTH) return;
  land();
  if (cur()->suspend && cur()->resume) {
    suspended = cur();
    suspended->suspend();
  } else if (cur()->leave) cur()->leave();
  stack[sp++] = a;
  enterCurrent();
}

void listen() {
  open(&app_assistant);
  // The original down edge belonged to the screen it was held on. Start
  // recording now; the physical release will be delivered to the assistant
  // normally.
  if (cur() == &app_assistant && cur()->event)
    cur()->event({EV_SELECT_DOWN, 0});
}

static void dispatch(const Event& e) {
  land();                           // a press puts a slide down where it ends
  if (e.type == EV_HOME_LONG) { Power::sleepNow(); return; }
  if (cur() == &app_menu && e.type == EV_SELECT_LONG) { listen(); return; }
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
  if (revealing) revealFrame(now);
  else if (sliding) slideFrame(now);
  else if (a->tick && (int32_t)(now - nextTick) >= 0) {
    uint32_t period = a->period ? a->period : 33;
    if (Display::animating() && period > Display::animTickMs()) period = Display::animTickMs();   // frames, while one runs
    nextTick = now + period;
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
