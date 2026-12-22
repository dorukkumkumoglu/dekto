#include "power.h"
#include "display.h"
#include "input.h"
#include "buzzer.h"
#include "assistant.h"
#include "settings.h"
#include "ring.h"
#include "wallclock.h"
#include "battlog.h"
#include "esp_sleep.h"
#include "driver/rtc_io.h"

namespace Power {

static float    vbat = 4.0f;
static uint8_t  soc = 100;
static float    socF = 100;                     // the same, unrounded, for the log
constexpr float VBAT_NO_CELL = 2.5f;            // a protected LiPo is cut off well before this
static RTC_DATA_ATTR BattLog::Log rtcLog = {};
static uint8_t  holds = 0;
static uint16_t idleSec = 120;

static uint32_t tNextBatt = 0;

static void readBattery();
static void logBattery(bool slept);
static void deepSleep(int32_t wakeIn);

// Clock::monoMs() the sleep timer was set to go off at; 0 for none. Read on
// the way back up to tell an early or bumped wake from the real one.
static RTC_DATA_ATTR uint64_t rtcWakeAt = 0;

// Seconds still to go to the wake that was armed, -1 for none.
static int32_t armedLeft() {
  if (!rtcWakeAt) return -1;
  uint64_t now = Clock::monoMs();
  return now >= rtcWakeAt ? 0 : (int32_t)((rtcWakeAt - now + 999) / 1000);
}

void begin() {
  analogSetPinAttenuation(PIN_VBAT, ADC_11db);   // ~0-3.1 V; 2.1 V max fits
  tNextBatt = 0;

  // Read once, now, before anything can claim the gauge. Otherwise the first
  // ten seconds report the initialiser -- 4.0 V and 100% -- and with auto-join
  // bringing the radio up during setup() there may be no quiet moment later.
  readBattery();
  vbat = 0.0f;                 // discard the IIR seed; take the next as truth
  readBattery();
  esp_sleep_wakeup_cause_t why = esp_sleep_get_wakeup_cause();
  logBattery(why == ESP_SLEEP_WAKEUP_EXT1 || why == ESP_SLEEP_WAKEUP_TIMER);
}

void suppress(bool v) {
  if (v) { if (holds < 255) holds++; }
  else if (holds)  holds--;
}
void setIdleTimeout(uint16_t s) { idleSec = s; }

static uint8_t boosts = 0;
static uint32_t boostMhz = BOOST_MHZ;
void setBoostMhz(uint32_t mhz) {
  if (mhz == boostMhz) return;
  boostMhz = mhz;
  if (boosts) setCpuFrequencyMhz(boostMhz);
}
void boost(bool v) {
  if (v) { if (boosts++ == 0) setCpuFrequencyMhz(boostMhz); }
  else if (boosts && --boosts == 0) setCpuFrequencyMhz(CPU_MHZ);
}

float   volts()    { return vbat; }
uint8_t percent()  { return soc; }

// A LiPo's discharge curve is flat through the middle. Interpolating 3.4-4.2 V
// linearly reads 50% when the cell is nearly full and again when it is nearly
// empty; this is the piecewise curve from README.md.
static float socFromVolts(float v) {
  struct P { float v; uint8_t p; };
  static const P k[] = {
    {4.20f,100},{4.00f,75},{3.87f,50},{3.75f,30},
    {3.70f,20},{3.60f,10},{3.40f,0}
  };
  if (v >= k[0].v) return 100;
  for (uint8_t i = 1; i < sizeof(k)/sizeof(k[0]); i++) {
    if (v >= k[i].v) {
      float t = (v - k[i].v) / (k[i-1].v - k[i].v);
      return (k[i].p + t * (k[i-1].p - k[i].p));
    }
  }
  return 0;
}

static void readBattery() {
  uint32_t acc = 0;
  for (uint8_t i = 0; i < 16; i++) acc += analogReadMilliVolts(PIN_VBAT);
  float v = (acc / 16) * VBAT_DIVIDER / 1000.0f;
  vbat = (vbat > 0.1f) ? (vbat * 3.0f + v) * 0.25f : v;   // light IIR once seeded
  socF = socFromVolts(vbat);
  soc = (uint8_t)socF;   // reads high while USB is charging: nothing senses it
}

static void logBattery(bool slept) {
  if (vbat > VBAT_NO_CELL) BattLog::add(rtcLog, socF, Clock::monoMs(), slept);
}

void useText(char* out, size_t cap) {
  float h = BattLog::perHour(rtcLog);
  if (h < 0) snprintf(out, cap, "Measuring");
  else       snprintf(out, cap, "%.1f%% an hour", h);
}

void tick(uint32_t now) {
  if (!holds && (int32_t)(now - tNextBatt) >= 0) {
    tNextBatt = now + 10000;
    readBattery();
    logBattery(false);
  }

  if (idleSec && (now - Input::lastActivity()) > (uint32_t)idleSec * 1000UL) {
    sleepNow();
  }
}

static void (*sleepHook)() = nullptr;
void onSleep(void (*fn)()) { sleepHook = fn; }

void sleepNow() {
  if (sleepHook) { void (*fn)() = sleepHook; sleepHook = nullptr; fn(); }
  settingsSaveNow(); // Flush deferred settings/high scores before RAM is lost.
  Assistant::cancel(); // stop I2S and discard any in-flight answer before reboot
  Buzzer::stop();

  // Wait for every switch to come up first. Sleeping with the wake key still
  // held means EXT1 sees a low the instant it arms, and the device wakes
  // straight back up — which looks exactly like a reset loop.
  uint32_t t0 = millis();
  while (Input::anyButtonDown() && millis() - t0 < 3000) {
    Input::poll(millis());
    delay(5);
  }
  Input::flushQueue();
  logBattery(false);   // the last reading, up to now: what follows is sleep

  // EXTMD is pulled low on the breakout, so VCOM inversion is software's job
  // and a sleeping MCU cannot send it. Clear the panel: nothing held, nothing
  // to bias. See README.md open item 2 for the hardware-VCOM alternative.
  Display::clearPanel();
  delay(20);

  deepSleep(Ring::secondsToWake());
}

// The tail of sleepNow(), and the whole of going back down after a wake that
// turned out to be a bump: by then the panel is already blank and nothing
// else has started. `wakeIn` (seconds, -1 for none) also arms the sleep timer,
// for the alarm, the timer or a reminder (ring.h).
static void deepSleep(int32_t wakeIn) {
  pinMode(PIN_LCD_CS, INPUT);        // 100k pulldown holds it, not the pad

  // The digital pull-up that pinMode(INPUT_PULLUP) set belongs to the IO_MUX,
  // and it goes away when the chip powers the peripheral domain down. The wake
  // pin then floats, reads low, and wakes immediately. The pull has to be the
  // *RTC* one, and the RTC domain has to be told to stay powered so it holds.
  rtc_gpio_init((gpio_num_t)PIN_WAKE);
  rtc_gpio_set_direction((gpio_num_t)PIN_WAKE, RTC_GPIO_MODE_INPUT_ONLY);
  rtc_gpio_pulldown_dis((gpio_num_t)PIN_WAKE);
  rtc_gpio_pullup_en((gpio_num_t)PIN_WAKE);
  esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);

  esp_sleep_enable_ext1_wakeup(1ULL << PIN_WAKE, ESP_EXT1_WAKEUP_ANY_LOW);
  // Something to ring. One that is due within the second wakes in one.
  if (wakeIn >= 0) {
    uint32_t s = wakeIn > 0 ? (uint32_t)wakeIn : 1;
    esp_sleep_enable_timer_wakeup((uint64_t)s * 1000000ULL);
    rtcWakeAt = Clock::monoMs() + (uint64_t)s * 1000;
  } else {
    rtcWakeAt = 0;
  }
  esp_deep_sleep_start();
}

// EXT1 can only see a level, so any touch of the key wakes the chip. Whether
// it was a hold is decided here, first thing in setup(), before the panel,
// the radio or the speaker do anything: a bump in a pocket costs a few
// hundred milliseconds awake and leaves the screen blank.
//
// The clock is millis() since boot, not since this call, so the bootloader's
// own time counts toward the hold and the press feels the same length as the
// one that put the device to sleep.
void confirmWake() {
  esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
  if (cause == ESP_SLEEP_WAKEUP_TIMER) {
    // Something to ring. The RTC timer that timed the sleep is the one
    // monoMs() reads, so this is normally on the dot; early by more than a
    // couple of seconds, sleep the rest rather than boot into a wait.
    if (armedLeft() > 2) deepSleep(armedLeft());
    rtc_gpio_deinit((gpio_num_t)PIN_WAKE);   // switch 3 back to the digital side
    return;
  }
  if (cause != ESP_SLEEP_WAKEUP_EXT1) return;

  // Hand the pad back from the RTC mux, or digitalRead() sees nothing.
  rtc_gpio_deinit((gpio_num_t)PIN_WAKE);
  pinMode(PIN_WAKE, INPUT_PULLUP);

  // Awake only if the key is still down when the threshold passes (or at the
  // first look, if the boot itself ran past it). Up for 25 ms before then is a
  // release, not contact bounce, and the chip goes straight back down.
  uint32_t upSince = 0;              // 0: not seen released
  for (;;) {
    uint32_t now = millis();
    if (digitalRead(PIN_WAKE) == HIGH) {
      if (!upSince) upSince = now;
      // Settings are not loaded yet: keep the timer the last sleep set.
      if (now - upSince >= 25) deepSleep(armedLeft());
    } else {
      upSince = 0;
      if (now >= WAKE_HOLD_MS) return;
    }
    delay(2);
  }
}

}  // namespace Power
