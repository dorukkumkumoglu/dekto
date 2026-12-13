// splash.h — the power-on screen: the mascot wakes up over the wordmark, then
// jumps down onto its spot on the desk, and the desk is the home screen.
//
// It fits inside the wait the boot already had (SPLASH_MS); it adds no time.
// draw() paints the whole screen and the first frame, tick() animates; only
// the mascot's stage is redrawn, except for the one frame the desk appears.
#pragma once
#include "config.h"

namespace Splash {

constexpr uint32_t SPLASH_MS = 900;   // from the first frame to the desktop

// The mascot stands where the System icon used to, on the same centre line,
// with headroom above. The wordmark sits under it and is drawn once.
constexpr int16_t STAGE_W = 180, STAGE_X = (SCREEN_W - STAGE_W) / 2;
constexpr int16_t STAGE_Y = 6, STAGE_H = 140;
constexpr float   SIZE    = 1.2f;                 // an 86 px body
constexpr int16_t FLOOR_Y = STAGE_Y + STAGE_H - 8;  // where Mascot stands it
constexpr int16_t WORD_Y  = STAGE_Y + STAGE_H + 10; // "Dekto", 28 px of 4x bold
constexpr int16_t RULE_Y  = WORD_Y + 28 + 10;
constexpr int16_t VER_Y   = RULE_Y + 3 + 10;

// Awake and ^ ^ (the WAKE mood's last beat), it jumps: the home screen comes
// up behind it and it lands in its own place on the desk, a bounce and done
// before SPLASH_MS: 8 px up, the 36 px drop to the desk floor, one small
// bounce, down for good by ~850 ms.
constexpr uint32_t LEAP_MS = 380;
constexpr float    LEAP_V  = 160;               // px/s up

void draw(uint32_t now);              // full screen; caller flushes
void tick(uint32_t now);              // redraws the stage when a frame is due

}  // namespace Splash
