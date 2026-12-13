// hear.h — telling a few sounds apart, without a model.
//
// The microphone is cut into 21 ms frames (512 samples at 24 kHz). Each frame
// gets a loudness, a spectrum, the strongest pitch in it and how much of the
// sound sits at that pitch (its purity). Two sounds fall out of those:
//
//   whistle   a pure pitch that holds for a quarter second or more. Reported
//             every frame while it lasts, with its pitch, so a tune can be
//             followed; breaths of up to ~0.2 s do not end it.
//   kiss      a short, quiet, very bright squeak or smack, over before it
//             could be a whistle, and not straight after one.
//
// Claps were tried and dropped: through this microphone a clap, a knock on the
// case and the loud edges of talking look the same.
//
// Everything is relative to a noise floor that follows the room, with absolute
// minimums under it so a silent room cannot amplify itself into events. The
// thresholds are in hear.cpp and are first guesses: `AI HEAR` over USB prints
// what each frame looked like when something was heard, to tune them by.
//
// Pure code: no Arduino, no I2S. Feed it the microphone's own samples (no
// gain: it applies the Assistant's gain itself, in float, so loud sounds do
// not clip) and poll it for events.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace Hear {

constexpr uint32_t RATE = 24000;
constexpr uint16_t FRAME = 512;

enum Kind : uint8_t { NONE, WHISTLE, WHISTLE_END, KISS };

struct Event {
  Kind     kind = NONE;
  float    pitchHz = 0;     // WHISTLE: the note now; KISS: where it sat
  uint16_t ms = 0;          // how long the sound has lasted / lasted
  uint32_t level = 0;       // loudest sample in it, at the Assistant's gain
};

void reset();                                  // a new listening session
void feed(const int16_t* samples, size_t n);   // any amount; frames are cut inside
bool poll(Event& out);                         // oldest first; false when empty

// Diagnostics, on the device only: 1 prints each detection with its frame's
// numbers; 2 also prints every frame loud enough to matter, detected or not,
// which is what tuning the thresholds needs.
void setDebug(uint8_t level);
uint8_t debug();

}  // namespace Hear
