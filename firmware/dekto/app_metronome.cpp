// app_metronome.cpp - a pendulum metronome, seen close up: wheel sets the
// tempo, switch 1 runs it, holding switch 1 cycles the bar length. Beats are
// scheduled in microseconds off a running anchor, so the tempo does not
// drift with the 5 ms tick.
//
// The face (2026-12-16; it was a big number and a row of dots) is the top of
// a clockwork metronome with the case taken away, as the analog clock is a
// station clock without one: the pivot is below the panel, so only the upper
// rod, its sliding weight and the arc of ticks it sweeps are in view. It
// swings as a pendulum does, slowing into each end and fastest through the
// middle, and it reaches an end exactly on each click: one beat is one
// sweep across. As on the real thing, the weight sits higher on the rod for
// a slow tempo and lower for a fast one. The tempo is in the clock's dial
// figures at the lower left, its Italian name and the beats of the bar at the
// lower right, out of the rod's way.
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "settings.h"
#include "input.h"
#include "display.h"
#include "esp_timer.h"
#include <math.h>

namespace {

constexpr uint16_t BPM_MIN = 30, BPM_MAX = 300;

// The pendulum, in panel pixels: the pivot sits under the middle of the
// panel, just below it, so the rod sweeps wide at the top and stays narrow
// at the foot, clear of the words in the lower corners; it reaches up to
// 18 px under the top bar (10 until 2026-12-16: the arc's ticks crowded it).
constexpr int16_t PIVOT_X = SCREEN_W / 2, PIVOT_Y = 262;
constexpr int16_t ROD_R = PIVOT_Y - CONTENT_Y - 18;     // the rod's tip, from the pivot
constexpr int16_t ROD_W = 4;
constexpr float   SWING = 0.45f;                        // radians either way, about 26 degrees
// The arc of ticks behind the tip, a dial's minute marks.
constexpr int16_t ARC_IN = ROD_R - 2, ARC_OUT = ROD_R + 8;
constexpr uint8_t ARC_TICKS = 16;                       // spaces across the swing
// The weight: a disc (2026-12-16; it was a trapezoid).
constexpr float   WEIGHT_R = 14.5f;
// The pendulum's shadow, as the analog clock's hands cast theirs: its shape
// SHADOW px down and to the right, in 50% that only darkens (2026-12-16).
constexpr int16_t SHADOW = 4;
constexpr int16_t WEIGHT_SLOW = ROD_R - 50;             // centre, from the pivot, at BPM_MIN
constexpr int16_t WEIGHT_FAST = 92;                     // at BPM_MAX

constexpr size_t SCREEN_BYTES = (size_t)SCREEN_H * (SCREEN_W / 8);

bool     running;
uint8_t  beat;                 // the next beat to sound; 0 = downbeat
uint8_t  lit = 0xFF;           // the beat pip lit, 0xFF none
uint64_t nextBeatUs;
int8_t   nextSide = 1;         // the side the rod reaches on the next beat: +1 right
float    angle = 0;            // as last drawn, radians, + to the right
float    weightR = 0;          // as last drawn, px from the pivot
float    stopFrom = 0;         // the angle a stop eases back from
uint32_t stopAt = 0;
bool     stopping = false;
bool     animOn = false;
bool     opening = false;
uint32_t openAt = 0;
uint8_t* face = nullptr;       // everything but the pendulum
ui::Wheel wheel;

const Note SND_DOWN[1] = {{1568, 22}};
const Note SND_UP[1]   = {{988, 16}};

int16_t bottom() { return ui::contentBottom(); }

// Where the weight sits for a tempo: by the logarithm of it, as the marks on
// a real scale crowd together toward the fast end.
float weightFor(uint16_t bpm) {
  float k = logf((float)bpm / BPM_MIN) / logf((float)BPM_MAX / BPM_MIN);
  return WEIGHT_SLOW + (WEIGHT_FAST - WEIGHT_SLOW) * k;
}

const char* tempoName(uint16_t bpm) {
  if (bpm < 40)  return "Grave";
  if (bpm < 60)  return "Largo";
  if (bpm < 66)  return "Larghetto";
  if (bpm < 76)  return "Adagio";
  if (bpm < 108) return "Andante";
  if (bpm < 120) return "Moderato";
  if (bpm < 168) return "Allegro";
  if (bpm < 200) return "Presto";
  return "Prestissimo";
}

// A point `r` px up the rod at `a`.
inline float rodX(float r, float a) { return PIVOT_X + r * sinf(a); }
inline float rodY(float r, float a) { return PIVOT_Y - r * cosf(a); }

void paintArc() {
  for (int i = 0; i <= ARC_TICKS; i++) {
    float a = -SWING + 2 * SWING * i / ARC_TICKS;
    bool end = i == 0 || i == ARC_TICKS, mid = i == ARC_TICKS / 2;
    // The ends, where it clicks, and the middle are long and heavy.
    int16_t in = end || mid ? ARC_IN - 8 : ARC_IN;
    int16_t w = end ? 3 : mid ? 2 : 1;
    for (int16_t d = 0; d < w; d++) {
      float off = (d - (w - 1) / 2.f) / ARC_OUT;
      gfx::line((int16_t)lroundf(rodX(in, a + off)), (int16_t)lroundf(rodY(in, a + off)),
                (int16_t)lroundf(rodX(ARC_OUT, a + off)), (int16_t)lroundf(rodY(ARC_OUT, a + off)), gfx::BLACK);
    }
  }
}

// The labels' foot, and their size: "BPM" and the tempo's name alike, each
// at its side of the panel, on one line at the bottom (2026-12-16).
constexpr float LABEL_S = 1;                  // 1.5 for a while on 2026-12-16: too big
inline int16_t labelTop() { return bottom() - 11 - (int16_t)lroundf(7 * LABEL_S); }

void paintBeats() {
  // The bar over the tempo's name (under it until 2026-12-16): a pip a beat,
  // the downbeat's bigger, the one just sounded filled.
  // 15% larger since 2026-12-16 (radii 8 and 6, were 7 and 5).
  const int16_t n = cfg.metroBeats, pitch = 21, y = labelTop() - 17;
  const int16_t x0 = SCREEN_W - PAD_X - (n - 1) * pitch - 8;
  gfx::fillRect(x0 - 11, y - 11, (n - 1) * pitch + 22, 22, gfx::WHITE);
  for (int16_t i = 0; i < n; i++) {
    int16_t x = x0 + i * pitch, r = i == 0 ? 8 : 6;
    if (i == lit) gfx::fillCircle(x, y, r, gfx::BLACK);
    else { gfx::circle(x, y, r, gfx::BLACK); gfx::circle(x, y, r - 1, gfx::BLACK); }
  }
}

// The face behind the pendulum, into `face`: the arc, the tempo and its name.
void paintFace() {
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, bottom() - CONTENT_Y, gfx::WHITE);
  paintArc();
  char buf[8];
  snprintf(buf, sizeof(buf), "%u", (unsigned)cfg.metroBpm);
  // "BPM" under the figures, on the tempo name's line.
  const int16_t capTop = labelTop() - 8 - gfx::textDialCap();
  gfx::textDial(PAD_X, capTop, buf, gfx::BLACK);
  gfx::textF(PAD_X + 2, labelTop(), "BPM", LABEL_S, true, gfx::BLACK);
  const char* name = tempoName(cfg.metroBpm);
  gfx::textF(SCREEN_W - PAD_X - gfx::textFW(name, LABEL_S, true), labelTop(), name, LABEL_S, true, gfx::BLACK);
  paintBeats();
  if (face) ui::takeScreen(face);
}

// The rod: a ROD_W band, set row by row, from the panel's foot to its tip;
// `shade`, its shadow, moved SHADOW px down and right and only darkening.
void paintRod(float a, bool shade = false) {
  const float s = sinf(a), c = cosf(a);
  const int16_t d = shade ? SHADOW : 0;
  const int16_t tipY = (int16_t)lroundf(PIVOT_Y - ROD_R * c);
  for (int16_t y = tipY; y < bottom() - d; y++) {
    float r = (PIVOT_Y - y + .5f) / c;
    int16_t x = (int16_t)lroundf(PIVOT_X + r * s - ROD_W / 2.f);
    if (shade) gfx::darken(x + d, y + d, ROD_W, 1, 50);
    else gfx::hline(x, y, ROD_W, gfx::BLACK);
  }
}

// A disc at a sub-pixel centre, sampled at pixel centres so it does not
// jump a pixel at a time as the rod swings: black, white, or darkened by
// `shade` percent (a shadow's 50%, the weight's 75% grey).
void disc(float cx, float cy, float rad, uint8_t shade = 0, bool white = false) {
  for (int16_t y = (int16_t)ceilf(cy - rad - .5f); y <= (int16_t)floorf(cy + rad - .5f); y++) {
    float dy = y + .5f - cy, h = rad * rad - dy * dy;
    if (h < 0) continue;
    h = sqrtf(h);
    int16_t x0 = (int16_t)ceilf(cx - h - .5f), x1 = (int16_t)floorf(cx + h - .5f);
    if (x1 < x0) continue;
    if (shade == 75) {
      // Dark grey as an even grid, a white pixel in four (darken's 75% runs
      // in diagonals, which read as stripes on something this small).
      gfx::hline(x0, y, x1 - x0 + 1, gfx::BLACK);
      if (!(y & 1)) for (int16_t x = x0 + (x0 & 1); x <= x1; x += 2) gfx::pixel(x, y, gfx::WHITE);
    } else if (shade) gfx::darken(x0, y, x1 - x0 + 1, 1, shade);
    else gfx::hline(x0, y, x1 - x0 + 1, white ? gfx::WHITE : gfx::BLACK);
  }
}

// The weight: a dark grey disc in a black rim on the rod, `r` from the
// pivot, with a white dot in a black ring either side of the rod where a
// real one has its screws (2026-12-16: they were white dashes, the disc
// black).
constexpr float DOT_AT = 7.5f, DOT_R = 4.2f;
void paintWeight(float a, float r, bool shade = false) {
  const float s = sinf(a), c = cosf(a);
  const float cx = PIVOT_X + r * s, cy = PIVOT_Y - r * c;
  if (shade) { disc(cx + SHADOW, cy + SHADOW, WEIGHT_R, 50); return; }
  disc(cx, cy, WEIGHT_R);
  disc(cx, cy, WEIGHT_R - 1.6f, 75);
  for (int side = -1; side <= 1; side += 2) {
    const float x = cx + side * DOT_AT * c, y = cy + side * DOT_AT * s;
    disc(x, y, DOT_R);
    disc(x, y, DOT_R - 1.5f, 0, true);
  }
}

// Opening (2026-12-23): the pendulum swings right, left and back to
// the middle, and the face's parts slide in one after another, eased as a list's
// rows are (ui::cascade) but from outside the panel: the tempo and its "BPM"
// from the left, the beats and the tempo's name from the right. The arc of
// ticks is there from the first frame and never moves. A press or a turn
// puts the face down; the pendulum carries on from where it is.
constexpr uint32_t PART_GAP_MS = 35, PART_MS = 340;     // each part's start, and its time
// The pendulum's: back through the middle as the last of the four parts
// lands, then as long again for the left.
constexpr uint32_t OPEN_MS = 2 * (3 * PART_GAP_MS + PART_MS);
constexpr float    OPEN_SWING = SWING * .8f;

// One whole swing, the left a little smaller than the right as it dies away,
// its time eased at both ends so it starts and stops gently.
float openAngle(uint32_t ms) {
  if (ms >= OPEN_MS) return 0;
  const float t = (float)ms / OPEN_MS, u = t * t * (3 - 2 * t);
  return OPEN_SWING * (1.1f - .4f * u) * sinf(2 * 3.14159265f * u);
}

void paintParts(uint32_t ms) {
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, bottom() - CONTENT_Y, gfx::WHITE);
  const int16_t mid = SCREEN_W / 2, arc = PIVOT_Y - (int16_t)((ARC_IN - 8) * cosf(SWING)) + 2, words = labelTop() - 4;
  ui::shiftedInk(face, 0, CONTENT_Y, arc, 0, SCREEN_W);
  const struct { int16_t top, end, left, right; int8_t from; } P[] = {
    { arc, words, 0, mid, -1 }, { words, bottom(), 0, mid, -1 },
    { arc, words, mid, SCREEN_W, 1 }, { words, bottom(), mid, SCREEN_W, 1 },
  };
  for (uint8_t i = 0; i < sizeof(P) / sizeof(P[0]); i++) {
    const float t = ((float)ms - i * PART_GAP_MS) / PART_MS;
    if (t < 0) continue;                                // not its turn: out of sight
    ui::shiftedInk(face, (int)lroundf(P[i].from * SCREEN_W * ui::cascade(t)), P[i].top, P[i].end, P[i].left, P[i].right);
  }
}

// One frame: the face, then the pendulum over it.
void paintPendulum(float a, float r) {
  if (face && opening) paintParts(millis() - openAt);
  else if (face) {
    for (int16_t y = CONTENT_Y; y < bottom(); y++)
      memcpy(Display::fb[y], face + y * (SCREEN_W / 8), SCREEN_W / 8);
  } else paintFace();
  gfx::clipRows(CONTENT_Y, bottom());
  paintRod(a, true);                 // the shadow first, then the pendulum over it
  paintWeight(a, r, true);
  paintRod(a);
  paintWeight(a, r);
  gfx::noClip();
  Display::markRows(CONTENT_Y, bottom() - 1);
  angle = a;
  weightR = r;
}

void paintState() {
  char buf[24];
  snprintf(buf, sizeof(buf), "%s  %u/4", running ? "On" : "Off", cfg.metroBeats);
  ui::topBarRight(buf);
}

void animating(bool on) {
  if (on == animOn) return;
  animOn = on;
  Display::animate(on);
}

// Cut short: from here the pendulum eases upright as it does after a stop.
void endOpening() {
  if (!opening) return;
  opening = false;
  stopFrom = angle;
  stopAt = millis();
  stopping = true;
  paintPendulum(angle, weightR);
}

uint64_t beatUs() { return (uint64_t)60000000ULL / cfg.metroBpm; }

void show() {
  gfx::clear(gfx::WHITE);
  ui::topBar("Metronome");
  if (!face) face = (uint8_t*)malloc(SCREEN_BYTES);
  running = stopping = opening = false;
  beat = 0;
  lit = 0xFF;
  wheel.reset();
  paintState();
  paintFace();
  paintPendulum(0, weightFor(cfg.metroBpm));
  ui::keys("Start/Stop", "Back", "Desktop", "Beats");
}

void enter() {
  show();
  if (!face || calmMotion) return;
  opening = true;
  openAt = millis();
  animating(true);
  paintPendulum(openAngle(0), weightR);
}

void leave() {
  Buzzer::stop();
  animating(false);
  free(face);
  face = nullptr;
}

void suspendPractice() { Buzzer::stop(); animating(false); }

void resumePractice() {
  bool wasRunning = running;
  show();
  if (wasRunning) {
    running = true;
    nextBeatUs = esp_timer_get_time() + beatUs() / 2;
    nextSide = 1;
    animating(true);
    paintState();
  }
}

void start() {
  running = true;
  stopping = false;
  beat = 0;
  // From the middle out: the downbeat sounds as the rod reaches the right,
  // half a beat from now.
  nextSide = angle < 0 ? -1 : 1;
  float a = fabsf(angle) / SWING;
  if (a > 1) a = 1;
  // Already out to one side (a stop cut short): reach that side sooner.
  nextBeatUs = esp_timer_get_time() + (uint64_t)(beatUs() * (.5f - asinf(a) / 3.14159265f));
  animating(true);
}

void stop() {
  running = false;
  Buzzer::stop();
  lit = 0xFF;
  paintFace();                     // the face again, without the rod on it
  paintPendulum(angle, weightR);
  stopFrom = angle;
  stopAt = millis();
  stopping = true;
}

bool event(const Event& e) {
  switch (e.type) {
    case EV_ENC: {
      endOpening();
      int16_t d = wheel.turn(e.v, millis(), true);
      int32_t n = (int32_t)cfg.metroBpm + d;
      if (n < BPM_MIN) n = BPM_MIN;
      if (n > BPM_MAX) n = BPM_MAX;
      if ((uint16_t)n != cfg.metroBpm) {
        // The beat in flight keeps its time; the ones after it take the new one.
        cfg.metroBpm = (uint16_t)n;
        settingsMarkDirty();
        paintFace();
        // The weight slides to its new place (tick eases it there).
        animating(true);
        if (!running && !stopping) paintPendulum(angle, weightR);
      } else Buzzer::sfx(SFX_DENY);
      return true;
    }
    case EV_SELECT:
      endOpening();
      if (running) stop(); else start();
      paintState();
      return true;

    case EV_SELECT_LONG:
      endOpening();
      cfg.metroBeats = (uint8_t)(cfg.metroBeats % 6 + 1);
      if (cfg.metroBeats < 2) cfg.metroBeats = 2;
      settingsMarkDirty();
      beat = 0;
      lit = 0xFF;
      paintState();
      paintFace();
      paintPendulum(angle, weightR);
      return true;

    default:
      return false;
  }
}

void tick(uint32_t now) {
  const float target = weightFor(cfg.metroBpm);
  float r = weightR + (target - weightR) * .35f;        // the weight sliding along the rod
  if (fabsf(target - r) < .5f) r = target;
  if (!running) {
    if (opening) {
      const uint32_t ms = now - openAt;
      if (ms >= OPEN_MS) opening = false;
      paintPendulum(openAngle(ms), r);
    } else if (stopping) {
      // Back to rest, eased out, in a third of a second.
      float t = (now - stopAt) / 330.f;
      if (t >= 1) { stopping = false; t = 1; }
      float k = 1 - (1 - t) * (1 - t);
      paintPendulum(stopFrom * (1 - k), r);
    } else if (r != weightR) paintPendulum(angle, r);
    else animating(false);
    return;
  }
  // Playing along is using the device, hands off it: without this the idle
  // timer put it to sleep two minutes into a practice.
  Input::markActivity();
  uint64_t us = (uint64_t)esp_timer_get_time();
  if ((int64_t)(us - nextBeatUs) >= 0) {
    lit = beat;
    paintFace();
    Buzzer::play(beat == 0 ? SND_DOWN : SND_UP, 1, CAT_APP);
    beat = (uint8_t)((beat + 1) % cfg.metroBeats);
    nextSide = (int8_t)-nextSide;
    // Anchor on the scheduled time, not on now, so quantisation cannot accumulate.
    nextBeatUs += beatUs();
    if ((int64_t)(us - nextBeatUs) >= 0) nextBeatUs = us + beatUs();   // fell far behind
  }
  // A pendulum's swing: at an end on each beat, fastest through the middle.
  // `nextSide` is where it is going; half a period back it was at the other end.
  float u = (float)(int64_t)(us - nextBeatUs) / (float)beatUs();   // -1..0
  if (u < -1) u = -1;
  paintPendulum(nextSide * SWING * cosf(3.14159265f * u), r);
}

}  // namespace

const App app_metronome = { "Metronome", iconMetronome, enter, leave, event, tick, 5, suspendPractice, resumePractice };
