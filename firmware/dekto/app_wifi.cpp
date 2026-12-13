// app_wifi.cpp — the Network control panel: what the radio is doing, and the
// four things you can do about it. The chooser is its own screen one level
// deeper, the way Sound sits under Settings, so switch 2 comes back here
// instead of all the way out.
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "net.h"

namespace {

enum : uint8_t { R_CHOOSE, R_POWER, R_AUTO, R_DISCONNECT, NROWS };

// One line above the rows: the network's name, and at the right, before the
// signal bars, its address at 1x (a "DHCP worked" confirmation, not something
// read at arm's length). That leaves room for four rows above the key labels,
// ending where a five-row list does.
constexpr int16_t INFO_Y  = CONTENT_Y + 6;     // the network name at 2x
constexpr int16_t ADDR_Y  = INFO_Y + 4;        // the address, centred on the name's caps
constexpr int16_t ROWS_Y  = CONTENT_Y + 5 * ui::ROW_H - 4 * ui::ROW_H;   // 71
constexpr int16_t RULE_Y  = ROWS_Y - 4;

ui::List list;
uint32_t slowAt = 0;          // the status check's own 1 s beat
char    shownSsid[Net::SSID_CAP] = "";
char    shownIp[16] = "";
char    shownWord[12] = "";


// The name runs from the margin to just short of the address; longer names
// step down in size rather than lose their ends (ui::fitName).
constexpr int16_t BARS_X = SCREEN_W - PAD_X - 22;

void drawInfo() {
  bool on = (Net::state() == Net::ONLINE);

  // The whole band between the bar's shadow and the rule: the name at the
  // row size inks from two rows above INFO_Y, so clearing from INFO_Y left
  // the tops of the last name behind each time the WiFi switch changed it.
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, RULE_Y - CONTENT_Y, gfx::WHITE);

  // While a join is in flight there is a network worth naming that is not yet
  // the connected one — auto-join at boot is exactly that case, and a screen
  // reading "Not connected" through it would be lying by omission.
  bool busy = (Net::state() == Net::CONNECTING || Net::state() == Net::SCANNING);
  const char* name = !Net::enabled()                   ? "WiFi is off"
                   : on ? Net::ssid()
                   : (Net::state() == Net::CONNECTING) ? Net::ssid()
                   : (Net::state() == Net::SCANNING)   ? "Looking for networks"
                                                       : "Not connected";
  const char* addr = on ? Net::ip() : (busy ? "Joining..." : "");
  int16_t addrX = BARS_X - 8 - gfx::textW(addr, 1);
  ui::fitName(PAD_X, INFO_Y, addrX - 10 - PAD_X, name, gfx::BLACK);
  if (on) ui::signal(BARS_X, INFO_Y, Net::bars());
  gfx::text(addrX, ADDR_Y, addr, 1, gfx::BLACK);

  strlcpy(shownSsid, on ? Net::ssid() : "", sizeof(shownSsid));
  strlcpy(shownIp, on ? Net::ip() : "", sizeof(shownIp));
}

void drawRow(uint8_t i, int16_t y) {
  switch (i) {
    case R_CHOOSE: ui::row(y, "Choose a network...", "", false, false); break;
    // The saved switch, not whether the radio happens to be up: it goes down
    // between uses to save power while WiFi stays on.
    case R_POWER:  ui::rowCheck(y, "WiFi", Net::enabled(), false); break;
    case R_AUTO:   ui::rowCheck(y, "Auto-join", Net::autoJoinEnabled(), false); break;
    // Leaves the network and stays off it until you pick one or the next wake
    // auto-joins. Forgetting a network lives in the chooser, on the network
    // itself: hold switch 1 on its row.
    default: ui::row(y, "Disconnect", "", false, false); break;
  }
}

void drawAll() {
  list.y0 = ROWS_Y;
  list.visible = NROWS;
  list.row = drawRow;
  list.setCount(NROWS);
  list.stop();
  list.paint();
}

void enter() {
  gfx::clear(gfx::WHITE);
  strlcpy(shownWord, Net::statusWord(), sizeof(shownWord));
  ui::topBar("Network", shownWord);
  drawInfo();
  gfx::fillRect(0, RULE_Y, SCREEN_W, 2, gfx::BLACK);
  drawAll();
  ui::keys("Select", "Back", "Desktop");   // as on every other list screen
}

bool event(const Event& e) {
  switch (e.type) {
    case EV_ENC:
      if (list.move(e.v)) Buzzer::sfx(SFX_TICK);
      return true;

    case EV_SELECT:
      switch (list.sel) {
        case R_CHOOSE:
          OS::open(&app_wifiscan);         // turns the radio on for itself
          return true;
        case R_POWER:
          Net::setEnabled(!Net::enabled());     // saved; on also auto-joins
          Buzzer::sfx(SFX_SELECT);
          list.toggled();
          list.refresh(R_POWER);
          drawInfo();
          return true;
        case R_AUTO:
          Net::setAutoJoin(!Net::autoJoinEnabled());   // saved; on also joins now
          Buzzer::sfx(SFX_SELECT);
          list.toggled();
          list.refresh(R_AUTO);
          drawInfo();
          return true;
        default:
          if (Net::state() == Net::ONLINE || Net::state() == Net::CONNECTING) {
            Net::disconnect();
            Buzzer::sfx(SFX_BACK);
            drawInfo();
          } else {
            Buzzer::sfx(SFX_DENY);                // nothing to leave
          }
          return true;
      }

    default:
      return false;
  }
}

// The status word, the address and the bars are the only live things here; they
// repaint only when they actually change, so a screen sitting open costs
// nothing between events.
void tick(uint32_t now) {
  list.tick(now);
  if (now - slowAt < 1000) return;
  slowAt = now;
  const char* w = Net::statusWord();
  if (strcmp(w, shownWord)) {
    strlcpy(shownWord, w, sizeof(shownWord));
    ui::topBarRight(shownWord);
    drawInfo();      // the name line reads the state now, not just the SSID
  }
  bool on = (Net::state() == Net::ONLINE);
  if (strcmp(on ? Net::ssid() : "", shownSsid) || strcmp(on ? Net::ip() : "", shownIp))
    drawInfo();
}

}  // namespace

const App app_wifi = { "Network", iconWiFi, enter, nullptr, event, tick, 15 };
