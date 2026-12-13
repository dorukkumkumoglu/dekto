#include "hear.h"
#include <math.h>
#include <string.h>
#ifdef ARDUINO
#include <Arduino.h>
#endif

namespace Hear {
namespace {

// ------------------------------------------------------------------ tuning
// Tuned on 2026-11-03 from `AI HEAR RAW` logs of the real INMP441, held at arm's
// length in a quiet room. Energies are mean squares at the Assistant's mic gain
// of 4, applied in float here so nothing clips. For scale: the room sits around
// 1e3-1e4, talking at arm's length 1e5-1e6 and dull (spectral centre 1-2 kHz,
// no pure pitch), a whistle 1e6-1e8 at purity 0.9-1.0, and a kiss is a quiet
// (peak ~2000), very bright (centre 3.4-4.8 kHz) blip of two or three frames.
//
// Claps were dropped: in a real room a clap, a bump of the case and the loud
// peaks of talking are the same few frames of clipped noise.
constexpr float GAIN         = 4;
constexpr float BIN_HZ       = (float)RATE / FRAME;   // 46.9 Hz a bin
constexpr float FLOOR_MIN    = 2e3f;
constexpr float FLOOR_QUIET  = 3;         // only frames within this of the floor move it up
constexpr float TONAL_MIN_E  = 2e5f;      // a whistle has to be at least this loud...
constexpr float TONAL_OVER   = 8;         // ...and this far over the room
constexpr float PURITY       = 0.45f;     // share of the energy at the peak (+-1 bin)
constexpr float WHISTLE_LO   = 500, WHISTLE_HI = 4000;
constexpr uint16_t WHISTLE_FRAMES = 12;   // ~0.26 s of pure tone before it counts
constexpr uint16_t GAP_FRAMES     = 10;   // a tune may break ~0.2 s for breath and go on
constexpr float KISS_SQUEAK  = 2500;      // a kiss's squeak sits above any whistle's tail
constexpr uint16_t KISS_MAX_FRAMES = 8;   // and is over in ~0.17 s
constexpr float BURST_MIN_E  = 1e5f;      // a smack starts at least this loud...
constexpr float BURST_OVER   = 10;        // ...this far over the room...
constexpr float BURST_JUMP   = 4;         // ...and this much louder than the last frame
constexpr float BURST_TAIL   = 0.08f;     // it is over when it falls to this of its peak
constexpr uint16_t BURST_MAX_FRAMES = 6;  // longer than ~0.13 s is talk, not a kiss
constexpr float KISS_BRIGHT  = 3000;      // an unpitched smack is this bright...
constexpr uint32_t KISS_LOUDEST = 12000;  // ...and never this loud: that is a bump
constexpr uint16_t AFTER_WHISTLE = 28;    // no kiss for ~0.6 s after a tune ends
constexpr uint16_t REFRACTORY = 12;       // frames before another kiss (~0.25 s)

// ------------------------------------------------------------------ state
int16_t  buf[FRAME];
size_t   fill = 0;
float    re[FRAME], im[FRAME], win[FRAME];
bool     winReady = false;

float    floorE = 0, prevE = 0;
uint32_t frameNo = 0, lastKiss = 0, whistleEnded = 0;

uint16_t tonalRun = 0, gapRun = 0;
bool     whistling = false;
float    runPitch = 0;
uint32_t runPeak = 0;

bool     inBurst = false;
uint16_t burstFrames = 0, burstTonal = 0;
uint32_t burstPeak = 0;
float    burstTopE = 0, burstCentroid = 0;

Event    q[16];
uint8_t  qHead = 0, qCount = 0;
uint8_t  dbg = 0;

struct Look { float e, purity, peakHz, centroidHz; uint32_t peak; };

void push(Kind k, float hz, uint16_t frames, uint32_t level, const Look& l) {
  if (k == KISS) {
    if (lastKiss && frameNo - lastKiss < REFRACTORY) return;
    if (whistling || (whistleEnded && frameNo - whistleEnded < AFTER_WHISTLE)) return;
    lastKiss = frameNo;
  }
  if (qCount == sizeof(q) / sizeof(q[0])) { qHead = (uint8_t)((qHead + 1) % 16); qCount--; }
  Event& e = q[(qHead + qCount) % 16];
  e.kind = k; e.pitchHz = hz; e.ms = (uint16_t)(frames * 1000u * FRAME / RATE); e.level = level;
  qCount++;
#ifdef ARDUINO
  if (dbg && k != WHISTLE) {
    static const char* NAME[] = { "-", "WHISTLE", "WHISTLE_END", "KISS" };
    Serial.printf("HEAR %s hz=%.0f ms=%u level=%lu | frame e=%.2g floor=%.2g purity=%.2f peak=%.0fHz centroid=%.0fHz\n",
                  NAME[k], hz, e.ms, (unsigned long)level, l.e, floorE, l.purity, l.peakHz, l.centroidHz);
  }
#else
  (void)l;
#endif
}

void fft() {
  // Iterative radix-2, in place. 512 points: nine passes.
  for (uint16_t i = 1, j = 0; i < FRAME; i++) {
    uint16_t bit = FRAME >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
  }
  for (uint16_t len = 2; len <= FRAME; len <<= 1) {
    float a = -6.2831853f / len, wr = cosf(a), wi = sinf(a);
    for (uint16_t i = 0; i < FRAME; i += len) {
      float cr = 1, ci = 0;
      for (uint16_t k = 0; k < len / 2; k++) {
        uint16_t u = i + k, v = i + k + len / 2;
        float tr = re[v] * cr - im[v] * ci, ti = re[v] * ci + im[v] * cr;
        re[v] = re[u] - tr; im[v] = im[u] - ti;
        re[u] += tr; im[u] += ti;
        float n = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = n;
      }
    }
  }
}

Look analyse() {
  if (!winReady) {
    for (uint16_t i = 0; i < FRAME; i++) win[i] = 0.5f - 0.5f * cosf(6.2831853f * i / (FRAME - 1));
    winReady = true;
  }
  Look l = {};
  double e = 0;
  for (uint16_t i = 0; i < FRAME; i++) {
    float s = buf[i] * GAIN;
    e += (double)s * s;
    uint32_t a = (uint32_t)(s < 0 ? -s : s);
    if (a > l.peak) l.peak = a;
    re[i] = s * win[i]; im[i] = 0;
  }
  l.e = (float)(e / FRAME);
  fft();
  // The band people make these sounds in, 300 Hz to 6 kHz.
  const uint16_t lo = (uint16_t)(300 / BIN_HZ), hi = (uint16_t)(6000 / BIN_HZ);
  const uint16_t wlo = (uint16_t)(WHISTLE_LO / BIN_HZ), whi = (uint16_t)(5000 / BIN_HZ);
  float total = 0, moment = 0, best = 0;
  uint16_t at = wlo;
  static float mag[FRAME / 2];
  for (uint16_t k = lo; k <= hi; k++) {
    mag[k] = re[k] * re[k] + im[k] * im[k];
    total += mag[k];
    moment += mag[k] * k;
    if (k >= wlo && k <= whi && mag[k] > best) { best = mag[k]; at = k; }
  }
  if (total > 0) {
    l.purity = (mag[at - 1] + mag[at] + mag[at + 1]) / total;
    l.centroidHz = moment / total * BIN_HZ;
    // Between bins: the parabola through the peak and its neighbours.
    float a = mag[at - 1], b = mag[at], c = mag[at + 1];
    float d = a - 2 * b + c;
    l.peakHz = (at + (d != 0 ? 0.5f * (a - c) / d : 0)) * BIN_HZ;
  }
  return l;
}

void frame() {
  frameNo++;
  Look l = analyse();
  if (floorE == 0) floorE = l.e > FLOOR_MIN ? l.e : FLOOR_MIN;

  bool tonal = l.e > TONAL_MIN_E && l.e > floorE * TONAL_OVER && l.purity > PURITY;
#ifdef ARDUINO
  if (dbg >= 2 && l.e > 5e4f && l.e > floorE * 4)
    Serial.printf("F %lu e=%.2g fl=%.2g pur=%.2f pk=%.0f cen=%.0f peak=%lu tonal=%d\n",
                  (unsigned long)frameNo, l.e, floorE, l.purity, l.peakHz, l.centroidHz,
                  (unsigned long)l.peak, tonal);
#endif

  // ---- pitched sound: a whistle if it lasts, a kiss's squeak if it does not
  if (tonal) {
    gapRun = 0;
    tonalRun++;
    runPitch = runPitch == 0 ? l.peakHz : runPitch * 0.5f + l.peakHz * 0.5f;
    if (l.peak > runPeak) runPeak = l.peak;
    if (!whistling && tonalRun >= WHISTLE_FRAMES &&
        runPitch >= WHISTLE_LO && runPitch <= WHISTLE_HI) whistling = true;
    if (whistling) push(WHISTLE, l.peakHz, tonalRun, l.peak, l);
  } else if (tonalRun) {
    if (whistling && ++gapRun <= GAP_FRAMES) {
      // a breath in the middle of a tune
    } else {
      if (whistling) { push(WHISTLE_END, runPitch, tonalRun, runPeak, l); whistleEnded = frameNo; }
      whistling = false;
      if (tonalRun >= 2 && tonalRun <= KISS_MAX_FRAMES && runPitch >= KISS_SQUEAK)
        push(KISS, runPitch, tonalRun, runPeak, l);
      tonalRun = gapRun = 0;
      runPitch = 0; runPeak = 0;
    }
  }

  // ---- a short, quiet, bright burst: a kiss's smack
  if (!inBurst) {
    if (l.e > BURST_MIN_E && l.e > floorE * BURST_OVER && l.e > prevE * BURST_JUMP) {
      inBurst = true;
      burstFrames = 1; burstPeak = l.peak; burstTopE = l.e;
      burstTonal = tonal; burstCentroid = l.centroidHz;
    }
  } else if (l.e > burstTopE * BURST_TAIL) {
    burstFrames++;
    if (l.peak > burstPeak) burstPeak = l.peak;
    burstTonal += tonal;
    burstCentroid += l.centroidHz;
    if (l.e > burstTopE) burstTopE = l.e;
    if (burstFrames > BURST_MAX_FRAMES * 3) inBurst = false;   // talk, music: let it go
  } else {
    inBurst = false;
    float bright = burstCentroid / burstFrames;
    if (burstFrames <= BURST_MAX_FRAMES && burstTonal * 2 < burstFrames + 1 &&
        bright >= KISS_BRIGHT && burstPeak < KISS_LOUDEST)
      push(KISS, bright, burstFrames, burstPeak, l);
  }

  // The floor follows the room: down at once, up slowly, and only from frames
  // that are near it. A sound being heard is never taken for the room, or a
  // long tune or a conversation would raise it until nothing stood out.
  if (l.e < floorE) floorE = l.e;
  else if (l.e < floorE * FLOOR_QUIET) floorE += (l.e - floorE) * 0.02f;
  else floorE *= 1.002f;                                       // a room can get louder
  if (floorE < FLOOR_MIN) floorE = FLOOR_MIN;
  prevE = l.e;
}

}  // namespace

void reset() {
  fill = 0; floorE = prevE = 0; frameNo = 0; lastKiss = whistleEnded = 0;
  tonalRun = gapRun = 0; whistling = false; runPitch = 0; runPeak = 0;
  inBurst = false; qHead = qCount = 0;
}

void feed(const int16_t* s, size_t n) {
  while (n) {
    size_t take = FRAME - fill;
    if (take > n) take = n;
    memcpy(buf + fill, s, take * sizeof(int16_t));
    fill += take; s += take; n -= take;
    if (fill == FRAME) { frame(); fill = 0; }
  }
}

bool poll(Event& out) {
  if (!qCount) return false;
  out = q[qHead];
  qHead = (uint8_t)((qHead + 1) % 16);
  qCount--;
  return true;
}

void setDebug(uint8_t level) { dbg = level; }
uint8_t debug() { return dbg; }

}  // namespace Hear
