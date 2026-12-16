// input.h - encoder (interrupt, quadrature, see encoder.h) + three switches (polled, debounced).
#pragma once
#include "config.h"

enum EventType : uint8_t {
  EV_NONE = 0,
  EV_ENC,          // v = detents, signed
  EV_SELECT,       // switch 1
  EV_SELECT_LONG,
  EV_BACK,         // switch 2
  EV_HOME,         // switch 3
  EV_HOME_LONG,    // hold switch 3 = sleep now
  EV_SELECT_DOWN,  // debounced edges for push-to-talk; old gestures unchanged
  EV_SELECT_UP,
};

struct Event {
  uint8_t type;
  int8_t  v;
};

namespace Input {

void begin();
void poll(uint32_t now);            // debounce + drain the encoder into the queue
bool pop(Event& out);
void inject(uint8_t type, int8_t v);  // as if pressed: the serial test hooks (AI EV)
void flushQueue();
bool anyButtonDown();
bool switchDown(uint8_t i);         // 0..2 = switch 1..3, debounced, for apps that need held state
uint32_t lastActivity();
void markActivity();              // a bounded foreground operation is still active
void setEncoderInverted(bool v);
void setTrace(void (*fn)(const char*));   // nullptr = off; lines without newline

}  // namespace Input
