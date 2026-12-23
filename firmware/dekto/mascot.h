// mascot.h — the Assistant's character: a little computer with a face on its
// screen, a speaker grille, and a three-key pad that doubles as a progress bar.
//
// It is animated like a cartoon, not swapped between poses. The body is a box
// drawn in perspective, so when it looks around it turns: the side it is
// turning away from comes into view and the screen slides across the front.
// It squashes and stretches on springs, jumps and lands with a shadow that
// shrinks under it, grows when it leans in to listen and shrinks when it is
// sad, and when it has nothing to do it looks about, blinks, fidgets and hops.
//
// There is one stage, because one screen is up at a time. An app places it in
// a rectangle it owns, sets a mood from whatever it is doing, and ticks it
// every frame; the character runs its own physics from there.
#pragma once
#include "gfx.h"

namespace Mascot {

enum Mood : uint8_t {
  IDLE,       // looks around, blinks, breathes, the odd hop
  LISTEN,     // leans in, wide eyes, bounces with your voice; grille is a meter
  THINK,      // looks up and about, sways; one key lit, cycling
  WRITE,      // turns to the text, nods as it writes; keys typing
  HAPPY,      // jumps for joy, ^ ^, keys all lit
  SAD,        // shrinks, looks down, a shiver; x x
  SLEEPY,     // eyes shut, slow breathing, Zs: not set up, or nothing to do
  WAKE,       // the boot splash, under half a second: its screen switches on,
              // it blinks awake and stretches while its keys fill like a
              // progress bar, then ^ ^, turned the way it stands on the desk,
              // ready for the splash to jump it there. Not a resting mood.
};

// The stage. `rect` is cleared and owned: the character stands on its floor,
// jumps into the space above and wanders a little side to side. `size` scales
// the character for this stage; moving to a stage of another size keeps it the
// size it was and lets it spring to the new one, so a change of stage reads as
// the character growing or shrinking rather than being swapped.
//
// `backdrop`, when given, puts back what is behind the stage each frame instead
// of clearing it white, so the character can stand on a scene (the desk).
using Backdrop = void (*)(int16_t x, int16_t y, int16_t w, int16_t h);
void place(int16_t x, int16_t y, int16_t w, int16_t h, float size = 1.0f,
           Backdrop backdrop = nullptr);
// Like place(), but the character stays where it is on screen and gets to the
// new stage under its own physics: a lower floor is somewhere to fall to.
void moveTo(int16_t x, int16_t y, int16_t w, int16_t h, float size = 1.0f,
            Backdrop backdrop = nullptr);
// Like moveTo(), but a higher floor is jumped up to rather than snapped to:
// it springs off from where it stands, rises past the new floor, lands on it
// and settles, growing or shrinking on the way. On the way up it is drawn
// below the new stage, so give it a clearArea() that covers both until it
// has landed (landed() says when).
void hopTo(int16_t x, int16_t y, int16_t w, int16_t h, float size = 1.0f);
bool landed();
// What each frame clears before it draws, when that must be more than the
// stage: a stage on its way somewhere. A zero width puts it back to the stage.
void clearArea(int16_t x, int16_t y, int16_t w, int16_t h);
// Drawn after every frame, over the character: something it passes behind
// (the heading's rule, for one going up behind the bar). Null for none.
void foreground(void (*fn)());

// The launcher's camera for the stage it has just been moved to: turned by
// `yaw` radians, its right side in view, and from a little above (`pitch`: how
// much of a depth shows as height). The view eases over to it in a quarter of
// a second, in the air, so it lands the way the launcher's icon of it stands.
// place() puts its own camera back.
void camera(float yaw, float pitch, uint32_t now);

void jump(float pxPerSec);           // up, now, wherever it is

// The exploded view, for About: every few seconds the case comes apart into
// its layers (back shell, boards and battery, display, front shell, key caps),
// fanned out up and to the right, then goes back together. The face stays on
// the display layer, so it is still itself: it looks about and blinks. The
// battery shows `batteryPct` and the XIAO's LED
// blinks. Off, it is assembled at once.
void setExploded(bool on, uint8_t batteryPct = 100);
void setMood(Mood m, uint32_t now);  // a change restarts that mood's entrance
Mood mood();
void paint();                        // after a screen clear: draw the current frame
void tick(uint32_t now, uint8_t level = 0);   // level 0..255: LISTEN's meter; IDLE startles at loud

// A tickle, from the wheel: `detents` signed, as the encoder reports them.
// Tickles build up and drain away, so a nudge gets a twitch and a smile, and
// keeping at it works up to ^ ^, a squirm and a laughing hop. Returns how big
// a giggle this one deserves, 0 (none) to 3 (full laugh), at most a few a
// second.
uint8_t tickle(uint32_t now, int8_t detents);

// What it has heard (see hear.h), on the intro where it is listening:
void kiss(uint32_t now);              // heart eyes, a blush, a shy sway, hearts
void whistle(uint32_t now, float hz); // call while the tune lasts: it dances to it

// A still, for the desktop: standing at (cx, floorY). By default turned a
// little to its right, ^ ^ as in the drawing it came from; the desk's own
// animation turns it, opens its eyes and makes it blink. Scale 1 is a 72 px
// body. No stage needed and none disturbed.
// WIDE, FLAT and SMILE are for the Weather app's portrait (startled, squinting
// into fog, content).
// CROSS is x x (soaked). `squash` (> 0 flattened, < 0 tall) and `lift` (px
// off the floor) let a caller animate a still (Weather's reactions).
enum StillFace : uint8_t { STILL_HAPPY, STILL_OPEN, STILL_BLINK, STILL_WIDE, STILL_FLAT, STILL_SMILE, STILL_CROSS };
void still(int16_t cx, int16_t floorY, float scale, StillFace face = STILL_HAPPY,
           float lookX = 0.35f, float lookY = 0.2f, float squash = 0, float lift = 0);

}  // namespace Mascot
