// pdrt.h — a small Playdate Lua runtime: Lua 5.4 (with the Playdate dialect's
// compound assignment) plus the slice of the SDK one packed game needs.
//
// The host owns the clock, the input, storage and the speaker; pdrt owns the
// game. Each frame the host passes the buttons and crank, calls frame(), then
// ships screen() to the panel. The same code runs on the Mac (tools render
// frames to PNG) and on the handheld.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace pdrt {

// Playdate's button bits.
enum : uint8_t { BTN_LEFT = 1, BTN_RIGHT = 2, BTN_UP = 4, BTN_DOWN = 8, BTN_B = 16, BTN_A = 32 };

struct Host {
  uint32_t (*millis)();
  void*    (*alloc)(size_t n);              // the Lua heap and every bitmap
  void     (*release)(void* p);
  void*    (*realloc)(void* p, size_t n);
  void*    (*allocFast)(size_t n);          // the two screen buffers, touched every pixel; may be null
  const char* dataDir;                      // writable root for datastore and pd.file, no trailing '/'
  uint32_t epochSeconds;                    // wall clock at boot, seconds since 2000-01-01; 0 = unknown
  void     (*log)(const char* line);        // print() and errors; may be null
};

// Boots the packed game: runs main.lua. False on error (see error()).
bool begin(const Host& host);
void end();                                 // calls playdate.gameWillTerminate, frees everything

// One frame: input, playdate.update, or the menu overlay while it is open.
// `crankDeg` is the absolute crank angle, 0..360, 0 = up, clockwise.
// `steps` is wheel detents since the last frame; a game profile may turn them
// into d-pad presses on screens that want a d-pad rather than a crank.
void frame(uint8_t buttons, float crankDeg, int8_t steps);

// 240 rows of 50 bytes, LSB = leftmost, set = white: Display::fb's layout,
// with playdate.display.setOffset and setInverted already applied.
const uint8_t* screen();
float refreshRate();                        // what the game asked for, frames per second
const char* error();                        // last Lua error, or null

// The Playdate "menu" button: opens the system menu over the game, where the
// game's own menu items sit above "Quit". While open, frame() drives it.
void openMenu();
bool menuOpen();
bool quitRequested();                       // the player chose Quit in the menu

// The speaker: the loudest voice right now, sampled by the host as often as
// it likes. hz == 0 means silence. baseHz is the note as played, before LFOs,
// so a host can transpose a whole note (sweeps and all) by one fixed amount.
struct Tone {
  float    hz, amplitude, baseHz;
  uint32_t ageMs;     // since the note started
  bool     noise;     // the game asked for a noise waveform
};
void sound(Tone* out);

// The packed game's pdxinfo "name", for the launcher.
const char* gameName();

}  // namespace pdrt
