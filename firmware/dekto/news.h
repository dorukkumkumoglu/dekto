// news.h - BBC News: the World section's stories with a picture each.
//
// The feed is one HTTPS GET of about 25 KB (feeds.bbci.co.uk redirects plain
// HTTP to it). The pictures come over plain HTTP from ichef.bbci.co.uk: a
// 240 px JPEG of about 6 KB for each thumbnail, and a 480 px one of about
// 20 KB for the story being read. They are decoded by the TJpgDec that is in
// the ESP32-S3's ROM, so no library is added and no flash is spent on it, then
// dithered to 1 bit (news_img.h) and the JPEG thrown away.
//
// The feed only has a one-line summary, so the story on screen also fetches
// its BBC page over HTTPS and keeps the paragraphs (NewsParse::articleText).
// The page is ~430 KB but the story ends about half way in: the read stops
// at </article>, and the text kept is at most TEXT_CAP.
//
// One worker task does all of it, one request at a time, in this order: a
// feed that was asked for, the photo of the story on screen, its text, then
// the thumbnails nearest the list's selection. It never touches the screen; the
// loop task publishes what it finished (poll()) and the app redraws when
// revision() moves.
//
// Everything lives in PSRAM and survives until deep sleep, so coming back to
// News shows the last stories at once. Like Weather it never brings the radio
// up itself: the app does that, and only when the stories are stale.
#pragma once
#include "config.h"

namespace News {

constexpr uint8_t  MAX = 30;                     // the BBC's front page is about 30
constexpr int16_t  THUMB_W = 178, THUMB_H = 80;   // a newspaper column wide
constexpr int16_t  PHOTO_W = SCREEN_W, PHOTO_H = 108;
constexpr uint32_t MAX_AGE_S = 15 * 60;

void poll();                    // loop task, every loop: publishes, keeps the worker going
uint32_t generation();          // moves only on a new feed
const char* link(uint8_t i);    // stable identity across feed refreshes
uint32_t revision();            // moves whenever anything new can be drawn

bool refresh();                 // asks for the feed; false when offline or already asked
bool fetching();                // the feed is being fetched
bool failed();                  // the last feed fetch did not work
bool have();
bool fresh();                   // fetched less than MAX_AGE_S ago
uint32_t ageSeconds();          // since the last fetch; 0xFFFFFFFF when unknown

uint8_t     count();
const char* title(uint8_t i);   // in the font's encoding
const char* summary(uint8_t i);
uint32_t    published(uint8_t i);   // Unix time, 0 when the feed did not say
bool        hasPicture(uint8_t i);

// 1 bit, packed like Display::fb. Null until it has arrived.
const uint8_t* thumb(uint8_t i);    // THUMB_W x THUMB_H
void focus(uint8_t i);              // the list's selection: thumbnails near it first

enum Photo : uint8_t { PHOTO_NONE, PHOTO_LOADING, PHOTO_READY, PHOTO_FAILED };
void           wantPhoto(uint8_t i);   // the story on screen; replaces any earlier ask
Photo          photoState(uint8_t i);
const uint8_t* photo(uint8_t i);       // PHOTO_W x PHOTO_H, when READY

// The story's own text, paragraphs split by '\n'. Only article pages have
// one (NewsParse::isArticle); for the rest the state stays TEXT_NONE.
enum Text : uint8_t { TEXT_NONE, TEXT_LOADING, TEXT_READY, TEXT_FAILED };
constexpr size_t TEXT_CAP = 16 * 1024;     // the longest seen was ~15 KB
void        wantText(uint8_t i);        // the story on screen; replaces any earlier ask
Text        textState(uint8_t i);
const char* text(uint8_t i);            // when READY

// The app is going: finish what is in hand and stop. Stories stay.
void stop();

}  // namespace News
