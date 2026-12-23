#include "splash.h"
#include "gfx.h"
#include "mascot.h"
#include "desk.h"

#include "apps.h"

namespace Splash {
namespace {
uint32_t start = 0;
bool leapt = false;
// On the desk: centred on the mascot's spot, its floor the desk's, tall
// enough that the jump never meets the ceiling (it may cross the top bar's
// lower edge for a frame; the desk's cache puts that back).
constexpr int16_t DESK_W = 192, DESK_X = SCREEN_W / 2 - DESK_W / 2;
constexpr int16_t DESK_Y = 24, DESK_H = Desk::MASCOT_FLOOR + 8 - DESK_Y;
}

void draw(uint32_t now) {
  start = now;
  leapt = false;
  gfx::clear(gfx::WHITE);
  gfx::textBCenter(SCREEN_W / 2, WORD_Y, "Dekto", 4, gfx::BLACK);
  gfx::fillRect(120, RULE_Y, SCREEN_W - 240, 3, gfx::BLACK);
  gfx::textCenter(SCREEN_W / 2, VER_Y, "System 1.1", 1, gfx::BLACK);
  Mascot::place(STAGE_X, STAGE_Y, STAGE_W, STAGE_H, SIZE);
  Mascot::setMood(Mascot::WAKE, now);
  Mascot::tick(now);             // the first frame now, not one frame late
}

void tick(uint32_t now) {
  if (!leapt && now - start >= LEAP_MS) {
    leapt = true;
    // The home screen as it will be, then its middle object taken off the
    // desk: the mascot standing in the air above its own spot is what fills it.
    app_menu.enter();
    Mascot::moveTo(DESK_X, DESK_Y, DESK_W, DESK_H, Desk::MASCOT_SCALE, Desk::restore);
    Mascot::camera(Desk::YAW, Desk::PITCH, now);
    Mascot::jump(LEAP_V);
    Mascot::paint();
    return;
  }
  Mascot::tick(now);
}

}  // namespace Splash
