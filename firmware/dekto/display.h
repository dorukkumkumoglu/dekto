// display.h — SHARP LS027B7DH01 driver with per-line dirty tracking.
//
// Why not Adafruit_SharpMem: its refresh() always ships all 240 lines. That is
// 12482 bytes at 2 MHz = 50 ms of SPI and ~165 mA every frame, whatever changed.
// Draw calls mark candidate rows. With PSRAM, flush() compares them with
// the last panel contents and transmits only rows whose pixels changed.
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
// An animation is running: the CPU boosted, the panel at ANIM_SPI_HZ with
// writes as often as ANIM_FLUSH_MS, the app ticked every ANIM_TICK_MS (the
// OS asks animating()). One switch, not counted: on and off as often as it
// likes. The Clock's ways in and slides and Weather's slide run under it
// (2026-12-15).
void animate(bool on);
bool animating();
// Settings > Performance: animations with the panel overclocked to
// ANIM_SPI_HZ and frames capped at `frameMs` (0: no cap), or at the rated
// LCD_SPI_HZ with the ordinary FLUSH_INTERVAL_MS cap. Applied at once if
// an animation is running.
void setAnimPerf(bool overclock, uint32_t frameMs);
uint32_t animTickMs();             // the app's tick while one runs
// Frame timing, for "AI FPS": every panel write since the last call, its
// start, its SPI time and its rows, printed and cleared.
void printStats();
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
