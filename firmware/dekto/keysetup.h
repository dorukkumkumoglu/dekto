// keysetup.h - setting Dekto up from a phone or computer, no cable: the
// OpenAI key, and which WiFi to use.
//
// Dekto looks for networks first (it cannot while it is a hotspot without
// throwing the phone off), then starts its own WiFi network, "Dekto-XXXX",
// with a fresh random password shown only on its screen. Whoever joins it gets
// one page with two tabs, API key and WiFi (keysetup_page.h). Everything goes
// from that page straight to Dekto over the hotspot's WPA2 link and never
// touches the internet or any website.
//
// A key or a WiFi network is saved the moment it is sent, and as many networks
// as Net keeps (MAX_SAVED) can be added in one go. Only the joining waits for
// Finish (on the page, or Done on Dekto), because it means leaving the hotspot;
// Dekto then tries the networks added, the ones it saw in the scan first, until
// one takes, and shows how that went. A network that did not join stays saved.
// The hotspot closes at Finish, when the screen is left by any key, or
// TIMEOUT_MS after the last thing anyone did.
//
// Any address opened on the hotspot lands on the page (a catch-all DNS), so a
// phone usually shows it by itself as a sign-in page.
#pragma once
#include <stdint.h>
#include "net.h"

namespace KeySetup {

constexpr uint32_t TIMEOUT_MS = 5UL * 60 * 1000;   // after the last request

enum Tab : uint8_t { TAB_KEY, TAB_WIFI };

enum Phase : uint8_t {
  OFF,
  SCANNING,   // looking for networks, before the hotspot comes up
  FAILED,     // the hotspot would not start
  WAITING,    // up, nobody on it
  JOINED,     // a phone or computer is on it
  CLOSING,    // Finish was pressed; the page gets a moment to arrive
  JOINING,    // the hotspot is down; joining a network added on the page
  DONE,       // all finished; see keySaved(), keyRemoved(), wifi()
  TIMED_OUT,  // closed with nothing changed
};

void firstTab(Tab t);       // which tab "/" opens on; set before start()
bool start();               // begins with the scan; false if it cannot
void finish();              // close and apply; from Done on Dekto
void stop();                // leaving the screen: finish() if anything changed
void tick(uint32_t now);    // drives all of it; call every few tens of ms
Phase phase();
uint32_t remainingMs(uint32_t now);
bool active();              // SCANNING..CLOSING: the hotspot is or will be up

const char* ssid();         // "Dekto-53A4"
const char* password();     // "k7mp-x3qa-9fhd"; empty once the hotspot is down
const char* address();      // "192.168.4.1"

bool keySaved();            // this session
bool keyRemoved();
uint8_t wifiCount();        // networks added this session
const char* wifi();         // the last one added; from JOINING on, the one being
                            // joined, or whose failure() is shown; or ""
Net::Fail failure();        // DONE without a connection: why the first try failed

}  // namespace KeySetup
