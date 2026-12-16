// news.cpp - see news.h. Device only: the host tests cover news_parse.h and
// news_img.h, which hold everything here that is not radio or ROM.
#include "news.h"
#include "news_parse.h"
#include "news_img.h"
#include "net.h"
#include "power.h"
#include <esp_http_client.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <atomic>
#include "esp32s3/rom/tjpgd.h"

namespace News {
namespace {

constexpr const char* FEED_URL = "https://feeds.bbci.co.uk/news/world/rss.xml";
constexpr size_t   FEED_CAP = 96 * 1024;      // the feed is ~25 KB; room for a busy day
constexpr size_t   JPEG_CAP = 96 * 1024;      // a 480 px BBC picture is ~20 KB
constexpr size_t   PAGE_CAP = 384 * 1024;     // a story page; its </article> comes at ~180-230 KB
constexpr int      PHOTO_WIDTH = 480;         // asked of the BBC for the story photo
constexpr int16_t  THUMB_STRIDE = (THUMB_W + 7) / 8, PHOTO_STRIDE = PHOTO_W / 8;
constexpr uint32_t IMG_RETRY_MS = 30000;      // after the network failed twice running
// Where the crop is centred: across the middle, a little above half way down,
// which is where a news photo keeps its faces.
constexpr float FOCUS_X = 0.5f, FOCUS_Y = 0.4f;

enum : uint8_t { T_NONE, T_READY, T_FAILED };

struct Story {
  NewsParse::Item it;
  uint8_t thumb[THUMB_STRIDE * THUMB_H];
  uint8_t thumbState;           // T_*, written by the worker with release
};

void* psram(size_t n) {
  void* p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : calloc(1, n);
}

// ---- the loop task's
Story*   lists[2] = { nullptr, nullptr };
uint8_t  counts[2] = { 0, 0 };
uint8_t  active = 0;
uint32_t listGen = 0;            // moves with each published feed
uint32_t fetchedMs = 0;
bool     haveList = false, feedBusy = false, lastFailed = false, boosted = false;
uint32_t rev = 1, seenThumbs = 0, seenPhoto = 0, seenText = 0, imgRetryAt = 0;
uint8_t* photoBits = nullptr;
char*    textBuf = nullptr;          // TEXT_CAP, written by the worker while textSt is LOADING

// ---- shared with the worker
std::atomic<bool>     running{false}, stopReq{false}, wantFeed{false}, cpuBusy{false}, imgTrouble{false};
std::atomic<uint8_t>  activeA{0}, countA{0}, focusAt{0};
std::atomic<uint32_t> genA{0};
std::atomic<uint8_t>  feedResult{0};         // 0 nothing, 1 a list is staged, 2 it failed
uint8_t               stagedIdx = 0, stagedCount = 0;   // valid while feedResult is 1
std::atomic<int8_t>   thumbList{-1};          // the list the worker fills thumbnails in
std::atomic<uint8_t>  thumbCount{0};
std::atomic<uint32_t> thumbsDone{0};
std::atomic<uint32_t> photoAsk{0}, photoKey{0};   // (gen << 8) | (index + 1); 0 = none
std::atomic<uint8_t>  photoSt{PHOTO_NONE};
std::atomic<uint32_t> textAsk{0}, textKey{0};     // as photoAsk / photoKey
std::atomic<uint8_t>  textSt{TEXT_NONE};

uint32_t keyFor(uint8_t i) { return (listGen << 8) | (uint32_t)(i + 1); }
bool stopping() { return stopReq.load(std::memory_order_relaxed); }

// ------------------------------------------------------------------ HTTP
// GET into buf, NUL-terminated. Returns the HTTP status (200 with the body in
// hand), or -1 when the network failed. Follows two redirects. With `stopAt`
// the read ends once that text has arrived, and a body that fills `buf`
// counts as whole: the caller wants only the start of it.
int get(const char* url, uint8_t* buf, size_t cap, size_t& len, const char* stopAt = nullptr) {
  len = 0;
  esp_http_client_config_t c = {};
  c.url = url;
  c.timeout_ms = 8000;
  c.buffer_size = 2048;
  c.buffer_size_tx = 1024;
  c.crt_bundle_attach = esp_crt_bundle_attach;   // the Assistant's trust store
  c.user_agent = "Dekto";
  c.disable_auto_redirect = true;
  esp_http_client_handle_t h = esp_http_client_init(&c);
  if (!h) return -1;
  int status = -1;
  for (int hop = 0; hop < 3; ++hop) {
    if (esp_http_client_open(h, 0) != ESP_OK) break;
    int64_t length = esp_http_client_fetch_headers(h);
    status = esp_http_client_get_status_code(h);
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
      esp_http_client_flush_response(h, nullptr);
      if (esp_http_client_set_redirection(h) != ESP_OK) break;
      esp_http_client_close(h);
      status = -1;
      continue;
    }
    if (status != 200) break;
    const size_t markLen = stopAt ? strlen(stopAt) : 0;
    bool found = false;
    while (len + 1 < cap && !stopping()) {
      int r = esp_http_client_read(h, (char*)buf + len, (int)(cap - 1 - len));
      if (r <= 0) break;
      size_t from = len > markLen ? len - markLen : 0;   // the mark may straddle two reads
      len += (size_t)r;
      if (stopAt) {
        buf[len] = 0;
        if (strstr((const char*)buf + from, stopAt)) { found = true; break; }
      }
    }
    bool whole = found || (stopAt && len + 1 >= cap) ||
                 (length > 0 ? (int64_t)len == length : esp_http_client_is_complete_data_received(h));
    if (!whole || !len) { status = -1; len = 0; }
    break;
  }
  buf[len] = 0;
  esp_http_client_close(h);
  esp_http_client_cleanup(h);
  return status;
}

// ------------------------------------------------------------------ JPEG
struct Jpeg { const uint8_t* p; size_t n, pos; uint8_t* g; int w, h; };

UINT jpegIn(JDEC* jd, BYTE* buf, UINT n) {
  Jpeg* s = (Jpeg*)jd->device;
  if (n > s->n - s->pos) n = (UINT)(s->n - s->pos);
  if (buf) memcpy(buf, s->p + s->pos, n);
  s->pos += n;
  return n;
}
UINT jpegOut(JDEC* jd, void* bmp, JRECT* r) {
  Jpeg* s = (Jpeg*)jd->device;
  const uint8_t* px = (const uint8_t*)bmp;
  for (int y = r->top; y <= r->bottom; ++y)
    for (int x = r->left; x <= r->right; ++x, px += 3)
      if (x < s->w && y < s->h) s->g[y * s->w + x] = (uint8_t)((px[0] * 77 + px[1] * 150 + px[2] * 29) >> 8);
  return 1;
}

// Decodes to greyscale at the smallest of 1, 1/2, 1/4 and 1/8 that is still
// at least `minW` wide, so a 240 px picture for a 72 px thumbnail is decoded
// at 120. The caller frees *out.
bool decode(const uint8_t* jpg, size_t n, int minW, uint8_t** out, int& w, int& h) {
  constexpr size_t POOL = 4096;          // TJpgDec R0.01 wants ~3.1 KB
  void* pool = malloc(POOL);
  if (!pool) return false;
  Jpeg s = { jpg, n, 0, nullptr, 0, 0 };
  JDEC jd;
  bool ok = false;
  if (jd_prepare(&jd, jpegIn, pool, POOL, &s) == JDR_OK) {
    uint8_t scale = 0;
    while (scale < 3 && (int)(jd.width >> (scale + 1)) >= minW) ++scale;
    s.w = (int)(jd.width >> scale); s.h = (int)(jd.height >> scale);
    s.g = s.w > 0 && s.h > 0 ? (uint8_t*)psram((size_t)s.w * s.h) : nullptr;
    if (s.g && jd_decomp(&jd, jpegOut, scale) == JDR_OK) ok = true;
    if (!ok) { free(s.g); s.g = nullptr; }
  }
  free(pool);
  *out = s.g; w = s.w; h = s.h;
  return ok;
}

// Fetches, decodes and dithers one picture into `bits` (dw x dh).
// -1 network, 0 the picture itself was no good, 1 done.
int picture(const char* url, uint8_t* jpg, int dw, int dh, uint8_t* bits) {
  size_t len;
  int st = get(url, jpg, JPEG_CAP, len);
  if (st < 0) return -1;
  if (st != 200) return 0;
  cpuBusy.store(true);
  uint8_t* g = nullptr; int w = 0, h = 0;
  int result = 0;
  if (decode(jpg, len, dw, &g, w, h)) {
    uint8_t* scratch = (uint8_t*)psram((size_t)dw * dh);
    if (scratch && NewsImg::toBits(g, w, h, FOCUS_X, FOCUS_Y, dw, dh, scratch, bits)) result = 1;
    free(scratch);
  }
  free(g);
  cpuBusy.store(false);
  return result;
}

// ------------------------------------------------------------------ jobs
void doFeed() {
  wantFeed.store(false);
  uint8_t st = (uint8_t)(1 - activeA.load());
  uint8_t* buf = (uint8_t*)psram(FEED_CAP);
  NewsParse::Item* items = (NewsParse::Item*)psram(sizeof(NewsParse::Item) * MAX);
  uint8_t n = 0;
  if (buf && items && lists[st]) {
    size_t len;
    cpuBusy.store(true);                 // the TLS handshake is the slow part at 80 MHz
    int code = get(FEED_URL, buf, FEED_CAP, len);
    if (code == 200) n = NewsParse::parse((const char*)buf, items, MAX);
    cpuBusy.store(false);
    for (uint8_t i = 0; i < n; ++i) {
      lists[st][i].it = items[i];
      lists[st][i].thumbState = T_NONE;
    }
  }
  free(items);
  free(buf);
  if (n) {
    stagedIdx = st; stagedCount = n;
    thumbCount.store(n);
    thumbList.store((int8_t)st);
  }
  feedResult.store(n ? 1 : 2, std::memory_order_release);
}

// -1 network, 0 nothing was wanted, 1 done (or given up on that picture).
int doPhoto(uint8_t* jpg) {
  uint32_t ask = photoAsk.load();
  if (!ask || ask == photoKey.load()) return 0;
  photoSt.store(PHOTO_LOADING);
  photoKey.store(ask, std::memory_order_release);
  uint8_t idx = (uint8_t)((ask & 0xFF) - 1);
  if ((ask >> 8) != genA.load() || idx >= countA.load() || !photoBits) {
    photoSt.store(PHOTO_FAILED, std::memory_order_release);
    return 1;
  }
  const char* img = lists[activeA.load()][idx].it.img;
  char url[NewsParse::URL_CAP + 8];
  int r = -1;
  if (NewsParse::imageUrl(img, PHOTO_WIDTH, url, sizeof(url)))
    r = picture(url, jpg, PHOTO_W, PHOTO_H, photoBits);
  // No 480 of this one: the feed's own 240, stretched, beats no picture.
  if (r == 0 && NewsParse::imageUrl(img, 0, url, sizeof(url)))
    r = picture(url, jpg, PHOTO_W, PHOTO_H, photoBits);
  if (r < 0 && photoAsk.load() == ask) {
    photoKey.store(0);                 // ask again once the network is back
    photoSt.store(PHOTO_NONE, std::memory_order_release);
    return -1;
  }
  photoSt.store(r > 0 ? PHOTO_READY : PHOTO_FAILED, std::memory_order_release);
  return 1;
}

// The story's page, down to its text. Same returns as doPhoto.
int doText() {
  uint32_t ask = textAsk.load();
  if (!ask || ask == textKey.load()) return 0;
  textSt.store(TEXT_LOADING);
  textKey.store(ask, std::memory_order_release);
  uint8_t idx = (uint8_t)((ask & 0xFF) - 1);
  if ((ask >> 8) != genA.load() || idx >= countA.load() || !textBuf) {
    textSt.store(TEXT_FAILED, std::memory_order_release);
    return 1;
  }
  char url[NewsParse::URL_CAP];
  strlcpy(url, lists[activeA.load()][idx].it.link, sizeof(url));
  uint8_t* page = (uint8_t*)heap_caps_malloc(PAGE_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  int r = 0;
  if (page) {
    size_t len;
    cpuBusy.store(true);                 // TLS, and ~200 KB of it
    int st = get(url, page, PAGE_CAP, len, "</article>");
    if (st < 0) r = -1;
    else if (st == 200) r = NewsParse::articleText((const char*)page, textBuf, TEXT_CAP) ? 1 : 0;
    cpuBusy.store(false);
    free(page);
  }
  if (r < 0 && textAsk.load() == ask) {
    textKey.store(0);                    // ask again once the network is back
    textSt.store(TEXT_NONE, std::memory_order_release);
    return -1;
  }
  textSt.store(r > 0 ? TEXT_READY : TEXT_FAILED, std::memory_order_release);
  return 1;
}

int doThumb(uint8_t* jpg) {
  int8_t li = thumbList.load();
  uint8_t n = thumbCount.load();
  if (li < 0 || !n) return 0;
  Story* L = lists[li];
  uint8_t from = focusAt.load();
  from = from ? (uint8_t)(from - 1) : 0;
  int pick = -1;
  for (uint8_t k = 0; k < n && pick < 0; ++k) {
    uint8_t i = (uint8_t)((from + k) % n);
    if (__atomic_load_n(&L[i].thumbState, __ATOMIC_ACQUIRE) == T_NONE) pick = i;
  }
  if (pick < 0) return 0;
  Story& s = L[pick];
  char url[NewsParse::URL_CAP + 8];
  int r = 0;
  if (NewsParse::imageUrl(s.it.img, 0, url, sizeof(url)))
    r = picture(url, jpg, THUMB_W, THUMB_H, s.thumb);
  if (r < 0) return -1;
  __atomic_store_n(&s.thumbState, r > 0 ? T_READY : T_FAILED, __ATOMIC_RELEASE);
  thumbsDone.fetch_add(1, std::memory_order_release);
  return 1;
}

void worker(void*) {
  uint8_t* jpg = (uint8_t*)psram(JPEG_CAP);
  uint8_t netFails = 0;
  if (!jpg) imgTrouble.store(true);
  while (!stopping()) {
    if (wantFeed.load() && feedResult.load(std::memory_order_acquire) == 0) { doFeed(); continue; }
    if (wantFeed.load()) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }   // the last one is not published yet
    if (imgTrouble.load()) break;
    int r = doPhoto(jpg);
    if (r == 0) r = doText();
    if (r == 0) r = doThumb(jpg);
    if (r == 0) break;                                  // nothing left
    netFails = r < 0 ? (uint8_t)(netFails + 1) : 0;
    if (netFails >= 2) { imgTrouble.store(true); break; }
  }
  free(jpg);
  cpuBusy.store(false);
  running.store(false, std::memory_order_release);
  vTaskDelete(nullptr);
}

bool imagesWanted() {
  if (imgTrouble.load() || (int32_t)(millis() - imgRetryAt) < 0) return false;
  uint32_t ask = photoAsk.load();
  if (ask && ask != photoKey.load()) return true;
  ask = textAsk.load();
  if (ask && ask != textKey.load()) return true;
  int8_t li = thumbList.load();
  if (li < 0 || li != (int8_t)active || !haveList) return false;   // a staged list: wait for it
  for (uint8_t i = 0; i < counts[active]; ++i)
    if (__atomic_load_n(&lists[active][i].thumbState, __ATOMIC_ACQUIRE) == T_NONE) return true;
  return false;
}

void kick() {
  if (running.load() || stopReq.load() || Net::state() != Net::ONLINE) return;
  if (!wantFeed.load() && !imagesWanted()) return;
  running.store(true);
  // TLS wants its stack in internal RAM; freed when the worker ends.
  if (xTaskCreate(worker, "news", 12288, nullptr, 1, nullptr) != pdPASS) {
    running.store(false);
    imgRetryAt = millis() + IMG_RETRY_MS;
    if (wantFeed.exchange(false)) {
      feedBusy = false; lastFailed = true; ++rev;
    }
  }
}

bool ensureBuffers() {
  for (auto& l : lists) if (!l) l = (Story*)psram(sizeof(Story) * MAX);
  if (!photoBits) photoBits = (uint8_t*)psram((size_t)PHOTO_STRIDE * PHOTO_H);
  if (!textBuf) textBuf = (char*)psram(TEXT_CAP);
  return lists[0] && lists[1] && photoBits && textBuf;
}

}  // namespace

void poll() {
  uint8_t fr = feedResult.load(std::memory_order_acquire);
  if (fr) {
    if (fr == 1) {
      active = stagedIdx; counts[active] = stagedCount;
      ++listGen; haveList = true; lastFailed = false;
      fetchedMs = millis();
      genA.store(listGen); countA.store(stagedCount); activeA.store(active);
    } else {
      lastFailed = true;
    }
    feedBusy = false;
    feedResult.store(0, std::memory_order_release);
    ++rev;
  }
  uint32_t td = thumbsDone.load(std::memory_order_acquire);
  if (td != seenThumbs) { seenThumbs = td; ++rev; }
  uint32_t ps = photoSt.load(std::memory_order_acquire) | photoKey.load() << 2;
  if (ps != seenPhoto) { seenPhoto = ps; ++rev; }
  uint32_t ts = textSt.load(std::memory_order_acquire) | textKey.load() << 2;
  if (ts != seenText) { seenText = ts; ++rev; }
  bool cpu = cpuBusy.load();
  if (cpu != boosted) { Power::boost(cpu); boosted = cpu; }
  if (!running.load(std::memory_order_acquire) && imgTrouble.load()) {
    imgTrouble.store(false);
    imgRetryAt = millis() + IMG_RETRY_MS;
  }
  if (feedBusy && !running.load() && Net::state() != Net::ONLINE) {
    // Asked for, then the network went: count it as failed rather than hang.
    wantFeed.store(false); feedBusy = false; lastFailed = true; ++rev;
  }
  kick();
}

uint32_t revision() { return rev; }
uint32_t generation() { return listGen; }
const char* link(uint8_t i) { return i < count() ? lists[active][i].it.link : ""; }

bool refresh() {
  if (feedBusy) return true;
  if (Net::state() != Net::ONLINE || !ensureBuffers()) return false;
  feedBusy = true;
  stopReq.store(false);
  wantFeed.store(true);
  kick();
  return true;
}

bool fetching() { return feedBusy; }
bool failed() { return lastFailed; }
bool have() { return haveList && counts[active] > 0; }
uint32_t ageSeconds() { return haveList ? (millis() - fetchedMs) / 1000 : 0xFFFFFFFFu; }
bool fresh() { return have() && ageSeconds() <= MAX_AGE_S; }

uint8_t count() { return haveList ? counts[active] : 0; }
const char* title(uint8_t i) { return i < count() ? lists[active][i].it.title : ""; }
const char* summary(uint8_t i) { return i < count() ? lists[active][i].it.summary : ""; }
uint32_t published(uint8_t i) { return i < count() ? lists[active][i].it.at : 0; }
bool hasPicture(uint8_t i) { return i < count() && lists[active][i].it.img[0]; }

const uint8_t* thumb(uint8_t i) {
  if (i >= count() || thumbList.load() != (int8_t)active) return nullptr;
  Story& s = lists[active][i];
  return __atomic_load_n(&s.thumbState, __ATOMIC_ACQUIRE) == T_READY ? s.thumb : nullptr;
}

void focus(uint8_t i) { focusAt.store(i); stopReq.store(false); }

void wantPhoto(uint8_t i) {
  if (i >= count() || !hasPicture(i)) return;
  stopReq.store(false);
  photoAsk.store(keyFor(i));
  kick();
}

Photo photoState(uint8_t i) {
  if (i >= count() || !hasPicture(i)) return PHOTO_NONE;
  uint32_t k = keyFor(i);
  if (photoKey.load(std::memory_order_acquire) != k) return photoAsk.load() == k ? PHOTO_LOADING : PHOTO_NONE;
  return (Photo)photoSt.load(std::memory_order_acquire);
}

const uint8_t* photo(uint8_t i) { return photoState(i) == PHOTO_READY ? photoBits : nullptr; }

static bool isArticle(uint8_t i) { return i < count() && NewsParse::isArticle(lists[active][i].it.link); }

void wantText(uint8_t i) {
  if (!isArticle(i)) return;
  stopReq.store(false);
  textAsk.store(keyFor(i));
  kick();
}

Text textState(uint8_t i) {
  if (!isArticle(i)) return TEXT_NONE;
  uint32_t k = keyFor(i);
  if (textKey.load(std::memory_order_acquire) != k) return textAsk.load() == k ? TEXT_LOADING : TEXT_NONE;
  return (Text)textSt.load(std::memory_order_acquire);
}

const char* text(uint8_t i) { return textState(i) == TEXT_READY ? textBuf : nullptr; }

void stop() { stopReq.store(true); }

}  // namespace News
