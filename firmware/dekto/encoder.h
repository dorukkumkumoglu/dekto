// encoder.h - the wheel's quadrature decoder, kept free of hardware so the
// host tests can drive it. input.cpp calls step() from the pin interrupt.
//
// The Alps EC05E1220401 is 12 detents / 12 pulses: one click is one whole
// quadrature cycle, four edges, and the wheel always comes to rest in the
// same pin state (both open, or both closed). The old decoder counted every
// fourth edge from wherever it started and never looked at that rest state,
// so one lost edge (the pins have no capacitors and every edge bounces;
// an edge can land while the interrupt is still busy with the last one) left it a quarter or half click out of step for the
// rest of the session. From then on single clicks fell short of the count,
// and every change of direction swallowed one.
//
// This one counts when the wheel arrives back at its rest state, so it
// realigns at every click and tolerates up to two lost edges in one. A
// bounce on one pin goes there and back, and cancels itself, since it is the
// pin levels that are read, not the edges counted. Which
// state is the rest is learned from where the wheel sits still (see rest()).
#pragma once
#include <stdint.h>

namespace Enc {

// step() runs inside the pin interrupt, which lives in IRAM: it must be
// inlined into it, not left as a call into flash.
#define ENC_INLINE inline __attribute__((always_inline))

// A pin state is (A << 1) | B. Its place around the cycle: 00, 01, 11, 10.
ENC_INLINE uint8_t place(uint8_t s) { return (uint8_t)(s ^ (s >> 1)); }

struct State {
  uint8_t  prev    = 3;   // last pin state seen
  uint8_t  rest    = 3;   // the state a detent rests in
  int8_t   sub     = 0;   // quarter steps since the last rest
  int8_t   lastDir = 0;   // direction of the last clean edge
  uint16_t edges   = 0;   // clean edges, for the trace
  uint16_t jumps   = 0;   // both pins changed at once, for the trace
};

// One pin change. Returns the clicks completed (signed, usually 0 or +-1).
// The sign matches the old transition table, so Settings' invert still fits.
ENC_INLINE int8_t step(State& e, uint8_t cur) {
  if (cur == e.prev) return 0;
  uint8_t gap = (uint8_t)((place(cur) - place(e.prev)) & 3u);
  int8_t d;
  if (gap == 2) {
    // Both pins moved between two reads: two edges, most likely onward in the
    // direction the wheel was already going.
    d = (int8_t)(2 * e.lastDir);
    e.jumps++;
  } else {
    d = gap == 1 ? (int8_t)-1 : (int8_t)1;
    e.lastDir = d;
    e.edges++;
  }
  e.prev = cur;
  int8_t sub = (int8_t)(e.sub + d);
  if (sub > 12) sub = 12; else if (sub < -12) sub = -12;
  int8_t clicks = 0;
  if (cur == e.rest) {
    // Back at a detent. Two or more quarter steps one way is a click; less is
    // a bounce or a nudge that came back. Rounds to whole cycles for the rare
    // fast spin that jumped over a rest state.
    if (sub >= 2)       clicks = (int8_t)((sub + 2) / 4);
    else if (sub <= -2) clicks = (int8_t)-((-sub + 2) / 4);
    sub = 0;
  }
  e.sub = sub;
  return clicks;
}

// Votes for the rest state: each time the wheel has sat still at 00 or 11,
// that state gets a vote, and the rest is whichever has more. The detent wins
// by a wide margin over a session; a wheel parked halfway can only nudge it.
struct RestVote {
  uint8_t votes[2] = {0, 0};   // [0] = 00, [1] = 11
  void add(uint8_t s, uint8_t weight = 1) {
    if (s != 0 && s != 3) return;               // 01 and 10 are never a detent
    uint8_t& v = votes[s == 3];
    v = (uint8_t)(v + weight > 60 ? 60 : v + weight);
    if (v == 60) { votes[0] = (uint8_t)(votes[0] / 2); votes[1] = (uint8_t)(votes[1] / 2); }
  }
  uint8_t rest() const { return votes[0] > votes[1] ? 0 : 3; }
};

}  // namespace Enc
