#include "mascot.h"
#include <math.h>
#include <stdlib.h>

namespace Mascot {
namespace {

// ------------------------------------------------------------------ the model
// The body is a box 72 units square and 11 deep. Units are on the drawing's own
// grid: u runs left to right from the centre of the front, v up from its foot.
// Everything on the front is placed exactly as in the reference drawing.
constexpr float HALF = 36, TALL = 72, DEPTH = 11;
constexpr float UNIT = 1.0f;          // pixels per unit at scale 1: a 72 px body

enum Eyes : uint8_t { E_OPEN, E_BLINK, E_WIDE, E_HAPPY, E_CROSS, E_FLAT, E_SMILE, E_HEART };

// One frame's worth of everything that is drawn.
struct Frame {
  float x = 0, lift = 0;              // offset from the stage centre; height off the floor
  float scale = 1, squash = 0;        // squash > 0 is flattened and wide, < 0 tall
  float lookX = 0.3f, lookY = 0.15f;  // -1..1; also how far the body has turned
  uint8_t eyes = E_OPEN;
  bool    blush = false;              // hatch marks under the eyes: tickled
  uint8_t keys = 0;                   // bit i: key i lit
  uint8_t grill[3] = { 12, 12, 12 };
  float   screen = 1;                 // its own screen: 0 off, 1 on; between, warming up
};

// ------------------------------------------------------------------ drawing
// Where a point on the front (u, v) lands on screen: an affine map, so the
// same drawing works upright (u right, v up, as body() draws it) and on a
// face seen at an angle (the exploded view), where a rectangle becomes a
// parallelogram. (ox, oy) is u = v = 0; (ux, uy) and (vx, vy) are one unit of
// u and of v, in pixels.
struct Xf { float ox, oy, ux, uy, vx, vy; } xf;
Xf upright(float cx, float base, float kx, float ky) { return { cx, base, kx, 0, 0, -ky }; }
bool square() { return fabsf(xf.uy) < 1e-4f && fabsf(xf.vx) < 1e-4f; }
float SX(float u, float v) { return xf.ox + u * xf.ux + v * xf.vx; }
float SY(float u, float v) { return xf.oy + u * xf.uy + v * xf.vy; }
float unitPx() { return hypotf(xf.ux, xf.uy); }

int16_t PX(float u) { return (int16_t)lroundf(xf.ox + u * xf.ux); }
int16_t PY(float v) { return (int16_t)lroundf(xf.oy + v * xf.vy); }

// A convex polygon, sampled at pixel centres so neighbours meet without gaps
// or overlaps.
void fillConvex(const float* x, const float* y, uint8_t n, uint8_t c) {
  float lo = y[0], hi = y[0];
  for (uint8_t i = 1; i < n; i++) { lo = fminf(lo, y[i]); hi = fmaxf(hi, y[i]); }
  for (int16_t row = (int16_t)ceilf(lo - 0.5f); row <= (int16_t)floorf(hi - 0.5f); row++) {
    float yc = row + 0.5f, l = 1e9f, r = -1e9f;
    for (uint8_t i = 0; i < n; i++) {
      uint8_t j = (uint8_t)((i + 1) % n);
      if ((y[i] <= yc) == (y[j] <= yc)) continue;
      float xx = x[i] + (yc - y[i]) / (y[j] - y[i]) * (x[j] - x[i]);
      l = fminf(l, xx); r = fmaxf(r, xx);
    }
    int16_t a = (int16_t)ceilf(l - 0.5f), b = (int16_t)floorf(r - 0.5f);
    if (b >= a) gfx::hline(a, row, b - a + 1, c);
  }
}

// A rounded rectangle on the front, seen at an angle: its outline, corners
// as short arcs, through the map.
void slantBox(float u0, float v0, float u1, float v1, float r, uint8_t c) {
  float hw = (u1 - u0) / 2, hh = (v1 - v0) / 2;
  if (r > hw) r = hw;
  if (r > hh) r = hh;
  float x[16], y[16];
  uint8_t n = 0;
  const float cu[4] = { u1 - r, u0 + r, u0 + r, u1 - r }, cv[4] = { v1 - r, v1 - r, v0 + r, v0 + r };
  for (uint8_t q = 0; q < 4; q++) {
    for (uint8_t k = 0; k < (r > 0.3f ? 4 : 1); k++) {
      float a = (q + k / 3.0f) * 1.5707963f;
      float u = cu[q] + r * cosf(a), v = cv[q] + r * sinf(a);
      x[n] = SX(u, v); y[n] = SY(u, v); n++;
    }
  }
  fillConvex(x, y, n, c);
}

void box(float u0, float v0, float u1, float v1, float r, uint8_t c) {
  if (!square()) { slantBox(u0, v0, u1, v1, r, c); return; }
  const float kx = xf.ux, ky = -xf.vy;
  int16_t x0 = PX(u0), x1 = PX(u1), y0 = PY(v1), y1 = PY(v0);
  int16_t w = x1 - x0, h = y1 - y0;
  if (w < 1 || h < 1) return;
  int16_t rr = (int16_t)lroundf(r * (kx < ky ? kx : ky));
  if (rr * 2 > w) rr = w / 2;
  if (rr * 2 > h) rr = h / 2;
  if (rr < 1) gfx::fillRect(x0, y0, w, h, c);
  else gfx::fillRoundRect(x0, y0, w, h, rr, c);
}

// A round-ended stroke `t` units wide, so the ^ ^ stays a solid curve at any
// size instead of breaking into steps.
void pen(float u0, float v0, float u1, float v1, float t) {
  float ax = SX(u0, v0), ay = SY(u0, v0);
  float bx = SX(u1, v1), by = SY(u1, v1);
  int16_t r = (int16_t)lroundf(t * unitPx() / 2);
  if (r < 1) r = 1;
  float len = hypotf(bx - ax, by - ay);
  int16_t n = (int16_t)(len / (r > 1 ? r * 0.7f : 1)) + 1;
  for (int16_t i = 0; i <= n; i++) {
    float k = (float)i / n;
    gfx::fillCircle((int16_t)lroundf(ax + (bx - ax) * k), (int16_t)lroundf(ay + (by - ay) * k), r, gfx::BLACK);
  }
}

// A filled heart, `r` pixels a lobe, its point at the bottom.
void heart(int16_t x, int16_t y, int16_t r, uint8_t c = gfx::BLACK) {
  gfx::fillCircle(x - r, y, r, c);
  gfx::fillCircle(x + r, y, r, c);
  for (int16_t i = 0; i <= 2 * r + 1; i++)
    gfx::hline(x - 2 * r + i, y + i, 4 * r - 2 * i + 1, c);
}
// A quaver: a head, a stem and a flag.
void note(int16_t x, int16_t y) {
  gfx::fillCircle(x, y + 10, 3, gfx::BLACK);
  gfx::fillRect(x + 2, y, 2, 11, gfx::BLACK);
  gfx::fillRect(x + 3, y, 4, 2, gfx::BLACK);
  gfx::fillRect(x + 6, y + 1, 2, 3, gfx::BLACK);
}

void eye(float cu, float cv, const Frame& f) {
  float pu = cu + f.lookX * 3, pv = cv + f.lookY * 3;    // pupils follow the gaze
  switch (f.eyes) {
    case E_BLINK: box(cu - 5.5f, cv - 1.5f, cu + 5.5f, cv + 1.5f, 0, gfx::BLACK); break;
    case E_FLAT:  box(cu - 5.5f, cv - 3.5f, cu + 5.5f, cv - 0.5f, 0, gfx::BLACK); break;
    case E_WIDE: {
      if (!square()) { box(pu - 5.5f, pv - 5.5f, pu + 5.5f, pv + 5.5f, 5.5f, gfx::BLACK); }
      else gfx::fillCircle(PX(pu), PY(pv), (int16_t)lroundf(5.5f * xf.ux), gfx::BLACK);
      box(pu - 3, pv + 1, pu - 1, pv + 3, 0, gfx::WHITE);   // a catchlight: it is paying attention
      break;
    }
    case E_HAPPY:                                    // the ^ ^ of the drawing it came from
      pen(cu - 6, cv - 5, cu - 4, cv + 2, 4);
      pen(cu - 4, cv + 2, cu - 1, cv + 6, 4);
      pen(cu - 1, cv + 6, cu + 1, cv + 6, 4);
      pen(cu + 1, cv + 6, cu + 4, cv + 2, 4);
      pen(cu + 4, cv + 2, cu + 6, cv - 5, 4);
      break;
    case E_SMILE:                                    // eyes squeezed into a soft smile:
      pen(cu - 6, cv - 1, cu - 3, cv + 2, 4);        // the ^ ^ on its way, half closed
      pen(cu - 3, cv + 2, cu + 3, cv + 2, 4);
      pen(cu + 3, cv + 2, cu + 6, cv - 1, 4);
      break;
    case E_HEART:                                    // smitten
      heart((int16_t)lroundf(SX(cu, cv + 1.5f)), (int16_t)lroundf(SY(cu, cv + 1.5f)), (int16_t)lroundf(3 * unitPx()));
      break;
    case E_CROSS:
      pen(cu - 4, cv + 4, cu + 4, cv - 4, 3);
      pen(cu + 4, cv + 4, cu - 4, cv - 4, 3);
      break;
    default: box(pu - 3.5f, pv - 5, pu + 3.5f, pv + 5, 3, gfx::BLACK); break;
  }
}

// ------------------------------------------------------------------ stage
int16_t sx = 0, sy = 0, sw = 0, sh = 0;
int16_t cax = 0, cay = 0, caw = 0, cah = 0;   // clearArea(); caw 0: the stage
void (*fg)() = nullptr;                        // foreground()
float    stageSize = 1;
Backdrop backdrop = nullptr;
Mood     cur = IDLE;
uint32_t since = 0, lastFrame = 0, lastPhys = 0;
Frame    frame;
uint8_t  heard = 0;
bool     xray = false;                      // setExploded(): About's exploded view
uint8_t  xrayBatt = 100;
bool     xrayCharging = false;
uint32_t xrayNow = 0;                       // the clock the LED and the cells run on
// How far apart the layers are: 0 assembled, 1 exploded. A soft, slightly
// under-damped spring, so it settles open with a little give and closes with
// a small bump. It opens and closes on its own every few seconds.
float    openK = 0, vOpen = 0;
bool     openTo = false;
uint32_t nextFlip = 0;
bool     flipArmed = false;                 // nextFlip set since it was turned on
constexpr uint32_t OPEN_MS = 4200, SHUT_MS = 3400, FIRST_OPEN_MS = 1200;

// Physics, in pixels and seconds. Every spring is under-damped on purpose: a
// cartoon overshoots and wobbles back.
float lift = 0, vLift = 0;                 // ballistic
float squash = 0, vSquash = 0, squashTo = 0;
float scale = 1, vScale = 0, scaleTo = 1;
float posX = 0, vPosX = 0, posTo = 0;
float lookX = 0.3f, lookY = 0.15f, lookToX = 0.3f, lookToY = 0.15f;
uint32_t nextGlance = 0, nextHop = 0, nextBlink = 0, blinkUntil = 0, nextBeat = 0, nextZ = 0;
bool     hopped2 = false;
uint32_t tickledUntil = 0, lastTickle = 0, lastGiggle = 0, startledUntil = 0, nextStartle = 0;
uint8_t  tickles = 0;
// How tickled it is, 0..1: each detent adds to it, and it drains away in a
// second or two of leaving the wheel alone.
float    tickledness = 0;
// What it has heard (Hear, on the intro): a kiss, a whistled tune.
uint32_t kissUntil = 0, whistleUntil = 0, nextNote = 0;
float    whistlePitch = 0.5f;               // 0 low .. 1 high
constexpr float TICKLE_PER_DETENT = 0.14f, TICKLE_DRAIN = 0.7f;   // per second
float tickledNow(uint32_t now) {
  float k = tickledness - (now - lastTickle) / 1000.0f * TICKLE_DRAIN;
  return k > 0 ? k : 0;
}

constexpr float GRAVITY = 1500;
constexpr uint32_t FRAME_MS = 45;

// Things that float up off it: Zs asleep, hearts for a kiss, notes for a tune.
enum : uint8_t { P_Z, P_HEART, P_NOTE };
struct Z { float x, y, age; bool on; uint8_t kind; } zs[6];
void spawn(uint8_t kind, float x) {
  for (Z& z : zs) if (!z.on) { z = { x, 0, 0, true, kind }; return; }
}

uint32_t seed = 0x2545F491;
float rnd(float lo, float hi) {
  seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
  return lo + (hi - lo) * (float)(seed & 0xFFFF) / 65535.0f;
}

void hop(float v) {
  if (lift > 0.5f) return;
  vLift = v;
  vSquash -= v * 0.006f;                   // stretch on take-off
}

void spring(float& x, float& v, float to, float k, float c, float dt) {
  v += (-k * (x - to) - c * v) * dt;
  x += v * dt;
}

void physics(float dt) {
  vLift -= GRAVITY * dt;
  lift += vLift * dt;
  if (lift <= 0 && vLift <= 0) {           // rising from under a new floor is not landing
    if (vLift < -60) {
      vSquash += -vLift * 0.007f;           // squash on landing, harder the higher
      vLift = vLift < -260 ? -vLift * 0.32f : 0;   // and a little bounce
    } else vLift = 0;
    lift = 0;
  }
  spring(squash, vSquash, squashTo, 320, 11, dt);
  spring(scale, vScale, scaleTo, 140, 13, dt);
  spring(posX, vPosX, posTo, 90, 12, dt);
  spring(openK, vOpen, xray && openTo ? 1.0f : 0.0f, 42, 8, dt);
  if (!xray && openK < 0.002f) { openK = 0; vOpen = 0; }
  float e = dt * 9; if (e > 1) e = 1;
  lookX += (lookToX - lookX) * e;
  lookY += (lookToY - lookY) * e;
  if (squash > 0.32f) squash = 0.32f;
  if (squash < -0.3f) squash = -0.3f;
  for (Z& z : zs) if (z.on) {
    z.age += dt; z.y -= (z.kind == P_Z ? 18 : 30) * dt;
    if (z.kind == P_Z) z.x += 6 * dt;
    if (z.age > (z.kind == P_Z ? 2.6f : 1.8f)) z.on = false;
  }
}

// What each mood wants this instant: targets for the springs, and the events
// (hops, blinks, glances) that make it look like it is deciding things.
void direct(uint32_t now) {
  float t = (now - since) / 1000.0f, T = now / 1000.0f;
  Frame& f = frame;
  f.eyes = E_OPEN; f.keys = 0; f.blush = false;
  f.grill[0] = f.grill[1] = f.grill[2] = 12;
  f.screen = 1;
  squashTo = 0; scaleTo = 1; posTo = 0;
  bool blinking = now < blinkUntil;
  if (xray && !flipArmed) { nextFlip = now + FIRST_OPEN_MS; flipArmed = true; }
  if (xray && (int32_t)(now - nextFlip) >= 0) {
    openTo = !openTo;
    nextFlip = now + (openTo ? OPEN_MS : SHUT_MS);
  }
  if (openK > 0.05f) nextHop = now + 1500;   // in pieces it stays on the floor

  switch (cur) {
    case IDLE:
      scaleTo = 1 + 0.025f * sinf(T * 2.1f);         // breathing
      if (now >= nextGlance) {
        lookToX = rnd(-0.85f, 0.85f);
        lookToY = rnd(-0.35f, 0.55f);
        posTo = rnd(-8, 8);
        nextGlance = now + (uint32_t)rnd(900, 3200);
        if (rnd(0, 1) < 0.5f) blinkUntil = now + 130;  // a cartoon blinks as it looks
      } else posTo = posX;
      if (now >= nextHop) {
        hop(rnd(160, 300));
        nextHop = now + (uint32_t)rnd(3500, 8000);
      }
      break;

    case LISTEN: {
      // Leaning in: bigger, facing you, eyes wide, and bouncing to the voice.
      f.eyes = E_WIDE;
      scaleTo = 1.16f;
      lookToX = 0.05f * sinf(T * 3); lookToY = 0.2f;
      uint8_t l = heard;
      uint8_t wob = (uint8_t)((now / 90) % 3);
      for (uint8_t i = 0; i < 3; i++) {
        int16_t len = 2 + (int16_t)l * (i == 1 ? 10 : 7) / 255 + (l > 24 && i == wob ? 2 : 0);
        f.grill[i] = (uint8_t)(len > 12 ? 12 : len);
      }
      if (l > 60 && now >= nextBeat) {
        hop(80 + l * 0.7f);
        nextBeat = now + 240;
      } else if (l > 20) vSquash += l * 0.0009f;
      blinking = false;
      break;
    }

    case THINK:
      // Up and about, swaying with its gaze, one key lit and walking.
      lookToX = ((now / 900) & 1) ? 0.65f : -0.65f;
      lookToY = 0.55f;
      posTo = lookX * 7;
      scaleTo = 1 + 0.02f * sinf(T * 4);
      squashTo = 0.03f * sinf(T * 6);
      f.keys = (uint8_t)(1 << ((now / 220) % 3));
      break;

    case WRITE:
      // Turned to the text it is writing, nodding along like it is typing.
      lookToX = -0.8f; lookToY = -0.25f;
      posTo = -7;
      scaleTo = 1.04f;
      if (now >= nextBeat) { vSquash += 1.4f; nextBeat = now + 260; }
      f.keys = (uint8_t)((1 << ((now / 160) % 4)) - 1);
      break;

    case HAPPY:
      // Jumps for joy, then a second, smaller one; big and pleased, then calms.
      f.eyes = E_HAPPY; f.keys = 7;
      if (t < 0.05f) hop(360);
      if (!hopped2 && t > 0.75f) { hop(260); hopped2 = true; }
      scaleTo = t < 1.4f ? 1.2f : 1.07f;
      lookToX = 0.12f * sinf(T * 2.5f); lookToY = 0.2f;
      if (t > 3 && now >= nextHop) { hop(rnd(140, 220)); nextHop = now + (uint32_t)rnd(2500, 5000); }
      blinking = false;
      break;

    case SAD:
      // Shrinks, droops, looks at its feet; a shiver on the way down.
      f.eyes = E_CROSS;
      scaleTo = 0.84f;
      squashTo = 0.1f;
      posTo = t < 0.7f ? 6 * sinf(t * 45) : 0;
      if (t < 0.7f) { posX = posTo; vPosX = 0; }
      lookToX = 0.1f * sinf(T * 0.8f); lookToY = -0.65f;
      blinking = false;
      break;

    case SLEEPY:
      f.eyes = E_FLAT;
      scaleTo = 0.9f + 0.03f * sinf(T * 1.3f);
      squashTo = 0.06f + 0.05f * sinf(T * 1.3f);
      lookToX = 0.25f; lookToY = -0.3f;
      if (now >= nextZ) {
        spawn(P_Z, 18);
        nextZ = now + 1300;
      }
      blinking = false;
      break;

    case WAKE: {
      // Switched on with the device. Slumped with its screen dark; the screen
      // comes on the way an old tube does, a line opening out; drowsy eyes, a
      // blink, a stretch up as the keys fill one by one; then ^ ^, turned to
      // its right the way it stands on the desk, for the splash to jump it
      // there (Splash::LEAP_MS).
      constexpr float ON = 0.07f, LIT = 0.19f, BLINK = 0.26f, OPEN = 0.31f, READY = 0.37f;
      lookToX = 0; posTo = 0;
      if (t < ON) {
        f.screen = 0;
        scaleTo = 0.95f; squashTo = 0.06f; lookToY = -0.3f;
      } else if (t < LIT) {
        f.screen = (t - ON) / (LIT - ON);
        scaleTo = 0.95f; squashTo = 0.06f; lookToY = -0.3f;
        f.keys = 1;
      } else if (t < OPEN) {
        f.eyes = t < BLINK ? E_FLAT : E_BLINK;
        scaleTo = 1; squashTo = 0; lookToY = -0.1f;
        f.keys = 3;
      } else if (t < READY) {
        f.eyes = E_OPEN; f.keys = 7;
        lookToY = 0.2f;
        scaleTo = 1.04f; squashTo = -0.14f;            // up on its toes
      } else {
        f.eyes = E_HAPPY;                              // keys out: as Mascot::still() stands
        lookToX = 0.35f; lookToY = 0.2f;
        scaleTo = 1; squashTo = 0;
      }
      blinking = false;
      break;
    }
  }

  // A whistled tune: it dances to it, bouncing twice a second and swaying,
  // eyes squeezed happy, looking up the higher the note, the key for low,
  // middle or high lit, and notes floating off it.
  if (now < whistleUntil) {
    f.eyes = E_SMILE;
    lookToY = -0.3f + 0.9f * whistlePitch;
    lookToX = 0.45f * sinf(T * 3.2f);
    posTo = 9 * sinf(T * 3.2f);
    squashTo = 0.07f * sinf(T * 12.6f);
    f.keys = whistlePitch < 0.33f ? 1 : whistlePitch < 0.66f ? 2 : 4;
    if (now >= nextNote) {
      static bool right = false;
      right = !right;
      spawn(P_NOTE, right ? rnd(1, 20) : rnd(-20, -1));
      nextNote = now + 450;
    }
    blinking = false;
  }
  // A kiss: heart eyes, blushing, a shy sway; hearts float off it.
  if (now < kissUntil) {
    f.eyes = E_HEART;
    f.blush = true;
    scaleTo = 1.1f;
    lookToX = 0.15f * sinf(T * 4); lookToY = 0.2f;
    squashTo = 0.05f * sinf(T * 9);
    posTo = 0;
    blinking = false;
  }

  // A loud sound when it is only standing about: a start, wide eyes and a
  // little jump, then it settles. Quieter sounds do nothing; it is not
  // listening, just in the room.
  if (cur == IDLE) {
    if (heard > 200 && now >= nextStartle) {
      hop(230);
      vSquash -= 0.8f;
      lookToX = 0; lookToY = 0.3f;
      startledUntil = now + 700;
      nextStartle = now + 1500;
    }
    if (now < startledUntil) { f.eyes = E_WIDE; scaleTo = 1.08f; blinking = false; }
  }

  // Being tickled beats any mood it can be tickled in. How much it shows is
  // how tickled it is: a nudge is a twitch of the eyes, a good go is ^ ^ and
  // a full-body squirm.
  if (now < tickledUntil) {
    float k = tickledNow(now);
    f.eyes = k > 0.35f ? E_HAPPY : E_SMILE;   // even a nudge shows on its face
    f.blush = true;
    float swing = 0.2f + 0.35f * k;
    lookToX = ((now / (k > 0.6f ? 70 : 140)) & 1) ? swing : -swing;
    lookToY = 0.1f + 0.15f * k;
    squashTo = 0.07f * k * sinf(T * 38);
    scaleTo = 1 + 0.06f * k;
    posTo = 0;                               // wriggles, but springs back to the middle
    blinking = false;
  } else if (now - lastTickle > 1500) tickles = 0;

  if (cur == IDLE || cur == THINK || cur == WRITE) {
    if (now >= nextBlink) {
      blinkUntil = now + 130;
      nextBlink = now + (uint32_t)rnd(2200, 5200);
    }
    if (blinking) f.eyes = E_BLINK;
  }
}

// ------------------------------------------------------------ exploded view
// About's view of what it is made of, after the real device (Kiosk 2c.step,
// 2026-11-03), as an orthographic exploded drawing. Coming apart it turns and
// tips back, as if laid on a table screen up and seen from above and to its
// right, and its layers lift off one another along its depth, part of the
// way: enough to see each one, not a full teardown.
//   0 the back shell, a tray with four screw bosses
//   1 the insides: the XIAO and the charger on the left, the LiPo pouch in the
//     middle (filled to the charge), the scroll wheel on the right edge and the
//     three key switches along the bottom
//   2 the display: its board, the glass, and the face, which goes with it
//   3 the front shell: walls most of the way down, the screen window cut
//     through it, the grille and the key well
//   4 the three key caps
// Every part is a box on the body's grid (u across, v up the front, w out of
// it: the front face is w = 0, the back w = -11), drawn as its outline swept
// through its depth for the solid sides, then its face; parts go far to near.
// Positions are the model's, rounded; most parts are left out.
constexpr uint8_t LAYERS = 5;
// Three groups come apart: the top (front shell, display and key caps, which
// stay nearly together, so the face still looks out through the window and
// the caps sit just over their well), the insides, and the back tray.
const float LIFT_TO[LAYERS] = { 0, 18, 60, 63, 65 };   // units out along w, open
constexpr float YAW = -0.42f, PITCH = 0.85f;            // radians, fully turned

struct V2 { float x, y; };
struct Cam { V2 U, V, W; float ox, oy, s, e, sinY, cosY, sinP, cosP; } cam;
// The drawing frame on layer `i`'s plane at depth `w`.
void plane(uint8_t i, float w) {
  float d = w + cam.e * LIFT_TO[i];
  xf = { cam.ox + cam.s * cam.W.x * d, cam.oy + cam.s * cam.W.y * d,
         cam.s * cam.U.x, cam.s * cam.U.y, cam.s * cam.V.x, cam.s * cam.V.y };
}
// How near the camera a point on a layer's plane is: what is drawn last.
float nearness(float u, float v) { return u * -cam.sinY * cam.cosP - v * cam.sinP; }
// A solid: `outline` swept from `w0` (back) to `w1` (front) in black, then
// the frame left on its front face for the caller to draw on.
template <class F> void solid(uint8_t i, float w0, float w1, F outline) {
  float px = hypotf(cam.W.x, cam.W.y) * cam.s * (w1 - w0);
  int16_t steps = (int16_t)ceilf(px);
  for (int16_t n = 0; n < steps; n++) { plane(i, w0 + (w1 - w0) * n / steps); outline(); }
  plane(i, w1);
}
// A small board: black edge, white face.
void board(float u0, float v0, float u1, float v1) {
  box(u0, v0, u1, v1, 1.5f, gfx::BLACK);
  box(u0 + 1.2f, v0 + 1.2f, u1 - 1.2f, v1 - 1.2f, 1, gfx::WHITE);
}

static const float KEY_U[3] = { -8, 4, 14 }, KEY_W[3] = { 10, 8, 10 };

void layerBack() {
  solid(0, -11, -8, [] { box(-HALF, 0, HALF, TALL, 6, gfx::BLACK); });
  box(-HALF, 0, HALF, TALL, 6, gfx::BLACK);
  // The tray: its far walls (top and left) in shadow, its floor white.
  box(-32, 4, 32, 68, 4, gfx::BLACK);
  box(-30, 4, 32, 66, 3, gfx::WHITE);
  static const float BOSS[4][2] = { { -27, 63 }, { 28, 63 }, { -27, 9 }, { 28, 9 } };
  for (auto& b : BOSS) {
    box(b[0] - 2.8f, b[1] - 2.8f, b[0] + 2.8f, b[1] + 2.8f, 2.8f, gfx::BLACK);
    box(b[0] - 1.1f, b[1] - 1.1f, b[0] + 1.1f, b[1] + 1.1f, 1.1f, gfx::WHITE);
  }
}

// The insides, each part on its own, drawn far to near.
void partBattery() {
  solid(1, -7.5f, -4.5f, [] { box(-9, 20, 22, 64, 3, gfx::BLACK); });
  box(-9, 20, 22, 64, 3, gfx::BLACK);
  box(-7.5f, 21.5f, 20.5f, 62.5f, 2, gfx::WHITE);
  // Filled to the charge in three bars from the bottom; charging, they fill
  // in turn like the icon does.
  uint8_t bars = xrayCharging ? (uint8_t)(xrayNow / 500 % 4) : (uint8_t)((xrayBatt + 20) / 34);
  for (uint8_t b = 0; b < 3 && b < bars; b++)
    box(-4.5f, 25 + b * 12.5f, 17.5f, 34 + b * 12.5f, 1, gfx::BLACK);
  box(-6, 64, -3, 67.5f, 0, gfx::BLACK);              // its tabs
  box(0, 64, 3, 67.5f, 0, gfx::BLACK);
}
void partCharger() {                                  // USB-C on top, LED lit charging
  solid(1, -7, -5.5f, [] { box(-29, 44, -12, 66, 1.5f, gfx::BLACK); box(-24, 64.5f, -17, 69.5f, 1, gfx::BLACK); });
  board(-29, 44, -12, 66);
  box(-24, 64.5f, -17, 69.5f, 1, gfx::BLACK);
  box(-25, 50, -17, 58, 0.8f, gfx::BLACK);
  bool chg = xrayCharging && (xrayNow / 450) % 2 == 0;
  box(-16, 47, -13.5f, 49.5f, 0, gfx::BLACK);
  if (!chg) box(-15.2f, 47.8f, -14.3f, 48.7f, 0, gfx::WHITE);
}
void partXiao() {                                     // USB-C out the side, LED a heartbeat
  solid(1, -7, -5.5f, [] { box(-36, 26, -14, 39, 1.5f, gfx::BLACK); box(-39, 30, -34, 35, 1, gfx::BLACK); });
  board(-36, 26, -14, 39);
  box(-39, 30, -34, 35, 1, gfx::BLACK);
  box(-30, 29.5f, -21, 35.5f, 0.8f, gfx::BLACK);
  bool led = (xrayNow / 450) % 2 == 0;
  box(-19, 31, -16.5f, 33.5f, 0, gfx::BLACK);
  if (!led) box(-18.2f, 31.8f, -17.3f, 32.7f, 0, gfx::WHITE);
}
void partWheel() {                                    // a ridged roller on the right edge
  solid(1, -9, -3, [] { box(27, 27, 32, 64, 2, gfx::BLACK); });
  box(27, 27, 32, 64, 2, gfx::BLACK);
  for (float v = 30; v < 62; v += 3.2f) box(28, v, 31, v + 1.2f, 0, gfx::WHITE);
}
void partSwitch(uint8_t i) {                          // a dark block, its stem a white cross
  static float u0, u1;
  u0 = KEY_U[i] - 0.5f; u1 = KEY_U[i] + KEY_W[i] + 0.5f;
  solid(1, -7, -4, [] { box(u0, 11, u1, 24, 1, gfx::BLACK); });
  float c = (u0 + u1) / 2;
  box(u0, 11, u1, 24, 1, gfx::BLACK);
  box(c - 2.5f, 17, c + 2.5f, 18.2f, 0, gfx::WHITE);
  box(c - 0.6f, 15, c + 0.6f, 20, 0, gfx::WHITE);
}
void layerInsides() {
  struct P { float u, v; uint8_t id; } parts[7] = {
    { 6.5f, 42, 0 }, { -20.5f, 55, 1 }, { -25, 32.5f, 2 }, { 29.5f, 45.5f, 3 },
    { KEY_U[0] + KEY_W[0] / 2, 17.5f, 4 }, { KEY_U[1] + KEY_W[1] / 2, 17.5f, 5 }, { KEY_U[2] + KEY_W[2] / 2, 17.5f, 6 },
  };
  for (uint8_t a = 0; a < 7; a++)                     // far to near
    for (uint8_t b = a + 1; b < 7; b++)
      if (nearness(parts[b].u, parts[b].v) < nearness(parts[a].u, parts[a].v)) { P t = parts[a]; parts[a] = parts[b]; parts[b] = t; }
  for (auto& p : parts)
    switch (p.id) {
      case 0: partBattery(); break;
      case 1: partCharger(); break;
      case 2: partXiao(); break;
      case 3: partWheel(); break;
      default: partSwitch((uint8_t)(p.id - 4)); break;
    }
}

void layerDisplay(const Frame& f) {
  solid(2, -4, -2.5f, [] { box(-33, 24, 31, 66, 2, gfx::BLACK); });
  board(-33, 24, 31, 66);
  box(-14, 18, -8, 24.5f, 0.5f, gfx::BLACK);         // the flex tail
  box(-28, 30, 28, 62, 8, gfx::BLACK);               // the glass
  if (f.screen >= 1) {
    box(-24, 34, 24, 58, 5, gfx::WHITE);
    eye(-10, 46, f);
    eye(10, 46, f);
  } else if (f.screen > 0) {
    float h = 12 * f.screen, w = 18 + 6 * f.screen;
    box(-w, 46 - h, w, 46 + h, 0, gfx::WHITE);
  }
  if (f.blush)
    for (int8_t side = -1; side <= 1; side += 2)
      for (uint8_t i = 0; i < 3; i++) {
        float bu = side * 19 + i * 2.5f - 2.5f;
        pen(bu - 0.6f, 35.8f, bu + 0.6f, 38.2f, 1.2f);
      }
}

// The front shell: an outer wall 8 deep and a top plate 2 thick, with the
// screen window cut clean through, so whatever is behind shows in it.
void frontWall() {
  box(-HALF, 0, HALF, 12, 6, gfx::BLACK);
  box(-HALF, 60, HALF, TALL, 6, gfx::BLACK);
  box(-HALF, 6, -30, 66, 0, gfx::BLACK);
  box(30, 6, HALF, 66, 0, gfx::BLACK);
}
void framePlate(uint8_t c) {
  box(-30, 6, 30, 30, 0, c);
  box(-30, 62, 30, 66, 0, c);
  box(-30, 30, -28, 62, 0, c);
  box(28, 30, 30, 62, 0, c);
}
void layerFront(const Frame& f) {
  solid(3, -8, 0, [] { frontWall(); });
  solid(3, -2, 0, [] { framePlate(gfx::BLACK); });
  frontWall();
  framePlate(gfx::WHITE);
  for (uint8_t i = 0; i < 3; i++)
    if (f.grill[i]) box(-26, 23 - i * 6, -26 + f.grill[i], 25 - i * 6, 0, gfx::BLACK);
  box(-12, 10, 28, 26, 4, gfx::BLACK);               // the key well
}

void layerKeys(const Frame& f) {
  uint8_t order[3] = { 0, 1, 2 };
  if (nearness(KEY_U[2], 0) < nearness(KEY_U[0], 0)) { order[0] = 2; order[2] = 0; }
  for (uint8_t n = 0; n < 3; n++) {
    uint8_t i = order[n];
    static float u0, u1;
    u0 = KEY_U[i]; u1 = KEY_U[i] + KEY_W[i];
    solid(4, 0, 1.5f, [] { box(u0, 14, u1, 22, 1, gfx::BLACK); });
    box(u0, 14, u1, 22, 1, gfx::BLACK);
    box(u0 + 0.9f, 14.9f, u1 - 0.9f, 21.1f, 0.6f, gfx::WHITE);
    if (f.keys & (1 << i)) box(u0 + 2, 16, u1 - 2, 20, 0, gfx::BLACK);
  }
}

float smooth(float x) { x = x < 0 ? 0 : x > 1 ? 1 : x; return x * x * (3 - 2 * x); }

// The exploded view standing on `floorY` at `cx`, inside `room` and `up` as
// body() is.
void exploded(const Frame& f, float cx, float floorY, float room, float up) {
  float k = openK > 1.25f ? 1.25f : openK;
  float t = smooth(k / 0.75f);                        // the turn comes first...
  float e = (k - 0.3f) / 0.7f;                        // ...the layers lift after it,
  if (e < 0) e = 0;                                   // and overshoot with the spring
  float Y = YAW * t, P = PITCH * t;
  cam.sinY = sinf(Y); cam.cosY = cosf(Y); cam.sinP = sinf(P); cam.cosP = cosf(P);
  // Turned and tipped: a unit of u, v and w on screen (y down).
  V2 Ur = { cam.cosY, cam.sinY * cam.sinP }, Vr = { 0, -cam.cosP }, Wr = { cam.sinY, -cam.cosY * cam.sinP };
  // Starting from the body as it stands (turned by its gaze), so it does not
  // jump as it begins to come apart.
  float b = smooth(t / 0.4f);
  V2 U0 = { 1 - 0.18f * fabsf(f.lookX), 0 }, V0 = { 0, -1 }, W0 = { f.lookX, -f.lookY };
  cam.U = { U0.x + (Ur.x - U0.x) * b, U0.y + (Ur.y - U0.y) * b };
  cam.V = { V0.x + (Vr.x - V0.x) * b, V0.y + (Vr.y - V0.y) * b };
  cam.W = { W0.x + (Wr.x - W0.x) * b, W0.y + (Wr.y - W0.y) * b };
  cam.e = e;

  // Fit: the box the whole thing fills, open as far as it is, at unit scale.
  float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
  for (uint8_t c = 0; c < 8; c++) {
    float u = (c & 1) ? HALF : -HALF, v = (c & 2) ? TALL : 0;
    float w = (c & 4) ? 1.5f + e * LIFT_TO[LAYERS - 1] : -DEPTH;
    float x = u * cam.U.x + v * cam.V.x + w * cam.W.x, y = u * cam.U.y + v * cam.V.y + w * cam.W.y;
    x0 = fminf(x0, x); x1 = fmaxf(x1, x); y0 = fminf(y0, y); y1 = fmaxf(y1, y);
  }
  float S = UNIT * f.scale;
  float half = room + DEPTH * S;                      // body() keeps its sides out of `room`
  float sc = S;
  if ((x1 - x0) * sc > 2 * half) sc = 2 * half / (x1 - x0);
  float lift = f.lift < 0 ? f.lift : f.lift;
  if (lift < 0) lift = 0;
  if (lift + (y1 - y0) * sc > up) { lift = up - (y1 - y0) * sc; if (lift < 0) { lift = 0; sc = up / (y1 - y0); } }
  cam.s = sc;
  cam.ox = cx - sc * (x0 + x1) / 2;
  cam.oy = floorY - lift - sc * y1;

  layerBack();
  layerInsides();
  layerDisplay(f);
  layerFront(f);
  layerKeys(f);
  plane(3, 0);                                        // the front face, for what follows
}

// The character standing on `floorY` at `cx`, its half-width capped at `room`
// and its top, jump and stretch included, kept `up` pixels above the floor.
void body(const Frame& f, float cx, float floorY, float room, float up) {
  if (openK > 0.01f) { exploded(f, cx, floorY, room, up); return; }
  float S = UNIT * f.scale;
  float kx = S * (1 + f.squash) * (1 - 0.18f * fabsf(f.lookX));   // turned: narrower front
  float ky = S * (1 - f.squash);
  if (HALF * kx > room) kx = room / HALF;
  // Out of headroom, the jump gives way first, then the stretch.
  float lift = f.lift, depth = DEPTH * S;
  if (lift >= 0) {                         // below the floor is a hopTo() on its way up
    if (lift + TALL * ky + depth > up) lift = up - TALL * ky - depth;
    if (lift < 0) { lift = 0; if (TALL * ky + depth > up) ky = (up - depth) / TALL; }
  }
  xf = upright(cx, floorY - lift, kx, ky);

  // The box: the far face swept forward to the near one gives the solid sides,
  // on whichever side it is turning away from. Looking up shows the underside,
  // as in the drawing; looking down shows the top.
  float dx = -f.lookX * DEPTH * S, dy = f.lookY * DEPTH * S;
  int16_t steps = (int16_t)ceilf(fmaxf(fabsf(dx), fabsf(dy)));
  for (int16_t i = steps; i >= 1; i--) {
    float k = (float)i / steps;
    Xf keep = xf;
    xf.ox += dx * k; xf.oy += dy * k;
    box(-HALF, 0, HALF, TALL, 6, gfx::BLACK);
    xf = keep;
  }
  box(-HALF, 0, HALF, TALL, 6, gfx::BLACK);
  box(-30, 6, 30, 66, 0, gfx::WHITE);

  // The front's contents slide toward where it looks — the screen most, as the
  // nearest thing to a face — which is what sells the turn.
  float fu = f.lookX * 4, fv = f.lookY * 3;
  box(-28 + fu, 30 + fv, 28 + fu, 62 + fv, 8, gfx::BLACK);
  if (f.screen >= 1) {
    box(-24 + fu, 34 + fv, 24 + fu, 58 + fv, 5, gfx::WHITE);
    eye(-10 + fu * 1.4f, 46 + fv * 1.4f, f);
    eye(10 + fu * 1.4f, 46 + fv * 1.4f, f);
  } else if (f.screen > 0) {
    // Warming up: a line across the middle of the dark glass opens out to
    // fill it, a little narrower than the glass until it is nearly there.
    float h = 12 * f.screen, w = 18 + 6 * f.screen;
    box(-w + fu, 46 - h + fv, w + fu, 46 + h + fv, 0, gfx::WHITE);
  }
  if (f.blush)                                       // three short strokes on each cheek
    for (int8_t side = -1; side <= 1; side += 2)
      for (uint8_t i = 0; i < 3; i++) {
        float bu = side * 19 + fu * 1.4f + i * 2.5f - 2.5f, bv = 37 + fv * 1.4f;
        pen(bu - 0.6f, bv - 1.2f, bu + 0.6f, bv + 1.2f, 1.2f);
      }

  float gu = fu * 0.5f;
  for (uint8_t i = 0; i < 3; i++)
    if (f.grill[i]) box(-26 + gu, 23 - i * 6, -26 + gu + f.grill[i], 25 - i * 6, 0, gfx::BLACK);
  box(-12 + gu, 10, 28 + gu, 26, 4, gfx::BLACK);
  for (uint8_t i = 0; i < 3; i++) {
    box(KEY_U[i] + gu, 14, KEY_U[i] + KEY_W[i] + gu, 22, 1, gfx::WHITE);
    if (f.keys & (1 << i)) box(KEY_U[i] + 2 + gu, 16, KEY_U[i] + KEY_W[i] - 2 + gu, 20, 0, gfx::BLACK);
  }
}

void render() {
  if (backdrop) backdrop(sx, sy, sw, sh);
  else if (caw) gfx::fillRect(cax, cay, caw, cah, gfx::WHITE);
  else gfx::fillRect(sx, sy, sw, sh, gfx::WHITE);
  Frame& f = frame;
  f.x = posX; f.lift = lift; f.scale = scale * stageSize; f.squash = squash;
  f.lookX = lookX; f.lookY = lookY;
  float S = UNIT * f.scale;
  float floorY = sy + sh - 8, cx = sx + sw / 2.0f + f.x;

  // The shadow stays on the floor and tightens as the body leaves it.
  float away = f.lift / 80; if (away > 0.7f) away = 0.7f;
  int16_t shw = (int16_t)(HALF * S * (1 + f.squash) * (1 - away));
  if (f.lift < 0) {
    // Still coming up from under its new floor: no shadow on a floor above it.
  } else if (backdrop) {
    // On a scene, the scene's shadow: a solid flat oval, as the desk's objects
    // cast (Desk's shadow()), so standing still it is the desk's own mascot.
    for (int16_t y = -3; y <= 3; y++) {
      int16_t dx = (int16_t)lroundf((shw + 2) * sqrtf(1 - y * y / 9.0f));
      gfx::hline((int16_t)cx - dx, (int16_t)floorY + 2 + y, 2 * dx + 1, gfx::BLACK);
    }
  } else {
    gfx::gray50((int16_t)cx - shw, (int16_t)floorY + 1, 2 * shw, 2, 1);
    gfx::gray50((int16_t)cx - shw + 4, (int16_t)floorY + 3, 2 * shw - 8, 2, 1);
  }

  // Never wider than the stage: a frame that spilled out would leave ink in
  // the text column that nothing repaints.
  // Nor taller: nothing above the stage gets repainted either.
  // Measured against what is cleared each frame: the stage, or the wider
  // clearArea() of a stage it is on its way to.
  float left = caw ? cax : sx, right = caw ? cax + caw : sx + sw, top = caw ? cay : sy;
  body(f, cx, floorY, fminf(cx - left, right - cx) - DEPTH * S - 3, floorY - top - 2);

  // Zs float up and off to the right, growing as they go; hearts and notes
  // drift up from its top, swaying.
  // Hearts and notes rise beside it rather than off its top: on a big stage
  // its top is near the stage's, and they would be gone at once. z.x is the
  // side (sign) plus a little spread.
  for (Z& z : zs) if (z.on) {
    int16_t zx, zy;
    if (z.kind == P_Z) { zx = PX(HALF) - 30 + (int16_t)z.x; zy = PY(TALL) + (int16_t)z.y; }
    else {
      float side = z.x < 0 ? -1 : 1;
      zx = (int16_t)(xf.ox + side * (HALF * xf.ux + 14) + z.x * 0.3f + 6 * sinf(z.age * 5)) - 4;
      zy = PY(TALL * 0.55f) + (int16_t)z.y;
    }
    if (zx < sx + 2 || zx + 14 > sx + sw || zy < sy + 2 || zy + 16 > sy + sh) continue;
    if (z.kind == P_HEART) heart(zx, zy + 4, z.age < 0.6f ? 3 : 4);
    else if (z.kind == P_NOTE) note(zx, zy);
    else {
      uint8_t s = z.age < 1.2f ? 1 : 2;
      gfx::textB(zx, zy, s == 1 ? "z" : "Z", s, gfx::BLACK);
    }
  }
  if (fg) fg();
}

}  // namespace

void still(int16_t cx, int16_t floorY, float scale, StillFace face, float lookX, float lookY) {
  Frame f;
  f.scale = scale;
  f.lookX = lookX; f.lookY = lookY;
  static const uint8_t EYES[] = { E_HAPPY, E_OPEN, E_BLINK, E_WIDE, E_FLAT, E_SMILE };
  f.eyes = face < sizeof(EYES) ? EYES[face] : (uint8_t)E_HAPPY;
  body(f, cx, floorY, 1000, 1000);
}

void place(int16_t x, int16_t y, int16_t w, int16_t h, float size, Backdrop bg) {
  sx = x; sy = y; sw = w; sh = h;
  backdrop = bg;
  if (size != stageSize) { scale *= stageSize / size; stageSize = size; }
}

void moveTo(int16_t x, int16_t y, int16_t w, int16_t h, float size, Backdrop bg) {
  float floorWas = sy + sh - 8, centreWas = sx + sw / 2.0f;
  place(x, y, w, h, size, bg);
  lift += (sy + sh - 8) - floorWas;
  if (lift < 0) { lift = 0; vLift = 0; }
  posX += centreWas - (sx + sw / 2.0f);
}

void hopTo(int16_t x, int16_t y, int16_t w, int16_t h, float size) {
  float floorWas = sy + sh - 8, centreWas = sx + sw / 2.0f;
  place(x, y, w, h, size, nullptr);
  lift += (sy + sh - 8) - floorWas;
  posX += centreWas - (sx + sw / 2.0f);
  if (lift < 0) {
    // Enough to clear the new floor by a few px, then fall onto it.
    vLift = sqrtf(2 * GRAVITY * (-lift + 10));
    vSquash -= vLift * 0.004f;             // a stretch on take-off
  }
}

bool landed() { return lift <= 0.5f && vLift == 0; }

void clearArea(int16_t x, int16_t y, int16_t w, int16_t h) { cax = x; cay = y; caw = w; cah = h; }

void foreground(void (*fn)()) { fg = fn; }

// Unlike its own hops, this one is an order: it goes even from mid-air.
void jump(float v) { vLift = v; vSquash -= v * 0.006f; }

void setExploded(bool on, uint8_t batteryPct, bool charging) {
  if (on && !xray) { openTo = false; flipArmed = false; }   // direct() times the first opening
  xray = on; xrayBatt = batteryPct; xrayCharging = charging;
  if (!on) { openTo = false; openK = 0; vOpen = 0; }
}

void setMood(Mood m, uint32_t now) {
  if (m == cur) return;
  cur = m;
  since = now;
  hopped2 = false;
  nextBeat = nextZ = now;
  nextHop = now + (uint32_t)rnd(1500, 4000);
  for (Z& z : zs) z.on = false;
  if (m == WAKE) {           // it starts asleep where it stands, not springing there
    scale = 0.95f; squash = 0.06f; posX = lift = 0;
    vScale = vSquash = vPosX = vLift = 0;
    lookX = lookToX = 0; lookY = lookToY = -0.3f;
  }
}

Mood mood() { return cur; }

void kiss(uint32_t now) {
  kissUntil = now + 1800;
  vSquash += 1.2f;
  hop(150);
  spawn(P_HEART, -12); spawn(P_HEART, 10);
}

void whistle(uint32_t now, float hz) {
  // 500 Hz to 4 kHz is three octaves; where in them the note sits.
  float p = log2f((hz < 500 ? 500 : hz) / 500.0f) / 3;
  whistlePitch = p > 1 ? 1 : p;
  if (now >= whistleUntil) nextNote = now;   // a tune starting: a note at once
  whistleUntil = now + 350;
}

uint8_t tickle(uint32_t now, int8_t detents) {
  float k = tickledNow(now) + TICKLE_PER_DETENT * (detents < 0 ? -detents : detents);
  if (k > 1) k = 1;
  tickledness = k;
  lastTickle = now;
  tickledUntil = now + 450 + (uint32_t)(400 * k);
  int8_t dir = detents > 0 ? 1 : -1;
  vPosX += dir * (70 + 90 * k);
  vSquash += 0.8f + 1.0f * k;
  // Only properly tickled does it laugh itself off the floor.
  if (++tickles % 5 == 0 && k > 0.8f) hop(160 + 120 * k);
  nextGlance = now + 1500;                   // and does not look away mid-giggle
  if (now - lastGiggle < (k > 0.6f ? 280u : 420u)) return 0;
  lastGiggle = now;
  return k < 0.3f ? 1 : k < 0.65f ? 2 : 3;
}

void paint() { if (sw) render(); }

void tick(uint32_t now, uint8_t level) {
  if (!sw) return;
  heard = level;
  xrayNow = now;
  if ((int32_t)(now - lastFrame) < (int32_t)FRAME_MS) return;
  lastFrame = now;
  float dt = (now - lastPhys) / 1000.0f;
  lastPhys = now;
  if (dt > 0.1f) dt = 0.1f;
  direct(now);
  // Small steps: the springs are stiff, and a long frame must not blow up.
  while (dt > 0) { float h = dt > 0.012f ? 0.012f : dt; physics(h); dt -= h; }
  render();
}

}  // namespace Mascot
