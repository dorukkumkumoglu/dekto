// app_metronome.cpp — wheel sets the tempo, switch 1 runs it, holding switch 1
// cycles the bar length. Beats are scheduled in microseconds off a running
// anchor, so the tempo does not drift with the 5 ms tick.
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "settings.h"
#include "input.h"
#include "esp_timer.h"

namespace {

constexpr uint16_t BPM_MIN = 30, BPM_MAX = 300;
constexpr uint8_t  BPM_SCALE = 9;                       // the 90 px numerals, 63 px figures
constexpr int16_t  BPM_Y = CONTENT_Y + 10;
constexpr int16_t  DOT_Y = SCREEN_H - 52;
constexpr int16_t  DOT_R = 13;
constexpr int16_t  DOT_PITCH = 52;

bool     running;
uint8_t  beat;                 // 0 = downbeat
uint64_t nextBeatUs;
char     bpmShown[4];

const Note SND_DOWN[1] = {{1568, 22}};
const Note SND_UP[1]   = {{988, 16}};

void paintBpm() {
  char buf[8];
  snprintf(buf, sizeof(buf), "%3u", (unsigned)(cfg.metroBpm % 1000));
  gfx::textDiff((SCREEN_W - gfx::textDiffW("000", BPM_SCALE)) / 2, BPM_Y, buf, bpmShown, 3,
                BPM_SCALE, gfx::BLACK, gfx::WHITE);
}

int16_t dotX(uint8_t i) {
  int16_t span = (cfg.metroBeats - 1) * DOT_PITCH;
  return (int16_t)(SCREEN_W / 2 - span / 2 + i * DOT_PITCH);
}

// Only the two dots that change state are repainted on each beat.
void paintDot(uint8_t i, bool on) {
  int16_t x = dotX(i);
  int16_t r = (i == 0) ? DOT_R + 3 : DOT_R;
  gfx::fillRect(x - DOT_R - 5, DOT_Y - DOT_R - 5, 2 * DOT_R + 11, 2 * DOT_R + 11, gfx::WHITE);
  if (on) gfx::fillCircle(x, DOT_Y, r, gfx::BLACK);
  else {
    gfx::circle(x, DOT_Y, r, gfx::BLACK);
    gfx::circle(x, DOT_Y, r - 1, gfx::BLACK);
    gfx::circle(x, DOT_Y, r - 2, gfx::BLACK);
  }
}

void paintDots() {
  gfx::fillRect(0, DOT_Y - DOT_R - 6, SCREEN_W, 2 * DOT_R + 13, gfx::WHITE);
  for (uint8_t i = 0; i < cfg.metroBeats; i++) paintDot(i, false);
}

void paintState() {
  char buf[24];
  snprintf(buf, sizeof(buf), "%s  %u/4", running ? "On" : "Off", cfg.metroBeats);
  ui::topBarRight(buf);
}

void schedule(uint64_t fromUs) {
  nextBeatUs = fromUs + (uint64_t)60000000ULL / cfg.metroBpm;
}

void enter() {
  gfx::clear(gfx::WHITE);
  ui::topBar("Metronome");
  memset(bpmShown, 0, sizeof(bpmShown));

  running = false;
  beat = 0;
  paintState();
  paintBpm();
  gfx::textBCenter(SCREEN_W / 2, BPM_Y + 8 * BPM_SCALE + 2, "BPM", 2, gfx::BLACK);
  paintDots();
  ui::keys("Start/Stop", "Back", "Desktop", "Beats");
}

void leave() { Buzzer::stop(); }

void resumePractice() {
  bool wasRunning = running;
  enter();
  if (wasRunning) {
    running = true;
    nextBeatUs = esp_timer_get_time();
    paintState();
  }
}

bool event(const Event& e) {
  switch (e.type) {
    case EV_ENC: {
      int32_t n = (int32_t)cfg.metroBpm + e.v;
      if (n < BPM_MIN) n = BPM_MIN;
      if (n > BPM_MAX) n = BPM_MAX;
      if ((uint16_t)n != cfg.metroBpm) {
        cfg.metroBpm = (uint16_t)n;
        settingsMarkDirty();
        paintBpm();
      }
      return true;
    }
    case EV_SELECT:
      running = !running;
      if (running) {
        beat = 0;
        nextBeatUs = esp_timer_get_time();      // fire the downbeat immediately
      } else {
        Buzzer::stop();
        paintDots();
      }
      paintState();
      return true;

    case EV_SELECT_LONG:
      cfg.metroBeats = (uint8_t)(cfg.metroBeats % 6 + 1);
      if (cfg.metroBeats < 2) cfg.metroBeats = 2;
      settingsMarkDirty();
      beat = 0;
      paintState();
      paintDots();
      return true;

    default:
      return false;
  }
}

void tick(uint32_t now) {
  (void)now;
  if (!running) return;
  // Playing along is using the device, hands off it: without this the idle
  // timer put it to sleep two minutes into a practice.
  Input::markActivity();
  uint64_t us = (uint64_t)esp_timer_get_time();
  if ((int64_t)(us - nextBeatUs) < 0) return;

  uint8_t prev = (uint8_t)((beat + cfg.metroBeats - 1) % cfg.metroBeats);
  paintDot(prev, false);
  paintDot(beat, true);
  Buzzer::play(beat == 0 ? SND_DOWN : SND_UP, 1, CAT_APP);

  beat = (uint8_t)((beat + 1) % cfg.metroBeats);
  // Anchor on the scheduled time, not on now, so quantisation cannot accumulate.
  schedule(nextBeatUs);
}

}  // namespace

const App app_metronome = { "Metronome", iconMetronome, enter, leave, event, tick, 5, leave, resumePractice };
