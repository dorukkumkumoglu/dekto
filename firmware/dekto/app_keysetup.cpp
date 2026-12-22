// app_keysetup.cpp - Hotspot setup, from Settings > AI and from Network's
// chooser. The panel half of the setup hotspot (keysetup.h): the network to
// join, its password and the address to open, as plain rows, with the time
// left in the bar; then, once the phone is done, the join and how it went.
// The phone or computer does all the typing.
//
// Switch 1 is Done once something has been saved. Leaving by any key also
// finishes: a key or network is already saved, and a network added on the page
// is still joined, in the background.
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "net.h"
#include "keysetup.h"

namespace {

KeySetup::Phase shown = KeySetup::OFF;
bool     shownChanged = false;
uint32_t shownSec = 0xFFFFFFFF;
char     clockText[24];        // "m:ss"; sized for any uint32_t so the compiler can see it fits
uint8_t  shownNets = 0;       // networks added, as last shown
char     shownJoin[Net::SSID_CAP] = "";   // the network "Joining" names
const char* shownStatus = nullptr;   // a literal from status(): compared by pointer

bool hotspot(KeySetup::Phase p) { return p == KeySetup::WAITING || p == KeySetup::JOINED; }
bool anyChange() { return KeySetup::keySaved() || KeySetup::keyRemoved() || KeySetup::wifiCount(); }

void timeLeft(uint32_t now) {
  uint32_t s = (KeySetup::remainingMs(now) + 999) / 1000;
  snprintf(clockText, sizeof(clockText), "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

const char* status() {
  bool key = KeySetup::keySaved(), gone = KeySetup::keyRemoved(), net = KeySetup::wifiCount();
  if ((key || gone) && net) return "Key, WiFi";
  if (key) return "Key saved";
  if (gone) return "Key removed";
  if (net) {
    static const char* const SAVED[] = { "WiFi saved", "2 WiFi saved", "3 WiFi saved", "4 WiFi saved" };
    static_assert(sizeof(SAVED) / sizeof(SAVED[0]) == Net::MAX_SAVED, "one per count");
    return SAVED[KeySetup::wifiCount() - 1];
  }
  return KeySetup::phase() == KeySetup::JOINED ? "Connected" : "Waiting";
}

void drawRows() {
  int16_t y = CONTENT_Y + ui::extraHeight() / 2;
  ui::row(y,                 "Join WiFi", KeySetup::ssid(), false, false);
  ui::row(y + ui::ROW_H,     "Password",  KeySetup::password(), false, false);
  ui::row(y + 2 * ui::ROW_H, "Then open", KeySetup::address(), false, false);
  shownStatus = status();
  ui::row(y + 3 * ui::ROW_H, "Status",    shownStatus, false, false);
}

// A word in the middle and a smaller line under it, for the in-between stages.
void middle(const char* big, const char* small) {
  int16_t mid = (CONTENT_Y + ui::contentBottom()) / 2;
  gfx::textBCenter(SCREEN_W / 2, mid-32, big, 3, gfx::BLACK);
  if (small && *small) ui::fitName(PAD_X, mid+14, SCREEN_W - 2 * PAD_X, small, gfx::BLACK, true);
}

// How it ended. The join's wording is the chooser's: what to do next, not
// just "could not connect". With several networks added, the second line names
// the one it is about.
void result() {
  const char* net = KeySetup::wifi();
  bool many = KeySetup::wifiCount() > 1;
  if (KeySetup::wifiCount()) {
    if (Net::connectedTo(net)) {
      ui::alert("Connected", KeySetup::keySaved() ? "Key saved too." : net, "OK");
      return;
    }
    switch (KeySetup::failure()) {
      case Net::FAIL_PASSWORD:  ui::alert("Wrong password", many ? net : "Set it up again.", "OK"); break;
      case Net::FAIL_NOT_FOUND: ui::alert("Not found", many ? net : "2.4 GHz networks only", "OK"); break;
      case Net::FAIL_TIMEOUT:   ui::alert("No address", many ? net : "The router did not reply.", "OK"); break;
      default:                  ui::alert("Not connected", many ? net : "The join was refused.", "OK"); break;
    }
    return;
  }
  if (KeySetup::keySaved())   { ui::alert("Key saved", "Reconnecting to your WiFi.", "OK"); return; }
  if (KeySetup::keyRemoved()) { ui::alert("Key removed", "The Assistant needs one.", "OK"); return; }
  ui::alert("All done", "Nothing was changed.", "OK");
}

void paint(uint32_t now) {
  KeySetup::Phase p = KeySetup::phase();
  gfx::clear(gfx::WHITE);
  shown = p;
  shownChanged = anyChange();
  shownNets = KeySetup::wifiCount();
  strlcpy(shownJoin, KeySetup::wifi(), sizeof(shownJoin));
  if (hotspot(p)) {
    timeLeft(now);
    shownSec = KeySetup::remainingMs(now) / 1000;
    ui::topBar("Hotspot setup", clockText);
    drawRows();
    if (shownChanged) ui::keys("Done", "Back", "Desktop");
    else              ui::keys(nullptr, "Cancel", "Desktop");
    return;
  }
  ui::topBar("Hotspot setup");
  switch (p) {
    case KeySetup::SCANNING:
      middle("Getting ready", "Looking for networks");
      ui::keys(nullptr, "Cancel", "Desktop");
      break;
    case KeySetup::CLOSING:
      middle("Finishing", nullptr);
      ui::keys(nullptr, nullptr, nullptr);
      break;
    case KeySetup::JOINING:
      middle("Joining", KeySetup::wifi());
      ui::keys(nullptr, "Back", "Desktop");
      break;
    case KeySetup::DONE:
      result();
      ui::keys("OK", "Back", "Desktop");
      break;
    case KeySetup::TIMED_OUT:
      ui::alert("Timed out", "Nothing was changed.", "OK");
      ui::keys("OK", "Back", "Desktop");
      break;
    default:
      ui::alert("Couldn't start", "Try again in a moment.", "OK");
      ui::keys("OK", "Back", "Desktop");
      break;
  }
}

void enter() {
  shown = KeySetup::OFF;
  shownSec = 0xFFFFFFFF;
  if (!KeySetup::start()) Buzzer::sfx(SFX_DENY);
  paint(millis());
}

void leave() { KeySetup::stop(); }

bool event(const Event& e) {
  KeySetup::Phase p = KeySetup::phase();
  switch (e.type) {
    case EV_SELECT:
      if (hotspot(p)) {
        if (!anyChange()) return true;
        Buzzer::sfx(SFX_SELECT);
        KeySetup::finish();
        paint(millis());
        return true;
      }
      if (p == KeySetup::DONE || p == KeySetup::TIMED_OUT || p == KeySetup::FAILED) {
        Buzzer::sfx(SFX_SELECT);
        OS::back();
      }
      return true;
    case EV_ENC:
      return true;                     // nothing to move through
    default:
      return false;                    // back and home: the kernel leaves, leave() finishes
  }
}

void tick(uint32_t now) {
  KeySetup::tick(now);
  KeySetup::Phase p = KeySetup::phase();
  if (KeySetup::active() || p == KeySetup::JOINING) Input::markActivity();   // no idle sleep mid-setup
  bool nextJoin = p == KeySetup::JOINING && strcmp(KeySetup::wifi(), shownJoin);
  if (p != shown || nextJoin || (hotspot(p) && anyChange() != shownChanged)) {
    if (p == KeySetup::DONE) {
      const char* net = KeySetup::wifi();
      Buzzer::sfx(KeySetup::wifiCount() && !Net::connectedTo(net) ? SFX_DENY : SFX_SELECT);
    } else if (p == KeySetup::TIMED_OUT || p == KeySetup::FAILED) {
      Buzzer::sfx(SFX_DENY);
    } else if (hotspot(p) && anyChange() && !shownChanged) {
      Buzzer::sfx(SFX_SELECT);         // the phone just saved something
    }
    paint(now);
    return;
  }
  if (!hotspot(p)) return;
  if (KeySetup::wifiCount() != shownNets) {   // one more network saved
    shownNets = KeySetup::wifiCount();
    Buzzer::sfx(SFX_SELECT);
  }
  if (status() != shownStatus) {       // a phone joined or left, or saved more
    shownStatus = status();
    ui::row(CONTENT_Y + ui::extraHeight() / 2 + 3 * ui::ROW_H, "Status", shownStatus, false, false);
  }
  uint32_t sec = KeySetup::remainingMs(now) / 1000;
  if (sec != shownSec) {
    shownSec = sec;
    timeLeft(now);
    ui::topBarRight(clockText);
  }
}

}  // namespace

const App app_keysetup = { "Hotspot setup", iconAssistant, enter, leave, event, tick, 20 };
