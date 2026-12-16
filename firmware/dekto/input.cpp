#include "input.h"
#include "soc/soc.h"
#include "soc/gpio_reg.h"
#include "encoder.h"
#include <stdarg.h>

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

void inject(uint8_t type, int8_t v) { push(type, v); markActivity(); }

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
// The decoding is in encoder.h: it counts a click when the wheel lands back
// on its detent, so a lost edge can no longer put it out of step for good.
// `enc` belongs to the interrupt; poll() reads it with interrupts off.
static Enc::State enc;
static volatile int16_t encAccum = 0;
static bool encInverted = false;

static inline __attribute__((always_inline)) uint8_t encPins() {
  uint32_t in = REG_READ(GPIO_IN_REG);   // both pins below 32: one read gets both
  return (uint8_t)((((in >> PIN_ENC_A) & 1u) << 1) | ((in >> PIN_ENC_B) & 1u));
}

// Nothing in here touches flash: the register read, then encoder.h inlined.
static void IRAM_ATTR encIsr() {
  int8_t c = Enc::step(enc, encPins());
  if (c) encAccum = (int16_t)(encAccum + c);
}

// Where the wheel rests is learned from where it sits still; see encoder.h.
constexpr uint32_t ENC_STILL_MS = 300;
static Enc::RestVote restVote;
static uint8_t  stillState = 0xFF;
static uint32_t stillSince = 0;
static bool     stillVoted = false;

// ---------------------------------------------------------------- trace
// "AI KEYS WATCH": every raw switch edge and every click, as it happens, so
// a key that misses can be told apart from a key that never closed.
static void (*traceFn)(const char*) = nullptr;
void setTrace(void (*fn)(const char*)) { traceFn = fn; }

static void trace(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void trace(const char* fmt, ...) {
  if (!traceFn) return;
  char buf[96];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  traceFn(buf);
}

void setEncoderInverted(bool v) { encInverted = v; }

// ---------------------------------------------------------------- switches
// A press counts after 10 ms closed, a release after 25 ms open. The keys
// have no capacitors, so every bounce reaches the pin; each one restarts the
// wait, which only delays a clean press by the few ms the bounce lasts. The
// old 25 ms for the press too meant a contact that chatters under the finger
// (a worn or dirty switch, a loose wire) could go a whole press without ever
// staying closed that long, and the press was lost. Release keeps 25 ms so
// one press never arrives twice.
constexpr uint32_t PRESS_DEBOUNCE_MS   = 10;
constexpr uint32_t RELEASE_DEBOUNCE_MS = 25;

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
  // A pin whose pull-up has not settled yet reads as held too; its first poll
  // lets it go, silently.
  uint32_t t = millis();
  for (auto& b : btns) {
    if (digitalRead(b.pin) == LOW) {
      b.raw = b.down = b.longSent = b.quiet = true;
      b.since = b.tDown = t;
    }
  }

  // The wheel is almost certainly on a detent at boot: a head start for it.
  enc.prev = encPins();
  restVote.add(enc.prev, 3);
  enc.rest = restVote.rest();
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
    trace("ENC %+d  t=%lu", d, (unsigned long)now);
    if (encInverted) d = (int16_t)-d;
    if (d > 8) d = 8; else if (d < -8) d = -8;
    push(EV_ENC, (int8_t)d);
    activity = now;
  }

  if (now - lastPoll < INPUT_POLL_MS) return;
  lastPoll = now;

  // The wheel sitting still: one vote for that state as the rest, per stop.
  uint8_t pins = encPins();
  if (pins != stillState) { stillState = pins; stillSince = now; stillVoted = false; }
  else if (!stillVoted && now - stillSince >= ENC_STILL_MS) {
    stillVoted = true;
    restVote.add(pins);
    uint8_t r = restVote.rest();
    noInterrupts();
    bool moved = (r != enc.rest);
    if (moved) { enc.rest = r; if (enc.prev == r) enc.sub = 0; }
    uint16_t edges = enc.edges, jumps = enc.jumps;
    int8_t sub = enc.sub;
    interrupts();
    if (moved) trace("ENC rest is now %u%u", (unsigned)(r >> 1), (unsigned)(r & 1));
    trace("ENC still at %u%u  sub=%d edges=%u jumps=%u", (unsigned)(pins >> 1), (unsigned)(pins & 1),
          sub, (unsigned)edges, (unsigned)jumps);
  }

  for (auto& b : btns) {
    // Debounce on elapsed time, not on a count of polls. A shift register
    // needs N consecutive samples, so it silently demands a longer and longer
    // press as the main loop slows down — an app that blocks for 60 ms on a
    // peripheral read would need the key held for half a second, which looks
    // exactly like the device having locked up. Time is the honest measure.
    bool pressed = (digitalRead(b.pin) == LOW);
    if (pressed != b.raw) {
      trace("SW%d raw %s after %lu ms  t=%lu", (int)(&b - btns) + 1, pressed ? "closed" : "open",
            (unsigned long)(now - b.since), (unsigned long)now);
      b.raw = pressed; b.since = now;
    }

    if (b.down != b.raw && (now - b.since) >= (b.raw ? PRESS_DEBOUNCE_MS : RELEASE_DEBOUNCE_MS)) {
      b.down = b.raw;
      trace("SW%d %s", (int)(&b - btns) + 1, b.down ? "DOWN" : "UP");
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
