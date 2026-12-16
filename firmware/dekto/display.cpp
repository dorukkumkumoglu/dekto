#include "display.h"
#include "input.h"
#include "power.h"
#include <SPI.h>
#ifdef ESP_PLATFORM
#include "driver/gpio.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#endif

namespace Display {

uint8_t  fb[SCREEN_H][STRIDE];
uint32_t dirtyBits[DIRTY_WORDS];

// SHARP serial protocol, all bits sent LSB-first:
//   M0 (write) | M1 (VCOM) | M2 (clear), then per line: address, 50 data bytes,
//   8 dummy bits. 16 dummy bits close the transfer. Lines carry their own
//   address, so a partial update needs no contiguity — we ship exactly the
//   dirty set in one CS assertion.
constexpr uint8_t CMD_WRITE = 0x01;
constexpr uint8_t CMD_VCOM  = 0x02;
constexpr uint8_t CMD_CLEAR = 0x04;

constexpr uint16_t LINES_PER_TX = 32;                        // 1666-byte scratch
static uint8_t  txbuf[2 + LINES_PER_TX * (1 + STRIDE + 1)];

static uint8_t  vcom      = 0;
static bool     inverted_ = false;
static uint32_t lastWrite = 0;
static uint32_t lastFlush = 0;

// Logical pixels last sent to the panel. If PSRAM is unavailable, fall
// back to the original dirty rows without using the internal heap.
using Row = uint8_t[STRIDE];
static Row* sent = nullptr;
static uint32_t known[DIRTY_WORDS];

static uint32_t sclkHz = LCD_SPI_HZ;

void setSpiHz(uint32_t hz) { sclkHz = hz ? hz : LCD_SPI_HZ; }
static uint32_t flushMs = FLUSH_INTERVAL_MS;
static bool animOn = false;
static bool animOc = true;
static uint32_t animMs = ANIM_FLUSH_MS;
static void applyAnim() {
  sclkHz = animOn && animOc ? ANIM_SPI_HZ : LCD_SPI_HZ;
  flushMs = animOn && animOc ? animMs : FLUSH_INTERVAL_MS;
}
void animate(bool on) {
  if (on == animOn) return;
  animOn = on;
  Power::boost(on);
  applyAnim();
}
void setAnimPerf(bool overclock, uint32_t frameMs) {
  animOc = overclock;
  animMs = frameMs;
  applyAnim();
}
uint32_t animTickMs() { return animOc ? animMs : FLUSH_INTERVAL_MS; }
bool animating() { return animOn; }
uint32_t spiHz() { return sclkHz; }

static inline SPISettings spiCfg() {
  return SPISettings(sclkHz, LSBFIRST, SPI_MODE0);
}

// CS is ACTIVE HIGH on this panel (printed on the back of Adafruit 4694).
static inline void csOn()  { digitalWrite(PIN_LCD_CS, HIGH); delayMicroseconds(3); }
static inline void csOff() { delayMicroseconds(3); digitalWrite(PIN_LCD_CS, LOW); }

static void sendCmd(uint8_t cmd) {
  uint8_t pkt[2] = { (uint8_t)(cmd | vcom), 0x00 };
  SPI.beginTransaction(spiCfg());
  csOn();
  SPI.writeBytes(pkt, 2);
  csOff();
  SPI.endTransaction();
}

// ---------------------------------------------------------------- power-on blank
// A memory LCD comes up holding whatever its pixel latches settled to, which
// is noise, and the Adafruit breakout ties DISP high, so that noise is on the
// glass from the moment the power switch closes until the first CLEAR. The
// datasheet's answer is to hold DISP low until the memory is cleared; DISP has
// no GPIO here (all fifteen are spoken for), so the only lever is how soon the
// CLEAR goes out.
//
// begin() runs inside setup(), after the bootloader, app start-up, NVS, USB
// and the radio shutdown in setup() itself. This runs as a static constructor
// instead, before app_main(): the earliest point a sketch can reach. It cannot
// use the SPI driver (no FreeRTOS yet), so it bit-bangs the two-byte command
// on the three pins. That is all it does; begin() still sets the bus up and
// clears again, which also re-syncs VCOM. On a wake from deep sleep the panel
// was already cleared on the way down, so this is a no-op there.
//
// What remains is the ROM and the second-stage bootloader hashing the image,
// which run before any of our code exists.
#ifdef ESP_PLATFORM
static void bangByte(uint8_t b) {
  for (uint8_t i = 0; i < 8; i++, b >>= 1) {           // LSB first, mode 0
    gpio_set_level((gpio_num_t)PIN_LCD_MOSI, b & 1);
    esp_rom_delay_us(1);
    gpio_set_level((gpio_num_t)PIN_LCD_SCK, 1);
    esp_rom_delay_us(1);
    gpio_set_level((gpio_num_t)PIN_LCD_SCK, 0);
  }
}

__attribute__((constructor(101))) static void blankAtPowerOn() {
  // CS first and low, so nothing clocked while the other two settle is heard.
  const gpio_num_t pins[3] = { (gpio_num_t)PIN_LCD_CS, (gpio_num_t)PIN_LCD_SCK,
                               (gpio_num_t)PIN_LCD_MOSI };
  for (gpio_num_t p : pins) {
    esp_rom_gpio_pad_select_gpio(p);
    gpio_set_level(p, 0);
    gpio_set_direction(p, GPIO_MODE_OUTPUT);
  }
  gpio_set_level((gpio_num_t)PIN_LCD_CS, 1);           // active high
  esp_rom_delay_us(3);
  bangByte(CMD_CLEAR);                                 // VCOM bit 0, as `vcom` starts
  bangByte(0x00);
  esp_rom_delay_us(1);
  gpio_set_level((gpio_num_t)PIN_LCD_CS, 0);
}
#endif

void begin() {
  if (!sent) {
#ifdef ESP_PLATFORM
    sent = static_cast<Row*>(ps_malloc(sizeof(fb)));
#else
    sent = static_cast<Row*>(malloc(sizeof(fb)));
#endif
  }
  pinMode(PIN_LCD_CS, OUTPUT);
  digitalWrite(PIN_LCD_CS, LOW);
  // Default SPI pins are D8/D9/D10 — those are the switches. MISO is -1: the
  // panel is write-only, so a successful begin() proves nothing about wiring.
  SPI.begin(PIN_LCD_SCK, -1, PIN_LCD_MOSI, -1);

  memset(fb, 0xFF, sizeof(fb));   // 0xFF = white
  memset(dirtyBits, 0, sizeof(dirtyBits));
  clearPanel();
}

void setInverted(bool v) {
  if (v == inverted_) return;
  inverted_ = v;
  memset(known, 0, sizeof(known));
  markAll();
}
bool inverted() { return inverted_; }

void clearPanel() {
  vcom ^= CMD_VCOM;
  sendCmd(CMD_CLEAR);
  memset(known, 0, sizeof(known));
  memset(fb, 0xFF, sizeof(fb));
  memset(dirtyBits, 0, sizeof(dirtyBits));
  lastWrite = millis();
}

// The last STAT_N panel writes, for printStats().
constexpr uint8_t STAT_N = 96;
struct Stat { uint32_t at, us; uint16_t lines; uint32_t hz; };
static Stat stats[STAT_N];
static uint16_t statCount = 0;

void printStats() {
  const uint16_t n = statCount < STAT_N ? statCount : STAT_N;
  Serial.printf("FPS frames=%u kept=%u\n", statCount, n);
  const uint16_t first = statCount < STAT_N ? 0 : statCount % STAT_N;
  uint32_t prev = 0;
  for (uint16_t k = 0; k < n; k++) {
    const Stat& s = stats[(first + k) % STAT_N];
    Serial.printf("F %lu %lu %u %lu %lu\n", (unsigned long)s.at, (unsigned long)s.us, s.lines,
                  (unsigned long)(k ? s.at - prev : 0), (unsigned long)s.hz);
    prev = s.at;
  }
  Serial.println("FPS END");
  statCount = 0;
}

void flushNow() {
  static uint8_t lines[SCREEN_H];
  uint16_t count = 0;

  for (uint8_t w = 0; w < DIRTY_WORDS; w++) {
    uint32_t bits = dirtyBits[w];
    while (bits) {
      uint8_t b = __builtin_ctz(bits);
      bits &= bits - 1;
      uint16_t y = (uint16_t)((w << 5) + b);
      if (y >= SCREEN_H) continue;
      if (sent && (known[w] & (1u << b)) && !memcmp(sent[y], fb[y], STRIDE)) continue;
      lines[count++] = (uint8_t)y;
    }
  }
  memset(dirtyBits, 0, sizeof(dirtyBits));
  if (!count) return;

  const uint32_t started = millis();
  const uint32_t startedUs = micros();
  vcom ^= CMD_VCOM;   // one inversion per frame is enough at any sane frame rate

  SPI.beginTransaction(spiCfg());
  for (uint16_t i = 0; i < count;) {
    uint16_t n = count - i;
    if (n > LINES_PER_TX) n = LINES_PER_TX;

    uint16_t p = 0;
    txbuf[p++] = CMD_WRITE | vcom;
    for (uint16_t k = 0; k < n; k++) {
      uint8_t y = lines[i + k];
      txbuf[p++] = (uint8_t)(y + 1);              // panel lines are 1-based
      const uint8_t* src = fb[y];
      if (sent) {
        memcpy(sent[y], src, STRIDE);
        known[y >> 5] |= 1u << (y & 31);
      }
      if (inverted_) {
        for (uint16_t j = 0; j < STRIDE; j++) txbuf[p + j] = (uint8_t)~src[j];
      } else {
        memcpy(&txbuf[p], src, STRIDE);
      }
      p += STRIDE;
      txbuf[p++] = 0x00;                          // 8 dummy bits close the line
    }
    txbuf[p++] = 0x00;                            // 16 total close the transfer

    csOn();
    SPI.writeBytes(txbuf, p);
    csOff();
    // A full frame takes about 50 ms at 2 MHz. Sampling after each 32-line
    // chunk keeps debounce and short taps alive while SPI is busy. This only
    // queues input; app dispatch stays outside the display transaction.
    Input::poll(millis());
    i += n;
  }
  SPI.endTransaction();

  stats[statCount % STAT_N] = { startedUs, micros() - startedUs, count, sclkHz };
  statCount++;
  lastWrite = millis();
  lastFlush = started; // Cap frame starts, without adding an idle gap after a long transfer.
}

void flush(uint32_t now) {
  if (now - lastFlush < flushMs) return;   // coalesce; dirt keeps
  flushNow();
  // flushNow records its actual start; do not overwrite it with the caller's timestamp.
}

// EXTMD is pulled low on the breakout, so VCOM inversion is software's job. If
// nothing has drawn for a while the panel still needs the toggle or the liquid
// crystal takes a DC bias. Two bytes, ~10 us.
void keepAlive(uint32_t now) {
  if (now - lastWrite < VCOM_INTERVAL_MS) return;
  vcom ^= CMD_VCOM;
  sendCmd(0x00);
  lastWrite = now;
}

}  // namespace Display
