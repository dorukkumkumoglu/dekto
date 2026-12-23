// Made by tools/launcher/bake.py from the icons picture. Do not edit.
#pragma once
#include <stdint.h>
namespace LauncherArt {
// Icons, in this order.
enum { ASSISTANT, NOTES, TETRIS, CLOCK, METRONOME, WEATHER, NEWS, SETTINGS, COUNT };
// Turntable frames: STEPS a place, from REACH steps left of the middle to
// REACH right of it; after them the icon's own, for when it stands in the
// middle.
constexpr int STEPS = 16, REACH = 30, TURNS = 2 * REACH + 1;
constexpr int PLACES = 8;
constexpr float PERSP = 0.666f;
constexpr int CENTRE = 96;                   // where an icon stands, from a row's left
extern const uint8_t DATA[];
extern const uint32_t AT[];
constexpr uint16_t FIRST[COUNT] = { 0, 79, 140, 201, 262, 336, 405, 466 };
constexpr uint8_t IDLE[COUNT] = { 18, 0, 0, 0, 13, 8, 0, 0 };
// The clock's front, to draw the time on it (Desk's digits()).
// From the clock's middle, in the picture's pixels; SCALE makes them the panel's.
constexpr float SCALE = 0.335f, CLOCK_LEFT = 12.010f;   // its front stands this far left
constexpr int DIGIT_W = 48, DIGIT_H = 90, DIGIT_TOP = 188;
constexpr int DIGIT_X[4] = { -132, -77, 33, 88 };
extern const uint32_t DIGITS[11][DIGIT_W][3];   // columns, bit 0 at the top; [10] is a dash
}
