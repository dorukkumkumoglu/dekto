#pragma once
#include "apps.h"
// World-space objects, anchored on the same tabletop. No icon-cell clearing.
namespace Desk {
constexpr int16_t SPACING = 164;
// Where the Assistant's mascot stands when it is the middle object: centred,
// feet on this row, at this scale. The boot splash lands it exactly here.
constexpr int16_t MASCOT_FLOOR = 166;
constexpr float   MASCOT_SCALE = 1.1f;
void draw(uint8_t selected, int16_t offset);   // every object still; for scrolling
// Once the row has stopped: settle() caches the desk without its middle object
// and draws it; animate() then brings the middle object to life, `ms` from the
// moment it settled. The OS calls it every frame or two while it is on screen.
void settle(uint8_t selected);
void animate(uint8_t selected, uint32_t ms);
// Puts back the settled desk (without its middle object) over a rectangle,
// widened to whole bytes. Valid after settle(); a Mascot::Backdrop.
void restore(int16_t x, int16_t y, int16_t w, int16_t h);
bool cached();                                  // false: restore() does nothing
void drawExcept(uint8_t selected, int16_t offset, bool skipMiddle);
extern bool animated;                           // off: the desk stays still (tests)
}
