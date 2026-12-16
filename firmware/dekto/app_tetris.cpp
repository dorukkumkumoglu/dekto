// app_tetris.cpp — played with the device turned a quarter turn. Everything
// here is drawn through gfx::p90, so the code works in a 240x400 portrait
// space and the coordinate map puts it on the panel sideways. A well twenty
// rows deep needs the long axis; laying it across the short one would have
// meant cells half the size.
//
// Controls: wheel moves, tap 1 rotates, hold 1 accelerates the fall. The fast
// fall remains steerable and uses a short landing delay instead of locking the
// piece the instant it touches the stack.
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "icons.h"
#include "buzzer.h"
#include "settings.h"
#include "esp_random.h"

namespace {

namespace P = gfx::p90;

constexpr uint8_t COLS = 10, ROWS = 20;
constexpr int16_t CELL = 18;

// Logical y runs along the panel's 400 px axis, so both ends of the well sit
// near a screen edge and both need the bezel margin. Logical x runs along the
// 240 px axis — and 240 is a hard ceiling everything in the header has to fit
// inside, which is easy to forget when writing a string.
constexpr int16_t LX   = 16;                            // logical left margin
constexpr int16_t FW   = COLS * CELL;                   // 180
constexpr int16_t FH   = ROWS * CELL;                   // 360
constexpr int16_t FX   = (gfx::p90::W - FW) / 2;        // 30
constexpr int16_t FY   = 27;                            // 27..387, frame 24..390
constexpr int16_t NEXT_X = 204, NEXT_Y = 0, NEXT_C = 5;

constexpr uint32_t FAST_FALL_MS = 35;
constexpr uint32_t LOCK_DELAY_MS = 360;

// Row-major 4x4 masks, bit 0x8000 = top-left. Four rotations each; the pieces
// with two distinct states simply repeat.
const uint16_t SHAPES[7][4] = {
  { 0x0F00, 0x2222, 0x00F0, 0x4444 },   // I
  { 0x44C0, 0x8E00, 0x6440, 0x0E20 },   // J
  { 0x4460, 0x0E80, 0xC440, 0x2E00 },   // L
  { 0x0660, 0x0660, 0x0660, 0x0660 },   // O
  { 0x06C0, 0x4620, 0x06C0, 0x4620 },   // S
  { 0x0E40, 0x4640, 0x4E00, 0x4C40 },   // T
  { 0x0C60, 0x2640, 0x0C60, 0x2640 },   // Z
};

// Each piece gets its own fill so a settled well is readable without colour.
enum : uint8_t { F_SOLID, F_GRAY, F_LIGHT, F_HOLLOW };
const uint8_t FILL[7] = { F_SOLID, F_GRAY, F_LIGHT, F_HOLLOW, F_GRAY, F_SOLID, F_LIGHT };

enum State : uint8_t { ST_READY, ST_RUN, ST_CLEAR, ST_OVER };

uint16_t board[ROWS];          // bit c set = column c filled
uint8_t  colour[ROWS][COLS];   // which fill to redraw a settled cell with
uint8_t  curPiece, curRot, nextPiece;
int8_t   curX, curY;
uint32_t score;
uint16_t lines;
uint8_t  level;
State    st;
uint32_t nextFall, clearUntil;
bool     overShown;
bool     fastFall;
bool     landing;
uint32_t lockAt;
uint32_t clearMask;            // 20 rows need more than 16 bits
uint32_t fallMs;

const Note SND_MOVE[1] = {{880, 8}};
const Note SND_ROT[1]  = {{1175, 14}};
const Note SND_LOCK[1] = {{392, 26}};
const Note SND_DROP[2] = {{659, 18}, {330, 40}};
const Note SND_LINE[3] = {{784, 50}, {988, 50}, {1319, 90}};

inline bool cellOf(uint16_t mask, uint8_t r, uint8_t c) {
  return mask & (uint16_t)(0x8000u >> (r * 4 + c));
}

void paintCell(int8_t cx, int8_t cy, uint8_t fill) {
  int16_t x = FX + cx * CELL, y = FY + cy * CELL;
  P::fillRect(x, y, CELL, CELL, gfx::WHITE);
  switch (fill) {
    case F_SOLID:
      P::fillRect(x + 1, y + 1, CELL - 2, CELL - 2, gfx::BLACK);
      P::fillRect(x + 4, y + 4, CELL - 8, CELL - 8, gfx::WHITE);
      break;
    case F_GRAY:
      P::rect(x + 1, y + 1, CELL - 2, CELL - 2, gfx::BLACK);
      P::gray50(x + 3, y + 3, CELL - 6, CELL - 6, 2);
      break;
    case F_LIGHT:
      P::frame(x + 1, y + 1, CELL - 2, CELL - 2, 2, gfx::BLACK);
      break;
    default:
      P::rect(x + 1, y + 1, CELL - 2, CELL - 2, gfx::BLACK);
      P::rect(x + 5, y + 5, CELL - 10, CELL - 10, gfx::BLACK);
      break;
  }
}

void clearCell(int8_t cx, int8_t cy) {
  P::fillRect(FX + cx * CELL, FY + cy * CELL, CELL, CELL, gfx::WHITE);
}

void paintPiece(bool on) {
  uint16_t m = SHAPES[curPiece][curRot];
  for (uint8_t r = 0; r < 4; r++)
    for (uint8_t c = 0; c < 4; c++) {
      if (!cellOf(m, r, c)) continue;
      int8_t x = (int8_t)(curX + c), y = (int8_t)(curY + r);
      if (y < 0 || y >= (int8_t)ROWS || x < 0 || x >= (int8_t)COLS) continue;
      if (on) paintCell(x, y, FILL[curPiece]);
      else    clearCell(x, y);
    }
}

bool collides(uint8_t piece, uint8_t rot, int8_t px, int8_t py) {
  uint16_t m = SHAPES[piece][rot];
  for (uint8_t r = 0; r < 4; r++)
    for (uint8_t c = 0; c < 4; c++) {
      if (!cellOf(m, r, c)) continue;
      int8_t x = (int8_t)(px + c), y = (int8_t)(py + r);
      if (x < 0 || x >= (int8_t)COLS || y >= (int8_t)ROWS) return true;
      if (y < 0) continue;                       // above the well is legal
      if (board[y] & (1u << x)) return true;
    }
  return false;
}

void paintField() {
  P::fillRect(FX, FY, FW, FH, gfx::WHITE);
  for (uint8_t r = 0; r < ROWS; r++)
    for (uint8_t c = 0; c < COLS; c++)
      if (board[r] & (1u << c)) paintCell((int8_t)c, (int8_t)r, colour[r][c]);
}

void paintNext() {
  P::fillRect(NEXT_X, NEXT_Y, 4 * NEXT_C + 4, 4 * NEXT_C + 4, gfx::WHITE);
  uint16_t m = SHAPES[nextPiece][0];
  for (uint8_t r = 0; r < 4; r++)
    for (uint8_t c = 0; c < 4; c++) {
      if (!cellOf(m, r, c)) continue;
      int16_t x = NEXT_X + 2 + c * NEXT_C, y = NEXT_Y + 2 + r * NEXT_C;
      P::rect(x, y, NEXT_C, NEXT_C, gfx::BLACK);
      if (FILL[nextPiece] == F_SOLID) P::fillRect(x + 2, y + 2, NEXT_C - 4, NEXT_C - 4, gfx::BLACK);
      else if (FILL[nextPiece] == F_GRAY) P::gray50(x + 2, y + 2, NEXT_C - 4, NEXT_C - 4, 2);
    }
}

void paintScore() {
  char buf[24];
  P::fillRect(LX - 2, 2, 174, 26, gfx::WHITE);
  snprintf(buf, sizeof(buf), "%lu", (unsigned long)score);
  P::textB(LX, 3, buf, 2, gfx::BLACK);
  snprintf(buf, sizeof(buf), "LV %u  LN %u", level, lines);
  P::text(LX, 20, buf, 1, gfx::BLACK);
}

void finishGame() {
  st = ST_OVER;
  fastFall = false;
  landing = false;
  Buzzer::sfx(SFX_GAMEOVER, CAT_APP);
  if (score > cfg.hsTetris) { cfg.hsTetris = score; settingsMarkDirty(); }
}

void spawn() {
  curPiece = nextPiece;
  nextPiece = (uint8_t)(esp_random() % 7);
  curRot = 0;
  curX = 3;
  curY = -1;
  paintNext();
  if (collides(curPiece, curRot, curX, curY)) {
    finishGame();
    return;
  }
  fastFall = false;
  landing = false;
  paintPiece(true);
}

void setLevel() {
  level = (uint8_t)(1 + lines / 10);
  if (level > 15) level = 15;
  fallMs = 800 - (uint32_t)(level - 1) * 50;      // 800 ms down to 100 ms
  if (fallMs < 100) fallMs = 100;
}

void lockPiece(uint32_t now) {
  uint16_t m = SHAPES[curPiece][curRot];
  bool aboveTop = false;
  for (uint8_t r = 0; r < 4; r++)
    for (uint8_t c = 0; c < 4; c++) {
      if (!cellOf(m, r, c)) continue;
      int8_t x = (int8_t)(curX + c), y = (int8_t)(curY + r);
      if (y < 0) { aboveTop = true; continue; }
      if (y >= (int8_t)ROWS) continue;
      board[y] |= (uint16_t)(1u << x);
      colour[y][x] = FILL[curPiece];
    }

  // Do not silently discard the part of a locked piece above the well. That
  // used to let an overfilled game continue with incomplete pieces.
  if (aboveTop) { finishGame(); return; }

  clearMask = 0;
  uint8_t n = 0;
  for (uint8_t r = 0; r < ROWS; r++)
    if (board[r] == 0x03FF) { clearMask |= (uint32_t)(1UL << r); n++; }

  if (n) {
    static const uint16_t PTS[5] = { 0, 40, 100, 300, 1200 };
    score += (uint32_t)PTS[n] * level;
    lines = (uint16_t)(lines + n);
    setLevel();
    Buzzer::play(SND_LINE, 3, CAT_APP);
    for (uint8_t r = 0; r < ROWS; r++)
      if (clearMask & (1UL << r)) P::invertRect(FX, FY + r * CELL, FW, CELL);
    paintScore();
    st = ST_CLEAR;
    clearUntil = now + 220;
    return;
  }

  // Fast-fall points are accumulated while the piece descends. Redraw once
  // at lock rather than dirtying the header for every accelerated row.
  paintScore();
  Buzzer::play(SND_LOCK, 1, CAT_APP);
  spawn();
  nextFall = now + fallMs;
}

void collapse(uint32_t now) {
  int8_t dst = ROWS - 1;
  for (int8_t src = ROWS - 1; src >= 0; src--) {
    if (clearMask & (1UL << src)) continue;
    if (dst != src) {
      board[dst] = board[src];
      memcpy(colour[dst], colour[src], COLS);
    }
    dst--;
  }
  while (dst >= 0) { board[dst] = 0; memset(colour[dst], 0, COLS); dst--; }

  paintField();
  st = ST_RUN;
  spawn();
  nextFall = now + fallMs;
}

void paintChrome() {
  gfx::clear(gfx::WHITE);
  P::text(NEXT_X - 12, 5, "N", 1, gfx::BLACK);
  P::frame(FX - 3, FY - 3, FW + 6, FH + 6, 3, gfx::BLACK);
}

void resetGame() {
  // Both the start and game-over dialogs extend outside the well. Repainting
  // only its cells leaves pieces of their border and drop shadow beside the
  // frame, so a new game always restores the complete static screen first.
  paintChrome();
  memset(board, 0, sizeof(board));
  memset(colour, 0, sizeof(colour));
  score = 0;
  lines = 0;
  overShown = false;
  fastFall = false;
  landing = false;
  setLevel();
  nextPiece = (uint8_t)(esp_random() % 7);
  paintField();
  paintScore();
  st = ST_RUN;          // before spawn(), which is allowed to end the game
  spawn();
  nextFall = millis() + fallMs;
}

// A portrait alert. ui::alert draws in landscape, which would land sideways in
// the middle of a game held the other way up.
//
// Three short body lines rather than one long one: the logical screen is only
// 240 px across, so a single 40-character instruction is 252 px and runs off
// both ends. Titles fit 13 characters at 2x, body lines 30 at 1x.
constexpr int16_t AW = 200, AH = 178;

// ui::shadow in portrait: the top bar's 2 px of 50% then 2 of 25%, down and
// right of the box as the game is held.
void portraitShadow(int16_t x, int16_t y, int16_t w, int16_t h) {
  P::fillRect(x + 4, y + h, w, 4, gfx::WHITE);
  P::fillRect(x + w, y + 4, 4, h, gfx::WHITE);
  P::gray50(x + 4, y + h, w - 2, 2);
  P::gray50(x + w, y + 4, 2, h - 4);
  P::gray25(x + 6, y + h + 2, w - 2, 2);
  P::gray25(x + w + 2, y + 6, 2, h - 4);
}

void portraitAlert(const char* title, const char* a, const char* b,
                   const char* c, const char* btn) {
  const int16_t x = (P::W - AW) / 2, y = (P::H - AH) / 2;
  portraitShadow(x, y, AW, AH);
  P::fillRect(x, y, AW, AH, gfx::WHITE);
  P::frame(x, y, AW, AH, 2, gfx::BLACK);

  P::textBCenter(x + AW / 2, y + 22, title, 2, gfx::BLACK);
  if (a && *a) P::textCenter(x + AW / 2, y + 58, a, 1, gfx::BLACK);
  if (b && *b) P::textCenter(x + AW / 2, y + 74, b, 1, gfx::BLACK);
  if (c && *c) P::textCenter(x + AW / 2, y + 90, c, 1, gfx::BLACK);

  // The button as ui::button draws it: one 2 px outline and the bar's shadow.
  const int16_t by = y + AH - 52, bh = 32, bx = x + 26, bw = AW - 52;
  portraitShadow(bx, by, bw, bh);
  P::fillRect(bx, by, bw, bh, gfx::WHITE);
  P::frame(bx, by, bw, bh, 2, gfx::BLACK);
  P::textBCenter(x + AW / 2, by + 8, btn, 2, gfx::BLACK);
}

void showGameOver() {
  char a[24], b[24];
  snprintf(a, sizeof(a), "Score %lu", (unsigned long)score);
  snprintf(b, sizeof(b), "Best %lu", (unsigned long)cfg.hsTetris);
  portraitAlert("Game Over", a, b, nullptr, "Play Again");
}

void startFastFall(uint32_t now) {
  fastFall = true;
  nextFall = now;                 // respond on the next game tick
  Buzzer::play(SND_DROP, 2, CAT_APP);
}

bool paused = false;
void enter() {
  paused = false;
  paintChrome();

  memset(board, 0, sizeof(board));
  memset(colour, 0, sizeof(colour));
  score = 0; lines = 0;
  overShown = false;
  setLevel();
  nextPiece = (uint8_t)(esp_random() % 7);
  paintScore();
  paintNext();

  st = ST_READY;
  portraitAlert("Tetris",
                "Turn the device sideways",
                "wheel moves, 1 rotates",
                "hold 1 for fast fall",
                "Start");
}

void suspendGame() { fastFall = false; }
void resumeGame() {
  if (st == ST_READY) { enter(); return; }
  paintChrome(); paintField(); paintScore(); paintNext();
  if (st == ST_OVER) { showGameOver(); return; }
  if (st == ST_RUN) paintPiece(true);
  paused = true;
  portraitAlert("Paused", "Press 1 to continue", nullptr, nullptr, "Resume");
}

void updateLandingAfterMove(uint32_t now) {
  if (collides(curPiece, curRot, curX, (int8_t)(curY + 1))) {
    landing = true;
    lockAt = now + LOCK_DELAY_MS;
  } else {
    landing = false;
  }
}

bool event(const Event& e) {
  uint32_t now = millis();
  if (paused) {
    if (e.type == EV_SELECT) {
      paused = false;
      paintChrome(); paintField(); paintScore(); paintNext();
      if (st == ST_CLEAR) collapse(now);
      else {
        paintPiece(true);
        nextFall = now + fallMs;
        if (landing) lockAt = now + LOCK_DELAY_MS;
      }
    }
    return e.type != EV_HOME && e.type != EV_BACK;
  }
  switch (e.type) {
    case EV_ENC: {
      if (st != ST_RUN) return true;
      int8_t dir = (e.v > 0) ? 1 : -1;
      uint8_t steps = (uint8_t)(e.v > 0 ? e.v : -e.v);
      bool moved = false;
      paintPiece(false);
      for (uint8_t i = 0; i < steps; i++) {
        if (collides(curPiece, curRot, (int8_t)(curX + dir), curY)) break;
        curX = (int8_t)(curX + dir);
        moved = true;
      }
      paintPiece(true);
      if (moved) {
        updateLandingAfterMove(now);
        Buzzer::play(SND_MOVE, 1, CAT_APP);
      }
      else       Buzzer::sfx(SFX_DENY, CAT_APP);
      return true;
    }

    case EV_SELECT:
      if (st == ST_READY)  { resetGame(); return true; }
      if (st == ST_OVER)   { resetGame(); return true; }
      if (st != ST_RUN) return true;
      {
        uint8_t nr = (uint8_t)((curRot + 1) & 3);
        // Wall kick: straight, then one and two cells off each wall. Without
        // it an I-piece can never be stood up against the side.
        static const int8_t KICK[5] = { 0, -1, 1, -2, 2 };
        for (uint8_t k = 0; k < 5; k++) {
          if (collides(curPiece, nr, (int8_t)(curX + KICK[k]), curY)) continue;
          paintPiece(false);
          curRot = nr;
          curX = (int8_t)(curX + KICK[k]);
          paintPiece(true);
          updateLandingAfterMove(now);
          Buzzer::play(SND_ROT, 1, CAT_APP);
          return true;
        }
        Buzzer::sfx(SFX_DENY, CAT_APP);
      }
      return true;

    case EV_SELECT_LONG:
      if (st == ST_RUN) startFastFall(now);
      return true;

    case EV_SELECT_UP:
      if (st == ST_RUN && fastFall) {
        fastFall = false;
        nextFall = now + fallMs;
      }
      return true;

    default:
      return false;                 // 2 and 3 stay the kernel's
  }
}

void tick(uint32_t now) {
  if (paused) return;
  // spawn() can end the game after a normal lock or a collapse. Reporting it
  // in one place beats catching it in every path.
  if (st == ST_OVER) {
    if (!overShown) { overShown = true; showGameOver(); }
    return;
  }
  if (st == ST_CLEAR) {
    if ((int32_t)(now - clearUntil) >= 0) collapse(now);
    return;
  }
  if (st != ST_RUN) return;
  if (landing) {
    if (!collides(curPiece, curRot, curX, (int8_t)(curY + 1))) {
      landing = false;
    } else if ((int32_t)(now - lockAt) >= 0) {
      lockPiece(now);
      return;
    }
  }
  if ((int32_t)(now - nextFall) < 0) return;

  if (collides(curPiece, curRot, curX, (int8_t)(curY + 1))) {
    if (!landing) { landing = true; lockAt = now + LOCK_DELAY_MS; }
    return;
  }
  paintPiece(false);
  curY++;
  if (fastFall) score++;
  paintPiece(true);
  nextFall = now + (fastFall ? FAST_FALL_MS : fallMs);
}

}  // namespace

const App app_tetris = { "Tetris", iconTetris, enter, nullptr, event, tick, 20, suspendGame, resumeGame };
