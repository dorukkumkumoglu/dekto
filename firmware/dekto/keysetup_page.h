// keysetup_page.h - what the setup hotspot serves, and the small pieces of
// the setup that need no hardware, so tests/test_keysetup.cpp can check them.
//
// One page with two tabs, API key and WiFi, black on white like the panel. It
// works the same in a phone's sign-in sheet and a desktop browser: one column,
// at most 30rem wide, 16 px type so iOS does not zoom into a field. No script,
// no images, nothing fetched from anywhere: the response headers
// (keysetup.cpp) forbid all of it, so the page cannot send anything anywhere
// but back to Dekto, even if someone changed it. Links are only ever to
// Dekto's own paths.
//
// Network names come from the air, so every one is escaped. The key is never
// written into a page, not even partly.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace KeySetupPage {

// ------------------------------------------------------------ passphrase
// The hotspot's WPA2 passphrase: three groups of four, "k7mp-x3qa-9fhd".
// Lower case only, without 0/o, 1/l/i, so it can be read off the panel and
// typed on a phone without guessing. 31 symbols x 12 = about 59 bits.
constexpr char ALPHABET[] = "abcdefghjkmnpqrstuvwxyz23456789";
constexpr size_t ALPHABET_N = sizeof(ALPHABET) - 1;
constexpr size_t PASS_LEN = 14;            // 12 symbols and two hyphens

// `rnd` is esp_random() on the device. Rejection sampling, not a modulo, so
// every symbol is equally likely.
inline void makePass(char* out, size_t cap, uint32_t (*rnd)()) {
  if (cap < PASS_LEN + 1) { if (cap) out[0] = 0; return; }
  size_t w = 0;
  while (w < PASS_LEN) {
    if (w == 4 || w == 9) { out[w++] = '-'; continue; }
    uint32_t r = rnd();
    for (int b = 0; b < 4 && w < PASS_LEN; b++, r >>= 8) {
      if (w == 4 || w == 9) break;
      uint8_t v = r & 31;                   // 0..31; 31 is thrown away
      if (v < ALPHABET_N) out[w++] = ALPHABET[v];
    }
  }
  out[w] = 0;
}

// A pasted key or typed network name often brings a space or a line break
// with it. Trimmed in place; nothing inside is touched. Not for WiFi
// passwords, which may start or end with a space.
inline void trim(char* s) {
  size_t n = strlen(s), a = 0;
  while (a < n && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
  while (n > a && (s[n-1] == ' ' || s[n-1] == '\t' || s[n-1] == '\r' || s[n-1] == '\n')) n--;
  memmove(s, s + a, n - a);
  s[n - a] = 0;
}

// A WPA2 passphrase is 8 to 63 characters; an open network has none. (The
// 64-hex-digit raw form does not fit Net's store and is not offered.)
inline bool wifiPassOk(const char* p) {
  size_t n = strlen(p);
  return n == 0 || (n >= 8 && n <= 63);
}
inline bool wifiNameOk(const char* s) {
  size_t n = strlen(s);
  return n >= 1 && n <= 32;
}

// ------------------------------------------------------------ the page
// Bounded append-only HTML. Once anything does not fit, the whole page is
// refused (done() returns 0) rather than sent cut off.
struct Html {
  char*  p;
  size_t cap, n = 0;
  bool   full = false;
  Html(char* buf, size_t c) : p(buf), cap(c) { if (cap) p[0] = 0; }
  void add(const char* s) {
    size_t l = strlen(s);
    if (full || n + l >= cap) { full = true; return; }
    memcpy(p + n, s, l);
    n += l;
    p[n] = 0;
  }
  void esc(const char* s) {
    for (; *s; s++) {
      switch (*s) {
        case '&':  add("&amp;");  break;
        case '<':  add("&lt;");   break;
        case '>':  add("&gt;");   break;
        case '"':  add("&quot;"); break;
        case '\'': add("&#39;");  break;
        default: {
          char c[2] = { (unsigned char)*s < 0x20 ? '?' : *s, 0 };
          add(c);
        }
      }
    }
  }
  size_t done() const { return full ? 0 : n; }
};

enum Tab : uint8_t { TAB_KEY, TAB_WIFI };

// Above the form: what just happened, in a box. Fixed strings, except
// WIFI_SAVED, which names the network (escaped).
enum Note : uint8_t {
  NOTE_NONE,
  NOTE_KEY_INVALID, NOTE_KEY_BUSY, NOTE_KEY_FAILED, NOTE_KEY_SAVED, NOTE_KEY_REMOVED,
  NOTE_WIFI_NAME, NOTE_WIFI_PASS, NOTE_WIFI_LOCKED, NOTE_WIFI_FAILED, NOTE_WIFI_SAVED,
};
inline const char* noteText(Note n) {
  switch (n) {
    case NOTE_KEY_INVALID: return "That doesn't look like an OpenAI key. Keys start with \"sk-\".";
    case NOTE_KEY_BUSY:    return "Dekto is busy. Close the Assistant on Dekto and try again.";
    case NOTE_KEY_FAILED:  return "Dekto couldn't save that. Please try again.";
    case NOTE_KEY_SAVED:   return "Key saved.";
    case NOTE_KEY_REMOVED: return "Key removed.";
    case NOTE_WIFI_NAME:   return "Choose a network, or type its name (up to 32 characters).";
    case NOTE_WIFI_PASS:   return "WiFi passwords are 8 to 63 characters. Leave it empty for an open network.";
    case NOTE_WIFI_LOCKED: return "That network needs a password.";
    case NOTE_WIFI_FAILED: return "Dekto couldn't save that. Please try again.";
    default:               return nullptr;
  }
}

struct Ap { char ssid[33]; int8_t rssi; bool open; };

inline bool inScan(const Ap* aps, uint8_t n, const char* s) {
  for (uint8_t i = 0; i < n; i++) if (!strcmp(aps[i].ssid, s)) return true;
  return false;
}
// Seen in the scan, and asking for a password.
inline bool locked(const Ap* aps, uint8_t n, const char* s) {
  for (uint8_t i = 0; i < n; i++) if (!strcmp(aps[i].ssid, s)) return !aps[i].open;
  return false;
}

constexpr uint8_t SAVED_MAX = 4;       // Net::MAX_SAVED

// Everything a page shows. The device fills it; tests build their own.
struct View {
  Tab         tab = TAB_KEY;
  Note        note = NOTE_NONE;
  bool        keyInstalled = false;
  bool        changed = false;         // something saved this session: offer Finish
  const Ap*   aps = nullptr;           // the scan from before the hotspot came up
  uint8_t     nAps = 0;
  const char* saved[SAVED_MAX] = {};   // networks Dekto knows, the newest first
  uint8_t     nSaved = 0;
  const char* lastWifi = "";           // the last network added this session
  uint8_t     nWifi = 0;               // how many were; one is joined at Finish
  const char* pick = "";               // after a refusal: the network it was about
};

constexpr char HEAD[] =
  "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
  "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
  "<title>Dekto setup</title><style>"
  "*{box-sizing:border-box}"
  "body{margin:0;background:#fff;color:#111;"
  "font:16px/1.5 -apple-system,BlinkMacSystemFont,\"Segoe UI\",Roboto,Helvetica,Arial,sans-serif}"
  "main{max-width:30rem;margin:0 auto;padding:2rem 1.25rem 2.5rem}"
  "h1{font-size:1.75rem;line-height:1.2;margin:0 0 1.25rem}"
  "p{margin:0 0 1rem}"
  ".tabs{display:flex;border:2px solid #111;border-radius:6px;overflow:hidden;margin:0 0 1.5rem}"
  ".tabs a{flex:1;text-align:center;padding:.6rem;color:#111;text-decoration:none;font-weight:600}"
  ".tabs a[aria-current]{background:#111;color:#fff}"
  "label{display:block;font-weight:600;margin:1.25rem 0 .4rem}"
  "input,select{display:block;width:100%;font:inherit;padding:.75rem;color:#111;background:#fff;"
  "border:2px solid #111;border-radius:6px}"
  "input:focus,select:focus,.btn:focus,button:focus{outline:3px solid #111;outline-offset:2px}"
  "button,.btn{display:block;width:100%;margin-top:1rem;font:inherit;font-weight:600;padding:.8rem;"
  "text-align:center;text-decoration:none;color:#fff;background:#111;border:2px solid #111;"
  "border-radius:6px;cursor:pointer}"
  ".alt{color:#111;background:#fff}"
  ".msg{margin:0 0 1.25rem;padding:.6rem .8rem;border:2px solid #111;border-radius:6px;font-weight:600}"
  ".hint{color:#555;font-size:.9rem;margin:.4rem 0 0}"
  ".tip{margin-top:2rem;padding-top:1rem;border-top:1px solid #ccc;color:#555;font-size:.9rem}"
  ".finish{margin-top:2rem;padding-top:1rem;border-top:1px solid #ccc}"
  "</style></head><body><main><h1>Dekto setup</h1>";

constexpr char FOOT[] = "</main></body></html>";

inline void tabs(Html& h, Tab t) {
  h.add("<nav class=\"tabs\">");
  h.add(t == TAB_KEY  ? "<a href=\"/key\" aria-current=\"page\">API key</a>"
                      : "<a href=\"/key\">API key</a>");
  h.add(t == TAB_WIFI ? "<a href=\"/wifi\" aria-current=\"page\">WiFi</a>"
                      : "<a href=\"/wifi\">WiFi</a>");
  h.add("</nav>");
}

inline void note(Html& h, const View& v) {
  if (v.note == NOTE_WIFI_SAVED) {
    h.add("<p class=\"msg\" role=\"status\">");
    h.esc(v.lastWifi);
    h.add(" is saved. Add another network, or finish setup.</p>");
    return;
  }
  const char* t = noteText(v.note);
  if (!t) return;
  bool good = v.note == NOTE_KEY_SAVED || v.note == NOTE_KEY_REMOVED;
  h.add(good ? "<p class=\"msg\" role=\"status\">" : "<p class=\"msg\" role=\"alert\">");
  h.add(t);
  h.add("</p>");
}

// Finish: shown once something was saved. It closes the hotspot and joins a
// network added here, if any was.
inline void finish(Html& h, const View& v) {
  if (!v.changed) return;
  h.add("<form class=\"finish\" method=\"post\" action=\"/done\">"
        "<p>Done here? Dekto closes this network");
  h.add(v.nWifi ? " and joins your WiFi." : ".");
  h.add("</p><button type=\"submit\">Finish setup</button></form>");
}

constexpr char KEY_INPUT[] =
  "<input id=\"key\" name=\"key\" type=\"password\" placeholder=\"sk-...\" required "
  "minlength=\"20\" maxlength=\"511\" autocomplete=\"off\" autocapitalize=\"off\" "
  "autocorrect=\"off\" spellcheck=\"false\">";

inline void keyTab(Html& h, const View& v) {
  if (v.keyInstalled) {
    h.add("<p><strong>A key is installed.</strong> To replace it, paste a new one below.</p>"
          "<form method=\"post\" action=\"/key\"><label for=\"key\">New key</label>");
    h.add(KEY_INPUT);
    h.add("<button type=\"submit\">Save new key</button></form>"
          "<a class=\"btn alt\" href=\"/key/remove\">Remove key</a>");
  } else {
    h.add("<p>Paste your OpenAI API key and press Save. "
          "It is stored on your Dekto and only used to talk to OpenAI.</p>"
          "<form method=\"post\" action=\"/key\"><label for=\"key\">API key</label>");
    h.add(KEY_INPUT);
    h.add("<button type=\"submit\">Save</button></form>");
  }
  h.add("<p class=\"tip\">Tip: make a separate key just for Dekto at "
        "platform.openai.com/api-keys and give it a monthly limit. "
        "You can delete it there at any time.</p>");
}

inline bool known(const View& v, const char* s) {
  for (uint8_t i = 0; i < v.nSaved; i++) if (!strcmp(v.saved[i], s)) return true;
  return false;
}

inline void wifiTab(Html& h, const View& v) {
  h.add("<p>Add each network Dekto should know, one at a time. Each is saved right away. "
        "Dekto connects when you finish setup.</p>");
  if (v.nSaved) {
    h.add("<p class=\"hint\">Saved on Dekto: ");
    for (uint8_t i = 0; i < v.nSaved; i++) {
      if (i) h.add(", ");
      h.esc(v.saved[i]);
    }
    h.add(".");
    if (v.nSaved == SAVED_MAX) {
      h.add(" That is as many as it keeps: a new one replaces ");
      h.esc(v.saved[SAVED_MAX - 1]);
      h.add(".");
    }
    h.add("</p>");
  }
  // What the list opens on: the network just refused, so a second try at its
  // password is not saved under another name; else the strongest not saved yet.
  bool typed = v.pick[0] && !inScan(v.aps, v.nAps, v.pick);
  uint8_t sel = 0;
  bool found = false;
  for (uint8_t i = 0; i < v.nAps && !found; i++) {
    found = (v.pick[0] && !typed) ? !strcmp(v.aps[i].ssid, v.pick) : !known(v, v.aps[i].ssid);
    if (found) sel = i;
  }
  h.add("<form method=\"post\" action=\"/wifi\"><label for=\"ssid\">Network</label>"
        "<select id=\"ssid\" name=\"ssid\">");
  if (!v.nAps) h.add("<option value=\"\">No networks found</option>");
  for (uint8_t i = 0; i < v.nAps; i++) {
    h.add("<option value=\"");
    h.esc(v.aps[i].ssid);
    h.add(i == sel ? "\" selected>" : "\">");
    h.esc(v.aps[i].ssid);
    if (known(v, v.aps[i].ssid)) h.add(" (saved)");
    else if (v.aps[i].open) h.add(" (open)");
    h.add("</option>");
  }
  h.add("</select>"
        "<label for=\"other\">Or type a network name</label>"
        "<input id=\"other\" name=\"other\" type=\"text\" maxlength=\"32\" value=\"");
  if (typed) h.esc(v.pick);
  h.add("\" "
        "autocomplete=\"off\" autocapitalize=\"off\" autocorrect=\"off\" spellcheck=\"false\">"
        "<p class=\"hint\">For a hidden network, or one not in the list.</p>"
        "<label for=\"pass\">Password</label>"
        "<input id=\"pass\" name=\"pass\" type=\"password\" maxlength=\"63\" "
        "autocomplete=\"off\" autocapitalize=\"off\" autocorrect=\"off\" spellcheck=\"false\">"
        "<button type=\"submit\">Save WiFi</button></form>"
        "<p class=\"tip\">Dekto works with 2.4 GHz networks. The list is from when "
        "setup started. Passwords are first tried when you finish setup.</p>");
}

// The two tabs. Returns the length, or 0 when it does not fit.
inline size_t page(char* out, size_t cap, const View& v) {
  Html h(out, cap);
  h.add(HEAD);
  tabs(h, v.tab);
  note(h, v);
  if (v.tab == TAB_WIFI) wifiTab(h, v); else keyTab(h, v);
  finish(h, v);
  h.add(FOOT);
  return h.done();
}

// "Are you sure?" for removing the key: no script, so it is a page of its own.
inline size_t removePage(char* out, size_t cap) {
  Html h(out, cap);
  h.add(HEAD);
  tabs(h, TAB_KEY);
  h.add("<p><strong>Remove the API key from Dekto?</strong></p>"
        "<p>The Assistant stops working until you add a new key. "
        "The key itself stays valid at OpenAI.</p>"
        "<form method=\"post\" action=\"/key/remove\">"
        "<button type=\"submit\">Remove key</button></form>"
        "<a class=\"btn alt\" href=\"/key\">Cancel</a>");
  h.add(FOOT);
  return h.done();
}

// After Finish. The hotspot goes down a moment later.
inline size_t donePage(char* out, size_t cap, const char* joining, uint8_t nWifi) {
  Html h(out, cap);
  h.add(HEAD);
  h.add("<p><strong>All set.</strong> You can close this page.</p>");
  if (nWifi > 1) {
    h.add("<p>Your networks are saved. Dekto is joining one of them now. "
          "Its screen shows how that went.</p>");
  } else if (nWifi) {
    h.add("<p>Dekto is joining <strong>");
    h.esc(joining);
    h.add("</strong> now. Its screen shows how that went.</p>");
  } else {
    h.add("<p>Dekto turns this network off and goes back to your usual WiFi.</p>");
  }
  h.add(FOOT);
  return h.done();
}

constexpr size_t PAGE_CAP = 16384;   // a full scan with long, escaped names fits

}  // namespace KeySetupPage
