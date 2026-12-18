// notes.h — a short list of short notes, kept in their own NVS blob.
//
// Two limits, both fixed here and nowhere else: how many notes, and how long
// each may be. They are small on purpose. A note is something read at arm's
// length on a 400x240 panel, and a hundred characters is what fits one screen
// of the 2x bold type a long note is shown in. Anything that writes a note —
// dictation or the Assistant's chat — goes through add()/edit(), so the limits
// hold whoever is asking, and a model that cannot count characters is told why
// it was refused rather than trusted to have obeyed.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace Notes {

constexpr uint8_t MAX      = 16;   // notes kept
constexpr uint8_t TEXT_MAX = 100;  // characters per note, ASCII

enum Result : uint8_t { OK, EMPTY, TOO_LONG, FULL, STORAGE, MISSING };

void begin();

uint8_t     count();
const char* text(uint8_t i);       // 0 is the newest
uint32_t    savedAt(uint8_t i);    // UTC epoch seconds; 0 when the clock was unset
// A note may carry a reminder (2026-12-16; reminders were their own list on
// Clock before): when it rings next, UTC epoch, 0 for none; when it was set
// for, snoozes aside; and how many rings went unanswered. remind.h rings
// them and checks the times; here they are only kept.
uint32_t    remindAt(uint8_t i);
uint32_t    remindSet(uint8_t i);
uint8_t     snoozes(uint8_t i);

// Text is cleaned before it is measured: UTF-8 is folded to the panel's ASCII,
// line breaks become spaces and the ends are trimmed. So the limit is on what
// would be shown, not on the bytes that arrived.
Result add(const char* text, uint32_t at, uint32_t remind = 0);
Result edit(uint8_t i, const char* text);         // the reminder stays
// `at` 0 takes the reminder off. `set` is when it was set for (0: `at`).
Result setRemind(uint8_t i, uint32_t at, uint32_t set = 0, uint8_t snoozes = 0);
Result remove(uint8_t i);

// The cleaned form and its length, without saving anything. `out` holds at
// least TEXT_MAX + 1 bytes; the return is the full cleaned length, which may
// exceed TEXT_MAX (out is then truncated).
size_t clean(const char* in, char* out, size_t cap);

// A short reason, for an alert or an Assistant reply.
const char* why(Result r);

}  // namespace Notes
