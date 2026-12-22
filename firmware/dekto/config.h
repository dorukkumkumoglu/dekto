// config.h — board constants. Mirrors PINOUT.md; change nothing here without changing that.
#pragma once
#include <Arduino.h>

// ---------------------------------------------------------------- pins (GPIO numbers, not Dn)
constexpr int8_t PIN_ENC_A    = 1;    // D0
constexpr int8_t PIN_ENC_B    = 2;    // D1
constexpr int8_t PIN_MIC_WS   = 3;    // D2  strapping pin, safe: mic WS is an input
constexpr int8_t PIN_MIC_SCK  = 43;   // D6  U0TXD: the ROM boot text clocks the mic, harmless (SCK is its input)
constexpr int8_t PIN_MIC_SD   = 5;    // D4
constexpr int8_t PIN_VBAT     = 6;    // D5  ADC1_CH5, 100k/100k divider
constexpr int8_t PIN_BUZZ_P   = 44;   // D7
constexpr int8_t PIN_BUZZ_N   = 4;    // D3  moved off the MTMS back pad 2026-12-19
constexpr int8_t PIN_SW1      = 7;    // D8  select
constexpr int8_t PIN_SW2      = 8;    // D9  back
constexpr int8_t PIN_SW3      = 9;    // D10 home     (EXT1 wake, held)
constexpr int8_t PIN_WAKE     = PIN_SW3;   // hold to sleep, hold to wake
constexpr int8_t PIN_LCD_SCK  = 39;   // MTCK back pad
constexpr int8_t PIN_LCD_MOSI = 40;   // MTDO back pad
constexpr int8_t PIN_LCD_CS   = 41;   // MTDI back pad — ACTIVE HIGH

// ---------------------------------------------------------------- display
constexpr int16_t  SCREEN_W    = 400;
constexpr int16_t  SCREEN_H    = 240;
constexpr uint32_t LCD_SPI_HZ  = 2000000;   // LS027B7DH01 datasheet max

// Layout. There is no menu bar and no window frame: on a 2.7" panel held in
// the hand, chrome is the most expensive thing on screen. Apps own all 400x240
// and the System 1 feel is carried by the type, the patterns and inversion
// instead. Screens that want a heading get a 28 px strip closed with a heavy
// rule; games take the whole panel.
constexpr int16_t TOPBAR_H  = 32;   // 38 until 2026-11-03: made 15% thinner
// The 2x bold line in the bar (14 px of ink), centred above its 2 px rule.
constexpr int16_t TOPBAR_TEXT_Y = (TOPBAR_H - 2 - 14) / 2;
// Every bar, the home screen's included, is closed by the same 2 px rule on
// its last two rows and a dithered shadow under it. Content starts below the
// shadow, so the first row of a list keeps its full height.
constexpr int16_t BAR_SHADOW = 4;
constexpr int16_t CONTENT_Y = TOPBAR_H + BAR_SHADOW;
constexpr int16_t CONTENT_H = SCREEN_H - CONTENT_Y;

// One margin for every screen edge. The home screen and the app headings use
// the same number so the title does not appear to shift when you open an app.
constexpr int16_t PAD_X = 16;

// The bezel sits slightly over the glass, so the outermost columns are not
// reliably visible. Borders, frames and playfield edges stay inside this;
// text uses the wider PAD_X. Nothing load-bearing is drawn outside it.
constexpr int16_t SAFE_X = 8;

// Bottom margin. Anything anchored to the foot of the screen — a hint line, a
// button, a playfield floor — leaves this much clear.
constexpr int16_t PAD_Y = 12;

// Baseline for a scale-1 hint line sitting at the bottom of a screen.
constexpr int16_t HINT_BASE = SCREEN_H - PAD_Y - 8;

// The key bar (ui::keys). The three switches sit under the right three
// quarters of the panel, so their labels go there, one per quarter, over the
// key they name; the left quarter says what the wheel does. Screen content
// stays above KEYS_TOP.
constexpr int16_t KEYS_Y   = SCREEN_H - PAD_Y - 9;   // bold labels
constexpr int16_t KEYS_TOP = KEYS_Y - 15;            // the "hold" line sits above them
constexpr int16_t KEYS_SLIM = KEYS_Y - 5;            // the band when there is no hold line
constexpr int16_t KEY_COL  = SCREEN_W / 4;

// ---------------------------------------------------------------- buzzer
// PKLCS1212E2400-R1 is rated at 2400 Hz; in this case it peaks at 2550 Hz,
// measured with the device's own mic on 2026-12-13 (AI SOUND, two fine sweeps,
// -3 dB from about 2400 to 2700 Hz). Swap to 4000 for the PUI SMTB-1240-S-R
// substitute — melodies are auto-transposed by whole octaves onto this number, so
// this one constant is most of the port; the measured RESPONSE table in
// buzzer.cpp is the rest. See README.md "Substitutions".
constexpr uint16_t BUZZ_RESONANCE_HZ = 2550;
#define BUZZ_DIFFERENTIAL 1   // 0 = drive P only, hold N low (fallback if the matrix trick misbehaves)

// ---------------------------------------------------------------- weather
// Open-Meteo needs no API key, which is the reason it was picked: there is
// nothing here that has to be kept off the device. `timezone=auto` means the
// response also carries the UTC offset, so this pair sets the clock's timezone
// as well as the forecast. Change these two numbers and the device moves.
constexpr float WX_LAT = 41.0082f;      // Istanbul
constexpr float WX_LON = 28.9784f;

// ---------------------------------------------------------------- power / timing
constexpr uint32_t CPU_MHZ            = 80;    // 240 MHz buys nothing here, and 80 is WiFi's floor
constexpr uint32_t BOOST_MHZ          = 240;   // while something needs it: Power::boost()
constexpr uint32_t FLUSH_INTERVAL_MS  = 25;    // coalesce dirty rows, cap panel writes at 40 Hz
// While an animation runs (Display::animate): the panel's clock, the cap on
// its writes and the app's tick, all raised for the frame rate, with the CPU
// at BOOST_MHZ. Measured 2026-12-15 with tools/fps_probe.py. Frames are
// capped at ~60 fps (16 ms): past that nothing looks smoother, the CPU only
// works harder, and VCOM, flipped once a frame, would pass the panel's 60 Hz
// (at 8 ms the settings lists ran at ~110 fps).
constexpr uint32_t ANIM_SPI_HZ        = 8000000;
constexpr uint32_t ANIM_FLUSH_MS      = 16;
constexpr uint32_t ANIM_TICK_MS       = 16;
constexpr uint32_t VCOM_INTERVAL_MS   = 500;   // panel needs VCOM inversion at 1-60 Hz
constexpr uint32_t INPUT_POLL_MS      = 4;
constexpr uint32_t LONG_PRESS_MS      = 600;
constexpr uint32_t WAKE_HOLD_MS       = LONG_PRESS_MS;   // from boot, see Power::confirmWake
constexpr float    VBAT_DIVIDER       = 2.0f;  // 100k/100k - measure yours for better than +/-50 mV
