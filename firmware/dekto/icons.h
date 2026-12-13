// icons.h — launcher icons in the System 1-6 idiom: black outline, dithered
// shading, a recognisable object rather than a symbol. Drawn with primitives
// instead of stored as bitmaps, which is what lets one function serve both the
// 32 px About-box size and the 64 px launcher tile.
//
// `s` is pixels per unit on the icon's own 32x32 grid: 1 = 32x32, 2 = 64x64.
// Scaling up keeps the outlines one unit thick, so a large icon stays chunky
// the way a scaled 1-bit icon should, rather than turning into hairlines.
#pragma once
#include "gfx.h"

constexpr int16_t ICON_UNITS = 32;

void iconAssistant(int16_t x, int16_t y, int16_t s);
void iconNotes(int16_t x, int16_t y, int16_t s);
void iconTetris(int16_t x, int16_t y, int16_t s);
void iconClock(int16_t x, int16_t y, int16_t s);
void iconMetronome(int16_t x, int16_t y, int16_t s);
void iconSound(int16_t x, int16_t y, int16_t s);
void iconSettings(int16_t x, int16_t y, int16_t s);
void iconWiFi(int16_t x, int16_t y, int16_t s);
void iconWeather(int16_t x, int16_t y, int16_t s);
void iconNews(int16_t x, int16_t y, int16_t s);
void iconMoon(int16_t x, int16_t y, int16_t s);

// The forecast conditions, on the same 32x32 grid as everything else so the
// launcher tile and the 32 px strip along the bottom of the Weather app are
// the same drawing at two scales. Takes a Wx::Cond.
void wxIcon(uint8_t cond, int16_t x, int16_t y, int16_t s);
void iconSystem(int16_t x, int16_t y, int16_t s);
