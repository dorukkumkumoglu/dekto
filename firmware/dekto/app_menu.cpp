// app_menu.cpp — the home screen: a desk with one object per app standing on
// it, the selected one in the middle with its name on a plate on the desk's
// front edge. The wheel slides the desk along, switch 1 opens.
//
// It is a carousel, not a list. The selection never moves — it sits dead centre
// and the objects travel under it — and the row wraps, so the wheel has no ends
// and turning it never refuses. That suits the control: a rotary encoder is a
// loop, and a launcher that stops at one end was asking the hand to remember
// where it was.
//
// Always the bottom of the stack, so "back" and "home" both land here.
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "buzzer.h"
#include "net.h"
#include "power.h"
#include "wallclock.h"
#include "settings.h"
#include "desk.h"
#include "alarm.h"
#include <math.h>

namespace {

// The name is a plate on the desk's front edge, under the object in the
// middle, the way a name sits under a selected icon.
constexpr int16_t PLATE_Y = 176, PLATE_H = 34;   // over the desk's front edge

// The two status pips, in the corner the System put its clock. The radio sits
// inboard of the battery: it comes and goes, and a thing that appears should
// not shove a thing that is always there. The time has the left corner.
constexpr int16_t CHROME_Y = ui::BAR_TEXT_Y;            // the 14 px pips, centred in the bar
constexpr int16_t BATT_X   = SCREEN_W - PAD_X - 33;
constexpr int16_t WIFI_X   = BATT_X - ui::WIFI_W - 6;
constexpr int16_t CLOCK_W  = WIFI_X - 64 - PAD_X;       // room cleared for the time

uint8_t phase    = 0;         // drives the pip's fill-and-drain while it works
uint8_t  shownPip = 0xFF;     // what the pip last looked like
uint8_t  shownPct = 0xFF;
bool     shownBell = false;
uint16_t shownMin = 0xFFFE;   // the clock repaints once a minute, not 4x a second

uint8_t sel = 0;       // survives leaving and re-entering

uint8_t wrapIdx(int16_t i) {
  int16_t n = (int16_t)kAppCount;
  i %= n;
  if (i < 0) i += n;              // C's % keeps the sign of the dividend
  return (uint8_t)i;
}

// ------------------------------------------------------------------ scrolling
// Offset retains world-space continuity while the selected desk object changes.
//
// A detent re-centres the desk on a cubic Hermite, so position and velocity
// stay continuous as further detents arrive. It does not arrive at rest: it
// comes in still moving, carries a few pixels past and springs back, the way
// a thing slid along a table does. The spring takes over at exactly the
// arrival speed, so the two read as one motion: a fast glide, a soft
// overshoot, back. Kept deliberately small, ~3 px. Both halves are closed
// forms in elapsed time, so a late frame lands on the curve, not behind it.
int16_t deskOffset = 0;
float scrollFrom = 0;
float scrollVelocity = 0; // pixels per animation duration, preserved on retarget
float arriveVelocity = 0; // the same units: how fast it reaches the middle
uint32_t scrollAt = 0;
uint32_t scrollDuration = 220;
ui::Wheel deskWheel;
constexpr float    ARRIVE_PX_S = 160;               // a ~3 px overshoot
constexpr float    BOUNCE_W = 31, BOUNCE_Z = 0.5f;  // a stiff spring that rings once
constexpr float    BOUNCE_WD = BOUNCE_W * 0.8660254f, BOUNCE_DECAY = BOUNCE_W * BOUNCE_Z;
constexpr uint32_t BOUNCE_MS = 220;                 // under half a pixel by then
bool selecting = false;
bool titleDirty = false;

float bounceV0() { return arriveVelocity * 1000.0f / scrollDuration; }   // px/s

float scrollPosition(uint32_t now) {
  uint32_t elapsed = now - scrollAt;
  if (elapsed < scrollDuration) {
    float t = (float)elapsed / scrollDuration;
    return (2*t*t*t - 3*t*t + 1)*scrollFrom + (t*t*t - 2*t*t + t)*scrollVelocity
         + (t*t*t - t*t)*arriveVelocity;
  }
  elapsed -= scrollDuration;
  if (elapsed >= BOUNCE_MS || arriveVelocity == 0) return 0;
  float tau = elapsed / 1000.0f;
  return bounceV0() / BOUNCE_WD * expf(-BOUNCE_DECAY * tau) * sinf(BOUNCE_WD * tau);
}
float scrollSpeed(uint32_t now) {    // per animation duration, like scrollVelocity
  uint32_t elapsed = now - scrollAt;
  if (elapsed < scrollDuration) {
    float t = (float)elapsed / scrollDuration;
    return (6*t*t - 6*t)*scrollFrom + (3*t*t - 4*t + 1)*scrollVelocity
         + (3*t*t - 2*t)*arriveVelocity;
  }
  elapsed -= scrollDuration;
  if (elapsed >= BOUNCE_MS || arriveVelocity == 0) return 0;
  float tau = elapsed / 1000.0f;
  float v = bounceV0() * expf(-BOUNCE_DECAY * tau) *
            (cosf(BOUNCE_WD * tau) - BOUNCE_DECAY / BOUNCE_WD * sinf(BOUNCE_WD * tau));
  return v * scrollDuration / 1000.0f;
}
// Rounded, not truncated: the bounce is a few pixels either side of zero.
int16_t offsetAt(uint32_t now) { return (int16_t)lroundf(scrollPosition(now)); }
bool moving(uint32_t now) {
  if (scrollFrom == 0 && scrollVelocity == 0 && arriveVelocity == 0) return false;
  return now - scrollAt < scrollDuration + (arriveVelocity != 0 ? BOUNCE_MS : 0);
}
void stopScroll() {
  deskOffset = 0;
  scrollFrom = scrollVelocity = arriveVelocity = 0;
}

// Full speed while the desk moves. Every frame of a scroll redraws the whole
// desk, and at 80 MHz drawing it took about as long as shipping it; the
// animations' fast mode (the CPU, and since 2026-12-15 the panel and the
// tick too) drops back the moment it settles, so the extra current is spent
// only on motion. Released on leaving too, whatever opened the next screen.
bool boosting = false;
void boostWhileMoving(bool on) {
  if (on == boosting) return;
  boosting = on;
  Display::animate(on);
}

uint32_t chromeAt = 0;
void drawName();
// The desk runs to the bottom edge, so its key labels are tags drawn on it,
// and every desk frame puts them back. Once the row has stopped the desk is
// settled and its middle object comes to life (Desk::animate, from tick).
bool settled = false;
uint32_t settledAt = 0, animAt = 0;
constexpr uint32_t ANIM_MS = 70;
// 3 does nothing here but sleep, held. A tap says so: a tag over the key for
// a couple of seconds, so the key is never silently dead.
constexpr uint32_t HINT_MS = 2500;
constexpr const char* SLEEP_HINT = "Hold to sleep";
bool hintOn = false;
uint32_t hintAt = 0;
int objectShown = 0;      // what the centre object last looked like (Desk::idleKey)

// The rows the objects stand in. All a scrolling frame draws.
void drawObjects() {
  if (deskOffset == 0 && !moving(millis()) && Desk::animated) {
    Desk::settle(sel);
    settled = true;
    settledAt = animAt = millis();
    objectShown = Desk::idleKey(kApps[sel], 0);
  } else {
    Desk::drawBand(sel, deskOffset);
    settled = false;
  }
}
// The rows under them: the plate and the key tags, only when they change. The
// tags' outlines, each label drawn 21 times over, were most of a scrolling
// frame until 2026-12-23. Another app in the middle changes only the plate,
// which with its shadow ends above PLATE_END, where the tags begin.
constexpr int16_t PLATE_END = PLATE_Y + PLATE_H + 6;
static_assert(PLATE_END <= KEYS_Y - 2, "the plate's shadow would cut the key tags");
void drawPlate() {
  Desk::under(PLATE_END);
  drawName();
}
void drawLabels() {
  Desk::under(SCREEN_H);
  drawName();
  ui::keyTags("Open", nullptr, hintOn ? SLEEP_HINT : nullptr, "Hold 1: Talk");
}
void drawDesktop() { drawObjects(); drawLabels(); }

uint8_t pipKey() {
  if (!Net::radioUp()) return 0;
  switch (Net::state()) {
    case Net::ONLINE:     return (uint8_t)(0x10 | Net::bars());
    case Net::SCANNING:   return (uint8_t)(0x20 | (phase & 7));
    case Net::CONNECTING: return (uint8_t)(0x40 | (phase & 7));
    default:              return 0x30;
  }
}

void drawChrome() {
  // The time has the left corner to itself; the status pips keep the right.
  char t[8];
  Clock::hhmm(t, sizeof(t));
  gfx::fillRect(PAD_X, 0, CLOCK_W, ui::BAR_RULE_Y, gfx::WHITE);
  gfx::textB(PAD_X, ui::BAR_TEXT_Y, t, 2, gfx::BLACK);
  // The alarm is set: a bell after the time, as a bedside clock shows it.
  // Centred on the 14 px line the time and the pips share.
  if (Alarm::on()) ui::bell(PAD_X + gfx::textBW(t, 2) + 10, CHROME_Y + 7 - ui::BELL_H / 2);
  ui::wifi(WIFI_X, CHROME_Y, phase);
  ui::battery(BATT_X, CHROME_Y);
}

void drawName() {
  // A nameplate: white, a heavy border and a dithered shadow, deeper than
  // the bar's (ui::deepShadow).
  const char* name = kApps[sel]->name;
  int16_t tw = gfx::textFW(name, ui::MENU_S, true);   // the 22 px menu size
  int16_t w = tw + 28, x = (SCREEN_W - w) / 2;
  ui::deepShadow(x, PLATE_Y, w, PLATE_H);
  gfx::fillRect(x, PLATE_Y, w, PLATE_H, gfx::WHITE);
  gfx::frame(x, PLATE_Y, w, PLATE_H, 3, gfx::BLACK);
  // Caps centred in the frame, with the room under them a descender needs.
  gfx::textF((SCREEN_W - tw) / 2, PLATE_Y + 8, name, ui::MENU_S, true, gfx::BLACK);
}

void enter() {
  hintOn = false;
  deskWheel.reset();
  stopScroll();
  selecting = titleDirty = false;
  gfx::clear(gfx::WHITE);
  shownPip = 0xFF;                    // force the first paint
  shownMin = 0xFFFE;
  drawChrome();
  ui::barRule();                      // the same rule and shadow as every app's bar
  drawDesktop();
}

void move(int8_t d) {
  if (!d) return;
  boostWhileMoving(true);
  settled = false;
  sel = wrapIdx((int16_t)sel + d);
  uint32_t now = millis();
  float speed = scrollSpeed(now);
  float next = scrollPosition(now) + d * Desk::SPACING;
  deskWheel.turn(d, now);
  uint32_t duration = 2200 / (10 + 2*deskWheel.speed);
  speed *= (float)duration / scrollDuration;
  scrollDuration = duration;
  // Bound a coalesced fast turn without changing its selected app.
  scrollFrom = next < -2 * Desk::SPACING ? -2 * Desk::SPACING :
               (next > 2 * Desk::SPACING ? 2 * Desk::SPACING : next);
  // On reversal, stop travel away from the new target. Limit the incoming
  // tangent to keep the cubic monotone on its way in.
  if (speed * scrollFrom > 0) speed = 0;
  float limit = 3 * (scrollFrom < 0 ? -scrollFrom : scrollFrom);
  scrollVelocity = speed < -limit ? -limit : (speed > limit ? limit : speed);
  // It arrives moving toward the middle, in proportion to how far it came: a
  // whole object's slide overshoots the full ~3 px, a nudge back barely does.
  float k = fabsf(scrollFrom) / Desk::SPACING;
  arriveVelocity = -copysignf(ARRIVE_PX_S * scrollDuration / 1000.0f * (k < 1 ? k : 1), scrollFrom);
  deskOffset = (int16_t)scrollFrom;
  scrollAt = now;
  titleDirty = true;
  Buzzer::sfx(SFX_TICK);
  // The next tick coalesces encoder events into one frame. Never render while
  // draining input: a queued select must be able to open its app immediately.
}

void leave() { boostWhileMoving(false); }

bool event(const Event& e) {
  switch (e.type) {
    case EV_SELECT_DOWN:
      // Freeze as soon as the debounced press arrives. Release opens the target;
      // OS still owns the long-press Assistant shortcut.
      selecting = true;
      return true;
    case EV_SELECT_UP:
      selecting = false;
      return true;
    case EV_ENC:
      if (!selecting) move(e.v);
      return true;
    case EV_SELECT: {
      stopScroll();
      selecting = titleDirty = false;
      OS::open(kApps[sel]);
      return true;
    }
    case EV_BACK:                       // already home
      Buzzer::sfx(SFX_DENY);
      return true;
    case EV_HOME:                       // already home: say what 3 does here
      if (hideKeyHints) return true;
      hintOn = true;
      hintAt = millis();
      Buzzer::sfx(SFX_TICK);
      ui::keyTags(nullptr, nullptr, SLEEP_HINT);
      return true;
    default:
      return false;
  }
}

// The only live chrome anywhere, and the whole of it lands in the 16 rows the
// battery was already dirtying. 250 ms so the pip can fill and drain in two
// seconds — but nothing is drawn unless what would be drawn has changed, so an
// idle home screen costs three comparisons a quarter-second and no SPI at all.
void tick(uint32_t now) {
  if (hintOn && now - hintAt >= HINT_MS) {
    hintOn = false;
    // Put the desk back under the tag from the settled cache, which leaves
    // the middle object's animation alone; otherwise redraw the desk. The
    // tag is wider than its column and reaches left of it, so from its edge.
    if (settled && Desk::cached()) {
      int16_t x = ui::keyTagLeft(2, SLEEP_HINT);
      if (x > KEY_COL * 3) x = KEY_COL * 3;
      Desk::restore(x, KEYS_TOP - 4, SCREEN_W - x, SCREEN_H - KEYS_TOP + 4);
    } else {
      drawLabels();
    }
  }
  if (!selecting) {
    int16_t next = offsetAt(now);
    if (titleDirty) drawPlate();                            // another name on the plate
    if (next != deskOffset || titleDirty) { deskOffset = next; drawObjects(); }
    else if (!settled && Desk::animated && deskOffset == 0 && !moving(now)) drawObjects();   // bounce done
    else if (settled && now - animAt >= ANIM_MS) {
      animAt = now;
      const int k = Desk::idleKey(kApps[sel], now - settledAt);
      if (k != objectShown) {
        objectShown = k;
        Desk::animate(sel, now - settledAt);
      }
    }
    titleDirty = false;
  }
  // After the frame that settled it, so that frame is drawn at speed too.
  if (deskOffset == 0 && !moving(now)) boostWhileMoving(false);
  if ((uint32_t)(now - chromeAt) < 250) return;
  chromeAt = now;
  if (Net::state() == Net::SCANNING || Net::state() == Net::CONNECTING) phase++;

  uint8_t  k = pipKey();
  uint8_t  p = Power::percent();
  uint16_t m = Clock::minuteOfDay();
  bool     b = Alarm::on();
  if (k == shownPip && p == shownPct && m == shownMin && b == shownBell) return;
  shownBell = b;
  shownPip = k;
  shownPct = p;
  shownMin = m;
  drawChrome();
}

}  // namespace

const App app_menu = { "Home", nullptr, enter, leave, event, tick, 25 };
