// app_sound.cpp — microphone visualiser, and the tool for answering "is the
// INMP441 actually wired up". A live waveform is the honest test: a level bar
// can sit at zero for a dozen reasons, but a trace that moves when you speak
// proves clock, data and slot are all right at once.
//
// Wheel changes gain, switch 1 freezes the trace so you can look at it. The
// raw peak count is on screen because that number distinguishes the three
// failure modes: dead flat zero is no data at all, a stuck rail is a wiring
// fault, and a small but non-zero wiggle is a working mic in a quiet room.
//
// Like Assistant, it touches I2S only while active. It claims it on entry and
// gives it back on exit rather than leaving it running for the other eight.
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "power.h"
#include "buzzer.h"
#include "mic_samples.h"
#include "driver/i2s_std.h"

namespace {

constexpr uint32_t RATE   = 16000;
constexpr int16_t  PLOT_X = SAFE_X + 2;
constexpr uint16_t NSAMP  = SCREEN_W - 2 * (SAFE_X + 2);   // one sample per column
constexpr int16_t  SCOPE_Y = CONTENT_Y + 6;
inline int16_t scopeH() { return 96 + ui::extraHeight(); }      // leaves the key bar its band
inline int16_t mid() { return SCOPE_Y + scopeH() / 2; }
inline int16_t barY() { return SCOPE_Y + scopeH() + 12; }
constexpr int16_t  BAR_H   = 26;
inline int16_t textY() { return barY() + BAR_H + 8; }

i2s_chan_handle_t rx = nullptr;
int32_t  raw[NSAMP];
uint8_t  gain = 3;            // 1..7, a power-of-two shift
bool     frozen;
bool     failed;
bool     silentShown;
uint16_t dryReads;            // consecutive reads that returned nothing
uint32_t peakRaw, peakShown;
uint8_t  levelPct, peakPct;
uint32_t peakAt;

void drawChrome() {
  // No frame round the scope (2026-12-12): the trace and its dotted zero line
  // are the whole graph.
  for (int16_t x = PLOT_X; x < PLOT_X + NSAMP; x += 6) gfx::pixel(x, mid(), gfx::BLACK);
  gfx::rect(PAD_X, barY(), SCREEN_W - 2 * PAD_X, BAR_H, gfx::BLACK);
  gfx::rect(PAD_X + 1, barY() + 1, SCREEN_W - 2 * PAD_X - 2, BAR_H - 2, gfx::BLACK);
}

void drawBar() {
  int16_t iw = SCREEN_W - 2 * PAD_X - 6;
  int16_t fill = (int16_t)(iw * levelPct / 100);
  gfx::fillRect(PAD_X + 3, barY() + 3, fill, BAR_H - 6, gfx::BLACK);
  gfx::fillRect(PAD_X + 3 + fill, barY() + 3, iw - fill, BAR_H - 6, gfx::WHITE);
  int16_t pk = (int16_t)(iw * peakPct / 100);
  if (pk > 2) gfx::fillRect(PAD_X + 1 + pk, barY() + 3, 3, BAR_H - 6, gfx::BLACK);
}

void drawReadout() {
  char buf[48];
  gfx::fillRect(0, textY(), SCREEN_W, 20, gfx::WHITE);
  snprintf(buf, sizeof(buf), "Peak %lu", (unsigned long)peakShown);
  gfx::textB(PAD_X, textY(), buf, 2, gfx::BLACK);
  snprintf(buf, sizeof(buf), "x%u%s", (unsigned)(1u << (gain - 1)), frozen ? "  HOLD" : "");
  gfx::textB(SCREEN_W - PAD_X - gfx::textBW(buf, 2), textY(), buf, 2, gfx::BLACK);
}

// Erase the band and draw the trace in a 3 px pen. The band is all the
// trace ever dirties, so the panel write stays the scope's rows only.
constexpr int16_t PEN = 3;
void drawTrace() {
  int16_t half = scopeH() / 2 - 2;
  int16_t prev = mid();
  gfx::fillRect(PLOT_X - PEN / 2, SCOPE_Y, NSAMP + PEN, scopeH(), gfx::WHITE);
  for (int16_t i = 0; i < (int16_t)NSAMP; i++) {
    int32_t s = raw[i];                 // 24-bit left-justified in 32
    int32_t v = (s * (1 << (gain - 1))) >> 6;
    if (v > half) v = half;
    if (v < -half) v = -half;
    int16_t y = (int16_t)(mid() - v);
    int16_t x = PLOT_X + i;

    if (i == 0) prev = y;
    int16_t a = (y < prev) ? y : prev;
    int16_t b = (y < prev) ? prev : y;
    // Connect the dots, the pen centred on the column and on both ends.
    gfx::fillRect(x - PEN / 2, a - PEN / 2, PEN, (int16_t)(b - a + PEN), gfx::BLACK);
    prev = y;
  }
}

bool capture() {
  size_t got = 0;
  // Never block the main loop waiting on a peripheral that may not be there.
  // A zero timeout takes whatever the DMA already holds and returns; the
  // channel buffers ~64 ms, comfortably more than one 66 ms frame, so a
  // working mic still fills the trace. ESP_ERR_TIMEOUT here means "partial",
  // not "failed" — bytes_read is valid either way.
  i2s_channel_read(rx, raw, sizeof(raw), &got, 0);
  uint16_t n = (uint16_t)(got / sizeof(int32_t));
  if (n < 32) { if (dryReads < 60000) dryReads++; return false; }
  dryReads = 0;

  MicSamples::center(raw, n);

  uint64_t acc = 0;
  peakRaw = 0;
  for (uint16_t i = 0; i < n; i++) {
    int32_t s = raw[i]; // centered counts stay wide; no signed left shift
    uint32_t a = (uint32_t)(s < 0 ? -s : s);
    if (a > peakRaw) peakRaw = a;
    acc += (uint64_t)((int64_t)s * s);
  }
  for (uint16_t i = n; i < NSAMP; i++) raw[i] = 0;

  uint32_t rms = (uint32_t)sqrt((double)(acc / n));
  if (rms < 1) rms = 1;
  float db = 20.0f * log10f((float)rms / 32768.0f);
  if (db < -78.0f) db = -78.0f;
  if (db > 0.0f) db = 0.0f;
  levelPct = (uint8_t)((db + 78.0f) * 100.0f / 78.0f);
  return true;
}

void enter() {
  gfx::clear(gfx::WHITE);
  ui::topBar("Microphone test");
  drawChrome();
  drawBar();

  gain = 3;
  frozen = false;
  failed = false;
  silentShown = false;
  dryReads = 0;
  peakRaw = peakShown = 0;
  levelPct = peakPct = 0;
  memset(raw, 0, sizeof(raw));

  // A panel write is ~165 mA of SPI on the rail the mic's front end shares,
  // and the ADC lies while it happens — hold the fuel gauge off for the app.
  Power::suppress(true);

  i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
  cc.dma_desc_num = 4;
  cc.dma_frame_num = 256;
  if (i2s_new_channel(&cc, nullptr, &rx) != ESP_OK) { failed = true; rx = nullptr; }

  if (!failed) {
    i2s_std_config_t sc = {};
    sc.clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(RATE);
    sc.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                     I2S_SLOT_MODE_MONO);
    sc.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;    // matches L/R tied to GND
    sc.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    sc.gpio_cfg.bclk = (gpio_num_t)PIN_MIC_SCK;
    sc.gpio_cfg.ws   = (gpio_num_t)PIN_MIC_WS;
    sc.gpio_cfg.dout = I2S_GPIO_UNUSED;
    sc.gpio_cfg.din  = (gpio_num_t)PIN_MIC_SD;
    if (i2s_channel_init_std_mode(rx, &sc) != ESP_OK ||
        i2s_channel_enable(rx) != ESP_OK) {
      failed = true;
    }
  }

  drawReadout();
  if (failed) {
    gfx::textBCenter(SCREEN_W / 2, mid() - 8, " I2S would not start ", 2,
                     gfx::BLACK, gfx::WHITE);
  } else {
    ui::keys("Hold trace", "Back", "Desktop");
  }
}

void leave() {
  if (rx) {
    i2s_channel_disable(rx);
    i2s_del_channel(rx);
    rx = nullptr;
  }
  Power::suppress(false);
}

bool event(const Event& e) {
  switch (e.type) {
    case EV_ENC: {
      int16_t g = gain + e.v;
      if (g < 1) g = 1;
      if (g > 7) g = 7;
      if ((uint8_t)g != gain) {
        gain = (uint8_t)g;
        Buzzer::sfx(SFX_TICK);
        if (frozen) drawTrace();
        drawReadout();
      }
      return true;
    }
    case EV_SELECT:
      frozen = !frozen;
      Buzzer::sfx(SFX_SELECT);
      drawReadout();
      return true;
    default:
      return false;
  }
}

void tick(uint32_t now) {
  if (failed || !rx || frozen) return;

  if (!capture()) {
    // Say so rather than just sitting there. Two seconds of nothing means the
    // mic is not clocking data back, which is a wiring answer, not a quiet room.
    if (dryReads > 30 && !silentShown) {
      silentShown = true;
      gfx::textBCenter(SCREEN_W / 2, mid() - 8, " No data from the mic ", 2,
                       gfx::BLACK, gfx::WHITE);
    }
    return;
  }
  if (silentShown) { silentShown = false; }

  drawTrace();
  drawBar();

  if (levelPct > peakPct) { peakPct = levelPct; peakAt = now; }
  else if (now - peakAt > 1500 && peakPct > levelPct) peakPct--;

  // The readout only repaints when the number visibly moves — at 15 Hz an
  // unfiltered peak count is unreadable anyway.
  if (peakRaw > peakShown || now - peakAt > 700) {
    peakShown = peakRaw;
    drawReadout();
  }
}

}  // namespace

const App app_sound = { "Microphone test", iconSound, enter, leave, event, tick, 66,
    nullptr, nullptr, APP_SLIDES };
