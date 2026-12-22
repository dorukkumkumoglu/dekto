// buzzer.h — non-blocking tone sequencer for the differential piezo.
#pragma once
#include "config.h"

struct Note { uint16_t hz; uint16_t ms; };   // hz == 0 is a rest

// Sounds are filed under one of two categories so they can be silenced
// separately: the wheel click and the open/close chirps are interface, a game
// or the metronome is the app itself. Alerts always sound if the master is on.
// The alarm sounds whatever the settings, at full volume: an alarm muted by a
// setting made for the interface would fail at the one thing it is for.
enum : uint8_t { CAT_UI = 1, CAT_APP = 2, CAT_ALERT = 4, CAT_ALARM = 8 };

constexpr uint8_t VOL_MAX = 4;        // levels are 0..VOL_MAX

// The OS's own voice, named rather than passed as a table. A caller asks for
// the meaning and the active pack decides what that sounds like — which is the
// whole reason packs are possible without touching sixty call sites again.
//
// Each sound carries its own category (see SFX_CAT in buzzer.cpp), so a game
// over cannot be filed as an interface click by a caller that forgot the
// argument. Pass a category only to override — the settings screen auditions
// at CAT_ALERT so you can still hear what you are choosing with clicks off.
enum : uint8_t {
  SFX_TICK,        // one wheel detent
  SFX_SELECT,      // switch 1: opened, confirmed, committed
  SFX_BACK,        // switch 2: closed, popped
  SFX_DENY,        // refused — end of a list, full field, failed join
  SFX_BOOT,        // the splash chime
  SFX_EAT,         // a small reward inside a game
  SFX_LEVEL,       // a large one
  SFX_GAMEOVER,
  SFX_COUNT
};

namespace Buzzer {

void begin();
void setEnabled(bool on);
bool enabled();
// 0 is mute. The steps are not evenly spaced in dB and cannot be: they are
// what the part gives cleanly, and timbre was worth more than arithmetic.
// See DRIVE in buzzer.cpp.
void setVolume(uint8_t level);        // 0 mute .. VOL_MAX loudest
uint8_t volume();
const char* volumeName(uint8_t level);
void setCategories(uint8_t mask);     // bitwise OR of CAT_*

// Sound packs retune the eight sounds above, system wide. Everything else —
// Breakout's bricks, Tetris' locks, Simon's four pitches — is gameplay rather
// than chrome and stays where the game put it.
void        setPack(uint8_t i);
uint8_t     pack();
uint8_t     packCount();
const char* packName(uint8_t i);

// `cat` of 0 means "the category this sound is filed under".
void sfx(uint8_t id, uint8_t cat = 0);

void tone(uint16_t hz, uint16_t ms, uint8_t cat = CAT_APP);
// Plays a sequence, transposed by whole octaves so it sits on the piezo's
// resonance. Interrupts whatever was playing. `seq` must outlive playback —
// always a flash constant here, never a stack array. Apps with sounds of their
// own use this directly; the OS's own eight go through sfx().
// `oct` shifts the whole phrase by whole octaves *after* it has been centred,
// which is how a pack asks to sit deliberately off resonance. Centring alone
// cannot express that: it exists to undo exactly this kind of offset.
void play(const Note* seq, uint8_t n, uint8_t cat = CAT_APP, int8_t oct = 0);
void stop();
void tick(uint32_t now);
bool busy();
// A note of a play() sequence is sounding now, not a rest between notes:
// the ring screen flashes its figures with the beeps.
bool toneOn();

// For measuring the evening-out with the mic (AI SOUND EVEN): a pack's
// phrase, prepared as play() would, then sounded one note at a time and held
// until stop(). `even` false holds it at the level's plain drive instead.
uint8_t debugPhrase(uint8_t pack, uint8_t id);     // its length, 0 for none
uint16_t debugHold(uint8_t i, bool even);          // the note's Hz, 0 for a rest
float debugTrim(uint8_t i);                         // the trim it gets, dB

}  // namespace Buzzer
