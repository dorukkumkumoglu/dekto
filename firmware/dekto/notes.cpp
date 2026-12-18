#include "notes.h"
#include "assistant_text.h"
#include <Preferences.h>
#include <string.h>
#include <stdlib.h>

namespace Notes {
namespace {

struct Item {
  uint32_t at;
  uint32_t remind;                // next ring, UTC epoch; 0 is none
  uint32_t remindSet;             // when it was set for, snoozes aside
  uint8_t  snoozes;
  char     text[TEXT_MAX + 1];
};

// One blob, written whole. Sixteen notes is under 2 KB, and rewriting all of
// them on a change the user made by hand costs nothing they could notice. The
// magic changes whenever this layout does, so a blob of a layout nobody knows
// reads as empty instead of as garbage.
struct Store {
  uint8_t magic;
  uint8_t count;
  Item    items[MAX];             // [0] is the newest
};
constexpr uint8_t MAGIC = 0x50;

// The layout before reminders, a hundred characters a note and no times.
struct V2Item { uint32_t at; char text[TEXT_MAX + 1]; };
struct V2Store { uint8_t magic; uint8_t count; V2Item items[MAX]; };
constexpr uint8_t V2_MAGIC = 0x4F;

// The first layout, with forty characters a note. Its notes are carried over
// on the first boot after the limit grew, then saved in the new layout.
struct OldItem { uint32_t at; char text[41]; };
struct OldStore { uint8_t magic; uint8_t count; OldItem items[MAX]; };
constexpr uint8_t OLD_MAGIC = 0x4E;

Store st = {};

bool save() {
  Preferences p;
  if (!p.begin("notes", false)) return false;
  bool ok = p.putBytes("list", &st, sizeof(st)) == sizeof(st);
  p.end();
  return ok;
}

}  // namespace

void begin() {
  Preferences p;
  static Store tmp;                // 1.9 KB: not on the setup() stack
  tmp = {};
  st = {};
  st.magic = MAGIC;
  if (!p.begin("notes", true)) return;
  size_t len = p.getBytesLength("list");
  if (len == sizeof(Store)) {
    size_t n = p.getBytes("list", &tmp, sizeof(tmp));
    p.end();
    if (n == sizeof(tmp) && tmp.magic == MAGIC && tmp.count <= MAX) {
      for (uint8_t i = 0; i < tmp.count; i++) tmp.items[i].text[TEXT_MAX] = 0;
      st = tmp;
    }
    return;
  }
  if (len == sizeof(V2Store)) {
    // Once, so on the heap for the moment rather than held in RAM for good.
    V2Store* v2 = (V2Store*)malloc(sizeof(V2Store));
    size_t n = v2 ? p.getBytes("list", v2, sizeof(*v2)) : 0;
    p.end();
    if (n == sizeof(*v2) && v2->magic == V2_MAGIC && v2->count <= MAX) {
      for (uint8_t i = 0; i < v2->count; i++) {
        st.items[i].at = v2->items[i].at;
        v2->items[i].text[TEXT_MAX] = 0;
        memcpy(st.items[i].text, v2->items[i].text, strlen(v2->items[i].text) + 1);
      }
      st.count = v2->count;
      save();                      // once, in the layout with reminders
    }
    free(v2);
    return;
  }
  if (len == sizeof(OldStore)) {
    static OldStore old;
    size_t n = p.getBytes("list", &old, sizeof(old));
    p.end();
    if (n != sizeof(old) || old.magic != OLD_MAGIC || old.count > MAX) return;
    for (uint8_t i = 0; i < old.count; i++) {
      st.items[i].at = old.items[i].at;
      old.items[i].text[40] = 0;
      memcpy(st.items[i].text, old.items[i].text, strlen(old.items[i].text) + 1);
    }
    st.count = old.count;
    save();                        // once; from now on it is the new layout
    return;
  }
  p.end();
}

uint8_t     count()            { return st.count; }
const char* text(uint8_t i)    { return i < st.count ? st.items[i].text : ""; }
uint32_t    savedAt(uint8_t i) { return i < st.count ? st.items[i].at : 0; }
uint32_t    remindAt(uint8_t i)  { return i < st.count ? st.items[i].remind : 0; }
uint32_t    remindSet(uint8_t i) { return i < st.count ? st.items[i].remindSet : 0; }
uint8_t     snoozes(uint8_t i)   { return i < st.count ? st.items[i].snoozes : 0; }

size_t clean(const char* in, char* out, size_t cap) {
  char folded[256];
  AssistantText::displayText(in ? in : "", folded, sizeof(folded));
  // Whitespace runs collapse to one space and the ends are trimmed, so a
  // dictated note with a trailing newline is not refused for a character
  // nobody can see.
  size_t n = 0;
  bool space = false;
  for (const char* p = folded; *p; ++p) {
    if (*p == ' ' || *p == '\n') { space = n > 0; continue; }
    if (space) {
      if (n + 1 < cap) out[n] = ' ';
      ++n; space = false;
    }
    if (n + 1 < cap) out[n] = *p;
    ++n;
  }
  if (cap) out[n < cap ? n : cap - 1] = 0;
  return n;
}

namespace {
Result check(const char* in, char* out) {
  size_t n = clean(in, out, TEXT_MAX + 1);
  if (!n) return EMPTY;
  if (n > TEXT_MAX) return TOO_LONG;
  return OK;
}
}  // namespace

Result add(const char* in, uint32_t at, uint32_t remind) {
  char t[TEXT_MAX + 1];
  Result r = check(in, t);
  if (r != OK) return r;
  if (st.count >= MAX) return FULL;
  Store was = st;
  memmove(&st.items[1], &st.items[0], st.count * sizeof(Item));
  st.items[0] = {};
  st.items[0].at = at;
  st.items[0].remind = st.items[0].remindSet = remind;
  memcpy(st.items[0].text, t, strlen(t) + 1);
  st.count++;
  if (!save()) { st = was; return STORAGE; }
  return OK;
}

Result edit(uint8_t i, const char* in) {
  if (i >= st.count) return MISSING;
  char t[TEXT_MAX + 1];
  Result r = check(in, t);
  if (r != OK) return r;
  Store was = st;
  memset(st.items[i].text, 0, sizeof(st.items[i].text));
  memcpy(st.items[i].text, t, strlen(t) + 1);
  if (!save()) { st = was; return STORAGE; }
  return OK;
}

Result setRemind(uint8_t i, uint32_t at, uint32_t set, uint8_t snoozes) {
  if (i >= st.count) return MISSING;
  Store was = st;
  st.items[i].remind = at;
  st.items[i].remindSet = at ? (set ? set : at) : 0;
  st.items[i].snoozes = at ? snoozes : 0;
  if (!save()) { st = was; return STORAGE; }
  return OK;
}

Result remove(uint8_t i) {
  if (i >= st.count) return MISSING;
  Store was = st;
  memmove(&st.items[i], &st.items[i + 1], (st.count - i - 1) * sizeof(Item));
  st.count--;
  st.items[st.count] = {};
  if (!save()) { st = was; return STORAGE; }
  return OK;
}

// The numbers are spelled out because they are read on an alert; this keeps
// them honest if either limit moves.
static_assert(MAX == 16 && TEXT_MAX == 100, "update the wording in why()");

const char* why(Result r) {
  switch (r) {
    case OK:       return "Saved";
    case EMPTY:    return "The note is empty";
    case TOO_LONG: return "Over 100 characters";
    case FULL:     return "Notes is full, 16 of 16";
    case STORAGE:  return "Could not write to flash";
    default:       return "That note is gone";
  }
}

}  // namespace Notes
