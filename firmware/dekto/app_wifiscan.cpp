// app_wifiscan.cpp — the chooser, and the join that follows it.
//
// Picking a network out of a list is the half of this the wheel is genuinely
// good at, which is why the scan exists at all: nobody should ever type a name
// they could have pointed at. Only the passphrase goes through the keyboard,
// and only once — a network that joins is remembered.
//
// The scan is asynchronous and harvested in tick(). A blocking scan is two to
// four seconds with the panel frozen and the wheel dead, which on a handheld
// is indistinguishable from a crash.
#include "apps.h"
#include "textentry.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "net.h"
#include "keysetup.h"

namespace {

enum : uint8_t { V_LIST, V_JOIN, V_DONE };
enum : uint8_t { S_NONE, S_ASK_SSID, S_ASK_PASS };
enum : uint8_t { D_NONE, D_ASK_PASS, D_JOIN };


uint8_t view = V_LIST, stage = S_NONE, deferred = D_NONE;
ui::List list;
uint32_t slowAt = 0;         // the scan's own 400 ms beat, inside the list's frames
bool    lastScan = false;   // a scan was running at the last tick
uint8_t dots = 0;

// A name longer than its row is cut at the edge, at the same size as the
// rest; the highlighted one scrolls through, pausing at its start each time.
constexpr int16_t NAME_X = PAD_X + 18;
constexpr int16_t NAME_W = SCREEN_W - PAD_X - 46 - NAME_X;   // up to the padlock
constexpr int16_t MARQ_GAP = 48;                               // px between laps
constexpr uint32_t MARQ_PAUSE = 1200;                          // ms at the start
constexpr uint32_t MARQ_PX_PER_S = 40;
uint8_t  marqSel = 0xFF;     // the row the offset belongs to
int16_t  marqOff = 0;
uint32_t marqAt = 0;

char pendSsid[Net::SSID_CAP];
char pendPass[Net::PASS_CAP];

// Forgetting asks first, in place: the held row opens with Forget and Cancel
// over switches 1 and 2, the way Notes asks before a delete. askSsid is the
// network being asked about; askLine is its name as the open row shows it.
ui::RowAsk ask;
bool asking = false;
char askSsid[Net::SSID_CAP];
char askLine[Net::SSID_CAP + 4];

// The list is the scan between three standing rows: first, doing all of it
// from a phone instead (the setup hotspot, app_keysetup.cpp); after the scan,
// one for a network that does not advertise its name and one to look again.
constexpr uint8_t FIRST_AP = 1;                // the scan starts under the hotspot row
uint8_t rowCount()   { return (uint8_t)(Net::apCount() + 3); }
uint8_t iPhone()     { return 0; }
uint8_t iOther()     { return (uint8_t)(Net::apCount() + FIRST_AP); }
uint8_t iRescan()    { return (uint8_t)(Net::apCount() + FIRST_AP + 1); }
bool    isAp(uint8_t idx) { return idx >= FIRST_AP && idx < FIRST_AP + Net::apCount(); }
const Net::Ap& apAt(uint8_t idx) { return Net::ap((uint8_t)(idx - FIRST_AP)); }

void drawCount() {
  char v[12];
  if (Net::scanning()) { ui::topBarRight("Looking"); return; }
  snprintf(v, sizeof(v), "%u/%u", (unsigned)(list.sel + 1), (unsigned)rowCount());
  ui::topBarRight(v);
}

void drawRow(uint8_t idx, int16_t y) {
  gfx::fillRect(0, y, SCREEN_W, ui::ROW_H, gfx::WHITE);

  if (idx == iOther()) {
    ui::rowText(PAD_X + 18, y, "Other...");
  } else if (idx == iPhone()) {
    ui::rowText(PAD_X + 18, y, "Setup from hotspot");
  } else if (idx == iRescan()) {
    ui::rowText(PAD_X + 18, y, "Look again");
  } else {
    const Net::Ap& a = apAt(idx);
    // From the known-network bullet's column to just short of the padlock,
    // at the row size. Drawn whole, then the margins either side are cleared,
    // so a long name is cut at the edges (and the highlighted one scrolls).
    int16_t tw = ui::rowTextW(a.ssid);
    int16_t off = (idx == list.sel && idx == marqSel && tw > NAME_W) ? marqOff : 0;
    ui::rowText(NAME_X - off, y, a.ssid);
    if (off && NAME_X - off + tw + MARQ_GAP < NAME_X + NAME_W)
      ui::rowText(NAME_X - off + tw + MARQ_GAP, y, a.ssid);    // the next lap coming in
    gfx::fillRect(0, y, NAME_X, ui::ROW_H, gfx::WHITE);
    gfx::fillRect(NAME_X + NAME_W, y, SCREEN_W - NAME_X - NAME_W, ui::ROW_H, gfx::WHITE);

    // A tick is the network you are on (always the first network); a bullet means the
    // passphrase is already held, so switch 1 joins straight away. Without
    // them there is no way to tell which row is current or which will ask you
    // to type.
    if (Net::connectedTo(a.ssid)) {
      int16_t cx = PAD_X + 1, cy = y + ui::ROW_H / 2;
      for (int16_t t = 0; t < 3; t++) {
        gfx::line(cx, cy - 1 + t, cx + 3, cy + 2 + t, gfx::BLACK);
        gfx::line(cx + 3, cy + 2 + t, cx + 10, cy - 6 + t, gfx::BLACK);
      }
    } else if (a.known) gfx::fillCircle(PAD_X + 6, y + ui::ROW_H / 2 - 1, 3, gfx::BLACK);
    if (!a.open) ui::padlock(SCREEN_W - PAD_X - 40, y + 12);
    ui::signal(SCREEN_W - PAD_X - 22, y + 12, (uint8_t)(a.rssi >= -55 ? 4 :
                                                        a.rssi >= -67 ? 3 :
                                                        a.rssi >= -75 ? 2 :
                                                        a.rssi >= -85 ? 1 : 0));
  }

  ui::rowEnd(y, false);
}

void drawList() {
  list.visible = ui::listRows();
  list.row = drawRow;
  list.setCount(rowCount());
  list.paint();
  drawCount();
}

void drawScanning() {
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, ui::listRows() * ui::ROW_H, gfx::WHITE);
  char msg[24] = "Looking";
  for (uint8_t i = 0; i < dots; i++) strcat(msg, ".");
  // Centred between the bar's shadow and the key labels: the 3x face's caps
  // sit centred in its 21 px box.
  gfx::textBCenter(SCREEN_W / 2, (CONTENT_Y + ui::contentBottom()) / 2 - 21 / 2, msg, 3, gfx::BLACK);
  drawCount();
}

char lastNetwork[Net::SSID_CAP] = {};
void drawJoin() {
  gfx::fillRect(0, CONTENT_Y, SCREEN_W, SCREEN_H - CONTENT_Y, gfx::WHITE);
  int16_t mid = (CONTENT_Y + ui::contentBottom()) / 2;
  gfx::textBCenter(SCREEN_W / 2, mid-32, "Joining", 3, gfx::BLACK);
  ui::fitName(PAD_X, mid+10, SCREEN_W-2*PAD_X, pendSsid, gfx::BLACK, true);
  ui::keys(nullptr, "Stop", "Desktop");
}

// The four things that actually go wrong, in the words that tell you what to do
// next. "Could not connect" would send you back to retype a passphrase that was
// right all along.
void drawDone() {
  if (Net::state() == Net::ONLINE) { ui::alert("Connected", Net::ssid(), "OK"); return; }
  switch (Net::failure()) {
    case Net::FAIL_PASSWORD:  ui::alert("Wrong password", "Check it and try again.", "OK"); break;
    case Net::FAIL_NOT_FOUND: ui::alert("Not found", "2.4 GHz networks only", "OK"); break;
    case Net::FAIL_TIMEOUT:   ui::alert("No address", "The router did not reply.", "OK"); break;
    default:                  ui::alert("Not connected", "The join was refused.", "OK"); break;
  }
}

void drawView() {
  ui::topBar("Networks");
  if (view == V_JOIN) { drawJoin(); return; }
  if (view == V_DONE) {
    // The alert carries its own button, so the join screen's "2 stop" hint
    // must not survive underneath it.
    gfx::fillRect(0, CONTENT_Y, SCREEN_W, SCREEN_H - CONTENT_Y, gfx::WHITE);
    drawDone();
    return;
  }
  if (Net::scanning()) {
    drawScanning();
    ui::keys(nullptr, "Back", "Desktop");
  } else {
    drawList();
    ui::keys("Join", "Back", "Desktop", "Forget");
  }
}

// The name on the open row, cut with ".." when it would run off the panel.
void openForget(uint8_t sel) {
  strlcpy(askSsid, apAt(sel).ssid, sizeof(askSsid));
  strlcpy(askLine, askSsid, sizeof(askLine));
  const int16_t room = SCREEN_W - 2 * PAD_X;
  if (ui::rowTextW(askLine) > room) {
    size_t n = strlen(askLine);
    do { askLine[--n] = 0; } while (n && ui::rowTextW(askLine) + ui::rowTextW("..") > room);
    strlcat(askLine, "..", sizeof(askLine));
  }
  asking = true;
  list.stop();
  ui::keys("Forget", "Cancel", "Desktop");
  ask.open(askLine, "Forget", list);
}

void forget() {
  // Forgetting the network you are on also leaves it: staying joined to one
  // whose passphrase was just thrown away would not survive the next wake,
  // so it should not survive this.
  bool current = Net::connectedTo(askSsid);
  Net::forget(askSsid);
  if (current) Net::disconnect();
}

void startJoin() {
  view = V_JOIN;
  Net::connect(pendSsid, pendPass);
  drawView();
}

void askPass() {
  pendPass[0] = 0;
  stage = S_ASK_PASS;
  TextEntry::request("Password", pendSsid, pendPass, Net::PASS_CAP);
  OS::open(&app_textentry);
}

void enter() {
  gfx::clear(gfx::WHITE);
  // Back from the keyboard is the only time to resume where this screen was.
  // Otherwise it starts on the list: a "Joining" view left behind by Home,
  // or by sleep, used to greet the next visit with a join nobody asked for.
  if (stage == S_NONE) { view = V_LIST; deferred = D_NONE; }
  asking = false;
  ask.shut();
  // Opening the chooser is asking for WiFi, so the switch comes on with it.
  if (!Net::enabled()) Net::setEnabled(true);
  // The user is at the wheel now. An auto-join finishing under them, on a
  // network they did not pick, is the kind of surprise this screen exists to
  // prevent.
  Net::cancelAutoJoin();

  bool ok = false;
  if (stage != S_NONE && TextEntry::take(&ok)) {
    uint8_t was = stage;
    stage = S_NONE;
    if (!ok) {
      view = V_LIST;                     // backed out: the list, exactly as it was
    } else if (was == S_ASK_SSID) {
      // Opening a screen from inside enter() would re-enter the kernel's own
      // enter path. Both deferred steps are taken by tick() instead.
      deferred = pendSsid[0] ? D_ASK_PASS : D_NONE;
    } else {
      deferred = D_JOIN;
    }
  } else {
    TextEntry::take(nullptr);            // drop a result stranded by a Home press
  }

  if (view == V_LIST && deferred == D_NONE &&
      Net::apCount() == 0 && !Net::scanning()) {
    Net::startScan();
    lastScan = Net::scanning();
  }
  drawView();
}

void leave() {
  // Off to the keyboard for a password or a name: coming straight back, so
  // keep the radio and the list as they are.
  if (stage != S_NONE) return;
  if (!Net::scanning() && isAp(list.sel))
    strlcpy(lastNetwork,apAt(list.sel).ssid,sizeof(lastNetwork));
  view = V_LIST;
  // A radio held up by nothing is 80 mA for no reason. A connection is a
  // reason; a chooser you have walked away from is not.
  if (Net::state() == Net::CONNECTING) Net::disconnect();
  if (Net::state() != Net::ONLINE) Net::radioOff();
}

void activate() {
  uint8_t sel = list.sel;
  if (sel == iRescan()) {
    lastNetwork[0] = 0;
    Net::startScan();
    lastScan = Net::scanning();
    Buzzer::sfx(SFX_SELECT);
    drawView();
    return;
  }
  if (sel == iPhone()) {
    Buzzer::sfx(SFX_SELECT);
    KeySetup::firstTab(KeySetup::TAB_WIFI);
    OS::open(&app_keysetup);
    return;
  }
  if (sel == iOther()) {
    pendSsid[0] = 0;
    stage = S_ASK_SSID;
    TextEntry::request("Network name", nullptr, pendSsid, Net::SSID_CAP);
    OS::open(&app_textentry);
    return;
  }

  const Net::Ap& a = apAt(sel);
  // The one you are on: say so, rather than drop it and join it again.
  if (Net::connectedTo(a.ssid)) { Buzzer::sfx(SFX_SELECT); view = V_DONE; drawView(); return; }
  strlcpy(pendSsid, a.ssid, sizeof(pendSsid));
  if (a.open) { pendPass[0] = 0; startJoin(); return; }
  if (Net::savedPass(a.ssid, pendPass, sizeof(pendPass))) { startJoin(); return; }
  askPass();
}

bool event(const Event& e) {
  if (view == V_JOIN) {
    if (e.type == EV_BACK) { Net::disconnect(); view = V_LIST; drawView(); return true; }
    return e.type != EV_HOME;                  // nothing else while the radio works
  }
  if (view == V_DONE) {
    if (e.type == EV_SELECT || e.type == EV_BACK) {
      if (Net::state() == Net::ONLINE) { OS::back(); return true; }
      view = V_LIST;
      drawView();
      return true;
    }
    return e.type != EV_HOME;
  }
  if (Net::scanning()) return e.type != EV_HOME && e.type != EV_BACK;
  if (ask.closing && ask.up()) return e.type != EV_HOME;   // still shrinking back
  if (asking) {
    switch (e.type) {
      case EV_SELECT:
        forget();
        Buzzer::sfx(SFX_BACK);
        asking = false;
        ask.shut();
        gfx::clear(gfx::WHITE);
        drawView();
        return true;
      case EV_BACK:
      case EV_ENC:                       // turning away from it keeps it, as in Notes
        Buzzer::sfx(SFX_BACK);
        asking = false;
        ask.close();                     // shrinks back; tick repaints the list
        return true;
      default:
        return e.type != EV_HOME;        // home still goes home
    }
  }

  switch (e.type) {
    case EV_ENC:
      if (!list.move(e.v)) { Buzzer::sfx(SFX_DENY); return true; }
      Buzzer::sfx(SFX_TICK);
      drawCount();
      return true;

    case EV_SELECT:
      activate();
      return true;

    // The one gesture with nowhere else to live, on the one screen that can
    // show you which networks are saved in the first place.
    case EV_SELECT_LONG: {
      uint8_t sel = list.sel;
      if (isAp(sel) && apAt(sel).known) {
        Buzzer::sfx(SFX_SELECT);
        openForget(sel);
      } else {
        Buzzer::sfx(SFX_DENY);
      }
      return true;
    }

    default:
      return false;
  }
}

// The highlighted name, when it does not fit, scrolls once the list is still.
void marquee(uint32_t now) {
  uint8_t sel = list.sel;
  if (sel != marqSel) { marqSel = sel; marqOff = 0; marqAt = now; return; }
  if (!isAp(sel) || list.moving(now)) { marqAt = now; return; }
  int16_t tw = ui::rowTextW(apAt(sel).ssid);
  if (tw <= NAME_W) return;
  int32_t t = (int32_t)(now - marqAt) - (int32_t)MARQ_PAUSE;
  int16_t off = t <= 0 ? 0 : (int16_t)((uint32_t)t * MARQ_PX_PER_S / 1000);
  if (off >= tw + MARQ_GAP) { off = 0; marqAt = now; }   // a lap done: back to the pause
  if (off != marqOff) { marqOff = off; list.refresh(sel); }
}

void tick(uint32_t now) {
  if (ask.up()) {
    if (ask.tick(list, now)) { gfx::clear(gfx::WHITE); drawView(); }
    return;
  }
  if (view == V_LIST && !Net::scanning()) { list.tick(now); marquee(now); }
  if (now - slowAt < 400) return;
  slowAt = now;

  if (deferred == D_ASK_PASS) { deferred = D_NONE; askPass(); return; }
  if (deferred == D_JOIN)     { deferred = D_NONE; startJoin(); return; }

  uint8_t st = Net::state();

  if (view == V_JOIN) {
    if (st == Net::ONLINE) {
      Buzzer::sfx(SFX_LEVEL, CAT_ALERT);
      view = V_DONE;
      drawView();
    } else if (st == Net::FAILED) {
      Buzzer::sfx(SFX_DENY, CAT_ALERT);
      view = V_DONE;
      drawView();
    }
    return;
  }

  // Scanning, not the state: a rescan while joined leaves the state ONLINE.
  bool scan = Net::scanning();
  if (scan) {
    if (++dots > 3) dots = 0;
    drawScanning();
  } else if (lastScan) {
    // On the first network found (the one you are on, if any), with the
    // hotspot row showing just above it.
    list.setCount(rowCount());
    uint8_t target = Net::apCount() ? FIRST_AP : 0;
    for (uint8_t i=FIRST_AP; i<iOther(); ++i)
      if (lastNetwork[0] && !strcmp(apAt(i).ssid,lastNetwork)) { target=i; break; }
    list.select(target);
    drawView();
  }
  lastScan = scan;
}

}  // namespace

// Keep the connection attempt alive while a temporary alert is up.
const App app_wifiscan = { "Networks", iconWiFi, enter, leave, event, tick, 15,
                           [](){ list.stop(); }, drawView, APP_REVEALS };
