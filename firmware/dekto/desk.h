#pragma once
#include "apps.h"
// The launcher's round table with an icon per app going round (desk.cpp).
namespace Desk {
constexpr int16_t SPACING = 164;
// The row the middle object stands on. The boot splash lands the mascot here,
// at this scale, seen as the launcher sees it (radians: turned, from above).
constexpr int16_t MASCOT_FLOOR = 166;
constexpr float   MASCOT_SCALE = 1.34f, YAW = 0.29f, PITCH = 0.29f;
// The objects stand in the rows above this one; the name plate and the key
// tags lie below it, so a scrolling frame need not draw those again.
constexpr int16_t BAND_END = 172;
void draw(uint8_t selected, int16_t offset);       // the whole desk, every object still
void drawBand(uint8_t selected, int16_t offset);   // only the rows above BAND_END: a scroll's frame
void under(int16_t end);                           // only the empty table, from there to row `end`
// Once the row has stopped: settle() caches the desk without its middle object
// and draws the band; animate() then brings the middle object to life, `ms`
// from the moment it settled. Neither touches the rows below BAND_END.
void settle(uint8_t selected);
void animate(uint8_t selected, uint32_t ms);
// What `app` shows `ms` after settling, as a number: no change, no new frame.
int idleKey(const App* app, uint32_t ms);
constexpr uint32_t COLON_MS = 500;                 // the clock's colon, on and off
// Puts back the settled desk (without its middle object) over a rectangle,
// widened to whole bytes. Valid after settle(); a Mascot::Backdrop.
void restore(int16_t x, int16_t y, int16_t w, int16_t h);
bool cached();                                  // false: restore() does nothing
void drawExcept(uint8_t selected, int16_t offset, bool skipMiddle);
extern bool animated;                           // off: the desk stays still (tests)
}
