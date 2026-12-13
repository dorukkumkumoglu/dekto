// os.h — the whole operating system: a stack of screens, an event queue and a
// tick. One foreground screen; Assistant uses a worker for HTTPS. One app draws at a time
// because one screen exists.
#pragma once
#include "config.h"
#include "input.h"

// Draws the app's icon at (x,y) with `s` pixels per unit on its own 32x32
// grid — the System 1 icon size, scaled up rather than redrawn. Selection
// inverts the tile rather than recolouring the art, exactly as the Finder did,
// which is why an icon never needs to know it is selected.
typedef void (*IconFn)(int16_t x, int16_t y, int16_t s);

struct App {
  const char* name;
  IconFn      icon;
  void      (*enter)();                  // draw yourself; the screen is blank
  void      (*leave)();                  // release anything you claimed
  bool      (*event)(const Event& e);    // true = consumed, kernel keeps out
  void      (*tick)(uint32_t now);       // every `period` ms; null for none
  uint16_t    period;
};

namespace OS {

void begin();
void loop();

void open(const App* a);
void back();
void home();
// Opens `a` over the current screen even when the stack is full: the alarm.
void interrupt(const App* a);
uint8_t depth();

}  // namespace OS
