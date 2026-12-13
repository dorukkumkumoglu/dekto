// app_clock.cpp - the time, as big as the panel allows, the alarm, a
// stopwatch, a timer and reminders.
//
// Five pages, and the wheel turns between them: the clock, the alarm, the
// stopwatch, the timer, then reminders. The app always opens on the digital
// clock (or the page the Assistant asked for, or the one it was on when a ring
// screen came over it); switch 1 flips the face to analog and back while you
// are in it.
//
// The alarm page shows the one daily alarm (alarm.h). Switch 1 turns it on
// and off; hold 1 sets the time: the wheel sets the hours, 1 moves on to the
// minutes, 1 again saves and turns it on, 2 cancels. The minutes go by one a
// detent, and by five, on the fives, when the wheel is spun. The stopwatch is the old Stopwatch app, moved in:
// switch 1 runs and stops it, hold 1 takes a lap while it runs and zeroes it
// when stopped. The wheel used to do that last job, but here it turns pages.
//
// A stopwatch left running keeps running when you turn back to the clock or
// leave the app; it counts from millis(), so only deep sleep stops it.
//
// The timer page is set like the alarm: hold 1, the wheel sets the minutes
// (0 to 99), 1, the wheel sets the seconds, 1 starts it. 1 pauses and
// resumes; hold 1 resets it. It counts on the RTC timer (timer.h), so it keeps
// going through deep sleep and wakes the device to ring.
//
// The reminders page shows one reminder at a time, soonest first: when, and
// what. 1 goes to the next, hold 1 deletes the one shown (asked first: 1
// deletes, 2 or the wheel keeps it). They are set by asking the Assistant.
//
// The analog face repaints once a minute (it has no second hand), the digital one
// only the glyphs that changed, through gfx::textDiff. Left untouched for 20 s
// the clock goes full screen: the key bar goes, and the first touch brings it
// back without doing anything else.
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "settings.h"
#include "input.h"
#include "wallclock.h"
#include "alarm.h"
#include "timer.h"
#include "remind.h"
#include "ring.h"
#include "assistant_text.h"
#include <math.h>

namespace {

enum : uint8_t { P_CLOCK = CLOCK_FACE, P_ALARM = CLOCK_ALARM, P_WATCH = CLOCK_WATCH, P_TIMER = CLOCK_TIMER,
                 P_REMIND = CLOCK_REMIND, NPAGES };

// ------------------------------------------------------------------ analog
// A rectangular station clock, after the double-sided platform clocks, with
// the case taken away: the face is the whole panel above the key bar, or the
// whole panel once the clock goes full screen. Numerals in the bold hours face
// (gfx::textDial, 39 px figures) sit on their hour's ray where it meets an
// inner rounded rectangle (toOval), close to the panel's edge; nothing else marks the face. On
// a rectangle that wide the rays for 11, 12 and 1 (and 5, 6, 7) land within
// about 50 px of each other, and numerals there crowd the 12 and the 6 and
// tip the face off balance, so 1, 5, 7 and 11 are block batons along the ray.
// The hands are Swiss station-clock blocks: solid black bars, slightly
// tapered, with a short tail and no hub. No second hand: it changes once a
// minute and repaints only then.
constexpr int16_t NUM_IN_X = 26, NUM_IN_Y = 6;               // numerals, in from the panel edge
constexpr int16_t FULL_PAD_B = 3;                            // full screen: 3 px more under the 6 (2026-12-13)
constexpr float   BATON_L = 24, BATON_HALF = 3.5f;           // the 1, 5, 7, 11 blocks
constexpr uint32_t FULL_MS = 20000;                          // untouched this long: full screen
// Every big readout here sets its colon this much further from the figures
// either side than the face does.
constexpr int16_t COLON = 4;

// ------------------------------------------------------------------ digital
constexpr uint8_t BIG = 14;                                  // the 134 px numerals, 98 px figures
constexpr uint8_t SEC = 5;                                   // seconds, in the dial face's 32 px figures
constexpr float   DATE = 4;                                  // the date, in the 36 px regular
constexpr int16_t LINE_IN = 3;                               // the date, in from the time's ink
constexpr int16_t SEC_IN = LINE_IN + 4;                      // the seconds, 4 px further in (2026-12-13)
constexpr int16_t DATE_DY = 7;                               // its baseline onto the seconds'
constexpr int16_t DIG_GAP = 16;                              // figures to the line under them
constexpr int16_t DIG_BLOCK = 7 * BIG + DIG_GAP + 7 * SEC;   // figures, gap, date line

// ------------------------------------------------------------------ stopwatch
constexpr uint8_t DIGITS = 8;         // MM:SS.CC
constexpr uint8_t SCALE  = 8;         // the 80 px numerals, 56 px figures
constexpr uint8_t LAPS   = 8;         // the latest eight, in two columns of four
constexpr uint8_t LAP_ROWS = 4;
constexpr int16_t LAP_H  = 21;
constexpr int16_t LAP_COL_GAP = 40;  // between the two columns of laps
constexpr int16_t TIME_Y = CONTENT_Y + 12;
constexpr int16_t LAP_Y  = TIME_Y + 7 * SCALE + 12;
static_assert(LAP_Y + LAP_ROWS * LAP_H <= KEYS_TOP - 2, "the laps clear the key bar");

uint8_t  page = P_CLOCK;
uint8_t  nextPage = P_CLOCK;          // where the next visit opens (clockShowPage)
int32_t  shownSec = -2;
bool     full = false;                // clock page with the key bar hidden
uint32_t touchedAt;
char     shownBig[6], shownSmall[3];

char     shownWatch[DIGITS + 1];
uint32_t startedAt, elapsed;          // ms
bool     running;
uint32_t laps[LAPS];
uint8_t  lapCount;

// ------------------------------------------------------------------ alarm
constexpr uint8_t AL_SCALE = 12;      // the 120 px numerals, 84 px figures
constexpr int16_t AL_TIME_Y = CONTENT_Y + 22;
constexpr int16_t AL_LINE_Y = AL_TIME_Y + 7 * AL_SCALE + 26;
constexpr uint32_t AL_FAST_MS = 90;   // detents closer than this are a spin
constexpr int16_t AL_MARGIN = 10;     // the setting highlight, out from the figures' ink
enum : uint8_t { E_NONE, E_HOURS, E_MINUTES };
uint8_t  editing = E_NONE;
uint16_t editMin;                     // the time being set
uint32_t lastDetentAt;
char     shownStatus[40];
uint16_t shownBarMin = 0xFFFE;        // the time in the bar's left corner

// ------------------------------------------------------------------ timer
// Set with the alarm's `editing`: E_HOURS is the minutes field here, E_MINUTES
// the seconds.
uint16_t tmMin, tmSec;                // the length being set
char     shownTimer[6];               // the figures as drawn, for textDiff
uint8_t  shownTmState = 0xFF;

// ------------------------------------------------------------------ reminders
constexpr uint8_t RM_SCALE = 8;       // the stopwatch's 56 px figures
constexpr int16_t RM_TIME_Y = CONTENT_Y + 12;
constexpr int16_t RM_TEXT_Y = RM_TIME_Y + 7 * RM_SCALE + 18;
constexpr uint8_t RM_LINE_CAP = 80;
uint8_t  rmSel = 0;                   // the one shown
bool     rmAsk = false;               // "delete it?" is up

// ------------------------------------------------------------------ clock
int16_t faceH() { return full ? SCREEN_H : KEYS_SLIM - 2; }

// How far along a ray from the centre a superellipse of half-size w x h lies:
// |x/w|^4 + |y/h|^4 = 1, a rectangle with well rounded corners. The numerals
// sit on it, so on the taller full-screen face the 10, 2, 4 and 8 stay in
// from the corners, as on the windowed one.
float toOval(float s, float c, float w, float h) {
  float a = s / w, b = c / h;
  a *= a; b *= b;
  return 1.0f / sqrtf(sqrtf(a * a + b * b));
}

// A convex polygon, filled by scanline at pixel centres.
void fillPoly(const float* xs, const float* ys, uint8_t n, uint8_t col) {
  float y0 = ys[0], y1 = ys[0];
  for (uint8_t i = 1; i < n; i++) { if (ys[i] < y0) y0 = ys[i]; if (ys[i] > y1) y1 = ys[i]; }
  for (int16_t y = (int16_t)ceilf(y0 - 0.5f); y <= (int16_t)floorf(y1 - 0.5f); y++) {
    float yc = y + 0.5f, lo = 1e9f, hi = -1e9f;
    for (uint8_t i = 0; i < n; i++) {
      uint8_t j = (uint8_t)((i + 1) % n);
      if ((ys[i] <= yc) == (ys[j] <= yc)) continue;
      float x = xs[i] + (yc - ys[i]) * (xs[j] - xs[i]) / (ys[j] - ys[i]);
      if (x < lo) lo = x;
      if (x > hi) hi = x;
    }
    // No edge crossed (a corner exactly on this row's centre): nothing here.
    // Without this the 1e9 sentinels overflow int16 and draw a full-width line.
    if (hi < lo) continue;
    int16_t a = (int16_t)ceilf(lo - 0.5f), b = (int16_t)floorf(hi - 0.5f);
    if (b >= a) gfx::hline(a, y, b - a + 1, col);
  }
}

// A block along a ray from (cx, cy): from u0 to u1 along it, `h0` px either
// side at u0 narrowing to `h1` at u1. `grow` widens it every way (the halo).
// Solid and sampled at pixel centres: a 1-bit edge cannot be smoothed (a
// dithered fringe only roughens it), but a solid block keeps a steady width
// at every angle, where an outlined hand's thin walls break up.
void block(float cx, float cy, float dx, float dy, float u0, float u1, float h0, float h1, float grow,
           uint8_t col) {
  const float U[4] = { u0 - grow, u1 + grow, u1 + grow, u0 - grow };
  const float V[4] = { -h0 - grow, -h1 - grow, h1 + grow, h0 + grow };
  float xs[4], ys[4];
  for (uint8_t i = 0; i < 4; i++) {
    xs[i] = cx + U[i] * dx - V[i] * dy;
    ys[i] = cy + U[i] * dy + V[i] * dx;
  }
  fillPoly(xs, ys, 4, col);
}

// A hand: cut out of a 2 px white halo first, so it reads over the numerals
// and the other hand, then the block itself, from `tail` behind the pivot.
// The halo starts HALO_FROM out: at the pivot the two hands simply merge, so
// the minute hand's halo never cuts the hour hand's tail off.
constexpr float HALO_FROM = 14;
void hand(float cx, float cy, float turns, float len, float tail, float hBase, float hTip) {
  float a = turns * 6.2831853f, dx = sinf(a), dy = -cosf(a);
  float hFrom = hBase + (hTip - hBase) * (HALO_FROM + tail) / (len + tail);
  block(cx, cy, dx, dy, HALO_FROM, len, hFrom, hTip, 2, gfx::WHITE);
  block(cx, cy, dx, dy, -tail, len, hBase, hTip, 0, gfx::BLACK);
}

void corners() { ui::keys("Digital", "Back", "Desktop"); }

void paintFace(int32_t sec) {
  // Full screen, the face stops FULL_PAD_B short of the panel's foot. The
  // numerals hang from the top, so only the bottom half moves up.
  const int16_t H = full ? (int16_t)(SCREEN_H - FULL_PAD_B) : faceH(), CX = SCREEN_W / 2, CY = H / 2;
  // The centre as a fraction: an odd height puts it between two rows, and
  // rounding it to one would move the bottom numerals a pixel too far.
  const float CYF = H / 2.0f;
  const int16_t CAP = gfx::textDialCap();
  const float RW = SCREEN_W / 2.0f - NUM_IN_X, RH = H / 2.0f - NUM_IN_Y - CAP / 2.0f;   // numeral centres
  gfx::fillRect(0, 0, SCREEN_W, faceH(), gfx::WHITE);

  for (uint8_t h = 0; h < 12; h++) {
    float a = h * 0.5235988f, s = sinf(a), c = -cosf(a), t = toOval(s, c, RW, RH);
    char num[3];
    snprintf(num, sizeof(num), "%u", (unsigned)(h ? h : 12));
    int16_t w = gfx::textDialW(num);
    int16_t nx = CX + (int16_t)lroundf(s * t), ny = CY + (int16_t)lroundf(c * t + (CYF - CY));
    if (h == 1 || h == 5 || h == 7 || h == 11) {
      // A block on the ray, its middle where the numeral's would be.
      block(CX + s * t, CYF + c * t, s, c, -BATON_L / 2, BATON_L / 2, BATON_HALF, BATON_HALF, 0, gfx::BLACK);
      continue;
    }
    gfx::textDial(nx - w / 2, ny - CAP / 2, num, gfx::BLACK);
  }

  if (sec < 0) {
    // A clock nobody set should say so rather than show a confident 12:00.
    gfx::fillRect(CX - 90, CY - 30, 180, 56, gfx::WHITE);
    gfx::textBCenter(CX, CY - 24, "Not set", 3, gfx::BLACK);
    gfx::textCenter(CX, CY + 6, "Connect WiFi in Settings once", 1, gfx::BLACK);
    return;
  }
  float hr = (sec % 43200) / 43200.0f, mn = (sec % 3600) / 3600.0f;
  // Swiss proportions: the hour hand short and broad, the minute hand long,
  // reaching into the numerals at 12 and 6 over its halo; both a little
  // narrower at the tip.
  hand(CX, CYF, hr, RH * 0.66f, 16, 7.5f, 6);
  hand(CX, CYF, mn, RH - 6, 20, 5.5f, 4.5f);
}

// The time centred, the date and the seconds on one line under it, set to
// the figures' two edges. Full screen the block moves down to the middle.
int16_t digY()  { return (faceH() - DIG_BLOCK) / 2; }
int16_t digX()  { return (SCREEN_W - gfx::textDiffW("00:00", BIG, COLON)) / 2; }

void paintDigital(int32_t sec) {
  char big[12], small[8];
  if (sec < 0) { strlcpy(big, "--:--", sizeof(big)); strlcpy(small, "--", sizeof(small)); }
  else {
    snprintf(big, sizeof(big), "%02u:%02u", (unsigned)(sec / 3600 % 24), (unsigned)(sec / 60 % 60));
    snprintf(small, sizeof(small), "%02u", (unsigned)(sec % 60));
  }
  // Figures are one width, so centring on "00:00" centres every time.
  int16_t y = digY(), lineY = y + 7 * BIG + DIG_GAP;
  gfx::textDiff(digX(), y, big, shownBig, 5, BIG, gfx::BLACK, gfx::WHITE, COLON);
  // The seconds' ink ends SEC_IN short of where the minutes' does (cells are
  // wider than the ink, by different amounts at the two sizes).
  int16_t inkR = SCREEN_W - digX() - gfx::textDiffInset(BIG, true) - SEC_IN;
  gfx::textDiff(inkR + gfx::textDiffInset(SEC, true) - gfx::textDiffW("00", SEC), lineY, small, shownSmall, 2,
                SEC, gfx::BLACK, gfx::WHITE);
}

void drawClock() {
  gfx::clear(gfx::WHITE);
  int32_t sec = Clock::secondOfDay();
  if (clockDigital) {
    memset(shownBig, 0, sizeof(shownBig));
    memset(shownSmall, 0, sizeof(shownSmall));
    paintDigital(sec);
    char d[16];
    Clock::dateStr(d, sizeof(d));
    // On the seconds' baseline, starting LINE_IN in from the hours' ink.
    gfx::textF(digX() + gfx::textDiffInset(BIG, false) + LINE_IN, digY() + 7 * BIG + DIG_GAP + DATE_DY,
               d[0] ? d : "Not set", DATE, false, gfx::BLACK);
    if (!full) ui::keys("Analog", "Back", "Desktop");
  } else {
    paintFace(sec);
    if (!full) corners();
  }
  shownSec = sec;
}

// ------------------------------------------------------------------ stopwatch
// Rolls over at 100 minutes rather than widening the field — the display is a
// fixed 8 characters and textDiff compares against exactly that.
void fmt(char* out, uint32_t ms) {
  uint32_t cs = ms / 10;
  snprintf(out, 16, "%02u:%02u.%02u",
           (unsigned)((cs / 6000) % 100), (unsigned)((cs / 100) % 60), (unsigned)(cs % 100));
}

uint32_t nowElapsed(uint32_t now) { return running ? elapsed + (now - startedAt) : elapsed; }

void paintTime(uint32_t ms) {
  char buf[16];
  fmt(buf, ms);
  gfx::textDiff((SCREEN_W - gfx::textDiffW("00:00.00", SCALE, COLON)) / 2, TIME_Y, buf, shownWatch,
                DIGITS, SCALE, gfx::BLACK, gfx::WHITE, COLON);
}

void paintLaps() {
  gfx::fillRect(0, LAP_Y, SCREEN_W, KEYS_TOP - 2 - LAP_Y, gfx::WHITE);
  char buf[32], t[16];
  // Newest first, down the left column and on down the right. The lap
  // number right-aligned in a column of its own, so the times line up; the
  // two columns together centred on the screen.
  uint8_t n = (lapCount < LAPS) ? lapCount : LAPS;
  const int16_t numW = gfx::textBW("88", 2), gap = 14;
  const int16_t entryW = numW + gap + gfx::textBW("00:00.00", 2);
  const int16_t colW = entryW + LAP_COL_GAP;
  const int16_t x0 = (SCREEN_W - (2 * entryW + LAP_COL_GAP)) / 2;
  for (uint8_t i = 0; i < n; i++) {
    int16_t x = x0 + (i / LAP_ROWS) * colW, y = LAP_Y + (i % LAP_ROWS) * LAP_H;
    snprintf(buf, sizeof(buf), "%u", (unsigned)(lapCount - i));
    gfx::textB(x + numW - gfx::textBW(buf, 2), y, buf, 2, gfx::BLACK);
    fmt(t, laps[i]);
    gfx::textB(x + numW + gap, y, t, 2, gfx::BLACK);
  }
}

void drawWatch() {
  gfx::clear(gfx::WHITE);
  ui::topBar("Stopwatch", running ? "Running" : "Stopped");
  memset(shownWatch, 0, sizeof(shownWatch));
  paintTime(nowElapsed(millis()));
  paintLaps();
  ui::keys(running ? "Stop" : "Start", "Back", "Desktop", running ? "Lap" : "Zero");
}

// ------------------------------------------------------------------ alarm
int16_t alX()     { return (SCREEN_W - gfx::textDiffW("00:00", AL_SCALE, COLON)) / 2; }

// The time big and centred; while it is being set, the field the wheel moves
// is inverted, as a selection is everywhere else.
void paintAlarmTime() {
  uint16_t m = editing ? editMin : Alarm::minute();
  char t[8];
  snprintf(t, sizeof(t), "%02u:%02u", (unsigned)(m / 60), (unsigned)(m % 60));
  int16_t x = alX(), y = AL_TIME_Y, h = 7 * AL_SCALE;
  gfx::fillRect(0, y - 8, SCREEN_W, h + 16, gfx::WHITE);
  char prev[6] = {};
  gfx::textDiff(x, y, t, prev, 5, AL_SCALE, gfx::BLACK, gfx::WHITE, COLON);
  if (editing) {
    // The same margin round the two figures' ink on both sides.
    int16_t cell = editing == E_HOURS ? x : x + gfx::textDiffW("00:", AL_SCALE, COLON);
    int16_t inkL = cell + gfx::textDiffInset(AL_SCALE, false);
    int16_t inkR = cell + gfx::textDiffW("00", AL_SCALE) - gfx::textDiffInset(AL_SCALE, true);
    gfx::invertRect(inkL - AL_MARGIN, y - 8, inkR - inkL + 2 * AL_MARGIN, h + 16);
  } else if (!Alarm::on()) {
    // Off: the time stays readable, greyed the System way, over the whole
    // band (round figures overshoot the 7*s box top and bottom).
    for (int16_t yy = y - 8; yy < y + h + 8; yy += 2)
      gfx::hline(x, yy, gfx::textDiffW("00:00", AL_SCALE, COLON), gfx::WHITE);
  }
}

void alarmLine(char* out, size_t cap) {
  if (editing == E_HOURS)        snprintf(out, cap, "Turn for the hour");
  else if (editing == E_MINUTES) snprintf(out, cap, "Turn for the minutes");
  else if (Alarm::on() && !Clock::valid()) snprintf(out, cap, "Clock not set. Connect WiFi once.");
  else Alarm::status(out, cap);
}

void paintAlarmLine() {
  char l[40];
  alarmLine(l, sizeof(l));
  strlcpy(shownStatus, l, sizeof(shownStatus));
  gfx::fillRect(0, AL_LINE_Y - 2, SCREEN_W, 24, gfx::WHITE);
  gfx::textBCenter(SCREEN_W / 2, AL_LINE_Y, l, 2, gfx::BLACK);
}

void alarmKeys() {
  if (editing) ui::keys(editing == E_HOURS ? "Next" : "Done", "Cancel", "Desktop");
  else ui::keys(Alarm::on() ? "Turn off" : "Turn on", "Back", "Desktop", "Set time");
}

void paintBarTime() {
  char t[8];
  Clock::hhmm(t, sizeof(t));
  ui::topBarLeft(t);
  shownBarMin = Clock::minuteOfDay();
}

void drawAlarm() {
  gfx::clear(gfx::WHITE);
  ui::topBar("Alarm", Alarm::on() ? "On" : "Off");
  paintBarTime();
  paintAlarmTime();
  paintAlarmLine();
  alarmKeys();
}

// A field the wheel sets, 0..mod-1, wrapping: one a detent, or spun (detents
// closer than AL_FAST_MS), five on the fives.
uint16_t stepField(uint16_t x, uint16_t mod, int8_t v, bool fast) {
  if (!fast) return (uint16_t)(((int32_t)x + v % mod + mod) % mod);
  int32_t snapped = v > 0 ? (x / 5 + 1) * 5 : ((x + 4) / 5 - 1) * 5;
  snapped += v > 0 ? (v - 1) * 5 : (v + 1) * 5;
  return (uint16_t)(((snapped % mod) + mod) % mod);
}

// The wheel while setting: hours one a detent, minutes one a detent or, spun,
// five on the fives. Both wrap without carrying, like a bedside clock.
void nudge(int8_t v, uint32_t now) {
  uint16_t h = editMin / 60, m = editMin % 60;
  if (editing == E_HOURS) h = (uint16_t)((h + 24 + v % 24) % 24);
  else                    m = stepField(m, 60, v, now - lastDetentAt < AL_FAST_MS);
  lastDetentAt = now;
  editMin = (uint16_t)(h * 60 + m);
}

bool alarmEvent(const Event& e, uint32_t now) {
  if (!editing) {
    if (e.type == EV_SELECT) {
      Alarm::setOn(!Alarm::on());
      Buzzer::sfx(Alarm::on() ? SFX_SELECT : SFX_BACK);
      drawAlarm();
      return true;
    }
    if (e.type == EV_SELECT_LONG) {
      editing = E_HOURS;
      editMin = Alarm::minute();
      lastDetentAt = 0;
      Buzzer::sfx(SFX_SELECT);
      drawAlarm();
      return true;
    }
    return false;
  }
  switch (e.type) {
    case EV_ENC:
      nudge(e.v, now);
      Buzzer::sfx(SFX_TICK);
      paintAlarmTime();
      return true;
    case EV_SELECT:
      if (editing == E_HOURS) editing = E_MINUTES;
      else { editing = E_NONE; Alarm::set(editMin); }
      Buzzer::sfx(SFX_SELECT);
      drawAlarm();
      return true;
    case EV_SELECT_LONG:
      return true;
    case EV_BACK:
      editing = E_NONE;
      Buzzer::sfx(SFX_BACK);
      drawAlarm();
      return true;
    default:
      return false;
  }
}


// ------------------------------------------------------------------ timer
// Laid out as the alarm page: the figures big and centred, a line under them.
void paintTimerTime(bool whole) {
  char t[8];
  if (editing) snprintf(t, sizeof(t), "%02u:%02u", (unsigned)tmMin, (unsigned)tmSec);
  else Timer::figures(Timer::leftMs(), t, sizeof(t));
  int16_t x = alX(), y = AL_TIME_Y, h = 7 * AL_SCALE;
  if (whole) {
    gfx::fillRect(0, y - 8, SCREEN_W, h + 16, gfx::WHITE);
    memset(shownTimer, 0, sizeof(shownTimer));
  }
  gfx::textDiff(x, y, t, shownTimer, 5, AL_SCALE, gfx::BLACK, gfx::WHITE, COLON);
  if (editing) {
    int16_t cell = editing == E_HOURS ? x : x + gfx::textDiffW("00:", AL_SCALE, COLON);
    int16_t inkL = cell + gfx::textDiffInset(AL_SCALE, false);
    int16_t inkR = cell + gfx::textDiffW("00", AL_SCALE) - gfx::textDiffInset(AL_SCALE, true);
    gfx::invertRect(inkL - AL_MARGIN, y - 8, inkR - inkL + 2 * AL_MARGIN, h + 16);
    memset(shownTimer, 0, sizeof(shownTimer));   // inverted: never diffed against
  } else if (Timer::state() == Timer::PAUSED) {
    // Paused: greyed the System way, as the alarm is when off.
    for (int16_t yy = y - 8; yy < y + h + 8; yy += 2)
      gfx::hline(x, yy, gfx::textDiffW("00:00", AL_SCALE, COLON), gfx::WHITE);
    memset(shownTimer, 0, sizeof(shownTimer));
  }
}

void timerLine(char* out, size_t cap) {
  if (editing == E_HOURS)        { snprintf(out, cap, "Turn for the minutes"); return; }
  if (editing == E_MINUTES)      { snprintf(out, cap, "Turn for the seconds"); return; }
  switch (Timer::state()) {
    case Timer::RUNNING:
      if (Clock::valid()) {
        char hm[8];
        uint32_t end = Clock::epoch() + (Timer::leftMs() + 999) / 1000;
        Remind::timeStr(end, Clock::utcOffset(), hm, sizeof(hm));
        snprintf(out, cap, "Rings at %s", hm);
      } else {
        snprintf(out, cap, "Running");
      }
      return;
    case Timer::PAUSED: snprintf(out, cap, "Paused"); return;
    default:            snprintf(out, cap, "Ready"); return;
  }
}

void paintTimerLine() {
  char l[40];
  timerLine(l, sizeof(l));
  strlcpy(shownStatus, l, sizeof(shownStatus));
  gfx::fillRect(0, AL_LINE_Y - 2, SCREEN_W, 24, gfx::WHITE);
  gfx::textBCenter(SCREEN_W / 2, AL_LINE_Y, l, 2, gfx::BLACK);
}

void timerKeys() {
  if (editing) { ui::keys(editing == E_HOURS ? "Next" : "Start", "Cancel", "Desktop"); return; }
  switch (Timer::state()) {
    case Timer::RUNNING: ui::keys("Pause", "Back", "Desktop", "Reset"); break;
    case Timer::PAUSED:  ui::keys("Resume", "Back", "Desktop", "Reset"); break;
    default:             ui::keys("Start", "Back", "Desktop", "Set time"); break;
  }
}

void drawTimer() {
  gfx::clear(gfx::WHITE);
  Timer::State st = Timer::state();
  ui::topBar("Timer", editing ? nullptr : st == Timer::RUNNING ? "Running" : st == Timer::PAUSED ? "Paused" : nullptr);
  paintBarTime();
  paintTimerTime(true);
  paintTimerLine();
  timerKeys();
  shownTmState = st;
}

bool timerEvent(const Event& e, uint32_t now) {
  if (!editing) {
    if (e.type == EV_SELECT) {
      switch (Timer::state()) {
        case Timer::RUNNING: Timer::pause(); break;
        case Timer::PAUSED:  Timer::resume(); break;
        default:             Timer::start(); break;
      }
      Buzzer::sfx(SFX_SELECT);
      drawTimer();
      return true;
    }
    if (e.type == EV_SELECT_LONG) {
      if (Timer::state() == Timer::IDLE) {
        editing = E_HOURS;
        tmMin = (uint16_t)(Timer::length() / 60);
        tmSec = (uint16_t)(Timer::length() % 60);
        lastDetentAt = 0;
        Buzzer::sfx(SFX_SELECT);
      } else {
        Timer::reset();
        Buzzer::sfx(SFX_BACK);
      }
      drawTimer();
      return true;
    }
    return false;
  }
  switch (e.type) {
    case EV_ENC: {
      bool fast = now - lastDetentAt < AL_FAST_MS;
      if (editing == E_HOURS) tmMin = stepField(tmMin, 100, e.v, fast);
      else                    tmSec = stepField(tmSec, 60, e.v, fast);
      lastDetentAt = now;
      Buzzer::sfx(SFX_TICK);
      paintTimerTime(true);
      return true;
    }
    case EV_SELECT:
      if (editing == E_HOURS) { editing = E_MINUTES; Buzzer::sfx(SFX_SELECT); drawTimer(); return true; }
      if (!tmMin && !tmSec) { Buzzer::sfx(SFX_DENY); return true; }   // nothing to count down
      editing = E_NONE;
      Timer::start((uint32_t)tmMin * 60 + tmSec);
      Buzzer::sfx(SFX_SELECT);
      drawTimer();
      return true;
    case EV_SELECT_LONG:
      return true;
    case EV_BACK:
      editing = E_NONE;
      Buzzer::sfx(SFX_BACK);
      drawTimer();
      return true;
    default:
      return false;
  }
}

void timerTick() {
  if (Clock::minuteOfDay() != shownBarMin) paintBarTime();
  if (editing) return;
  // Run out (and rung) or reset from elsewhere: the whole page.
  if (Timer::state() != shownTmState) { drawTimer(); return; }
  if (Timer::state() != Timer::RUNNING) return;
  paintTimerTime(false);
  char l[40];
  timerLine(l, sizeof(l));
  if (strcmp(l, shownStatus)) paintTimerLine();
}

// ------------------------------------------------------------------ reminders
// One at a time: the time big on the left, the day at its foot on the right,
// the text under them in 3x bold when it fits three lines, else 2x.
void drawRemind() {
  gfx::clear(gfx::WHITE);
  uint8_t n = Remind::count();
  if (rmSel >= n) rmSel = n ? (uint8_t)(n - 1) : 0;
  if (!n) rmAsk = false;
  char right[16];
  snprintf(right, sizeof(right), "%u of %u", (unsigned)(rmSel + 1), (unsigned)n);
  ui::topBar("Reminders", rmAsk ? "Delete it?" : n > 1 ? right : nullptr);
  paintBarTime();
  if (!n) {
    gfx::textBCenter(SCREEN_W / 2, CONTENT_Y + 34, "No reminders", 3, gfx::BLACK);
    gfx::textCenter(SCREEN_W / 2, CONTENT_Y + 84, "Ask the Assistant, like", 2, gfx::BLACK);
    gfx::textBCenter(SCREEN_W / 2, CONTENT_Y + 110, "\"Remind me at 5", 2, gfx::BLACK);
    gfx::textBCenter(SCREEN_W / 2, CONTENT_Y + 132, "to call Ali\"", 2, gfx::BLACK);
    ui::keys(nullptr, "Back", "Desktop");
    return;
  }
  uint32_t at = Remind::at(rmSel);
  char hm[8], day[16], prev[6] = {};
  Remind::timeStr(at, Clock::utcOffset(), hm, sizeof(hm));
  Remind::dayStr(at, Clock::epoch(), Clock::utcOffset(), day, sizeof(day));
  int16_t x = PAD_X - gfx::textDiffInset(RM_SCALE, false);
  gfx::textDiff(x, RM_TIME_Y, hm, prev, (uint8_t)strlen(hm), RM_SCALE, gfx::BLACK, gfx::WHITE, COLON);
  // The day's foot on the figures' foot.
  gfx::textB(SCREEN_W - PAD_X - gfx::textBW(day, 3), RM_TIME_Y + 7 * RM_SCALE - 21, day, 3, gfx::BLACK);

  const char* t = Remind::text(rmSel);
  char line[RM_LINE_CAP + 1];
  const int16_t w = SCREEN_W - 2 * PAD_X;
  auto adv3 = [](char c) { return gfx::charW(c, 3, true); };
  auto adv2 = [](char c) { return gfx::charW(c, 2, true); };
  size_t pos = 0;
  uint8_t lines = 0;
  while (t[pos]) { pos = AssistantText::lineW(t, pos, line, RM_LINE_CAP, w, adv3); ++lines; }
  bool big = lines <= 3;
  pos = 0;
  for (uint8_t r = 0; r < 4 && t[pos]; r++) {
    pos = big ? AssistantText::lineW(t, pos, line, RM_LINE_CAP, w, adv3)
              : AssistantText::lineW(t, pos, line, RM_LINE_CAP, w, adv2);
    gfx::textB(PAD_X, RM_TEXT_Y + r * (big ? 30 : 22), line, big ? 3 : 2, gfx::BLACK);
  }
  if (rmAsk) ui::keys("Delete", "Cancel", "Desktop");
  else       ui::keys(n > 1 ? "Next" : nullptr, "Back", "Desktop", "Delete");
}

bool remindEvent(const Event& e) {
  uint8_t n = Remind::count();
  if (rmAsk) {
    switch (e.type) {
      case EV_SELECT:
        Remind::remove(rmSel);
        rmAsk = false;
        Buzzer::sfx(SFX_SELECT);
        drawRemind();
        return true;
      case EV_BACK:
      case EV_ENC:                    // the wheel keeps it too, and turns no page
        rmAsk = false;
        Buzzer::sfx(SFX_BACK);
        drawRemind();
        return true;
      case EV_SELECT_LONG:
        return true;
      default:
        return false;
    }
  }
  if (e.type == EV_SELECT) {
    if (n < 2) { Buzzer::sfx(SFX_DENY); return true; }
    rmSel = (uint8_t)((rmSel + 1) % n);
    Buzzer::sfx(SFX_TICK);
    drawRemind();
    return true;
  }
  if (e.type == EV_SELECT_LONG) {
    if (!n) { Buzzer::sfx(SFX_DENY); return true; }
    rmAsk = true;
    Buzzer::sfx(SFX_SELECT);
    drawRemind();
    return true;
  }
  return false;
}

// ------------------------------------------------------------------ app
void draw() {
  if (page == P_WATCH) drawWatch();
  else if (page == P_ALARM) drawAlarm();
  else if (page == P_TIMER) drawTimer();
  else if (page == P_REMIND) drawRemind();
  else drawClock();
}

void enter() {
  // Back from a ring screen: the page it came over, as it was left.
  if (!Ring::returning()) {
    // Otherwise always the digital clock first (or the page the Assistant asked for).
    page = nextPage;
    clockDigital = true;
    rmSel = 0;
  }
  nextPage = P_CLOCK;
  full = false;
  editing = E_NONE;
  rmAsk = false;
  touchedAt = millis();
  draw();
}
void leave() { editing = E_NONE; rmAsk = false; }

bool event(const Event& e) {
  uint32_t now = millis();
  if (e.type == EV_ENC || e.type == EV_SELECT || e.type == EV_SELECT_LONG) {
    touchedAt = now;
    // The first touch on a full-screen clock only brings the key bar back,
    // so you can see what the next one will do.
    if (full) { full = false; drawClock(); return true; }
  }
  if (page == P_ALARM && alarmEvent(e, now)) return true;
  if (page == P_TIMER && timerEvent(e, now)) return true;
  if (page == P_REMIND && remindEvent(e)) return true;
  switch (e.type) {
    case EV_ENC: {
      int16_t n = page + (e.v > 0 ? 1 : -1);
      if (n < 0 || n >= NPAGES) { Buzzer::sfx(SFX_DENY); return true; }
      page = (uint8_t)n;
      Buzzer::sfx(SFX_TICK);
      draw();
      return true;
    }
    case EV_SELECT:
      if (page == P_CLOCK) {
        clockDigital = !clockDigital;
      } else if (page != P_WATCH) {
        return true;
      } else if (running) { elapsed = nowElapsed(now); running = false; }
      else                { startedAt = now; running = true; }
      Buzzer::sfx(SFX_SELECT);
      draw();
      return true;
    case EV_SELECT_LONG:
      // The face has no hold of its own, so a slow press (past LONG_PRESS_MS
      // it arrives as a hold) still flips it rather than doing nothing.
      if (page == P_CLOCK) {
        clockDigital = !clockDigital;
        Buzzer::sfx(SFX_SELECT);
        draw();
        return true;
      }
      if (page != P_WATCH) return true;
      if (running) {
        for (uint8_t i = LAPS - 1; i > 0; i--) laps[i] = laps[i - 1];
        laps[0] = nowElapsed(now);
        if (lapCount < 255) lapCount++;
        Buzzer::sfx(SFX_TICK);
        paintLaps();
      } else {
        elapsed = 0;
        lapCount = 0;
        Buzzer::sfx(SFX_BACK);
        draw();
      }
      return true;
    default:
      return false;
  }
}

void tick(uint32_t now) {
  if (page == P_TIMER) { timerTick(); return; }
  if (page == P_REMIND) {
    // The day words and the bar's time move on with the minute.
    if (Clock::minuteOfDay() != shownBarMin && !rmAsk) drawRemind();
    return;
  }
  if (page == P_ALARM) {
    if (Clock::minuteOfDay() != shownBarMin) paintBarTime();
    // "Rings in ..." counts down a minute at a time; repaint when it changes.
    char l[40];
    alarmLine(l, sizeof(l));
    if (strcmp(l, shownStatus)) paintAlarmLine();
    return;
  }
  if (page == P_WATCH) {
    // A stopwatch on screen and counting keeps the device awake: sleep is a
    // reboot, and the time would be gone. Stopped, or with another screen in
    // front, the idle timer applies as usual.
    if (running) { Input::markActivity(); paintTime(nowElapsed(now)); }
    return;
  }
  if (!full && now - touchedAt >= FULL_MS) { full = true; drawClock(); return; }
  int32_t sec = Clock::secondOfDay();
  if (sec == shownSec) return;
  // Midnight changes the date in the corner, and a clock that just got set
  // changes everything; both are worth a full repaint.
  if ((sec >= 0) != (shownSec >= 0) || (sec >= 0 && sec < shownSec)) { drawClock(); return; }
  // The analog face has no second hand: it repaints when the minute turns.
  if (clockDigital) paintDigital(sec);
  else if (sec / 60 != shownSec / 60) paintFace(sec);
  shownSec = sec;
}

}  // namespace

void clockShowPage(uint8_t p) { nextPage = p < NPAGES ? p : (uint8_t)P_CLOCK; }

const App app_clock = { "Clock", iconClock, enter, leave, event, tick, 30 };
