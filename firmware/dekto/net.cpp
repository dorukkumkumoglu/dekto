#include "net.h"
#include "power.h"
#include <WiFi.h>
#include <Preferences.h>

namespace Net {
namespace {

// Bumped whenever Cred or Store changes, exactly as settings.cpp does it: an
// older blob is then ignored rather than read back with the fields shifted.
//
// Which is why nothing but the credentials lives in here. Adding one bool to
// this struct once changed its size and its magic, the load was rejected, and
// a saved network went with it. NVS is a key-value store: scalars get their own
// keys, where adding one cannot invalidate anything else. Only the array has to
// be a blob.
constexpr uint8_t  STORE_MAGIC     = 0x51;
constexpr uint32_t JOIN_TIMEOUT_MS = 15000;
constexpr uint32_t SCAN_TIMEOUT_MS = 10000;
// The direct rejoin on wake: the access point answers on its channel within a
// second when it is there. Past this, scan instead.
constexpr uint32_t FAST_JOIN_MS    = 6000;

struct Cred { char ssid[SSID_CAP]; char pass[PASS_CAP]; };
struct Store { uint8_t magic; uint8_t n; Cred v[MAX_SAVED]; };

Store   store = { STORE_MAGIC, 0, {} };

// Its own key, not a field in the blob above. Defaults on: it was asked for,
// and a feature that has to be found and switched on before it does anything is
// a feature nobody finds. The cost is bounded by the sleep timeout — see
// autoJoin() below.
bool    autoOn = true;
bool    wifiOn = true;       // the Settings switch, its own key too

// Where the last good connection was: the access point's address and channel.
// Joining with these skips the scan that otherwise comes first. Written only
// when they change, so a device rejoining the same router every wake does not
// write flash every wake.
struct Hint { char ssid[SSID_CAP]; uint8_t bssid[6]; uint8_t channel; };
Hint    hint = {};
bool    haveHint = false;
Ap      aps[MAX_SCAN];
uint8_t nAps = 0;

State    st = OFF;
Fail     fl = FAIL_NONE;
bool     up = false;
bool     apOn = false;   // the setup hotspot holds the radio; see hotspotStart()
uint32_t deadline = 0;
uint32_t scanDeadline = 0;

// A scan runs beside the state, not as one. It used to set st = SCANNING and
// end in IDLE, so opening Networks while joined left the device associated and
// working but reporting IDLE: the Assistant said "Connect me to WiFi", the
// weather would not fetch, and leaving Networks turned the radio off because
// the state said nothing held it up.
bool     scanOn = false;

// Auto-join walks the scan in signal order, trying each saved network it finds
// until one takes. 0 = not auto-joining, 1 = its scan is running, 2 = its join,
// 3 = the direct rejoin of the last network, before any scan.
uint8_t autoStage = 0;
int8_t  autoAt    = -1;      // index into aps[] of the candidate being tried

// The gauge is held off while the radio is noisy, and only while it is noisy.
// Suppressing for the whole time the radio is *up* would have been simpler and
// wrong: with auto-join holding a connection open, the battery would never be
// read again and the pip would show whatever it last saw.
bool busyHeld = false;

char curSsid[SSID_CAP] = "";
char curPass[PASS_CAP] = "";
char curIp[16]         = "";

// Written from the WiFi event task, read from the main loop. Each is a single
// byte, so a read cannot tear and `volatile` is the whole synchronisation. The
// handler must do nothing else: it runs on a stack that is not ours, and a
// draw call from there would race the framebuffer.
volatile uint8_t discReason = 0;
volatile bool    discFlag   = false;
volatile bool    gotIpFlag  = false;

void onWiFiEvent(WiFiEvent_t ev, WiFiEventInfo_t info) {
  switch (ev) {
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
      discReason = (uint8_t)info.wifi_sta_disconnected.reason;
      discFlag   = true;
      break;
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      gotIpFlag = true;
      break;
    default:
      break;
  }
}

// The 802.11 reason code, reduced to the four things a person can do something
// about. Everything else is FAIL_OTHER rather than a number on screen.
Fail mapReason(uint8_t r) {
  switch (r) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
    case WIFI_REASON_IE_IN_4WAY_DIFFERS:
      return FAIL_PASSWORD;
    case WIFI_REASON_NO_AP_FOUND:
      return FAIL_NOT_FOUND;
    default:
      return FAIL_OTHER;
  }
}

void storeLoad() {
  Preferences p;
  p.begin("net", true);
  Store tmp;
  size_t n = p.getBytes("nets", &tmp, sizeof(tmp));
  autoOn = p.getBool("auto", true);
  wifiOn = p.getBool("on", true);
  Hint h;
  haveHint = p.getBytes("hint", &h, sizeof(h)) == sizeof(h) && h.channel && h.ssid[0];
  if (haveHint) hint = h;
  p.end();
  if (n == sizeof(tmp) && tmp.magic == STORE_MAGIC && tmp.n <= MAX_SAVED) store = tmp;
}

bool storeSave() {
  Preferences p;
  if (!p.begin("net", false)) return false;
  bool ok = p.putBytes("nets", &store, sizeof(store)) == sizeof(store);
  p.end();
  return ok;
}

// Separate from storeSave() on purpose: toggling a preference must not rewrite
// the credentials, so a bug in one can never eat the other.
void autoSave() {
  Preferences p;
  p.begin("net", false);
  p.putBool("auto", autoOn);
  p.putBool("on", wifiOn);
  p.end();
}

void hintSave() {
  Hint h = {};
  strlcpy(h.ssid, curSsid, sizeof(h.ssid));
  const uint8_t* b = WiFi.BSSID();
  if (!b) return;
  memcpy(h.bssid, b, 6);
  h.channel = (uint8_t)WiFi.channel();
  if (!h.channel) return;
  if (haveHint && !memcmp(&h, &hint, sizeof(h))) return;
  hint = h; haveHint = true;
  Preferences p;
  p.begin("net", false);
  p.putBytes("hint", &hint, sizeof(hint));
  p.end();
}

int8_t findSaved(const char* s) {
  for (uint8_t i = 0; i < store.n; i++)
    if (!strcmp(store.v[i].ssid, s)) return (int8_t)i;
  return -1;
}

// Insertion sort on at most twenty entries, strongest first. The core returns
// scan results in whatever order the driver finished them, which is not RSSI
// order and is not stable between scans of the same room.
void sortByRssi() {
  for (uint8_t i = 1; i < nAps; i++) {
    Ap key = aps[i];
    int8_t j = (int8_t)(i - 1);
    while (j >= 0 && aps[j].rssi < key.rssi) { aps[j + 1] = aps[j]; j--; }
    aps[j + 1] = key;
  }
}

void harvest(int16_t n) {
  nAps = 0;
  for (int16_t i = 0; i < n && nAps < MAX_SCAN; i++) {
    String s = WiFi.SSID(i);
    if (s.length() == 0 || s.length() >= SSID_CAP) continue;   // hidden, or absurd

    // One network is usually several access points, and a dual-band router
    // answers on both radios under one name. Keep the strongest of each name
    // or the list is four copies of the same thing.
    int8_t dup = -1;
    for (uint8_t k = 0; k < nAps; k++)
      if (!strcmp(aps[k].ssid, s.c_str())) { dup = (int8_t)k; break; }

    int8_t r = (int8_t)WiFi.RSSI(i);
    if (dup >= 0) {
      if (r > aps[dup].rssi) aps[dup].rssi = r;
      continue;
    }

    Ap& a = aps[nAps++];
    strlcpy(a.ssid, s.c_str(), sizeof(a.ssid));
    a.rssi  = r;
    a.open  = (WiFi.encryptionType(i) == WIFI_AUTH_OPEN);
    a.known = (findSaved(a.ssid) >= 0);
  }
  sortByRssi();
  // The network you are on leads the list, whatever its signal.
  if (st == ONLINE)
    for (uint8_t k = 1; k < nAps; k++)
      if (!strcmp(aps[k].ssid, curSsid)) {
        Ap on = aps[k];
        for (uint8_t j = k; j > 0; j--) aps[j] = aps[j - 1];
        aps[0] = on;
        break;
      }
  WiFi.scanDelete();
}

}  // namespace

void begin() {
  storeLoad();
  WiFi.onEvent(onWiFiEvent);
}

State       state()   { return st; }
Fail        failure() { return fl; }
bool        radioUp() { return up; }
bool        scanning() { return scanOn; }
const char* ssid()    { return curSsid; }
const char* ip()      { return curIp; }
uint8_t     apCount() { return nAps; }
const Ap&   ap(uint8_t i) { return aps[i < nAps ? i : 0]; }
uint8_t     savedCount()  { return store.n; }
const char* savedSsid(uint8_t i) { return i < store.n ? store.v[i].ssid : ""; }
bool        enabled()     { return wifiOn; }
bool        connectedTo(const char* s) { return st == ONLINE && !strcmp(curSsid, s); }

const char* statusWord() {
  switch (st) {
    case IDLE:       return "On";
    case SCANNING:   return "Looking";
    case CONNECTING: return "Joining";
    case ONLINE:     return "Online";
    case FAILED:     return "Failed";
    default:         return "Off";
  }
}

int8_t rssi() { return (st == ONLINE) ? (int8_t)WiFi.RSSI() : 0; }

uint8_t bars() {
  int8_t r = rssi();
  if (r == 0)    return 0;
  if (r >= -55)  return 4;
  if (r >= -67)  return 3;
  if (r >= -75)  return 2;
  if (r >= -85)  return 1;
  return 0;
}

static uint8_t awakeHolds = 0;
static void applySleep() { if (up) WiFi.setSleep(awakeHolds == 0); }
void stayAwake(bool v) {
  if (v) { if (awakeHolds++ == 0) applySleep(); }
  else if (awakeHolds && --awakeHolds == 0) applySleep();
}

void radioOn() {
  if (up || apOn) return;
  WiFi.persistent(false);        // this module owns the credentials, not the IDF's NVS
  WiFi.setAutoReconnect(false);  // a wrong passphrase would otherwise retry forever
  WiFi.mode(WIFI_STA);
  up = true;
  applySleep();                  // modem sleep between beacons, unless held awake
  if (st == OFF) st = IDLE;
}

void radioOff() {
  if (!up) { st = OFF; return; }
  WiFi.scanDelete();
  WiFi.disconnect(true, false);
  WiFi.mode(WIFI_OFF);
  up = false;
  st = OFF;
  fl = FAIL_NONE;
  nAps = 0;
  curIp[0] = 0;
  scanOn = false;
  autoStage = 0;
  autoAt = -1;
  if (busyHeld) { Power::suppress(false); busyHeld = false; }
}

bool startScan() {
  if (apOn) return false;
  radioOn();
  WiFi.scanDelete();
  // false = asynchronous, false = skip hidden networks. A hidden network comes
  // back as an empty name and cannot be joined from a list anyway; it is what
  // the "Other..." row is for.
  if (WiFi.scanNetworks(true, false) == WIFI_SCAN_FAILED) {
    if (st == SCANNING) st = IDLE;
    return false;
  }
  nAps = 0;
  scanOn = true;
  // Joined, or joining: that is still the state. Only an idle radio reads as
  // looking.
  if (st != ONLINE && st != CONNECTING) st = SCANNING;
  scanDeadline = millis() + SCAN_TIMEOUT_MS;
  return true;
}

void connect(const char* s, const char* p) {
  if (apOn) return;
  radioOn();
  // Switching networks: leave this one first. Its "disconnected" event arrives
  // after the join has begun, with reason ASSOC_LEAVE, and tick() ignores that
  // one; it used to fail the new join on the old network's way out.
  if (st == ONLINE || st == CONNECTING) WiFi.disconnect(false, false);
  strlcpy(curSsid, s, sizeof(curSsid));
  strlcpy(curPass, p ? p : "", sizeof(curPass));
  curIp[0]   = 0;
  discFlag   = false;
  gotIpFlag  = false;
  discReason = 0;
  fl = FAIL_NONE;
  st = CONNECTING;
  deadline = millis() + JOIN_TIMEOUT_MS;
  WiFi.begin(curSsid, curPass[0] ? curPass : nullptr);
}

void disconnect() {
  if (!up) return;
  autoStage = 0;
  autoAt = -1;
  WiFi.disconnect(false, false);
  curIp[0] = 0;
  st = IDLE;
  fl = FAIL_NONE;
}

bool autoJoinEnabled() { return autoOn; }

void setAutoJoin(bool on) {
  if (autoOn == on) return;
  autoOn = on;
  autoSave();
  if (on && st != ONLINE && st != CONNECTING) autoJoin();
}

void setEnabled(bool on) {
  if (wifiOn == on) return;
  wifiOn = on;
  autoSave();
  if (!on) { radioOff(); return; }
  radioOn();
  autoJoin();      // a no-op with auto-join off: then the radio waits for a pick
}

void cancelAutoJoin() { autoStage = 0; autoAt = -1; }

// Bringing the radio up on every wake is not free, and on a device where
// nothing yet uses the network it buys nothing either. What bounds it is the
// sleep timeout: the radio can only be up while the device is awake, so the
// exposure is a couple of minutes per wake rather than a flat drain.
// The direct rejoin: the remembered access point on its remembered channel,
// no scan. A failure falls back to joinBest() (see tick).
static void joinHint() {
  char p[PASS_CAP];
  if (!savedPass(hint.ssid, p, sizeof(p))) { joinBest(); return; }
  radioOn();
  strlcpy(curSsid, hint.ssid, sizeof(curSsid));
  strlcpy(curPass, p, sizeof(curPass));
  curIp[0] = 0;
  discFlag = false;
  gotIpFlag = false;
  discReason = 0;
  fl = FAIL_NONE;
  st = CONNECTING;
  autoStage = 3;
  autoAt = -1;
  deadline = millis() + FAST_JOIN_MS;
  WiFi.begin(curSsid, curPass[0] ? curPass : nullptr, hint.channel, hint.bssid);
}

void autoJoin() {
  if (apOn) return;
  if (!autoOn || !wifiOn || store.n == 0 || st == CONNECTING || st == ONLINE) return;
  if (haveHint && findSaved(hint.ssid) >= 0) joinHint();
  else joinBest();
}

// The same machinery, minus the preference check. A screen that needs the
// network is a request, not a background convenience, so it is allowed to ask
// even when "join on wake" is off.
void joinBest() {
  if (apOn) return;
  if (!wifiOn || store.n == 0 || st == CONNECTING || st == ONLINE) return;
  autoAt = -1;
  autoStage = 1;
  startScan();
}

// Try the next saved network in the scan, strongest first. Failing over rather
// than stopping at the first candidate is the whole point: the strongest thing
// you know is not always the thing that lets you on.
static void autoAdvance() {
  char p[PASS_CAP];
  for (int8_t i = (int8_t)(autoAt + 1); i < (int8_t)nAps; i++) {
    if (!aps[i].known) continue;
    if (!savedPass(aps[i].ssid, p, sizeof(p))) continue;
    autoAt = i;
    autoStage = 2;
    connect(aps[i].ssid, p);
    return;
  }
  // Nothing here we know. Do not sit with the radio up waiting for one to
  // appear — that is the drain this feature has to be careful about.
  autoStage = 0;
  autoAt = -1;
  radioOff();
}

// A scan that ended, well or badly. Only an idle radio's SCANNING goes back to
// IDLE; a connection that was there throughout is still there.
static void scanEnded(bool ok) {
  scanOn = false;
  if (st == SCANNING) st = IDLE;
  if (autoStage != 1) return;
  if (ok) autoAdvance();
  else { autoStage = 0; autoAt = -1; if (st != ONLINE && st != CONNECTING) radioOff(); }
}

void tick(uint32_t now) {
  if (scanOn) {
    int16_t n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) {
      if ((int32_t)(now - scanDeadline) >= 0) { WiFi.scanDelete(); nAps = 0; scanEnded(false); }
    } else if (n < 0) {
      WiFi.scanDelete(); nAps = 0; scanEnded(false);
    } else {
      harvest(n);
      scanEnded(true);
    }
  }

  switch (st) {
    case CONNECTING:
      // GOT_IP, not WL_CONNECTED: association without an address is a network
      // you cannot use, and it is a distinct failure worth reporting.
      if (gotIpFlag) {
        gotIpFlag = false;
        discFlag  = false;
        strlcpy(curIp, WiFi.localIP().toString().c_str(), sizeof(curIp));
        st = ONLINE;
        autoStage = 0;
        autoAt = -1;
        remember(curSsid, curPass);
        hintSave();
      } else if (discFlag && discReason == WIFI_REASON_ASSOC_LEAVE) {
        discFlag = false;      // the network we just left, saying goodbye: not this join
      } else if (discFlag || (int32_t)(now - deadline) >= 0) {
        fl = discFlag ? mapReason(discReason) : FAIL_TIMEOUT;
        discFlag = false;
        WiFi.disconnect(false, false);
        st = FAILED;
        // An unattended join has nobody to read the alert, so it moves on: the
        // direct rejoin to a scan, a scanned candidate to the next one.
        if (autoStage == 3) { st = IDLE; autoStage = 0; joinBest(); }
        else if (autoStage == 2) autoAdvance();
      }
      break;

    case ONLINE:
      if (discFlag) {
        // Dropped by the network, not by us: disconnect() leaves ONLINE itself,
        // so its own event lands in the default case below. Routers do this now
        // and then (a rekey, a missed beacon or two, a reboot). It used to stop
        // here, radio up and pips dithered, until the next wake ran auto-join,
        // which read as "connected" while everything that needed the network
        // refused. Rejoin the same way a wake does, if auto-join is on: the
        // access point we were just on, directly (about a second), then a
        // scan, strongest saved network first, radio off again if none is in
        // range. Going straight to the scan made one missed beacon in it the
        // difference between a blip and WiFi off until the next wake.
        discFlag = false;
        curIp[0] = 0;
        st = IDLE;
        if (autoOn) { if (scanOn) joinBest(); else autoJoin(); }
      }
      break;

    default:
      // Nothing to do, and nothing to poll: the WiFi driver is not running.
      discFlag = false;
      break;
  }

  // One place decides whether the gauge is held off, so the claim can never be
  // left dangling by a path that returned early.
  bool busy = (scanOn || st == CONNECTING);
  if (busy != busyHeld) { Power::suppress(busy); busyHeld = busy; }
}

bool savedPass(const char* s, char* out, uint8_t cap) {
  int8_t i = findSaved(s);
  if (i < 0) return false;
  strlcpy(out, store.v[i].pass, cap);
  return true;
}

bool isSaved(const char* s) { return findSaved(s) >= 0; }

// Most recently used first, so the oldest network is the one that falls off
// the end. Four slots is a home, a workplace, a phone and one spare.
bool remember(const char* s, const char* p) {
  int8_t i = findSaved(s);
  if (i < 0) {
    if (store.n < MAX_SAVED) store.n++;
    i = (int8_t)(store.n - 1);
  }
  for (int8_t k = i; k > 0; k--) store.v[k] = store.v[k - 1];
  strlcpy(store.v[0].ssid, s, SSID_CAP);
  strlcpy(store.v[0].pass, p ? p : "", PASS_CAP);
  return storeSave();
}

void forget(const char* s) {
  int8_t i = findSaved(s);
  if (i < 0) return;
  for (uint8_t k = (uint8_t)i; k + 1 < store.n; k++) store.v[k] = store.v[k + 1];
  store.n--;
  memset(&store.v[store.n], 0, sizeof(Cred));
  storeSave();
  for (uint8_t k = 0; k < nAps; k++)
    if (!strcmp(aps[k].ssid, s)) aps[k].known = false;
}


// ---------------------------------------------------------------- hotspot
// Station mode is dropped first, so the two never share the radio: a phone on
// the hotspot and a join to the home network would fight over the channel.
// One client at a time, WPA2, on the default 192.168.4.1.
bool hotspotStart(const char* ssid, char* pass, size_t cap, void (*makePass)(char*, size_t)) {
  if (apOn) return true;
  cancelAutoJoin();
  radioOff();
  WiFi.persistent(false);
  if (!WiFi.mode(WIFI_AP)) { WiFi.mode(WIFI_OFF); return false; }
  // The radio is up now, so esp_random() draws on RF noise: a true RNG, not
  // the pseudo-random sequence it falls back to with the radio off.
  makePass(pass, cap);
  IPAddress ip(192, 168, 4, 1), mask(255, 255, 255, 0);
  bool ok = WiFi.softAPConfig(ip, ip, mask) &&
            WiFi.softAP(ssid, pass, 1, 0, 1);   // channel 1, visible, one client
  if (!ok) {
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    memset(pass, 0, cap);
    return false;
  }
  apOn = true;
  return true;
}

void hotspotStop(bool rejoin) {
  if (!apOn) return;
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  apOn = false;
  up = false;
  st = OFF;
  if (rejoin) autoJoin();   // back to the home network, if WiFi and auto-join are on
}

bool    hotspotOn()      { return apOn; }
uint8_t hotspotClients() { return apOn ? (uint8_t)WiFi.softAPgetStationNum() : 0; }

}  // namespace Net
