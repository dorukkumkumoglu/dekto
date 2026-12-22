// crash.h - why the last start happened, and what was up when one went wrong.
//
// A crash reboots into the splash and looks like a flicker, so it was only
// ever caught with a cable attached. The reason for each start is read here,
// and a bad one is kept in flash with the name of the screen that was open:
// About shows both. The core dump the ESP-IDF writes to its own partition has
// the rest; "AI CRASH" over USB prints its backtrace (tools: addr2line with
// the build's dekto.ino.elf).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace Crash {

void begin();                          // first thing after Power::confirmWake()
void screen(const char* name);         // the OS: this screen is up now
const char* startWord();               // "Power on", "Waking up", "Crash"...
void lastText(char* out, size_t cap);  // "None", or "Crash, Weather"
void print();                          // the kept crash and the core dump, to USB

}  // namespace Crash
