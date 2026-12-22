// keysetup.cpp - the setup hotspot and its page. See keysetup.h.
//
// The core's WebServer (wrapped in SetupServer, below, so spare connections
// cannot hold up a request), polled from tick(), and its DNSServer, which
// answers on its own: one person, one small page, so a task of its own would
// buy nothing. Both are created when the hotspot comes up and deleted when it
// goes down, and the page buffer lives in PSRAM only for that time, so the
// setup costs no RAM the rest of the time.
#include "keysetup.h"
#include "keysetup_page.h"
#include "assistant.h"
#include "net.h"
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <esp_random.h>
#include <esp_mac.h>
#include <esp_heap_caps.h>

namespace KeySetup {
namespace {

namespace P = KeySetupPage;

constexpr char ADDRESS[] = "192.168.4.1";
constexpr uint32_t SCAN_MAX_MS = 10000;      // Net gives up sooner; this is a backstop
constexpr uint32_t LINGER_MS = 1500;         // for the last page to reach the phone

Phase      ph = OFF;
Tab        first = TAB_KEY;
char       apName[16] = {};
char       apPass[P::PASS_LEN + 1] = {};
uint32_t   scanAt = 0, lastAt = 0, closeAt = 0;
bool       kSaved = false, kRemoved = false;
// Networks added this session. They are saved already, and Net keeps the
// newest first, so they are its first nWifi.
uint8_t    nWifi = 0;
char       wSsid[Net::SSID_CAP] = {};        // see wifi() in keysetup.h
char       tries[Net::MAX_SAVED][Net::SSID_CAP] = {};   // the order to join in
uint8_t    nTries = 0, tryAt = 0;
Net::Fail  firstFail = Net::FAIL_NONE;
P::Ap      aps[Net::MAX_SCAN];
uint8_t    nAps = 0;
// The core's WebServer takes one connection at a time, and once it has taken
// one it waits up to 5 s for that connection's request before it accepts the
// next. Phones open spare connections they may never use (and their system
// probes open more), so a tap's request queued behind an idle one and the page
// seemed to need a second tap. This keeps every waiting connection in a small
// pool and hands the base class whichever one has a request in, so an idle
// connection never holds up a real one.
class SetupServer : public WebServer {
public:
  using WebServer::WebServer;
  void handleClient() override {
    const uint32_t now = millis();
    for (;;) {                                   // take everything waiting
      NetworkClient c = _server.accept();
      if (!c) break;
      int8_t slot = -1;
      for (uint8_t i = 0; i < POOL; i++) if (!pool[i]) { slot = i; break; }
      if (slot < 0) {                            // full: the oldest goes
        slot = 0;
        for (uint8_t i = 1; i < POOL; i++) if ((int32_t)(at[i] - at[slot]) < 0) slot = i;
        pool[slot].stop();
      }
      pool[slot] = c; at[slot] = now;
    }
    for (uint8_t i = 0; i < POOL; i++) {
      if (!pool[i]) continue;
      if (pool[i].available()) {                 // a request: serve it now
        _currentClient = pool[i];
        pool[i] = NetworkClient();
        _currentStatus = HC_WAIT_READ;
        _statusChange = millis();
        WebServer::handleClient();               // parses, answers, lets it go
      } else if (!pool[i].connected() || (int32_t)(now - at[i]) > IDLE_MS) {
        pool[i].stop();
        pool[i] = NetworkClient();
      }
    }
  }
  void drop() { for (auto& c : pool) { if (c) c.stop(); c = NetworkClient(); } }
private:
  static constexpr uint8_t  POOL = 6;
  static constexpr int32_t  IDLE_MS = 15000;     // a spare kept longer is no use
  NetworkClient pool[POOL];
  uint32_t      at[POOL] = {};
};

SetupServer* web = nullptr;
DNSServer* dns = nullptr;
char*      buf = nullptr;

bool changed() { return kSaved || kRemoved || nWifi; }

// How long since `t`, as of `now`. The request handlers stamp lastAt and
// closeAt with millis(), which can be later than the `now` tick() was handed:
// a plain now - t then wraps to ~49 days, and the hotspot closed as "timed
// out" the moment a slow page (the WiFi list) was served. Never negative.
uint32_t since(uint32_t now, uint32_t t) {
  int32_t d = (int32_t)(now - t);
  return d > 0 ? (uint32_t)d : 0;
}
bool hotspotUp() { return ph == WAITING || ph == JOINED || ph == CLOSING; }

void fillPass(char* out, size_t cap) { P::makePass(out, cap, esp_random); }

// The scan as it stood before the hotspot took the radio: Net forgets it when
// the station side goes down. Duplicates (one network on several access
// points, or 2.4 and 5 GHz) are listed once.
void keepScan() {
  nAps = 0;
  for (uint8_t i = 0; i < Net::apCount() && nAps < Net::MAX_SCAN; i++) {
    const Net::Ap& a = Net::ap(i);
    if (!a.ssid[0]) continue;
    bool dup = false;
    for (uint8_t k = 0; k < nAps && !dup; k++) dup = !strcmp(aps[k].ssid, a.ssid);
    if (dup) continue;
    strlcpy(aps[nAps].ssid, a.ssid, sizeof(aps[nAps].ssid));
    aps[nAps].rssi = a.rssi;
    aps[nAps].open = a.open;
    nAps++;
  }
}

P::View view(P::Tab tab, P::Note note, const char* pick) {
  P::View v;
  v.tab = tab;
  v.note = note;
  v.keyInstalled = Assistant::configured();
  v.changed = changed();
  v.aps = aps;
  v.nAps = nAps;
  static_assert(P::SAVED_MAX == Net::MAX_SAVED, "the page lists every saved network");
  v.nSaved = Net::savedCount();
  for (uint8_t i = 0; i < v.nSaved; i++) v.saved[i] = Net::savedSsid(i);
  v.lastWifi = wSsid;
  v.nWifi = nWifi;
  v.pick = pick;
  return v;
}

// Every response: never cached, never framed, and nothing on the page may
// load or send anything except a form back to Dekto itself.
void headers() {
  web->sendHeader("Cache-Control", "no-store");
  web->sendHeader("Content-Security-Policy",
                  "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'; "
                  "frame-ancestors 'none'; base-uri 'none'");
  web->sendHeader("X-Content-Type-Options", "nosniff");
  web->sendHeader("Referrer-Policy", "no-referrer");
}

void reply(int code, size_t len) {
  lastAt = millis();
  headers();
  if (!len) { web->send(500, "text/plain", "Page too large"); return; }
  web->send_P(code, "text/html; charset=utf-8", buf, len);
}

void sendTab(int code, P::Tab tab, P::Note note, const char* pick = "") {
  reply(code, P::page(buf, P::PAGE_CAP, view(tab, note, pick)));
}

// A form field into a fixed buffer; anything too long is refused, not cut.
bool field(const char* name, char* out, size_t cap) {
  const String& a = web->arg(name);
  if (a.length() >= cap) { out[0] = 0; return false; }
  memcpy(out, a.c_str(), a.length());
  out[a.length()] = 0;
  return true;
}

void onRoot()    { sendTab(200, first == TAB_WIFI ? P::TAB_WIFI : P::TAB_KEY, P::NOTE_NONE); }
void onKeyGet()  { sendTab(200, P::TAB_KEY, P::NOTE_NONE); }
void onWifiGet() { sendTab(200, P::TAB_WIFI, P::NOTE_NONE); }

void onDoneSoFar() { reply(200, P::donePage(buf, P::PAGE_CAP, wSsid, nWifi)); }

void onKeyPost() {
  if (ph == CLOSING) { onDoneSoFar(); return; }
  char key[512];
  field("key", key, sizeof(key));
  P::trim(key);
  Assistant::SaveResult r = Assistant::setKey(key);
  memset(key, 0, sizeof(key));
  switch (r) {
    case Assistant::SAVE_OK:      kSaved = true; kRemoved = false; sendTab(200, P::TAB_KEY, P::NOTE_KEY_SAVED); break;
    case Assistant::SAVE_BUSY:    sendTab(503, P::TAB_KEY, P::NOTE_KEY_BUSY); break;
    case Assistant::SAVE_INVALID: sendTab(400, P::TAB_KEY, P::NOTE_KEY_INVALID); break;
    default:                      sendTab(500, P::TAB_KEY, P::NOTE_KEY_FAILED); break;
  }
}

void onRemoveGet() {
  if (!Assistant::configured()) { sendTab(200, P::TAB_KEY, P::NOTE_NONE); return; }
  reply(200, P::removePage(buf, P::PAGE_CAP));
}

void onRemovePost() {
  if (ph == CLOSING) { onDoneSoFar(); return; }
  if (!Assistant::configured()) { sendTab(200, P::TAB_KEY, P::NOTE_NONE); return; }
  if (Assistant::busy()) { sendTab(503, P::TAB_KEY, P::NOTE_KEY_BUSY); return; }
  if (!Assistant::clearKey()) { sendTab(500, P::TAB_KEY, P::NOTE_KEY_FAILED); return; }
  kRemoved = true; kSaved = false;
  sendTab(200, P::TAB_KEY, P::NOTE_KEY_REMOVED);
}

void onWifiPost() {
  if (ph == CLOSING) { onDoneSoFar(); return; }
  char name[Net::SSID_CAP], pass[Net::PASS_CAP];
  bool nameFits = field("other", name, sizeof(name));
  P::trim(name);
  if (nameFits && !name[0]) nameFits = field("ssid", name, sizeof(name));
  bool passFits = field("pass", pass, sizeof(pass));
  if (!nameFits || !P::wifiNameOk(name)) { memset(pass, 0, sizeof(pass)); sendTab(400, P::TAB_WIFI, P::NOTE_WIFI_NAME); return; }
  if (!passFits || !P::wifiPassOk(pass)) { memset(pass, 0, sizeof(pass)); sendTab(400, P::TAB_WIFI, P::NOTE_WIFI_PASS, name); return; }
  // Saved here and now, so a network the scan saw locked is not saved (or an
  // older good password written over) without one.
  if (!pass[0] && P::locked(aps, nAps, name)) { sendTab(400, P::TAB_WIFI, P::NOTE_WIFI_LOCKED, name); return; }
  bool again = false;                        // added already: this corrects it
  for (uint8_t i = 0; i < nWifi; i++) again |= !strcmp(Net::savedSsid(i), name);
  bool ok = Net::remember(name, pass);
  memset(pass, 0, sizeof(pass));
  if (!ok) { sendTab(500, P::TAB_WIFI, P::NOTE_WIFI_FAILED, name); return; }
  if (!again && nWifi < Net::MAX_SAVED) nWifi++;
  strlcpy(wSsid, name, sizeof(wSsid));
  sendTab(200, P::TAB_WIFI, P::NOTE_WIFI_SAVED);
}

void onDone() {
  if (ph != CLOSING) { ph = CLOSING; closeAt = millis(); }
  onDoneSoFar();
}

// Anything else, including the phones' "is there internet?" probes, is sent
// to the page. That redirect is what makes a phone offer it as a sign-in page.
void onOther() {
  lastAt = millis();
  headers();
  web->sendHeader("Location", String("http://") + ADDRESS + "/");
  web->send(302, "text/plain", "");
}

void serversDown() {
  if (web) { web->drop(); web->stop(); delete web; web = nullptr; }
  if (dns) { dns->stop(); delete dns; dns = nullptr; }
  if (buf) { heap_caps_free(buf); buf = nullptr; }
  memset(apPass, 0, sizeof(apPass));
}

void bringUp() {
  keepScan();
  uint8_t mac[6] = {};
  esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
  snprintf(apName, sizeof(apName), "Dekto-%02X%02X", mac[4], mac[5]);
  buf = static_cast<char*>(heap_caps_malloc(P::PAGE_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!buf) buf = static_cast<char*>(heap_caps_malloc(P::PAGE_CAP, MALLOC_CAP_8BIT));
  if (!buf || !Net::hotspotStart(apName, apPass, sizeof(apPass), fillPass)) {
    serversDown();
    ph = FAILED;
    return;
  }

  dns = new DNSServer();
  dns->setErrorReplyCode(DNSReplyCode::NoError);
  dns->start(53, "*", IPAddress(192, 168, 4, 1));

  web = new SetupServer(80);
  web->on("/",           HTTP_GET,  onRoot);
  web->on("/key",        HTTP_GET,  onKeyGet);
  web->on("/key",        HTTP_POST, onKeyPost);
  web->on("/key/remove", HTTP_GET,  onRemoveGet);
  web->on("/key/remove", HTTP_POST, onRemovePost);
  web->on("/wifi",       HTTP_GET,  onWifiGet);
  web->on("/wifi",       HTTP_POST, onWifiPost);
  web->on("/done",       HTTP_POST, onDone);
  web->onNotFound(onOther);
  web->begin();

  lastAt = millis();
  ph = WAITING;
}

// The networks added this session in the order to try them: the ones the scan
// saw, then the rest (hidden, or not here), the newest first in each. Copied
// out, because a join moves its network to the front of Net's list.
void planJoins() {
  nTries = tryAt = 0;
  firstFail = Net::FAIL_NONE;
  for (uint8_t pass = 0; pass < 2; pass++)
    for (uint8_t i = 0; i < nWifi; i++) {
      const char* s = Net::savedSsid(i);
      if (P::inScan(aps, nAps, s) == (pass == 0)) strlcpy(tries[nTries++], s, sizeof(tries[0]));
    }
}

void joinNext() {
  char pass[Net::PASS_CAP] = {};
  strlcpy(wSsid, tries[tryAt], sizeof(wSsid));
  Net::savedPass(wSsid, pass, sizeof(pass));
  Net::connect(wSsid, pass);
  memset(pass, 0, sizeof(pass));
}

// The hotspot comes down. With networks added, Dekto joins one of them;
// otherwise it rejoins as it would on waking.
void closeNow(Phase ifNothing) {
  serversDown();
  if (nWifi) {
    planJoins();
    // Adding a network by hand turns WiFi on. While the hotspot still has the
    // radio, so that this does not start an auto-join of its own.
    Net::setEnabled(true);
    Net::hotspotStop(false);
    Net::cancelAutoJoin();
    joinNext();
    ph = JOINING;
  } else {
    Net::hotspotStop(true);
    ph = (kSaved || kRemoved) ? DONE : ifNothing;
  }
}

}  // namespace

void firstTab(Tab t) { first = t; }

bool start() {
  if (active()) return true;
  kSaved = kRemoved = false;
  memset(wSsid, 0, sizeof(wSsid));
  nWifi = nTries = tryAt = 0;
  firstFail = Net::FAIL_NONE;
  nAps = 0;
  Net::cancelAutoJoin();
  scanAt = millis();
  ph = SCANNING;
  if (!Net::startScan()) bringUp();   // no list, then; the name can still be typed
  return ph != FAILED;
}

void finish() {
  if (hotspotUp()) closeNow(DONE);
}

void stop() {
  if (ph == SCANNING) {
    if (Net::state() != Net::ONLINE) Net::radioOff();
    ph = OFF;
  } else if (hotspotUp()) {
    closeNow(OFF);                    // a network added is still joined
  }
  if (ph != JOINING) ph = OFF;        // a join carries on in Net, unwatched
}

void tick(uint32_t now) {
  switch (ph) {
    case SCANNING:
      if (!Net::scanning() || since(now, scanAt) >= SCAN_MAX_MS) bringUp();
      break;
    case WAITING:
    case JOINED:
      web->handleClient();
      if (ph == CLOSING) break;       // Finish arrived in that request
      if (since(millis(), lastAt) >= TIMEOUT_MS) { closeNow(TIMED_OUT); break; }
      ph = Net::hotspotClients() ? JOINED : WAITING;
      break;
    case CLOSING:
      web->handleClient();
      if (since(millis(), closeAt) >= LINGER_MS) closeNow(DONE);
      break;
    case JOINING:
      if (Net::state() == Net::CONNECTING) break;
      if (Net::state() != Net::ONLINE) {
        if (tryAt == 0) firstFail = Net::failure();
        if (++tryAt < nTries) { joinNext(); break; }
        strlcpy(wSsid, tries[0], sizeof(wSsid));   // report the likeliest one
      }
      ph = DONE;
      break;
    default:
      break;
  }
}

Phase phase() { return ph; }

bool active() { return ph == SCANNING || hotspotUp(); }

uint32_t remainingMs(uint32_t now) {
  if (ph != WAITING && ph != JOINED) return 0;
  uint32_t gone = since(now, lastAt);
  return gone >= TIMEOUT_MS ? 0 : TIMEOUT_MS - gone;
}

const char* ssid()     { return apName; }
const char* password() { return apPass; }
const char* address()  { return ADDRESS; }
bool keySaved()        { return kSaved; }
bool keyRemoved()      { return kRemoved; }
uint8_t wifiCount()    { return nWifi; }
const char* wifi()     { return wSsid; }
Net::Fail failure()    { return firstFail; }

}  // namespace KeySetup
