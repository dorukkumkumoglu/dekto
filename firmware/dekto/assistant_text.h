// Pure helpers, also compiled by the host regression test.
#pragma once
#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
namespace AssistantText {
// The Turkish letters the font has past ASCII. On screen each is one byte, a
// control code from EXT_FIRST up that text never otherwise holds (tab, newline
// and return are below it), in this order. One byte keeps every width and
// length calculation as it was, and leaves the high bit for HEAVY.
constexpr unsigned char EXT_FIRST = 14, EXT_COUNT = 12;
constexpr uint16_t EXT_CP[EXT_COUNT] = { 0xE7, 0xC7, 0x11F, 0x11E, 0x131, 0x130,
                                         0xF6, 0xD6, 0x15F, 0x15E, 0xFC, 0xDC };
inline bool extChar(char c) { return (unsigned char)((unsigned char)c - EXT_FIRST) < EXT_COUNT; }
// A letter or digit, the Turkish ones and emphasised ones included.
inline bool wordChar(char c) {
  c = (char)(c & 0x7F);
  return extChar(c) || isalnum(static_cast<unsigned char>(c));
}
inline void put16(uint8_t* p, uint16_t n) { p[0] = n; p[1] = n >> 8; }
inline void put32(uint8_t* p, uint32_t n) { for (int i=0;i<4;++i) p[i] = n >> (8*i); }
inline void wavHeader(uint8_t* p, uint32_t bytes, uint32_t rate) {
  memcpy(p, "RIFF", 4); put32(p+4, bytes+36); memcpy(p+8, "WAVEfmt ", 8);
  put32(p+16,16); put16(p+20,1); put16(p+22,1); put32(p+24,rate);
  put32(p+28,rate*2); put16(p+32,2); put16(p+34,16);
  memcpy(p+36,"data",4); put32(p+40,bytes);
}
// Web citations, for a screen with no browser: a markdown link becomes its
// label, "([bbc.com](https://www.bbc.com/...))" reads "(bbc.com)", and a bare
// URL becomes its site, without "www.". While `streaming`, a link still
// arriving at the end is held back until it is whole, so a half URL never
// flashes up; a finished text has no such tail. In place on ASCII text: the
// result is never longer.
inline bool urlAt(const char* s) { return !strncmp(s,"http://",7) || !strncmp(s,"https://",8); }
inline bool urlChar(char c) { return c>' ' && c!=')' && c!=']' && c!='(' && c!='[' && c!='"'; }
inline void unlink(char* s, bool streaming) {
  size_t r=0,w=0;
  while (s[r]) {
    if (s[r]=='[') {
      size_t j=r+1;
      while (s[j] && s[j]!=']' && s[j]!='[' && s[j]!='\n' && j-r<120) ++j;
      if (s[j]==']' && s[j+1]=='(' && (urlAt(s+j+2) || !s[j+2] || !strncmp("https://",s+j+2,strlen(s+j+2)))) {
        size_t k=j+2;
        while (urlChar(s[k])) ++k;
        if (!s[k] && streaming) break;             // still arriving: hold it back
        if (s[k]==')') {
          for (size_t i=r+1;i<j;++i) s[w++]=s[i];  // the label alone
          r=k+1; continue;
        }
      } else if (!s[j] && streaming) break;        // "[label" still arriving
    }
    if (urlAt(s+r) && (r==0 || !isalnum(static_cast<unsigned char>(s[r-1])))) {
      size_t h=r+(s[r+4]=='s'?8:7);
      if (!strncmp(s+h,"www.",4)) h+=4;
      size_t e=h;
      while (urlChar(s[e])) ++e;
      if (!s[e] && streaming) break;               // may be cut mid-URL: hold it back
      size_t he=h;
      while (he<e && s[he]!='/' && s[he]!='?' && s[he]!='#') ++he;
      while (e>he && (s[e-1]=='.' || s[e-1]==',')) --e;   // sentence punctuation stays
      for (size_t i=h;i<he;++i) s[w++]=s[i];
      r=e; continue;
    }
    s[w++]=s[r++];
  }
  s[w]=0;
}
// Markdown, for a screen with one font. The answer is drawn in SemiBold, so
// **bold** (and a "# " heading) is marked for the heavier Bold face instead:
// its characters get the high bit, HEAVY, which ASCII never uses and gfx
// draws from that face (spaces stay unmarked, so line breaking is unchanged).
// *Italic* has no face and just loses its stars, as do backticks. "* " and
// "+ " bullets become "- ". A line of nothing but marks and spaces ("---",
// "***", "- ** -") is a divider: it becomes a blank line, and a heading gets
// one above it, so sections still read as sections. Blank lines never stack. A star or "__" between two spaces
// or between two letters/digits is not emphasis and stays: "2 * 3", "x*y".
// A "**" with no partner on its line is a stray, and its marking is undone
// when the line ends, or when the finished text does. While `streaming`, marks
// at the very end are held back, since they may be the first half of "**";
// an open bold is shown as it arrives. In place on ASCII text: never longer.
constexpr unsigned char HEAVY = 0x80;
inline bool mdSpace(char c) { return !c || c==' ' || c=='\n'; }
inline bool mdMark(char c) { return c=='-' || c=='*' || c=='_' || c=='='; }
inline void unmark(char* s, bool streaming) {
  size_t r=0,w=0,openAt=0;
  char prev='\n';                     // last character kept, as read
  bool bol=true;                       // at the start of a line
  bool lead=true;                      // only indentation so far on this line
  bool heavy=false, heading=false;
  auto unheavy=[&]{ for (size_t i=openAt;i<w;++i) s[i]=(char)(s[i]&~HEAVY); heavy=false; };
  // End what is written so far with a blank line. Only called with the two
  // or more characters of a divider or "# " consumed, so it never overtakes r.
  auto paragraph=[&]{ if (!w) return; while (w<2 || s[w-1]!='\n' || s[w-2]!='\n') s[w++]='\n'; };
  while (s[r]) {
    if (bol) {
      bol=false;
      size_t j=r; int marks=0; bool only=true;
      for (; s[j] && s[j]!='\n'; ++j) {
        if (mdMark(s[j])) ++marks; else if (s[j]!=' ') { only=false; break; }
      }
      if (only && !s[j] && streaming) break;   // could still become a divider
      if (only && marks>=3) {
        r=s[j]?j+1:j;
        paragraph();
        bol=true; continue;
      }
    }
    char c=s[r];
    if (lead && c=='#') {
      size_t j=r; while (s[j]=='#') ++j;
      if (!s[j] && streaming) break;            // "##" still arriving
      if (j-r<=6 && s[j]==' ') {
        r=j+1; heading=true;
        if (w && s[w-1]=='\n') paragraph();
        continue;
      }
    }
    if (lead && (c=='*' || c=='+') && s[r+1]==' ') {
      s[w++]='-'; prev='-'; lead=false; ++r; continue;
    }
    if (c=='`') { ++r; continue; }
    if (c=='*' || (c=='_' && s[r+1]=='_')) {
      size_t j=r; while (s[j]==c) ++j;
      if (!s[j] && streaming) break;            // may be "**" arriving
      char next=s[j];
      bool spaced=mdSpace(prev) && mdSpace(next);
      bool inWord=wordChar(prev) && wordChar(next);
      if (spaced || inWord) {                   // not emphasis: keep it
        while (r<j) s[w++]=s[r++];
        prev=c; lead=false; continue;
      }
      if (j-r>=2) { if (heavy) heavy=false; else { heavy=true; openAt=w; } }
      r=j; continue;                            // emphasis: drop the run
    }
    ++r;
    // No leading blank lines, and never two in a row.
    if (c=='\n' && (!w || (w>=2 && s[w-1]=='\n' && s[w-2]=='\n'))) { bol=lead=true; continue; }
    if (c=='\n') {
      if (heavy) unheavy();                     // bold never spans a line break
      heading=false; bol=lead=true;
    } else if (c!=' ') lead=false;
    prev=c;
    s[w++]=(char)((heavy||heading) && c!=' ' && c!='\n' ? (unsigned char)c|HEAVY : (unsigned char)c);
  }
  if (heavy && !streaming) unheavy();
  s[w]=0;
}
// Convert UTF-8 to the font's characters without splitting multi-byte glyphs,
// with web citations shortened (unlink) and Markdown stripped (unmark);
// `streaming` for an answer still being written. Keep original UTF-8 elsewhere for follow-up requests.
inline void displayText(const char* src, char* dst, size_t cap, bool streaming=false) {
  if (!cap) return;
  size_t n=0;
  const unsigned char* p = reinterpret_cast<const unsigned char*>(src);
  while (*p && n+1<cap) {
    uint32_t cp=*p++;
    if (cp>=0xC2 && cp<=0xF4) {
      int extra=cp<0xE0?1:cp<0xF0?2:3;
      cp &= extra==1?0x1F:extra==2?0x0F:0x07;
      for (int i=0;i<extra;++i) {
        if ((*p&0xC0)!=0x80) { cp='?'; break; }
        cp=(cp<<6)|(*p++&0x3F);
      }
    }
    char c='?';
    if (cp>=32 && cp<127) c=static_cast<char>(cp);
    else if (cp=='\n') c='\n';
    else if (cp=='\r') continue;
    else if (cp=='\t' || cp==0xA0) c=' ';
    else if (cp==0x2018 || cp==0x2019) c='\'';
    else if (cp==0x201C || cp==0x201D) c='"';
    else if (cp==0x2013 || cp==0x2014) c='-';
    else if (cp==0x2022) c='*';
    else if (cp==0x2026) c='.';
    else for (unsigned char i=0;i<EXT_COUNT;++i) if (cp==EXT_CP[i]) { c=static_cast<char>(EXT_FIRST+i); break; }
    dst[n++]=c;
  }
  dst[n]=0;
  unlink(dst,streaming);
  unmark(dst,streaming);
}
// Produce one word-wrapped line; long words still make progress.
// The same breaks measured in pixels, for a proportional face: `adv(c)` is a
// character's advance, and the line ends before it would pass `width` or
// reach `cap` characters (the caller's buffer, less the terminator).
template <class Adv>
inline size_t lineW(const char* s, size_t pos, char* out, size_t cap, int width, Adv adv) {
  size_t end=pos, space=pos; int w=0;
  while (s[end] && s[end]!='\n' && end-pos<cap) {
    int a=adv(s[end]);
    if (w+a>width) break;
    w+=a;
    if (s[end]==' ') space=end;
    ++end;
  }
  size_t next=end;
  if (s[end]=='\n') ++next;
  else if (s[end] && s[end]!=' ' && space>pos) { end=space; next=space+1; }
  else if (s[end]==' ') ++next;
  else if (end==pos && s[end]) { ++end; next=end; }   // one glyph wider than the line: never stall
  memcpy(out,s+pos,end-pos); out[end-pos]=0;
  return next;
}
inline size_t line(const char* s, size_t pos, char* out, size_t columns) {
  size_t end=pos, space=pos;
  while (s[end] && s[end]!='\n' && end-pos<columns) {
    if (s[end]==' ') space=end;
    ++end;
  }
  size_t next=end;
  if (s[end]=='\n') ++next;
  else if (s[end] && s[end]!=' ' && space>pos) { end=space; next=space+1; }
  else if (s[end]==' ') ++next;
  memcpy(out,s+pos,end-pos); out[end-pos]=0;
  return next;
}
// Dictation that may say when to be reminded (2026-12-16: Notes' one New
// row takes notes and reminders alike). A note with none of these is saved as
// said, with no model call; one with any goes to the model, which gives the
// time apart or says there is none. So a false alarm costs a second, a miss
// a reminder: the list leans wide. Digits, and English and Turkish time
// words, matched in lower case on the raw UTF-8.
inline bool mentionsTime(const char* s) {
  static const char* const WORDS[] = {
    "remind", "tomorrow", "today", "tonight", "morning", "evening", "afternoon", "noon",
    "midnight", "minute", "hour", "o'clock", "oclock",
    "monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday",
    "next week", "weekend", "later",
    "hatırlat", "yarın", "bugün", "akşam", "sabah", "öğle", "saat", "dakika",
    "pazartesi", "salı", "çarşamba", "perşembe", "cuma", "pazar" };
  char low[256];
  size_t n = 0;
  for (; s && s[n] && n + 1 < sizeof(low); n++) {
    if (isdigit(static_cast<unsigned char>(s[n]))) return true;
    low[n] = (char)tolower(static_cast<unsigned char>(s[n]));
  }
  low[n] = 0;
  for (const char* w : WORDS) if (strstr(low, w)) return true;
  return false;
}
}
