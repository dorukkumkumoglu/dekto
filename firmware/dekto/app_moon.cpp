// app_moon.cpp — The Moon is Our Friend, a Playdate game by Paige Ruten (MIT),
// running unmodified on pdrt: Lua 5.4 plus the part of the Playdate SDK it
// uses. Source and assets are packed into src/pdrt/game_data.cpp by
// tools/pack_moon.sh; the game itself is in games/moon-is-friend.
//
// This file is only the seam between pdrt and the OS:
//   wheel     the crank, faster the faster it turns; on menu screens the d-pad too
//   switch 1  A
//   switch 2  B (held state, so the in-game suction works)
//   switch 3  the Playdate menu button: pause menu with Resume and Quit
//   hold 3    sleep, as everywhere; the game is saved first
//
// The game asks for 50 fps and is frame-locked, so a slow frame is slow
// motion rather than a skipped frame. While it runs the CPU is at 240 MHz.
#include "apps.h"
#include "buzzer.h"
#include "display.h"
#include "icons.h"
#include "input.h"
#include "power.h"
#include "wallclock.h"
#include "src/pdrt/pdrt.h"
#include <LittleFS.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <time.h>

namespace {

// The wheel is stiff and the game wants whole orbits, so the crank is
// velocity-scaled: a slow detent is 24° (fifteen to go round, fine enough to
// place the Moon), a quick spin approaches 50° a detent (about seven).
constexpr float    DEG_SLOW       = 24.0f;
constexpr float    DEG_FAST       = 50.0f;
constexpr float    DEG_PER_RATE   = 2.0f;     // extra degrees per detent/s of speed
// A detent is a jump; the Moon should travel it. It closes 30% of the gap a
// frame and never more than 12° (600°/s at 50 fps), so a detent plays out
// over a few frames and a fast spin reads as motion, not teleporting.
constexpr float    CRANK_EASE     = 0.3f;
constexpr float    CRANK_MAX_STEP = 12.0f;
// Game sound is moved, a note at a time, into the octave two below the
// piezo's resonance: quieter and rounder than at resonance, where every
// effect was a shriek. Quiet tails are cut (the piezo has no volume per
// note, so a fading tail was a full-volume tail), noise becomes a short tick
// and nothing drones.
constexpr float    SOUND_LO       = BUZZ_RESONANCE_HZ / 4.0f;   // 600 Hz
constexpr float    SOUND_MIN_AMP  = 0.3f;
constexpr uint32_t SOUND_MAX_MS   = 400;
constexpr uint32_t NOISE_MAX_MS   = 45;
// The game redraws most of the screen every frame, and at the OS's 2 MHz the
// panel write is about half of each frame. Trial value: see README.
constexpr uint32_t GAME_SPI_HZ    = 4000000;
constexpr uint32_t CAPS           = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;

bool     running = false;
bool     fsReady = false;
int16_t  pendingSteps = 0;
float    crankTarget = 0, crankShown = 0;   // unwrapped degrees
float    wheelRate = 0;                     // detents per second, smoothed
uint32_t lastFrameAt = 0;
uint16_t toneHz = 0;
uint32_t toneAt = 0;
uint32_t nextFrame = 0;
bool     sounding = false;
bool     quitting = false;
uint32_t statFrames = 0, statLuaUs = 0, statSince = 0;   // logged to serial every 5 s

// Lua's heap and every bitmap live in PSRAM: the game peaks around 1.5 MB.
void* psAlloc(size_t n) {
  void* p = heap_caps_malloc(n, CAPS);
  return p ? p : malloc(n);
}
void psFree(void* p) { heap_caps_free(p); }
// The screen is read and written on every pixel of every frame: internal RAM.
void* fastAlloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
void* psRealloc(void* p, size_t n) {
  void* q = heap_caps_realloc(p, n, CAPS);
  return q ? q : heap_caps_realloc(p, n, MALLOC_CAP_8BIT);
}

uint32_t clockMs() { return millis(); }

void logLine(const char* s) { Serial.println(s); }

void stopGame() {
  if (!running) return;
  running = false;
  pdrt::end();   // playdate.gameWillTerminate: the game saves itself
  Buzzer::stop();
  sounding = false;
  Power::onSleep(nullptr);
}

void present() {
  // Ship only the rows that changed: most frames move a moon and a few
  // meteors over a still starfield, so this is a fraction of the panel.
  const uint8_t* src = pdrt::screen();
  if (!src) return;                 // no game: begin() could not get its buffers
  for (int y = 0; y < SCREEN_H; y++) {
    const uint8_t* row = src + y * Display::STRIDE;
    if (memcmp(Display::fb[y], row, Display::STRIDE) == 0) continue;
    memcpy(Display::fb[y], row, Display::STRIDE);
    Display::markRows(y, y);
  }
}

void sound(uint32_t now) {
  pdrt::Tone t;
  pdrt::sound(&t);
  bool on = t.hz > 0 && t.amplitude >= SOUND_MIN_AMP && t.ageMs < (t.noise ? NOISE_MAX_MS : SOUND_MAX_MS);
  if (!on) {
    if (sounding) { Buzzer::stop(); sounding = false; toneHz = 0; }
    return;
  }
  // One octave shift per note, chosen from the note as played, so a sweep or
  // an arpeggio keeps its shape instead of folding back at an octave edge.
  float k = 1;
  while (t.baseHz * k < SOUND_LO) k *= 2;
  while (t.baseHz * k >= SOUND_LO * 2) k /= 2;
  float hz = (t.noise ? t.baseHz : t.hz) * k;
  if (hz < SOUND_LO / 2) hz = SOUND_LO / 2;
  if (hz > SOUND_LO * 4) hz = SOUND_LO * 4;
  // Retune only on a real change; re-arming the same pitch every frame clicks.
  uint16_t want = (uint16_t)hz;
  if (!sounding || abs((int)want - (int)toneHz) * 50 > toneHz || now - toneAt > 40) {
    Buzzer::tone(want, 70, CAT_APP);
    toneHz = want;
    toneAt = now;
  }
  sounding = true;
}

bool suspended = false;
void enter() {
  suspended = false;
  quitting = false;
  pendingSteps = 0;
  crankTarget = crankShown = 0;
  wheelRate = 0;
  lastFrameAt = millis();
  Power::boost(true);
  Display::setSpiHz(GAME_SPI_HZ);
  if (!fsReady) fsReady = LittleFS.begin(true, "/littlefs", 10, "spiffs");

  pdrt::Host h{};
  h.millis = clockMs;
  h.alloc = psAlloc;
  h.release = psFree;
  h.realloc = psRealloc;
  h.allocFast = fastAlloc;
  h.dataDir = fsReady ? "/littlefs/moon" : "/nonexistent";
  // Seconds since 2000. Without a synced clock the game still needs a
  // different random seed each time, so start somewhere unpredictable.
  time_t t = time(nullptr);
  h.epochSeconds = Clock::valid() && t > 946684800 ? (uint32_t)(t - 946684800)
                                                   : 820000000u + esp_random() % 86400u;
  h.log = logLine;
  running = true;
  Power::onSleep(stopGame);
  pdrt::begin(h);   // on failure the error screen is what frame() draws
  nextFrame = millis();
}

void suspendGame() {
  suspended = true;
  Buzzer::stop();
  sounding = false;
  toneHz = 0;
  Display::setSpiHz(0);
  Power::boost(false);
}

void resumeGame() {
  suspended = false;
  Power::boost(true);
  Display::setSpiHz(GAME_SPI_HZ);
  pendingSteps = 0;
  wheelRate = 0;
  nextFrame = lastFrameAt = millis();
  if (!pdrt::error() && !pdrt::menuOpen()) pdrt::openMenu();
  present();
}

void leave() {
  stopGame();
  if (!suspended) suspendGame();
}

bool event(const Event& e) {
  switch (e.type) {
    case EV_ENC:
      pendingSteps += e.v;
      return true;
    case EV_HOME:
      if (pdrt::error()) quitting = true;   // nothing to pause: leave
      else pdrt::openMenu();
      return true;
    case EV_BACK:           // B: read as held state in tick()
    case EV_SELECT:
    case EV_SELECT_DOWN:
    case EV_SELECT_UP:
    case EV_SELECT_LONG:
      if (pdrt::error() && e.type == EV_SELECT) quitting = true;
      return true;
    default:
      return false;
  }
}

void tick(uint32_t now) {
  if (pdrt::quitRequested()) quitting = true;
  if (quitting) {
    stopGame();
    // Wait for the hand to leave the keys: the release of the switch that
    // chose Quit would otherwise reach the desk and open the game again.
    if (Input::anyButtonDown()) return;
    Input::flushQueue();
    OS::home();
    return;
  }
  if ((int32_t)(now - nextFrame) < 0) return;
  float rate = pdrt::refreshRate();
  uint32_t period = (uint32_t)(1000.0f / (rate > 1 ? rate : 30));
  nextFrame += period;
  if ((int32_t)(now - nextFrame) > (int32_t)period) nextFrame = now;   // behind: don't chase

  uint8_t buttons = 0;
  if (Input::switchDown(0)) buttons |= pdrt::BTN_A;
  if (Input::switchDown(1)) buttons |= pdrt::BTN_B;

  int16_t steps = pendingSteps;
  pendingSteps = 0;
  if (steps > 100) steps = 100; else if (steps < -100) steps = -100;
  uint32_t dt = now - lastFrameAt;
  lastFrameAt = now;
  if (dt) wheelRate = wheelRate * 0.75f + abs(steps) * 1000.0f / dt * 0.25f;
  float perDetent = DEG_SLOW + wheelRate * DEG_PER_RATE;
  if (perDetent > DEG_FAST) perDetent = DEG_FAST;
  crankTarget += steps * perDetent;
  float move = (crankTarget - crankShown) * CRANK_EASE;
  if (move > CRANK_MAX_STEP) move = CRANK_MAX_STEP;
  if (move < -CRANK_MAX_STEP) move = -CRANK_MAX_STEP;
  crankShown += move;
  float deg = fmodf(crankShown, 360.0f);
  if (deg < 0) deg += 360.0f;

  uint32_t t0 = micros();
  pdrt::frame(buttons, deg, (int8_t)steps);
  statLuaUs += micros() - t0;
  present();
  sound(now);

  if (++statFrames == 1) statSince = now;
  if (now - statSince >= 5000) {
    Serial.printf("moon: %.1f fps, game %.1f ms/frame, panel %u MHz, heap %u KB PSRAM free\n",
                  statFrames * 1000.0f / (now - statSince), statLuaUs / 1000.0f / statFrames,
                  (unsigned)(Display::spiHz() / 1000000),
                  (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    statFrames = 0; statLuaUs = 0;
  }
}

}  // namespace

const App app_moon = { "The Moon", iconMoon, enter, leave, event, tick, 4, suspendGame, resumeGame };
