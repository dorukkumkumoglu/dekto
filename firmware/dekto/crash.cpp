#include "crash.h"
#include <Arduino.h>
#include <Preferences.h>
#include "esp_system.h"
#include "esp_core_dump.h"
#include "esp_heap_caps.h"

namespace Crash {
namespace {

constexpr uint32_t MAGIC = 0xC4A54001;
constexpr size_t   NAME_CAP = 16;
// Kept through a reset that keeps power, which every crash is. Noise after a
// power cut, which is what the magic is for.
RTC_NOINIT_ATTR uint32_t noMagic;
RTC_NOINIT_ATTR char     noScreen[NAME_CAP];

struct Kept { uint8_t reason; char screen[NAME_CAP]; uint16_t count; };
Kept kept = {};
esp_reset_reason_t why = ESP_RST_UNKNOWN;

const char* reasonWord(uint8_t r) {
  switch (r) {
    case ESP_RST_POWERON:   return "Power on";
    case ESP_RST_DEEPSLEEP: return "Waking up";
    case ESP_RST_PANIC:     return "Crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:       return "Froze";
    case ESP_RST_BROWNOUT:  return "Low power";
    case ESP_RST_SW:        return "Restart";
    case ESP_RST_USB:       return "USB";
    case ESP_RST_EXT:       return "Reset key";
    default:                return "Unknown";
  }
}
bool bad(uint8_t r) {
  return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT ||
         r == ESP_RST_BROWNOUT;
}

}  // namespace

void begin() {
  why = esp_reset_reason();
  Preferences p;
  if (p.begin("crash", true)) {
    if (p.getBytes("last", &kept, sizeof(kept)) != sizeof(kept)) kept = {};
    p.end();
  }
  kept.screen[NAME_CAP - 1] = 0;
  if (bad(why)) {
    uint16_t n = kept.count;
    kept = {};
    kept.reason = (uint8_t)why;
    kept.count = n < 0xFFFF ? n + 1 : n;
    if (noMagic == MAGIC) { noScreen[NAME_CAP - 1] = 0; strlcpy(kept.screen, noScreen, NAME_CAP); }
    if (p.begin("crash", false)) { p.putBytes("last", &kept, sizeof(kept)); p.end(); }
  }
  screen("Starting");
}

void screen(const char* name) {
  strlcpy(noScreen, name ? name : "", NAME_CAP);
  noMagic = MAGIC;
}

const char* startWord() { return reasonWord(why); }

void lastText(char* out, size_t cap) {
  if (!kept.count) strlcpy(out, "None", cap);
  else if (!kept.screen[0]) strlcpy(out, reasonWord(kept.reason), cap);
  else snprintf(out, cap, "%s, %s", reasonWord(kept.reason), kept.screen);
}

void print() {
  Serial.printf("AI CRASH start=%s last=%s screen=%s count=%u\n", reasonWord(why),
                kept.count ? reasonWord(kept.reason) : "none", kept.screen[0] ? kept.screen : "-", (unsigned)kept.count);
  if (esp_core_dump_image_check() != ESP_OK) { Serial.println("AI CRASH no core dump"); return; }
  auto* s = static_cast<esp_core_dump_summary_t*>(heap_caps_calloc(1, sizeof(esp_core_dump_summary_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (!s) { Serial.println("AI ERR memory"); return; }
  if (esp_core_dump_get_summary(s) == ESP_OK) {
    Serial.printf("AI CRASH task=%.16s pc=0x%08lx elf=%.16s\nAI CRASH backtrace", s->exc_task,
                  (unsigned long)s->exc_pc, (const char*)s->app_elf_sha256);
    for (uint32_t i = 0; i < s->exc_bt_info.depth && i < 16; i++) Serial.printf(" 0x%08lx", (unsigned long)s->exc_bt_info.bt[i]);
    Serial.println(s->exc_bt_info.corrupted ? " (corrupted)" : "");
  } else {
    Serial.println("AI CRASH core dump not readable");
  }
  free(s);
}

}  // namespace Crash
