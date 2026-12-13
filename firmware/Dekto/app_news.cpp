// app_news.cpp - BBC News: a list of headlines with a thumbnail each, and a
// story screen with the photo, the summary and how long ago it was posted.
// The data and the radio work are news.cpp's; this file only draws.
//
// The layout was settled on the Mac first (firmware/previews/news): three
// stories to a screen, the headline in two bold lines beside a 72 x 46
// thumbnail, the selection inverted. The story opens on a 400 x 108 photo
// strip, then the source and age, the headline and the summary; once the
// story's page has arrived its paragraphs replace the summary. The wheel
// scrolls, a line a detent and five when turned fast.
//
// Power follows Weather: what is cached draws at once; the radio comes up only
// when the stories are stale (or a picture is still missing), and goes back
// down on the way out if this screen was what brought it up.
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "net.h"
#include "news.h"
#include "news_parse.h"
#include "wallclock.h"
#include "assistant_text.h"
#include <time.h>

namespace {

constexpr int16_t ROW_H = 56, VISIBLE = 3;      // 168 of the 178 px between bar and keys
constexpr int16_t LINE_W = SCREEN_W - 2 * PAD_X;
constexpr int16_t THUMB_X = SCREEN_W - PAD_X - News::THUMB_W;
constexpr int16_t THUMB_GAP = 10;
constexpr int16_t PITCH = 20;                   // the 2x face's line
constexpr int16_t TEXT_W = SCREEN_W - PAD_X - (SAFE_X + ui::SCROLL_W + 6);   // clear of the thumb
constexpr int16_t VIEW_H = KEYS_SLIM - CONTENT_Y;
constexpr int16_t SCROLL_STEP = PITCH;
constexpr int16_t PARA_GAP = 10;                // between the story's paragraphs
constexpr uint32_t GIVE_UP_MS = 25000;
static_assert(CONTENT_Y + VISIBLE * ROW_H <= KEYS_SLIM, "three rows fit over the keys");

enum Screen : uint8_t { LIST, STORY };
Screen   screen = LIST;
uint8_t  sel = 0, top = 0;           // the list
uint8_t  story = 0;                  // the story open
int16_t  scroll = 0, docH = 0;
bool     busy = false;               // waiting on the feed
bool     asked = false;              // News::refresh() has been called for it
bool     owned = false;              // this screen turned the radio on
uint32_t deadline = 0, shownRev = 0;
char     shownAge[16] = "";

auto advB = [](char c) { return gfx::charW(c, 2, true); };
auto advR = [](char c) { return gfx::charW(c, 2, false); };

// Up to `maxLines` lines of `t`; the last one ends "..." when more is left.
// Returns the lines used. Draws nothing when `draw` is false (measuring).
template <class Adv>
int wrap(const char* t, int16_t x, int16_t y, int16_t w, int maxLines, bool bold, Adv adv, bool draw = true) {
  char line[120]; size_t pos = 0; int n = 0;
  while (t[pos] == ' ') ++pos;
  while (t[pos] && n < maxLines) {
    size_t next = AssistantText::lineW(t, pos, line, sizeof(line) - 1, w, adv);
    if (next == pos) break;
    if (n == maxLines - 1 && t[next]) {
      int16_t dots = gfx::textFW("...", 2, bold);
      AssistantText::lineW(t, pos, line, sizeof(line) - 4, w - dots, adv);
      size_t k = strlen(line);
      while (k && line[k - 1] == ' ') line[--k] = 0;
      strlcat(line, "...", sizeof(line));
    }
    int16_t ly = (int16_t)(y + n * PITCH);
    if (draw && ly > CONTENT_Y - PITCH && ly < KEYS_SLIM) gfx::textF(x, ly, line, 2, bold, gfx::BLACK);
    pos = next; n++;
    while (t[pos] == ' ' || t[pos] == '\n') ++pos;
  }
  return n;
}

// A 1-bit picture packed like the framebuffer, at any x, inside the clip.
void blit(const uint8_t* bits, int16_t x, int16_t y, int16_t w, int16_t h) {
  const int16_t s = (int16_t)((w + 7) / 8);
  int16_t c0, c1;
  gfx::getClip(c0, c1);
  if (x == 0 && w == SCREEN_W) {             // the photo: whole rows, copied
    for (int16_t r = 0; r < h; r++) {
      int16_t yy = y + r;
      if (yy < c0 || yy >= c1 || yy < 0 || yy >= SCREEN_H) continue;
      memcpy(Display::fb[yy], bits + r * s, Display::STRIDE);
      Display::markRows(yy, yy);
    }
    return;
  }
  for (int16_t r = 0; r < h; r++)
    for (int16_t c = 0; c < w; c++)
      gfx::pixel(x + c, y + r, (bits[r * s + (c >> 3)] >> (c & 7)) & 1 ? gfx::WHITE : gfx::BLACK);
}

// Waiting for a picture: the 25% grey in a hairline frame.
void placeholder(int16_t x, int16_t y, int16_t w, int16_t h) {
  gfx::fillRect(x, y, w, h, gfx::WHITE);
  gfx::gray25(x, y, w, h);
  gfx::rect(x, y, w, h, gfx::BLACK);
}

// ------------------------------------------------------------------ radio
// Brings the radio up for this screen if nothing else has it up.
void needNet() {
  if (Net::state() == Net::ONLINE || Net::radioUp()) return;
  owned = true;
  Net::joinBest();
}

void startRefresh() {
  if (busy) return;
  busy = true; asked = false;
  deadline = millis() + GIVE_UP_MS;
  needNet();
}

// "Updating" / "Now" / "12m" / "3h" / "--", as Weather does.
void drawAge() {
  char v[16];
  uint32_t a = News::ageSeconds();
  if (busy)               snprintf(v, sizeof(v), "Updating");
  else if (!News::have()) snprintf(v, sizeof(v), "--");
  else if (a < 90)        snprintf(v, sizeof(v), "Now");
  else if (a < 3600)      snprintf(v, sizeof(v), "%um", (unsigned)(a / 60));
  else                    snprintf(v, sizeof(v), "%uh", (unsigned)(a / 3600));
  if (!strcmp(v, shownAge)) return;
  strlcpy(shownAge, v, sizeof(shownAge));
  ui::topBarRight(shownAge);
}

// ------------------------------------------------------------------ list
void drawRow(uint8_t i) {
  int16_t y = CONTENT_Y + (int16_t)(i - top) * ROW_H;
  gfx::fillRect(0, y, SCREEN_W, ROW_H, gfx::WHITE);
  int16_t w = LINE_W;
  if (News::hasPicture(i)) {
    w -= News::THUMB_W + THUMB_GAP;
    int16_t ty = y + (ROW_H - 2 - News::THUMB_H) / 2;
    const uint8_t* t = News::thumb(i);
    if (t) blit(t, THUMB_X, ty, News::THUMB_W, News::THUMB_H);
    else placeholder(THUMB_X, ty, News::THUMB_W, News::THUMB_H);
  }
  int lines = wrap(News::title(i), PAD_X, 0, w, 2, true, advB, false);
  int16_t ty = y + (ROW_H - 2 - (lines * PITCH - 6)) / 2;    // the type's own 14 px, centred
  wrap(News::title(i), PAD_X, ty, w, 2, true, advB);
  if (i == sel) gfx::invertRect(0, y, SCREEN_W, ROW_H - 2);
  gfx::fillRect(0, y + ROW_H - 2, SCREEN_W, 2, gfx::BLACK);
}

void drawEmpty() {
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, VIEW_H, gfx::WHITE);
  const char* line = busy ? "Getting the news"
                   : News::failed() ? "Could not get the news"
                   : Net::state() != Net::ONLINE && !Net::enabled() ? "WiFi is off"
                   : "No news yet";
  gfx::textBCenter(SCREEN_W / 2, CONTENT_Y + VIEW_H / 2 - 7, line, 2, gfx::BLACK);
}

void drawList() {
  gfx::clipRows(CONTENT_Y, KEYS_SLIM);
  if (!News::have()) drawEmpty();
  else {
    gfx::fillRect(0, CONTENT_Y, SCREEN_W, VIEW_H, gfx::WHITE);
    for (uint8_t i = top; i < News::count() && i < top + VISIBLE; ++i) drawRow(i);
  }
  gfx::noClip();
}

void enterList() {
  screen = LIST;
  gfx::clear(gfx::WHITE);
  shownAge[0] = 0;
  ui::topBar("News");
  drawAge();
  drawList();
  ui::keys(News::have() ? "Open" : nullptr, "Back", "Desktop", "Refresh");
}

void keepVisible() {
  uint8_t n = News::count();
  if (sel >= n) sel = n ? (uint8_t)(n - 1) : 0;
  if (sel < top) top = sel;
  if (sel >= top + VISIBLE) top = (uint8_t)(sel - VISIBLE + 1);
  if (n > VISIBLE && top > n - VISIBLE) top = (uint8_t)(n - VISIBLE);
  News::focus(top);
}

// ------------------------------------------------------------------ story
// Lays the story out from `scroll` and returns the height of all of it.
int16_t drawStoryBody() {
  gfx::clipRows(CONTENT_Y, KEYS_SLIM);
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, VIEW_H, gfx::WHITE);
  int16_t y = CONTENT_Y - scroll;
  News::Photo ph = News::photoState(story);
  if (News::hasPicture(story) && ph != News::PHOTO_FAILED) {
    const uint8_t* p = News::photo(story);
    if (p) blit(p, 0, y, News::PHOTO_W, News::PHOTO_H);
    else placeholder(-1, y, SCREEN_W + 2, News::PHOTO_H);
    y += News::PHOTO_H;
    gfx::fillRect(0, y, SCREEN_W, 2, gfx::BLACK);
    y += 2;
  }
  y += 7;
  char meta[48] = "BBC News", when[24];
  NewsParse::ago(Clock::valid() ? (uint32_t)time(nullptr) : 0, News::published(story), when, sizeof(when));
  if (when[0]) { strlcat(meta, ", ", sizeof(meta)); strlcat(meta, when, sizeof(meta)); }
  gfx::text(PAD_X, y, meta, 1, gfx::BLACK);
  y += 16;
  y += (int16_t)(wrap(News::title(story), PAD_X, y, TEXT_W, 5, true, advB) * PITCH + 8);
  const char* body = News::text(story);
  if (body) {
    // A paragraph at a time; the ones far below the view are measured, not drawn.
    static char para[2048];
    for (const char* p = body; *p; ) {
      const char* nl = strchr(p, '\n');
      size_t k = nl ? (size_t)(nl - p) : strlen(p);
      if (k >= sizeof(para)) k = sizeof(para) - 1;
      memcpy(para, p, k); para[k] = 0;
      y += (int16_t)(wrap(para, PAD_X, y, TEXT_W, 99, false, advR) * PITCH + PARA_GAP);
      p = nl ? nl + 1 : p + k;
    }
    y -= PARA_GAP;
  } else {
    y += (int16_t)(wrap(News::summary(story), PAD_X, y, TEXT_W, 14, false, advR) * PITCH);
    if (News::textState(story) == News::TEXT_LOADING) {
      y += 8;
      gfx::text(PAD_X, y, "Getting the whole story...", 1, gfx::BLACK);
      y += 10;
    }
  }
  int16_t h = (int16_t)(y + scroll - CONTENT_Y + 8);
  gfx::noClip();
  gfx::fillRect(SCREEN_W - SAFE_X - ui::SCROLL_W, CONTENT_Y, ui::SCROLL_W, VIEW_H, gfx::WHITE);
  ui::scrollMark(SCREEN_W - SAFE_X - ui::SCROLL_W, CONTENT_Y, VIEW_H, (float)scroll, (float)VIEW_H, (float)h);
  return h;
}

void drawStory() { docH = drawStoryBody(); }

void openStory(uint8_t i) {
  screen = STORY;
  story = i; scroll = 0;
  News::wantPhoto(i);
  News::wantText(i);
  if ((News::photoState(i) != News::PHOTO_READY && News::hasPicture(i)) ||
      News::textState(i) == News::TEXT_LOADING) needNet();
  gfx::clear(gfx::WHITE);
  char pos[12];
  snprintf(pos, sizeof(pos), "%u/%u", (unsigned)(i + 1), (unsigned)News::count());
  ui::topBar("News", pos);
  drawStory();
  ui::keys("Next", "List", "Desktop");
}

// ------------------------------------------------------------------ app
void enter() {
  busy = false; asked = false;
  // Whether a refresh is under way is settled first, so the first frame
  // already says "Getting the news" rather than "No news yet".
  if (News::fetching()) { busy = true; asked = true; deadline = millis() + GIVE_UP_MS; }
  else if (!News::fresh()) startRefresh();
  if (screen == STORY && story < News::count()) { openStory(story); }
  else { keepVisible(); enterList(); }
  shownRev = News::revision();
}

void leave() {
  News::stop();
  busy = false;
  if (owned) Net::radioOff();               // ours, and nothing else was using it
  owned = false;
}

bool event(const Event& e) {
  if (screen == STORY) {
    switch (e.type) {
      case EV_ENC: {
        int16_t maxScroll = docH > VIEW_H ? (int16_t)(docH - VIEW_H) : 0;
        // A whole story is a few thousand pixels: a fast turn moves by
        // five lines a detent, so the end is a few flicks away.
        int16_t v = e.v, step = (int16_t)(SCROLL_STEP * (v > 2 || v < -2 ? 5 : 1));
        int16_t next = (int16_t)(scroll + v * step);
        if (next < 0) next = 0;
        if (next > maxScroll) next = maxScroll;
        if (next == scroll) return true;
        scroll = next;
        Buzzer::sfx(SFX_TICK);
        drawStory();
        return true;
      }
      case EV_SELECT: case EV_SELECT_LONG: {
        uint8_t n = News::count();
        if (!n) return true;
        Buzzer::sfx(SFX_SELECT);
        sel = (uint8_t)((story + 1) % n);
        keepVisible();
        openStory(sel);
        return true;
      }
      case EV_BACK:
        Buzzer::sfx(SFX_BACK);
        sel = story;
        keepVisible();
        enterList();
        return true;
      default: return false;
    }
  }
  switch (e.type) {
    case EV_ENC: {
      uint8_t n = News::count();
      if (!n) return true;
      int16_t to = (int16_t)(sel + e.v);
      if (to < 0) to = 0;
      if (to > n - 1) to = (int16_t)(n - 1);
      if (to == sel) { Buzzer::sfx(SFX_DENY); return true; }
      uint8_t oldTop = top;
      uint8_t was = sel;
      sel = (uint8_t)to;
      keepVisible();
      Buzzer::sfx(SFX_TICK);
      gfx::clipRows(CONTENT_Y, KEYS_SLIM);
      if (top != oldTop) { gfx::noClip(); drawList(); }
      else { drawRow(was); drawRow(sel); gfx::noClip(); }
      return true;
    }
    case EV_SELECT:
      if (!News::have()) return true;
      Buzzer::sfx(SFX_SELECT);
      openStory(sel);
      return true;
    case EV_SELECT_LONG:
      if (busy) return true;
      Buzzer::sfx(SFX_SELECT);
      startRefresh();
      drawAge();
      if (!News::have()) drawList();
      return true;
    default: return false;
  }
}

void tick(uint32_t now) {
  if (busy) {
    if (!asked && Net::state() == Net::ONLINE) { asked = News::refresh(); }
    else if (asked && !News::fetching()) {
      busy = false;
      if (!News::have() || News::failed()) Buzzer::sfx(SFX_DENY, CAT_ALERT);
      if (screen == LIST) {
        if (News::have() && !News::failed()) { sel = 0; top = 0; keepVisible(); }
        ui::keys(News::have() ? "Open" : nullptr, "Back", "Desktop", "Refresh");
        drawList();
      }
      shownRev = News::revision();
    } else if (!asked && (int32_t)(now - deadline) >= 0) {   // no network, or it never came
      busy = false;
      Buzzer::sfx(SFX_DENY, CAT_ALERT);
      if (screen == LIST) drawList();
    }
  }
  if (News::revision() != shownRev) {
    shownRev = News::revision();
    if (screen == LIST) drawList();
    else drawStory();
  }
  if (screen == LIST) drawAge();
}

}  // namespace

const App app_news = { "News", iconNews, enter, leave, event, tick, 100 };
