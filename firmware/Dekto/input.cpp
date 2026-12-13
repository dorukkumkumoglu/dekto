#include "input.h"
#include "soc/soc.h"
#include "soc/gpio_reg.h"

namespace Input {

// ---------------------------------------------------------------- event queue
constexpr uint8_t QN = 16;
static volatile Event  q[QN];
static volatile uint8_t qHead = 0, qTail = 0;
static uint32_t activity = 0;

static void push(uint8_t type, int8_t v) {
  uint8_t n = (uint8_t)((qHead + 1) % QN);
  if (n == qTail) return;              // full: drop. Never blocks the ISR path.
  q[qHead].type = type;
  q[qHead].v = v;
  qHead = n;
}

bool pop(Event& out) {
  if (qTail == qHead) return false;
  out.type = q[qTail].type;
  out.v    = q[qTail].v;
  qTail = (uint8_t)((qTail + 1) % QN);
  return true;
}

void flushQueue() { qTail = qHead; }
uint32_t lastActivity() { return activity; }
void markActivity() { activity = millis(); }

// ---------------------------------------------------------------- encoder
// Gray-code transition table. Index = (prev << 2) | cur, value = +1/-1/0. A
// bounce walks back and forth and cancels itself, which is what the 100 nF at
// each pin cannot do on its own.
static const int8_t ENC_TABLE[16] = {
   0, -1,  1,  0,
   1,  0,  0, -1,
  -1,  0,  0,  1,
   0,  1, -1,  0
};

static volatile int8_t  encSub   = 0;    // quarter-steps within one detent
static volatile int16_t encAccum = 0;
static volatile uint8_t encPrev  = 0;
static bool encInverted = false;

// Reads the GPIO input register directly: both pins are below 32 so one read
// gets both, and nothing in here touches flash.
static void IRAM_ATTR encIsr() {
  uint32_t in = REG_READ(GPIO_IN_REG);
  uint8_t cur = (uint8_t)((((in >> PIN_ENC_A) & 1u) << 1) | ((in >> PIN_ENC_B) & 1u));
  int8_t d = ENC_TABLE[(encPrev << 2) | cur];
  encPrev = cur;
  if (!d) return;
  // Read-modify-write through locals: compound operators on volatiles are
  // deprecated in C++20 and their ordering was never what it looked like.
  int8_t sub = (int8_t)(encSub + d);
  int16_t acc = encAccum;
  if (sub >= 4)       { sub = (int8_t)(sub - 4); acc++; }
  else if (sub <= -4) { sub = (int8_t)(sub + 4); acc--; }
  encSub = sub;
  encAccum = acc;
}

void setEncoderInverted(bool v) { encInverted = v; }

// ---------------------------------------------------------------- switches
constexpr uint32_t DEBOUNCE_MS = 25;   // the 100 nF at each pin does the rest

struct Btn {
  uint8_t  pin;
  uint8_t  evPress;
  uint8_t  evLong;
  bool     raw;          // last level seen
  uint32_t since;        // when it last changed
  bool     down;         // debounced state
  bool     longSent;
  uint32_t tDown;
  bool     quiet;        // held since boot: its release says nothing
};

static Btn btns[3] = {
  { (uint8_t)PIN_SW1, EV_SELECT, EV_SELECT_LONG, false, 0, false, false, 0, false },
  { (uint8_t)PIN_SW2, EV_BACK,   EV_NONE,        false, 0, false, false, 0, false },
  { (uint8_t)PIN_SW3, EV_HOME,   EV_HOME_LONG,   false, 0, false, false, 0, false },
};

static uint32_t lastPoll = 0;

void begin() {
  pinMode(PIN_ENC_A, INPUT_PULLUP);
  pinMode(PIN_ENC_B, INPUT_PULLUP);
  for (auto& b : btns) pinMode(b.pin, INPUT_PULLUP);

  // A key already down here was pressed before the OS existed -- most often
  // switch 3, still held from the long press that woke the device. Take it as
  // down and spent, so letting go delivers nothing, and holding on does not
  // count up to a second long press that sends it straight back to sleep.
  // A key whose 100 nF has not charged yet reads as held too; its first poll
  // lets it go, silently.
  uint32_t t = millis();
  for (auto& b : btns) {
    if (digitalRead(b.pin) == LOW) {
      b.raw = b.down = b.longSent = b.quiet = true;
      b.since = b.tDown = t;
    }
  }

  uint32_t in = REG_READ(GPIO_IN_REG);
  encPrev = (uint8_t)((((in >> PIN_ENC_A) & 1u) << 1) | ((in >> PIN_ENC_B) & 1u));
  attachInterrupt(PIN_ENC_A, encIsr, CHANGE);
  attachInterrupt(PIN_ENC_B, encIsr, CHANGE);

  activity = millis();
}

bool anyButtonDown() {
  for (auto& b : btns) if (b.down) return true;
  return false;
}

bool switchDown(uint8_t i) { return i < 3 && btns[i].down; }

void poll(uint32_t now) {
  // Encoder first, so a turn and a click in the same tick arrive in that order.
  if (encAccum) {
    noInterrupts();
    int16_t d = encAccum;
    encAccum = 0;
    interrupts();
    if (encInverted) d = (int16_t)-d;
    if (d > 8) d = 8; else if (d < -8) d = -8;
    push(EV_ENC, (int8_t)d);
    activity = now;
  }

  if (now - lastPoll < INPUT_POLL_MS) return;
  lastPoll = now;

  for (auto& b : btns) {
    // Debounce on elapsed time, not on a count of polls. A shift register
    // needs N consecutive samples, so it silently demands a longer and longer
    // press as the main loop slows down — an app that blocks for 60 ms on a
    // peripheral read would need the key held for half a second, which looks
    // exactly like the device having locked up. Time is the honest measure.
    bool pressed = (digitalRead(b.pin) == LOW);
    if (pressed != b.raw) { b.raw = pressed; b.since = now; }

    if (b.down != b.raw && (now - b.since) >= DEBOUNCE_MS) {
      b.down = b.raw;
      activity = now;
      if (b.pin == PIN_SW1 && !b.quiet) push(b.down ? EV_SELECT_DOWN : EV_SELECT_UP, 0);
      if (!b.down) b.quiet = false;
      if (b.down) {
        b.longSent = false;
        b.tDown = now;
        // Buttons with no long gesture fire immediately; the other two fire on
        // release, so a long press never also delivers a short one.
        if (b.evLong == EV_NONE) push(b.evPress, 0);
      } else if (b.evLong != EV_NONE && !b.longSent) {
        push(b.evPress, 0);
      }
    } else if (b.down && !b.longSent && b.evLong != EV_NONE &&
               now - b.tDown >= LONG_PRESS_MS) {
      b.longSent = true;
      activity = now;
      push(b.evLong, 0);
    }
  }
}

}  // namespace Input
