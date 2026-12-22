// net.h — WiFi, off by default.
//
// The radio is the largest current draw in the build by an order of magnitude,
// and nothing on this device needs it unattended. So it is claimed the way the
// microphone is: a screen that wants it turns it on, and it goes off again on
// the way out unless a connection is actually holding it up.
//
// Two things this module owns that the ESP32 core would otherwise own badly:
// the credential store (its own NVS namespace, not the settings blob) and the
// reason a join failed. "Could not connect" sends you back to retype a
// passphrase that was right all along; the disconnect reason code knows the
// difference and this keeps it.
#pragma once
#include "config.h"

namespace Net {

enum State : uint8_t {
  OFF,          // radio down — the resting state
  IDLE,         // radio up, not associated
  SCANNING,
  CONNECTING,
  ONLINE,
  FAILED,
};

enum Fail : uint8_t {
  FAIL_NONE,
  FAIL_PASSWORD,     // auth rejected, or a 4-way handshake that never finished
  FAIL_NOT_FOUND,    // nothing with that name answered
  FAIL_TIMEOUT,      // associated, then nothing — usually DHCP
  FAIL_OTHER,
};

constexpr uint8_t SSID_CAP = 33;    // 32 characters + terminator
constexpr uint8_t PASS_CAP = 64;    // a WPA2 passphrase is 63 ASCII + terminator
constexpr uint8_t MAX_SCAN = 20;    // more than fits on four screens of list
constexpr uint8_t MAX_SAVED = 4;    // home, work, phone, one spare

struct Ap {
  char   ssid[SSID_CAP];
  int8_t rssi;
  bool   open;        // no passphrase wanted
  bool   known;       // we already hold a passphrase for it
};

void begin();                 // loads the saved networks; does not touch the radio
void tick(uint32_t now);      // drives the state machine; a no-op while OFF

State       state();
Fail        failure();
const char* statusWord();     // for a top bar: "Off" / "On" / "Joining" / ...

void radioOn();
void radioOff();              // drops the connection with it
bool radioUp();

// The WiFi switch in Settings, saved. Off: the radio is down and nothing turns
// it on by itself (auto-join, the Assistant, the weather); choosing a network
// by hand turns it back on. On: auto-join (below) may join a saved network.
// The radio itself still goes down whenever nothing needs it, so radioUp() is
// not the switch.
bool enabled();
void setEnabled(bool on);

// Joined to exactly this network.
bool connectedTo(const char* ssid);

// The radio idles in modem sleep: it dozes between the access point's beacons,
// which is most of the idle-WiFi power saving but holds every packet for up to
// a beacon interval, ~100 ms a round trip. Something that wants answers fast
// (an Assistant turn) holds the radio awake. Counted like Power::boost(): every
// stayAwake(true) needs its stayAwake(false); a radio coming up honours it.
void stayAwake(bool v);

// Scanning is asynchronous. A blocking scan is two to four seconds with the
// panel frozen and the wheel dead, which on a handheld reads as a crash.
// A scan while joined leaves the connection, and state(), alone: state() reads
// SCANNING only when there is no connection to report. scanning() says whether
// one is running either way.
bool startScan();
bool scanning();
uint8_t   apCount();
const Ap& ap(uint8_t i);

// Passing an empty passphrase joins an open network. A successful join is
// remembered automatically — nobody wants a "save this network?" question.
void connect(const char* ssid, const char* pass);
void disconnect();

const char* ssid();           // the network being joined, or joined
const char* ip();             // "" unless ONLINE
int8_t      rssi();
uint8_t     bars();           // 0..4, for ui::signal

// Saved networks, in their own NVS namespace. Not part of `cfg`: that is one
// fixed struct written from a settings screen, and a passphrase is neither.
// Note this is plain NVS — readable with esptool by anyone holding the board.
bool        savedPass(const char* ssid, char* out, uint8_t cap);
bool        remember(const char* ssid, const char* pass);   // false: flash refused it
void        forget(const char* ssid);
bool        isSaved(const char* ssid);
uint8_t     savedCount();

// The same decision for every screen needing a connection. A live radio
// alone is not a connection, and a deliberate refresh may request a join.
enum Access : uint8_t { AVAILABLE, ACCESS_DISABLED, UNCONFIGURED, JOINING, DISCONNECTED };
inline Access access() {
  State s = state();
  if (s == ONLINE) return AVAILABLE;
  if (!enabled()) return ACCESS_DISABLED;
  if (s == CONNECTING || s == SCANNING) return JOINING;
  return savedCount() ? DISCONNECTED : UNCONFIGURED;
}
inline bool needsSetup() { Access a = access(); return a == ACCESS_DISABLED || a == UNCONFIGURED; }
inline const char* offlineMessage() {
  switch (access()) {
    case ACCESS_DISABLED: return "WiFi is off";
    case UNCONFIGURED: return "Set up WiFi";
    case JOINING: return "Joining WiFi...";
    case DISCONNECTED: return "Could not connect";
    default: return "";
  }
}
const char* savedSsid(uint8_t i);   // most recently used first; "" past the end

// Rejoining without being asked. Deep sleep reboots the chip, so "at power on"
// and "on waking" are the same code path and there is only one to get right:
// setup() calls autoJoin() and tick() does the rest.
//
// It scans first and joins the strongest saved network that answered, rather
// than trying the last one and waiting for it to time out. One scan is two to
// four seconds; four failed joins is a minute.
//
// Auto-join covers waking, WiFi being switched on, and a connection the
// network dropped. A wake first tries the access point and channel of the last
// good connection directly (no scan, about a second), and scans only if that
// fails.
bool autoJoinEnabled();
void setAutoJoin(bool on);
void autoJoin();            // no-op when WiFi or auto-join is off, or nothing is saved
void joinBest();            // the same scan-and-join, asked for on purpose; no-op when WiFi is off
void cancelAutoJoin();      // the user took the wheel; stop deciding for them


// The setup hotspot (Settings > AI > Set up key, see keysetup.h). Dekto
// becomes a WPA2 access point that one phone or computer can join. Any
// connection is dropped first, and while the hotspot is up nothing else gets
// the radio: joins, scans and auto-join are refused, and radioUp() reads false.
// `makePass` fills the passphrase once the radio is on, when esp_random() is
// a true RNG. Stopping brings the radio down and lets auto-join reconnect.
bool    hotspotStart(const char* ssid, char* pass, size_t cap, void (*makePass)(char*, size_t));
void    hotspotStop(bool rejoin = true);   // false: the caller joins a network itself
bool    hotspotOn();
uint8_t hotspotClients();

}  // namespace Net
