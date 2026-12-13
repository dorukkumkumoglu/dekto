// display.h — SHARP LS027B7DH01 driver with per-line dirty tracking.
//
// Why not Adafruit_SharpMem: its refresh() always ships all 240 lines. That is
// 12482 bytes at 2 MHz = 50 ms of SPI and ~165 mA every frame, whatever changed.
// Here every draw call marks the rows it touched and flush() ships only those,
// so a moving snake head costs ~20 lines (1 ms) instead of 240.
#pragma once
#include "config.h"

namespace Display {

constexpr uint16_t STRIDE = SCREEN_W / 8;      // 50 bytes per line

// Round up: 240 rows need 8 words, and 240/32 truncates to 7. Getting this
// wrong leaves the last 16 rows permanently unmarkable — a dead strip across
// the bottom of the panel — while markRows() writes off the end of the array.
constexpr uint8_t DIRTY_WORDS = (SCREEN_H + 31) / 32;

// Panel-native framebuffer: bit set = white, bit clear = black, LSB = leftmost
// pixel. Stored exactly as the wire wants it so flush() is a memcpy, not a
// transform. 12000 bytes, statically allocated, the only large buffer in the OS.
extern uint8_t  fb[SCREEN_H][STRIDE];
extern uint32_t dirtyBits[DIRTY_WORDS];

void begin();
void flush(uint32_t now);        // rate-limited; ships dirty lines only
void flushNow();                 // ignore the rate limit (splash, sleep)
void keepAlive(uint32_t now);    // standalone VCOM toggle when nothing is drawing
void clearPanel();               // hardware clear-all, used on the way into sleep
void setInverted(bool v);        // applied during transmit — costs nothing
// SCLK for panel writes. 0 restores LCD_SPI_HZ. For an app that has been
// checked at a faster clock on this panel; the OS itself stays at the default.
void setSpiHz(uint32_t hz);
uint32_t spiHz();
bool inverted();

inline void markRows(int16_t y0, int16_t y1) {
  if (y1 < 0 || y0 >= SCREEN_H) return;
  if (y0 < 0) y0 = 0;
  if (y1 >= SCREEN_H) y1 = SCREEN_H - 1;
  for (int16_t y = y0; y <= y1; y++) dirtyBits[y >> 5] |= (1u << (y & 31));
}

inline void markAll() {
  for (uint8_t i = 0; i < DIRTY_WORDS; i++) dirtyBits[i] = 0xFFFFFFFFu;
}

}  // namespace Display
