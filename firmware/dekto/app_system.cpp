// app_system.cpp — "About device". Reached from Settings; it used to be
// its own launcher app.
//
// One page, taller than the panel, that the wheel scrolls on the same spring
// the lists use. At the top the mascot stands in a cutaway, showing what the
// machine is made of while it carries on being itself, beside the machine's
// name and parts; under it the live figures, set as the settings rows are.
// Switch 1 is the one action that matters here: sleep now.
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "power.h"
#include "mascot.h"
#include "net.h"
#include "crash.h"
#include "esp_heap_caps.h"
#include <math.h>

namespace {

// The window the page scrolls in: under the bar's shadow, over the key bar.
// The window ends where a five-row list does, so the last row keeps its rule
// and clears the key labels.
constexpr int16_t VIEW_Y0 = CONTENT_Y;
inline int16_t viewY1() { return hideKeyHints ? SCREEN_H : CONTENT_Y + 5 * ui::ROW_H; }
inline int16_t viewH() { return viewY1() - VIEW_Y0; }

// The page, top to bottom, in its own coordinates.
constexpr int16_t HERO_H = 184;                    // mascot and name, ruled off
// At rest the portrait and the text beside it are each centred between the
// bar's shadow and the key labels (both centre on row 125, measured from a
// render on 2026-12-12). The mascot stands on its stage's floor, so a shorter
// stage lifts it. HERO_H stays put so the rule still hides under the key bar
// until the page scrolls.
constexpr int16_t MASCOT_LIFT = 27;
constexpr int16_t STAGE_X = 4, STAGE_Y = 2, STAGE_W = 180, STAGE_H = 178 - MASCOT_LIFT;
constexpr int16_t TEXT_X = 188;
constexpr int16_t LINE_P = 19, PART_GAP = 6;       // the credit, a gap, then the parts
constexpr int16_t TEXT_TOP = 22;                    // page y of the name: block centred on 125
enum : uint8_t { R_BATTERY, R_USE, R_UPTIME, R_CPU, R_MEMORY, R_IP, R_START, R_CRASH, NROWS };
inline int16_t pageH() { return HERO_H + NROWS * ui::ROW_H; }
inline int16_t maxOff() { return pageH() - viewH(); }
constexpr int16_t STEP = 40;                       // px per detent


int16_t  off = 0;                 // where the page will come to rest
float    from = 0;                // and how far from it it was when it set off
uint32_t movedAt = 0;
bool     owed = false;            // a frame at rest is still to be drawn
uint32_t slowAt = 0;
char     shown[NROWS][24];

ui::Wheel wheel;
int16_t scrollNow(uint32_t now) { return off + (int16_t)lroundf(from * ui::settle(wheel.time(now - movedAt))); }
bool    scrolling(uint32_t now) { return from != 0 && wheel.time(now - movedAt) < ui::MOTION_MS; }

// A page coordinate on screen, at the scroll as it stands.
int16_t at(int16_t pageY, int16_t scroll) { return VIEW_Y0 + pageY - scroll; }

void value(uint8_t i, char* v, size_t n) {
  switch (i) {
    case R_BATTERY: snprintf(v, n, "%.2f V  %u%%", Power::volts(), Power::percent()); break;
    // Awake, measured since the last charge (battlog.h).
    case R_USE:     Power::useText(v, n); break;
    case R_START:   snprintf(v, n, "%s", Crash::startWord()); break;
    case R_CRASH:   Crash::lastText(v, n); break;
    case R_UPTIME: {
      uint32_t s = millis() / 1000;
      snprintf(v, n, "%luh %02lum %02lus", (unsigned long)(s / 3600),
               (unsigned long)((s / 60) % 60), (unsigned long)(s % 60));
      break;
    }
    case R_CPU:     snprintf(v, n, "%u MHz", (unsigned)getCpuFrequencyMhz()); break;
    // Moved here from the Network screen: worth having for finding the
    // Handheld on the router, not worth a place on the screen you join from.
    case R_IP:      snprintf(v, n, "%s", Net::state() == Net::ONLINE ? Net::ip() : "Not connected"); break;
    default:
      snprintf(v, n, "%u KB free", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
      break;
  }
}

const char* const LABEL[NROWS] = { "Battery", "Battery use", "Uptime", "Processor", "Memory", "IP address",
                                    "Started by", "Last crash" };

void drawRow(uint8_t i, int16_t scroll) {
  value(i, shown[i], sizeof(shown[i]));
  ui::row(at(HERO_H + i * ui::ROW_H, scroll), LABEL[i], shown[i], false, false);
}

void drawHero(int16_t scroll) {
  // The machine's name and what it is built from, beside its portrait.
  // Who made it and under what license, then the parts.
  gfx::textB(TEXT_X, at(TEXT_TOP, scroll), "Dekto", 3, gfx::BLACK);
  const char* const PARTS[] = {
    "Doruk Kumkumo\x10lu",                           // \x10 is the font's g-breve
    "CC BY-NC-SA 4.0",
    "XIAO ESP32-S3", "Sharp memory LCD", "400 x 240, 1-bit",
  };
  for (uint8_t i = 0; i < sizeof(PARTS) / sizeof(PARTS[0]); i++)
    gfx::text(TEXT_X, at(TEXT_TOP + 36 + i * LINE_P + (i >= 2 ? PART_GAP : 0), scroll), PARTS[i], 2, gfx::BLACK);
  gfx::fillRect(0, at(HERO_H - ui::RULE_H, scroll), SCREEN_W, ui::RULE_H, gfx::BLACK);
}

// The whole window at the scroll as it stands, mascot included.
void paint(uint32_t now) {
  int16_t scroll = scrollNow(now);
  gfx::clipRows(VIEW_Y0, viewY1());
  gfx::fillRect(0, VIEW_Y0, SCREEN_W, viewH(), gfx::WHITE);
  drawHero(scroll);
  Mascot::place(STAGE_X, at(STAGE_Y, scroll), STAGE_W, STAGE_H, 1.55f);
  Mascot::paint();
  for (uint8_t i = 0; i < NROWS; i++) {
    int16_t y = at(HERO_H + i * ui::ROW_H, scroll);
    if (y + ui::ROW_H > VIEW_Y0 && y < viewY1()) drawRow(i, scroll);
  }
  gfx::noClip();
}

void enter() {
  gfx::clear(gfx::WHITE);
  ui::topBar("About device");
  if (off > maxOff()) off = maxOff();
  wheel.reset();
  from = 0; owed = false;
  memset(shown, 0, sizeof(shown));
  uint32_t now = millis();
  Mascot::setExploded(true, Power::percent());
  Mascot::setMood(Mascot::IDLE, now);
  paint(now);
  ui::keys("Sleep", "Back", "Desktop");
}

void leave() { Mascot::setExploded(false); }

bool event(const Event& e) {
  switch (e.type) {
    case EV_SELECT:
      Buzzer::sfx(SFX_BACK, CAT_ALERT);
      delay(180);                // let the tone finish before the panel blanks
      Power::sleepNow();
      return true;
    case EV_ENC: {
      int16_t to = off + e.v * STEP;
      if (to < 0) to = 0;
      if (to > maxOff()) to = maxOff();
      if (to == off) { Buzzer::sfx(SFX_DENY); return true; }
      uint32_t now = millis();
      from = calmMotion ? 0 : scrollNow(now) - to;           // carry on from where it is
      wheel.turn(e.v,now);
      off = to;
      movedAt = now;
      owed = true;
      Buzzer::sfx(SFX_TICK);
      return true;
    }
    default:
      return false;
  }
}

void tick(uint32_t now) {
  // Scrolling, the animations' fast mode (it redraws the whole window, the
  // mascot too, every frame); the frame at rest goes out at the usual pace.
  if (scrolling(now)) { Display::animate(true); paint(now); return; }
  Display::animate(false);
  if (owed) { from = 0; owed = false; paint(now); return; }
  // At rest: the mascot runs its own frames, inside the window.
  Mascot::setExploded(true, Power::percent());
  gfx::clipRows(VIEW_Y0, viewY1());
  Mascot::tick(now);
  // The figures, twice a second, and only the rows whose text moved.
  if (now - slowAt >= 500) {
    slowAt = now;
    for (uint8_t i = 0; i < NROWS; i++) {
      char v[24];
      value(i, v, sizeof(v));
      int16_t y = at(HERO_H + i * ui::ROW_H, off);
      if (strcmp(v, shown[i]) && y + ui::ROW_H > VIEW_Y0 && y < viewY1()) drawRow(i, off);
    }
  }
  gfx::noClip();
}

}  // namespace

const App app_system = { "About device", iconSystem, enter, leave, event, tick, 15,
    nullptr, nullptr, APP_SLIDES };
