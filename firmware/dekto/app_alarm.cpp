// app_alarm.cpp - the ring screen: the alarm going off, the timer running out,
// or a reminder coming due (ring.h).
//
// Opened by Ring::poll over whatever is on screen (OS::interrupt), including
// straight after a timer wake from deep sleep. The time now is in the bar's
// left corner. What fills the middle, and what 2 does, depends on the kind:
//
//   alarm     the time it rings for       1 stop   2 snooze nine minutes
//   timer     how long it ran              1 stop   2 one more minute
//   reminder  the reminder's text          1 done   2 snooze ten minutes
//
// 3 is always "stop, to the desktop". Unanswered for Alarm::RING_S the alarm
// and a reminder snooze themselves (each gives up after a couple of those);
// the timer just stops. The device stays awake while it rings, and the sound
// ignores the sound settings (CAT_ALARM).
#include "apps.h"
#include "ring.h"
#include "alarm.h"
#include "timer.h"
#include "remind.h"
#include "assistant_text.h"
#include "gfx.h"
#include "ui.h"
#include "buzzer.h"
#include "input.h"
#include "os.h"
#include "wallclock.h"
#include "display.h"

namespace {

enum Kind : uint8_t { K_ALARM, K_TIMER, K_REMIND };

// Four quick beeps and a breath, on the piezo's resonance where it is loudest.
// Rests between the beeps keep them apart (butted notes slur, see buzzer.cpp).
const Note RING[] = {
  { 2400, 90 }, { 0, 70 }, { 2400, 90 }, { 0, 70 },
  { 2400, 90 }, { 0, 70 }, { 2400, 90 }, { 0, 600 },
};
// The timer: three, a little higher and longer apart, so it is not the alarm.
const Note TIMER_RING[] = {
  { 2700, 120 }, { 0, 110 }, { 2700, 120 }, { 0, 110 }, { 2700, 120 }, { 0, 800 },
};
// A reminder: a falling pair, a chime rather than an alarm.
const Note REMIND_RING[] = {
  { 2400, 160 }, { 0, 40 }, { 1800, 260 }, { 0, 1400 },
};

constexpr uint8_t TIME_S = 14;                    // the 140 px numerals, 98 px figures
constexpr int16_t COLON = 4;                      // the clock screens' colon tracking
// Centred between the bar's shadow and the key bar.
inline int16_t timeY() { return CONTENT_Y + ((hideKeyHints ? SCREEN_H : KEYS_TOP) - CONTENT_Y - 7 * TIME_S) / 2; }
// The timer's figures leave room for a line under them.
constexpr int16_t LINE_GAP = 14;
inline int16_t timerY() { return CONTENT_Y + ((hideKeyHints ? SCREEN_H : KEYS_TOP) - CONTENT_Y - 7 * TIME_S - LINE_GAP - 14) / 2; }
// A reminder's text: 3x bold when it fits three lines, else 2x.
constexpr int16_t TEXT_W = SCREEN_W - 2 * PAD_X;
constexpr uint8_t LINE_CAP = 80;

Kind     kind = K_ALARM;
// The time outlined while a beep sounds and solid in the rests (2026-12-19),
// so it flashes with the ring: the figures with their inside, OUTLINE px in
// from every edge, taken out. The alarm's and the timer's; a reminder has
// words, not a time.
constexpr int16_t OUTLINE = 3;
bool     outlined = false;
bool     up = false;
bool     goingBack = false;          // Ring::returning(), for the screen under it

void back() { goingBack = true; OS::back(); }
uint32_t startedAt;
uint16_t shownMin;

void sound() {
  if (kind == K_TIMER)       Buzzer::play(TIMER_RING, sizeof(TIMER_RING) / sizeof(Note), CAT_ALARM);
  else if (kind == K_REMIND) Buzzer::play(REMIND_RING, sizeof(REMIND_RING) / sizeof(Note), CAT_ALARM);
  else                       Buzzer::play(RING, sizeof(RING) / sizeof(Note), CAT_ALARM);
}

void paintBarTime() {
  char t[8];
  Clock::hhmm(t, sizeof(t));
  ui::topBarLeft(t);
  shownMin = Clock::minuteOfDay();
}

// The rows the figures are drawn in, with the room round figures overshoot.
int16_t figuresY() { return kind == K_TIMER ? timerY() : timeY(); }
int16_t bandTop() { return figuresY() - 8; }
int16_t bandBottom() { return figuresY() + 7 * TIME_S + 8; }

// Takes the inside out of the ink in rows top..bottom-1: a pixel stays ink
// only where some pixel within OUTLINE of it, across or down, is not. The
// erosion runs sideways into a scratch copy of the rows, then down.
void hollow(int16_t top, int16_t bottom) {
  constexpr int16_t BW = SCREEN_W / 8;
  const int16_t rows = bottom - top;
  uint8_t* in = (uint8_t*)calloc((size_t)rows, BW);   // 1: ink OUTLINE deep sideways
  if (!in) return;
  for (int16_t r = 0; r < rows; r++) {
    const uint8_t* row = Display::fb[top + r];
    int16_t run = 0;
    for (int16_t x = 0; x < SCREEN_W; x++) {
      run = (row[x >> 3] & (1 << (x & 7))) ? 0 : run + 1;   // ink is a clear bit
      if (run > 2 * OUTLINE) {
        int16_t c = x - OUTLINE;
        in[r * BW + (c >> 3)] |= (uint8_t)(1 << (c & 7));
      }
    }
  }
  for (int16_t r = OUTLINE; r < rows - OUTLINE; r++)
    for (int16_t i = 0; i < BW; i++) {
      uint8_t deep = 0xFF;
      for (int16_t k = -OUTLINE; k <= OUTLINE; k++) deep &= in[(r + k) * BW + i];
      Display::fb[top + r][i] |= deep;                      // the inside, white
    }
  free(in);
  Display::markRows(top, bottom - 1);
}

void bigFigures(const char* t, int16_t y) {
  char prev[6] = {};
  // Figures are one width; centre on a time of the same length.
  const char* shape = strlen(t) > 4 ? "00:00" : "0:00";
  gfx::textDiff((SCREEN_W - gfx::textDiffW(shape, TIME_S, COLON)) / 2, y, t, prev, (uint8_t)strlen(t),
                TIME_S, gfx::BLACK, gfx::WHITE, COLON);
}

void paintAlarm() {
  char t[8];
  Alarm::timeStr(Alarm::ringMinute(), t, sizeof(t));
  bigFigures(t, timeY());
}

void paintTimer() {
  char t[8];
  Timer::figures(Timer::rang() * 1000UL, t, sizeof(t));
  bigFigures(t, timerY());
  gfx::textBCenter(SCREEN_W / 2, timerY() + 7 * TIME_S + LINE_GAP, "Time is up", 2, gfx::BLACK);
}

// The text centred line by line, the block centred over "Set for 9:30".
void paintRemind() {
  const char* t = Remind::ringText();
  char line[LINE_CAP + 1];
  auto adv3 = [](char c) { return gfx::charW(c, 3, true); };
  auto adv2 = [](char c) { return gfx::charW(c, 2, true); };
  size_t pos = 0;
  uint8_t lines = 0;
  while (t[pos]) { pos = AssistantText::lineW(t, pos, line, LINE_CAP, TEXT_W, adv3); ++lines; }
  bool big = lines <= 3;
  if (!big) {
    lines = 0; pos = 0;
    while (t[pos]) { pos = AssistantText::lineW(t, pos, line, LINE_CAP, TEXT_W, adv2); ++lines; }
  }
  const int16_t pitch = big ? 30 : 22, ink = big ? 21 : 14, under = 18;
  int16_t blockH = (int16_t)((lines ? lines - 1 : 0) * pitch + ink + under + 14);
  int16_t y = CONTENT_Y + ((hideKeyHints ? SCREEN_H : KEYS_TOP) - CONTENT_Y - blockH) / 2;
  pos = 0;
  for (uint8_t r = 0; r < lines && t[pos]; r++) {
    pos = big ? AssistantText::lineW(t, pos, line, LINE_CAP, TEXT_W, adv3)
              : AssistantText::lineW(t, pos, line, LINE_CAP, TEXT_W, adv2);
    gfx::textBCenter(SCREEN_W / 2, y + r * pitch, line, big ? 3 : 2, gfx::BLACK);
  }
  char when[40], day[16], hm[8];
  uint32_t at = Remind::ringAt(), now = Clock::epoch();
  Remind::timeStr(at, Clock::utcOffset(at), hm, sizeof(hm));
  Remind::dayStr(at, now, Clock::utcOffset(at), day, sizeof(day));
  if (!Clock::localValid()) snprintf(when, sizeof(when), "Local time unavailable");
  else if (!strcmp(day, "Today")) snprintf(when, sizeof(when), "Set for %s", hm);
  else snprintf(when, sizeof(when), "Set for %s %s", day, hm);
  gfx::textCenter(SCREEN_W / 2, y + (lines ? lines - 1 : 0) * pitch + ink + under, when, 2, gfx::BLACK);
}

// The figures again, solid or outlined.
void paintFigures() {
  gfx::fillRect(0, bandTop(), SCREEN_W, bandBottom() - bandTop(), gfx::WHITE);
  char t[8];
  if (kind == K_TIMER) Timer::figures(Timer::rang() * 1000UL, t, sizeof(t));
  else                 Alarm::timeStr(Alarm::ringMinute(), t, sizeof(t));
  bigFigures(t, figuresY());
  if (outlined) hollow(bandTop(), bandBottom());
}

bool saveFailed = false;
void enter() {
  saveFailed = false;
  up = true;
  if (kind == K_TIMER)       Timer::started();
  else if (kind == K_REMIND) Remind::started();
  else                       Alarm::started();
  startedAt = millis();
  outlined = false;
  gfx::clear(gfx::WHITE);
  ui::topBar(kind == K_TIMER ? "Timer" : kind == K_REMIND ? "Reminder" : "Alarm");
  paintBarTime();
  if (kind == K_TIMER) {
    paintTimer();
    ui::keys("Stop", "1 more min", "Desktop");
  } else if (kind == K_REMIND) {
    paintRemind();
    ui::keys("Done", "Snooze", "Desktop");
  } else {
    paintAlarm();
    ui::keys("Stop", "Snooze", "Desktop");
  }
  sound();
  // The panel at its animation speed, so the flash keeps up with beeps
  // 90 ms long; only while it rings.
  if (kind != K_REMIND) Display::animate(true);
}

void leave() { Buzzer::stop(); Display::animate(false); up = false; }

bool saved(bool ok) {
  if (!ok) {
    saveFailed = true;
    ui::topBar("Save failed. Try again");
    Buzzer::sfx(SFX_DENY, CAT_ALERT);
  }
  return ok;
}

bool stopIt() {
  Buzzer::stop();
  if (kind == K_REMIND)     return saved(Remind::stop());
  else if (kind == K_ALARM) Alarm::stop();
  return true;   // the timer went back to idle when it started ringing
}

bool event(const Event& e) {
  switch (e.type) {
    case EV_SELECT:
      if (stopIt()) back();
      return true;
    case EV_BACK:
      Buzzer::stop();
      if (kind == K_TIMER)       Timer::extend(Timer::MORE_S);
      else if (kind == K_REMIND) { if (!saved(Remind::snooze())) return true; }
      else                       Alarm::snooze();
      back();
      return true;
    case EV_HOME:
      if (!stopIt()) return true;
      return false;               // the kernel takes it home
    default:
      return true;                // the wheel and the rest do nothing here
  }
}

void tick(uint32_t now) {
  if (saveFailed) return;  // quiet, allow retry or idle sleep with original still in flash
  Input::markActivity();          // never idle to sleep with it going
  if (now - startedAt >= Alarm::RING_S * 1000UL) {
    Buzzer::stop();
    if (kind == K_REMIND)     { if (!saved(Remind::snooze(false))) return; }
    else if (kind == K_ALARM) Alarm::snooze(false);
    back();
    return;
  }
  if (!Buzzer::busy()) sound();
  if (kind != K_REMIND && Buzzer::toneOn() != outlined) { outlined = !outlined; paintFigures(); }
  if (Clock::minuteOfDay() != shownMin) paintBarTime();
}

}  // namespace

namespace Ring {

bool returning() { bool r = goingBack; goingBack = false; return r; }

void poll() {
  goingBack = false;                 // only ever meant for the enter() just past
  if (up) return;
  if (Alarm::due())       kind = K_ALARM;
  else if (Timer::due())  kind = K_TIMER;
  else if (Remind::due()) kind = K_REMIND;
  else return;
  OS::interrupt(&app_alarm);
}

int32_t secondsToWake() {
  int32_t best = -1;
  const int32_t each[] = { Alarm::secondsLeft(), Timer::secondsLeft(), Remind::secondsLeft() };
  for (int32_t s : each) if (s >= 0 && (best < 0 || s < best)) best = s;
  return best;
}

}  // namespace Ring

// Ticked every 8 ms, to follow the beeps (was 100).
const App app_alarm = { "Alarm", nullptr, enter, leave, event, tick, 8 };
