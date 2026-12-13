// news_parse.h - the BBC News feed and its pictures, as plain helpers with no
// radio and no screen, so the host tests run them against a real feed.
//
// Not an XML parser, for the same reason weather.cpp is not a JSON parser:
// the feed is one fixed shape (RSS 2.0, an <item> per story with <title>,
// <description>, <pubDate> and a <media:thumbnail url="...">), and a few
// string searches read it in a 25 KB buffer.
#pragma once
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "assistant_text.h"

namespace NewsParse {

constexpr size_t TITLE_CAP = 160, SUMMARY_CAP = 360, URL_CAP = 192;

struct Item {
  char     title[TITLE_CAP];      // in the font's encoding (AssistantText::displayText)
  char     summary[SUMMARY_CAP];
  char     img[URL_CAP];          // the feed's picture, as given; "" for none
  char     link[URL_CAP];         // the story's page, without the "?at_medium=RSS" tracking
  uint32_t at;                    // pubDate as a Unix time; 0 when unreadable
};

// ------------------------------------------------------------------ text
// Appends one code point as UTF-8.
inline size_t putUtf8(char* d, size_t n, size_t cap, uint32_t cp) {
  char b[4]; size_t k;
  if (cp < 0x80)        { b[0] = (char)cp; k = 1; }
  else if (cp < 0x800)  { b[0] = (char)(0xC0 | cp >> 6); b[1] = (char)(0x80 | (cp & 0x3F)); k = 2; }
  else if (cp < 0x10000){ b[0] = (char)(0xE0 | cp >> 12); b[1] = (char)(0x80 | (cp >> 6 & 0x3F));
                          b[2] = (char)(0x80 | (cp & 0x3F)); k = 3; }
  else                  { b[0] = (char)(0xF0 | cp >> 18); b[1] = (char)(0x80 | (cp >> 12 & 0x3F));
                          b[2] = (char)(0x80 | (cp >> 6 & 0x3F)); b[3] = (char)(0x80 | (cp & 0x3F)); k = 4; }
  if (n + k >= cap) return n;
  memcpy(d + n, b, k);
  return n + k;
}

// The font is ASCII and the Turkish letters. Other accented Latin letters lose
// their accent ("Mbappé" reads "Mbappe", "Djurović" "Djurovic") rather than turning into "?", and
// the currency signs a headline uses are spelled out.
inline bool fontHas(uint32_t cp) {
  for (unsigned char i = 0; i < AssistantText::EXT_COUNT; ++i) if (cp == AssistantText::EXT_CP[i]) return true;
  return false;
}
inline const char* fold(uint32_t cp) {
  static const char LATIN1[] =    // U+00C0..U+00FF, one letter each
    "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTs" "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
  static const char EXT_A[] =     // U+0100..U+017F: Czech, Polish, Serbian, Hungarian...
    "AaAaAaCcCcCcCcDd" "DdEeEeEeEeEeGgGg" "GgGgHhHhIiIiIiIi" "IiJjJjKkkLlLlLlL"
    "lLlNnNnNnnNnOoOo" "OoOoRrRrRrSsSsSs" "SsTtTtTtUuUuUuUu" "UuUuWwYyYZzZzZzs";
  static_assert(sizeof(LATIN1) == 65 && sizeof(EXT_A) == 129, "one letter per code point");
  static char one[2];
  if (cp == 0xA3) return "GBP";
  if (cp == 0x20AC) return "EUR";
  if (cp == 0xA5) return "JPY";
  if (fontHas(cp)) return nullptr;
  if (cp >= 0xC0 && cp <= 0xFF)    { one[0] = LATIN1[cp - 0xC0]; one[1] = 0; return one; }
  if (cp >= 0x100 && cp <= 0x17F)  { one[0] = EXT_A[cp - 0x100]; one[1] = 0; return one; }
  if (cp >= 0x218 && cp <= 0x21B)  { one[0] = "SsTt"[cp - 0x218]; one[1] = 0; return one; }   // Romanian
  return nullptr;
}

// Entities (named, decimal and hex) and CDATA out, folding as above; UTF-8 in,
// UTF-8 out. Any tags left in a description go too: the BBC sends none, but
// a <p> would otherwise be drawn.
inline void clean(const char* s, size_t len, char* out, size_t cap) {
  size_t n = 0;
  const char* e = s + len;
  if (len >= 9 && !strncmp(s, "<![CDATA[", 9)) {
    s += 9;
    const char* c = strstr(s, "]]>");
    if (c && c < e) e = c;
  }
  auto put = [&](uint32_t cp) {
    const char* f = fold(cp);
    if (f) { while (*f && n + 1 < cap) out[n++] = *f++; }
    else n = putUtf8(out, n, cap, cp);
  };
  while (s < e && n + 1 < cap) {
    unsigned char c = (unsigned char)*s;
    if (c == '<') { while (s < e && *s != '>') ++s; if (s < e) ++s; continue; }
    if (c == '&') {
      const char* semi = (const char*)memchr(s, ';', (size_t)(e - s));
      if (semi && semi - s <= 10) {
        uint32_t cp = 0;
        size_t k = (size_t)(semi - s - 1);
        const char* name = s + 1;
        if (name[0] == '#') cp = (uint32_t)strtoul(name + 1 + (name[1] == 'x' || name[1] == 'X'), nullptr,
                                                   (name[1] == 'x' || name[1] == 'X') ? 16 : 10);
        else if (k == 3 && !strncmp(name, "amp", 3))  cp = '&';
        else if (k == 2 && !strncmp(name, "lt", 2))   cp = '<';
        else if (k == 2 && !strncmp(name, "gt", 2))   cp = '>';
        else if (k == 4 && !strncmp(name, "quot", 4)) cp = '"';
        else if (k == 4 && !strncmp(name, "apos", 4)) cp = '\'';
        else if (k == 4 && !strncmp(name, "nbsp", 4)) cp = ' ';
        if (cp) { put(cp); s = semi + 1; continue; }
      }
      put('&'); ++s; continue;
    }
    if (c >= 0xC2 && c <= 0xF4) {
      int extra = c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
      uint32_t cp = c & (extra == 1 ? 0x1F : extra == 2 ? 0x0F : 0x07);
      const char* p = s + 1;
      bool ok = true;
      for (int i = 0; i < extra; ++i, ++p) {
        if (p >= e || ((unsigned char)*p & 0xC0) != 0x80) { ok = false; break; }
        cp = cp << 6 | ((unsigned char)*p & 0x3F);
      }
      if (ok) { put(cp); s = p; continue; }
      put('?'); ++s; continue;
    }
    if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    if (c == ' ' && (!n || out[n - 1] == ' ')) { ++s; continue; }   // runs of space, one; none leading
    out[n++] = (char)c; ++s;
  }
  while (n && out[n - 1] == ' ') --n;
  out[n] = 0;
}

// Into the font's encoding, through the Assistant's own converter (the
// Turkish letters, curly quotes and dashes), after clean() has done the rest.
inline void field(const char* s, size_t len, char* out, size_t cap) {
  char* tmp = (char*)malloc(cap * 2);
  if (!tmp) { out[0] = 0; return; }
  clean(s, len, tmp, cap * 2);
  const char* t = tmp;
  while (*t == ' ') ++t;
  AssistantText::displayText(t, out, cap);
  free(tmp);
}

// ------------------------------------------------------------------ dates
// "Sat, 12 Dec 2026 21:15:47 GMT" (or +0000 / -0500) to a Unix time.
inline int64_t daysFromCivil(int y, unsigned m, unsigned d) {   // Howard Hinnant's
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return (int64_t)era * 146097 + (int64_t)doe - 719468;
}
inline uint32_t rfc822(const char* s) {
  static const char MON[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
  const char* comma = strchr(s, ',');
  if (comma && comma - s < 6) s = comma + 1;
  int d, y, hh, mm, ss = 0; char mon[4] = {0}; char zone[8] = {0};
  if (sscanf(s, " %d %3s %d %d:%d:%d %7s", &d, mon, &y, &hh, &mm, &ss, zone) < 5) return 0;
  const char* m = strstr(MON, mon);
  if (!m || mon[0] == 0 || (m - MON) % 3) return 0;
  if (y < 2000 || y > 2100 || d < 1 || d > 31 || hh > 23 || mm > 59 || ss > 60) return 0;
  int64_t t = daysFromCivil(y, (unsigned)((m - MON) / 3 + 1), (unsigned)d) * 86400 + hh * 3600 + mm * 60 + ss;
  if (zone[0] == '+' || zone[0] == '-') {
    int z = atoi(zone + 1);
    int off = (z / 100) * 3600 + (z % 100) * 60;
    t += zone[0] == '+' ? -off : off;
  }
  return t > 0 ? (uint32_t)t : 0;
}

// "Just now", "5 min ago", "2 h ago", "3 days ago".
inline void ago(uint32_t now, uint32_t at, char* out, size_t cap) {
  if (!at || !now || at > now + 300) { out[0] = 0; return; }
  uint32_t a = now > at ? now - at : 0;
  if (a < 120)          snprintf(out, cap, "Just now");
  else if (a < 3600)    snprintf(out, cap, "%u min ago", (unsigned)(a / 60));
  else if (a < 86400)   snprintf(out, cap, "%u h ago", (unsigned)(a / 3600));
  else if (a < 2*86400) snprintf(out, cap, "Yesterday");
  else                  snprintf(out, cap, "%u days ago", (unsigned)(a / 86400));
}

// ------------------------------------------------------------------ items
// The text between <tag ...> and </tag> inside [s, e), or false.
inline bool inner(const char* s, const char* e, const char* tag, const char*& a, size_t& len) {
  char open[32], close[32];
  snprintf(open, sizeof(open), "<%s", tag);
  snprintf(close, sizeof(close), "</%s>", tag);
  size_t ol = strlen(open);
  for (const char* p = s; p < e; ) {
    const char* o = strstr(p, open);
    if (!o || o >= e) return false;
    char after = o[ol];
    if (after != '>' && after != ' ') { p = o + 1; continue; }   // <title> but not <titles>
    const char* gt = strchr(o, '>');
    if (!gt || gt >= e) return false;
    const char* c = strstr(gt, close);
    if (!c || c > e) return false;
    a = gt + 1; len = (size_t)(c - a);
    return true;
  }
  return false;
}

// An attribute's value in the first <tag ...> inside [s, e).
inline bool attr(const char* s, const char* e, const char* tag, const char* name, char* out, size_t cap) {
  char open[32], key[32];
  snprintf(open, sizeof(open), "<%s", tag);
  snprintf(key, sizeof(key), " %s=\"", name);
  const char* o = strstr(s, open);
  if (!o || o >= e) return false;
  const char* gt = strchr(o, '>');
  if (!gt || gt >= e) return false;
  const char* k = strstr(o, key);
  if (!k || k > gt) return false;
  k += strlen(key);
  const char* q = strchr(k, '"');
  if (!q || q > gt) return false;
  size_t n = 0;
  for (const char* p = k; p < q && n + 1 < cap; ++p) {
    if (!strncmp(p, "&amp;", 5)) { out[n++] = '&'; p += 4; continue; }
    out[n++] = *p;
  }
  out[n] = 0;
  return n > 0;
}

// Fills up to `max` items from the feed in `xml` (NUL-terminated); returns
// how many. A story with no title is skipped; one with no picture is kept.
inline uint8_t parse(const char* xml, Item* out, uint8_t max) {
  uint8_t n = 0;
  const char* p = xml;
  while (n < max) {
    const char* it = strstr(p, "<item");
    if (!it) break;
    const char* end = strstr(it, "</item>");
    if (!end) break;
    p = end + 7;
    Item& o = out[n];
    memset(&o, 0, sizeof(o));
    const char* a; size_t len;
    if (!inner(it, end, "title", a, len)) continue;
    field(a, len, o.title, sizeof(o.title));
    if (!o.title[0]) continue;
    if (inner(it, end, "description", a, len)) field(a, len, o.summary, sizeof(o.summary));
    if (inner(it, end, "pubDate", a, len)) {
      char d[48]; size_t k = len < sizeof(d) - 1 ? len : sizeof(d) - 1;
      memcpy(d, a, k); d[k] = 0;
      o.at = rfc822(d);
    }
    if (inner(it, end, "link", a, len)) {
      size_t k = 0;
      while (k < len && k + 1 < sizeof(o.link) && a[k] != '?' && a[k] != '&' && a[k] != '<') { o.link[k] = a[k]; ++k; }
      o.link[k] = 0;
    }
    if (!attr(it, end, "media:thumbnail", "url", o.img, sizeof(o.img)))
      attr(it, end, "media:content", "url", o.img, sizeof(o.img));
    ++n;
  }
  return n;
}

// ------------------------------------------------------------------ stories
// The feed's summary is one line; the whole story is on the BBC's page for it.
// Only article pages have one: videos and live pages are left at the summary.
inline bool isArticle(const char* link) { return strstr(link, "/news/articles/") != nullptr; }

// The story's paragraphs out of its page (NUL-terminated, cut short is fine),
// in the font's encoding, one to a line ('\n' between them). The page is about
// 430 KB but the story is the <article> element: its <p>s, less the ones in a
// <figure> (picture and video captions) and in an <li> (links to other
// stories). A paragraph that does not fit is left out whole. Returns the
// length; 0 when the page had no story in it.
inline size_t articleText(const char* html, char* out, size_t cap) {
  out[0] = 0;
  const char* p = strstr(html, "<article");
  if (!p || cap < 2) return 0;
  const char* z = strstr(p, "</article>");
  if (!z) z = p + strlen(p);
  constexpr size_t PARA = 2048;
  char* para = (char*)malloc(PARA);
  if (!para) return 0;
  size_t n = 0;
  int fig = 0, li = 0;
  auto tag = [](const char* t, const char* name) {   // "<li" but not "<link"
    size_t k = strlen(name);
    return !strncmp(t, name, k) && (t[k] == '>' || t[k] == ' ');
  };
  while (p < z) {
    const char* lt = (const char*)memchr(p, '<', (size_t)(z - p));
    if (!lt) break;
    p = lt + 1;
    if (tag(lt, "<figure")) ++fig;
    else if (!strncmp(lt, "</figure>", 9)) { if (fig) --fig; }
    else if (tag(lt, "<li")) ++li;
    else if (!strncmp(lt, "</li>", 5)) { if (li) --li; }
    else if (tag(lt, "<p")) {
      const char* gt = (const char*)memchr(lt, '>', (size_t)(z - lt));
      const char* c = gt ? strstr(gt, "</p>") : nullptr;
      if (!c || c > z) break;
      p = c + 4;
      if (fig || li) continue;
      field(gt + 1, (size_t)(c - gt - 1), para, PARA);
      size_t k = strlen(para);
      if (!k) continue;
      if (n + (n ? 1 : 0) + k + 1 > cap) break;
      if (n) out[n++] = '\n';
      memcpy(out + n, para, k);
      n += k;
      out[n] = 0;
    }
  }
  free(para);
  return n;
}

// ------------------------------------------------------------------ pictures
// The BBC serves its pictures over plain HTTP as well, which saves a TLS
// handshake (and its 40 KB of heap) per picture: a news photo carries no
// secret. The width is in the path, "/240/", and other widths are there for
// the asking. `width` 0 keeps the feed's own.
inline bool imageUrl(const char* img, int width, char* out, size_t cap) {
  if (!img[0]) return false;
  const char* rest = !strncmp(img, "https://", 8) ? img + 8 : !strncmp(img, "http://", 7) ? img + 7 : nullptr;
  if (!rest) return false;
  const char* w = width ? strstr(rest, "/240/") : nullptr;
  int n;
  if (w) n = snprintf(out, cap, "http://%.*s/%d/%s", (int)(w - rest), rest, width, w + 5);
  else   n = snprintf(out, cap, "http://%s", rest);
  return n > 0 && (size_t)n < cap;
}

}  // namespace NewsParse
