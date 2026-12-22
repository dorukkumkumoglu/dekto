#include "buzzer.h"
#include "esp_rom_gpio.h"
#include "soc/gpio_sig_map.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include <math.h>
#include <mutex>

namespace Buzzer {

constexpr uint8_t  CH  = 0;      // LEDC channel; nothing else in the OS uses LEDC
constexpr uint8_t  RES = 10;

// Volume, and why it is two knobs rather than one.
//
// Duty cycle alone is a bad amplitude control and it was audibly bad: the
// fundamental of a square wave of duty d follows sin(pi*d), which is *flat*
// near 50% — 50% to 25% is only 3 dB — so the only way to get properly quiet
// is a narrow pulse, and a narrow pulse is mostly harmonics. The old table's
// quietest step was 40/1024, a 3.9% pulse whose third harmonic is about equal
// to its fundamental. That is the thin, tizzy tone, and it is not a fault in
// the piezo: it is what the waveform became on the way down.
//
// So the coarse step is the drive instead. Differential drive swings the
// element twice as far as single-ended for exactly the same waveform, which is
// a clean 6 dB with no change in timbre at all. Duty then only has to cover
// the gaps, and can stay in the range where the wave is still a square.
//
// Four levels, each one you can hear from the next. There used to be six,
// but 33% and 50% duty are only about 1 dB apart (the curve is flat there),
// so Low and Medium, and Loud and Full, sounded the same. Against Loud the
// four sit at about -14, -11, -6 and 0 dB.
//
// Only level 1 goes narrow enough to thin out. It is there because the range
// would otherwise stop at -11 dB, and it is documented rather than hidden: this
// is the floor of what the part can do cleanly, not a tuning choice.
struct Drive { uint16_t duty; bool diff; };
static const Drive DRIVE[VOL_MAX + 1] = {
  {   0, false },   // 0  Off
  { 128, false },   // 1  Faint    12.5% — the one step that thins
  { 205, false },   // 2  Quiet    20%
  { 512, false },   // 3  Medium   50%
  { 512, true  },   // 4  Loud     50%   doubled swing
};

// How loud this piezo, in this case, is at each frequency: the fundamental
// heard by the device's own mic at a fixed drive, in dB re the peak.
// Measured 2026-12-13 (AI SOUND, tools/sound_sweep.py): 1200-4800 Hz is the
// mean of two 25 Hz sweeps, which agreed to 0.5 dB; the ends come from the
// sixth-octave sweep. Below about 1.2 kHz what you hear is the third
// harmonic, not this, so trims there are clamped and mean little.
struct Resp { uint16_t hz; float db; };
static const Resp RESPONSE[] = {
  {   800, -47.8f }, {   898, -44.9f }, {  1008, -42.7f }, {  1131, -42.6f },
  {  1200, -38.0f }, {  1300, -33.7f }, {  1400, -31.2f }, {  1500, -27.2f },
  {  1600, -24.7f }, {  1700, -22.1f }, {  1800, -20.0f }, {  1900, -17.9f },
  {  2000, -15.2f }, {  2100, -12.4f }, {  2200,  -9.7f }, {  2300,  -6.2f },
  {  2400,  -3.1f }, {  2450,  -1.8f }, {  2500,  -0.6f }, {  2550,   0.0f },
  {  2600,  -0.5f }, {  2650,  -1.7f }, {  2700,  -2.8f }, {  2800,  -4.9f },
  {  2900,  -8.1f }, {  3000, -11.0f }, {  3100, -13.8f }, {  3200, -15.7f },
  {  3300, -17.7f }, {  3400, -19.2f }, {  3500, -21.8f }, {  3600, -24.7f },
  {  3700, -26.3f }, {  3800, -24.9f }, {  3900, -23.6f }, {  4000, -24.7f },
  {  4100, -25.4f }, {  4200, -25.4f }, {  4300, -23.4f }, {  4400, -21.5f },
  {  4500, -19.0f }, {  4600, -18.3f }, {  4700, -16.8f }, {  4800, -17.0f },
  {  5080, -14.6f }, {  5702, -16.6f }, {  6400, -20.3f }, {  7184, -21.0f },
  {  8063, -18.4f }, {  9051, -26.5f },
};

// Interpolated in log frequency; flat past either end.
static float response(uint16_t hz) {
  constexpr size_t N = sizeof(RESPONSE) / sizeof(RESPONSE[0]);
  if (hz <= RESPONSE[0].hz) return RESPONSE[0].db;
  if (hz >= RESPONSE[N - 1].hz) return RESPONSE[N - 1].db;
  size_t i = 1;
  while (RESPONSE[i].hz < hz) i++;
  const Resp& a = RESPONSE[i - 1];
  const Resp& b = RESPONSE[i];
  float t = logf((float)hz / a.hz) / logf((float)b.hz / a.hz);
  return a.db + (b.db - a.db) * t;
}

// A phrase is evened out note by note: each note's drive is trimmed by how
// far its frequency's response sits from the phrase's mean, so a tune whose
// middle note lands on the peak no longer jumps out of it. The trim moves
// the fundamental along sin(pi*duty), switching to differential above 0 dB
// (the 50% single-ended drive), between a floor and the loudest drive there
// is. Loud is left at full drive: there it could only cut, which measured as
// 7 dB off a phrase's loudest note and left Loud about 4 dB over Medium, and
// Loud is for being heard. A single note, the clicks, and the alarm are never
// trimmed either.
constexpr float TRIM_MAX = 12.0f;        // dB either way: the response past that is harmonics, not notes
constexpr float GAIN_MIN = -20.0f;       // dB re 50% single-ended: a 3.2% pulse
constexpr float DIFF_DB  = 6.02f;        // differential doubles the swing
#if BUZZ_DIFFERENTIAL
constexpr float GAIN_MAX = DIFF_DB;
#else
constexpr float GAIN_MAX = 0.0f;
#endif
static float phraseRef = 0;              // the mean response of the phrase playing
static bool  phraseEven = false;         // its notes are being trimmed

static bool          on = true;
static uint8_t       vol = VOL_MAX;
static uint8_t       cats = CAT_UI | CAT_APP | CAT_ALERT;
static bool          ready = false;
static const Note*   seq = nullptr;
static uint8_t       seqLen = 0, seqIdx = 0;
static int8_t        seqShift = 0;
static uint32_t      noteEnd = 0;
static bool          sounding = false;
static bool          loud = false;       // playing CAT_ALARM: full volume, whatever vol says
// All interface pulses are timed off the UI thread. A timer-task
// callback can gate LEDC while the main loop is rendering or writing SPI.
// The same lock protects cancellation so an old callback cannot mute a new SFX.
static std::recursive_mutex audioMutex;
using AudioLock = std::lock_guard<std::recursive_mutex>;
static esp_timer_handle_t clickTimer = nullptr;
static bool clickActive = false;
static uint8_t activeUiId = SFX_TICK;
static int64_t clickEndUs = 0, clickReadyUs = 0;
constexpr int64_t CLICK_US = 6000;
// The wheel's click. It was res/2 when res was 2400; it stays at 1200 with the
// measured 2550, because at 1275 its 2nd harmonic would sit on the peak.
constexpr uint16_t TICK_HZ = 1200;
constexpr int64_t CLICK_GAP_US = 18000;

static inline bool audible(uint8_t cat) {
  return (cat & CAT_ALARM) || (on && vol > 0 && ((cat & cats) || (cat & CAT_ALERT)));
}
static inline uint8_t level() { return loud ? VOL_MAX : vol; }

// The second leg either carries the inverted LEDC signal or is held low. This
// is the same GPIO-matrix route begin() sets up, re-pointed — so if the matrix
// trick ever misbehaves, BUZZ_DIFFERENTIAL 0 still disables the whole thing and
// the volume table simply loses its top 6 dB rather than breaking.
static bool diffNow = false;
static void setDifferential(bool want) {
  diffNow = want;
#if BUZZ_DIFFERENTIAL
  if (want) {
    esp_rom_gpio_connect_out_signal((gpio_num_t)PIN_BUZZ_N,
                                    LEDC_LS_SIG_OUT0_IDX + CH, true, false);
  } else {
    esp_rom_gpio_connect_out_signal((gpio_num_t)PIN_BUZZ_N, SIG_GPIO_OUT_IDX, false, false);
    gpio_set_level((gpio_num_t)PIN_BUZZ_N, 0);
  }
#else
  (void)want;
#endif
}

// The level's drive in dB re 50% single-ended.
static float levelGain(uint8_t l) {
  if (!l) return GAIN_MIN;
  float g = 20.0f * log10f(sinf((float)M_PI * DRIVE[l].duty / (1 << RES)));
  return DRIVE[l].diff ? g + DIFF_DB : g;
}

// A note at the level's own drive, or trimmed by `trim` dB (see RESPONSE).
static void output(uint16_t hz, float trim = 0) {
  if (!ready) return;
  if (hz == 0 || level() == 0) {
    ledcWrite(PIN_BUZZ_P, 0);
    sounding = false;
    return;
  }
  ledcChangeFrequency(PIN_BUZZ_P, hz, RES);
  bool diff = DRIVE[level()].diff;
  uint16_t duty = DRIVE[level()].duty;
  if (trim != 0) {
    float g = levelGain(level()) + trim;
    if (g < GAIN_MIN) g = GAIN_MIN;
    if (g > GAIN_MAX) g = GAIN_MAX;
    diff = g > 0.0f;
    float a = powf(10.0f, (diff ? g - DIFF_DB : g) / 20.0f);
    if (a > 1.0f) a = 1.0f;
    duty = (uint16_t)lroundf(asinf(a) / (float)M_PI * (1 << RES));
    if (duty < 1) duty = 1;
  }
  if (diff != diffNow) setDifferential(diff);
  ledcWrite(PIN_BUZZ_P, duty);
  sounding = true;
}

// The trim for one note of the phrase playing.
static float trimFor(uint16_t hz) {
  if (!phraseEven || !hz) return 0;
  float t = phraseRef - response(hz);
  return t > TRIM_MAX ? TRIM_MAX : t < -TRIM_MAX ? -TRIM_MAX : t;
}

static void cancelClick() {
  if (clickTimer) esp_timer_stop(clickTimer);
  clickActive = false;
  clickReadyUs = 0;
}

static void endClick(void*) {
  AudioLock lock(audioMutex);
  const int64_t now = esp_timer_get_time();
  if (!clickActive || now < clickEndUs) return;
  output(0);
  clickActive = false;
  clickReadyUs = now + CLICK_GAP_US;
}

void begin() {
  AudioLock lock(audioMutex);
  if (!clickTimer) {
    esp_timer_create_args_t args = {};
    args.callback = endClick;
    args.dispatch_method = ESP_TIMER_TASK;
    args.name = "interface-sound";
    esp_timer_create(&args, &clickTimer);
  }
  ready = ledcAttachChannel(PIN_BUZZ_P, 2000, RES, CH);
  if (!ready) return;
  ledcWrite(PIN_BUZZ_P, 0);

  // Both legs off one LEDC channel, the second inverted through the GPIO
  // matrix. Same timer by construction, so the two edges can never drift; the
  // piezo sees 2x the swing of a single-ended drive for no extra parts. Which
  // of the two the second leg is doing is now a volume level rather than a
  // build option — see DRIVE above — so the pin is only *prepared* here.
  gpio_reset_pin((gpio_num_t)PIN_BUZZ_N);
  gpio_set_direction((gpio_num_t)PIN_BUZZ_N, GPIO_MODE_OUTPUT);
  setDifferential(DRIVE[vol].diff);
}

void setEnabled(bool v) {
  AudioLock lock(audioMutex); on = v; if (!on) stop(); }
bool enabled() {
  AudioLock lock(audioMutex); return on; }
const char* volumeName(uint8_t l) {
  static const char* N[VOL_MAX + 1] = {
    "Off", "Faint", "Quiet", "Medium", "Loud" };
  return N[l > VOL_MAX ? VOL_MAX : l];
}

void setVolume(uint8_t l) {
  AudioLock lock(audioMutex);
  vol = (l > VOL_MAX) ? VOL_MAX : l;
  if (loud) return;                   // the alarm keeps its level; stop() restores this one
  setDifferential(DRIVE[vol].diff);   // only changes with the level, not per note
  if (!vol) stop();
}
uint8_t volume() {
  AudioLock lock(audioMutex); return vol; }
void setCategories(uint8_t mask) {
  AudioLock lock(audioMutex); cats = mask; }
bool busy() { AudioLock lock(audioMutex); return seq != nullptr || sounding; }
bool toneOn() { AudioLock lock(audioMutex); return seq != nullptr && sounding; }

void stop() {
  AudioLock lock(audioMutex);
  cancelClick();
  seq = nullptr;
  seqLen = seqIdx = 0;
  phraseEven = false;
  output(0);
  if (loud) loud = false;
  if (diffNow != DRIVE[vol].diff) setDifferential(DRIVE[vol].diff);
}

void tone(uint16_t hz, uint16_t ms, uint8_t cat) {
  AudioLock lock(audioMutex);
  if (!audible(cat)) return;
  cancelClick();
  seq = nullptr;
  output(hz);
  noteEnd = millis() + ms;
}

// One octave shift for the whole sequence keeps the intervals and lands the
// tune on the piezo's resonance, where it is perhaps 20 dB louder. Change
// BUZZ_RESONANCE_HZ when the Murata part is substituted and every melody in
// the OS re-centres itself.
static int8_t shiftFor(const Note* s, uint8_t n) {
  uint32_t sum = 0;
  uint8_t cnt = 0;
  for (uint8_t i = 0; i < n; i++) if (s[i].hz) { sum += s[i].hz; cnt++; }
  if (!cnt) return 0;
  uint32_t mean = sum / cnt;
  int8_t k = 0;
  while (mean * 2u <= BUZZ_RESONANCE_HZ && k < 4) { mean *= 2u; k++; }
  while (mean > (uint32_t)BUZZ_RESONANCE_HZ && k > -4) { mean /= 2u; k--; }

  // mean now sits in (res/2, res]. That was the whole rule, and the bottom of
  // that window is a full octave off resonance — where the piezo is quiet, and
  // which side of it a tune landed on was luck rather than design. One more
  // octave up lands in (res, 2*res]; take it when that is nearer to resonance
  // in ratio, which bounds the error at half an octave either way instead of a
  // whole one. Nearer means 2*mean/res < res/mean, i.e. 2*mean^2 < res^2.
  if (k < 4 && 2u * mean * mean < (uint32_t)BUZZ_RESONANCE_HZ * (uint32_t)BUZZ_RESONANCE_HZ) k++;
  return k;
}

static uint16_t shifted(uint16_t hz, int8_t k) {
  if (!hz) return 0;
  int32_t f = hz;
  while (k > 0) { f *= 2; k--; }
  while (k < 0) { f /= 2; k++; }
  if (f < 50) f = 50;
  if (f > 12000) f = 12000;
  return (uint16_t)f;
}

static void prepare(const Note* s, uint8_t n, int8_t k);
void play(const Note* s, uint8_t n, uint8_t cat, int8_t oct) {
  AudioLock lock(audioMutex);
  if (!audible(cat) || !n) return;
  cancelClick();
  bool wantLoud = (cat & CAT_ALARM) != 0;
  if (wantLoud != loud) { loud = wantLoud; setDifferential(DRIVE[level()].diff); }
  seq = s;
  seqLen = n;
  seqIdx = 0;
  int8_t k = (int8_t)(shiftFor(s, n) + oct);
  if (k >  6) k =  6;
  if (k < -6) k = -6;
  prepare(s, n, k);
  output(shifted(s[0].hz, seqShift), trimFor(shifted(s[0].hz, seqShift)));
  noteEnd = millis() + s[0].ms;
}

// Sets the phrase's shift and its evening-out (see RESPONSE).
static void prepare(const Note* s, uint8_t n, int8_t k) {
  seqShift = k;
  // The phrase's mean response, over the notes that sound, in dB. One
  // pitch (however many notes) has nothing to even out.
  float sum = 0;
  uint8_t cnt = 0;
  uint16_t first = 0;
  bool varied = false;
  for (uint8_t i = 0; i < n; i++) {
    uint16_t f = shifted(s[i].hz, k);
    if (!f) continue;
    if (!first) first = f; else if (f != first) varied = true;
    sum += response(f);
    cnt++;
  }
  phraseEven = varied && !loud && vol < VOL_MAX;
  phraseRef = cnt ? sum / cnt : 0;
}

void tick(uint32_t now) {
  AudioLock lock(audioMutex);
  if (clickActive) return; // Timer task owns the pulse, never the render loop.
  if (!sounding && !seq) return;
  if ((int32_t)(now - noteEnd) < 0) return;

  if (!seq) { output(0); return; }
  if (++seqIdx >= seqLen) { stop(); return; }
  uint16_t f = shifted(seq[seqIdx].hz, seqShift);
  output(f, trimFor(f));
  noteEnd = now + seq[seqIdx].ms;
}


// ---------------------------------------------------------------- sound packs
//
// Three things the piezo imposes on every one of these tables, and they are
// the reason the sounds are shaped the way they are rather than transcribed
// from something that sounds good on a speaker:
//
// **Everything lands near resonance whether you want it to or not.** shiftFor()
// moves a phrase by whole octaves until its mean sits in (res/2, res]. So there
// is no such thing as a *low* sound on this device — a bass thud written at
// 200 Hz arrives at 1600. Weight has to come from interval and length instead:
// a semitone drop reads as wrong, a slow fall reads as final.
//
// **A note far from resonance is a quiet note.** The mean lands near res, so
// the outer notes of a wide phrase would be 10-28 dB softer than the middle.
// Since 2026-12-13 play() evens that out from the measured RESPONSE (above),
// so a phrase's notes come out within a few dB of each other at Faint to
// Medium (Loud plays at full drive, uneven). The Soft pack still sits off resonance as a whole: evening keeps a
// phrase's mean, so it stays quiet, just even.
//
// **Butted notes slur.** The sequencer changes frequency without gating the
// output, so two adjacent notes are one continuous sound with a step in it.
// Every phrase below separates its notes with a short rest; that single change
// is most of what makes these articulate where the old set did not.
//
// One trap when editing these: centring happens *per phrase*, so the relative
// pitch of two different sounds is not preserved. Classic's back was written a
// fourth under its select and came out an octave over it, because the two
// landed on opposite sides of the centring threshold (res/sqrt(2), 1697 Hz at
// 2400 then, 1803 Hz at the measured 2550 now) and took a different number of
// octaves. Where two single-note sounds
// are meant to be heard against each other, keep them inside one octave.

namespace {

struct Seq { const Note* n; uint8_t len; };
struct Pack { const char* name; int8_t oct; Seq s[SFX_COUNT]; };

// A sound's category travels with the sound, not with the call site, so a
// caller that forgets the argument cannot file a game over as a wheel click.
const uint8_t SFX_CAT[SFX_COUNT] = {
  CAT_UI,     // TICK
  CAT_UI,     // SELECT
  CAT_UI,     // BACK
  CAT_UI,     // DENY
  CAT_UI,     // BOOT — a splash chime is interface; clicks off means silence
  CAT_APP,    // EAT
  CAT_APP,    // LEVEL
  CAT_APP,    // GAMEOVER
};

// UI sounds are single 6–12 ms pulses in every pack; theme identity is pitch.
// App/game melodies retain their longer phrases.
// --- Chime: the default.
const Note ch_tick[] = {{1200,6}};
const Note ch_sel[] = {{1500,8}};
const Note ch_back[] = {{1000,8}};
const Note ch_deny[] = {{800,12}};
const Note ch_boot[] = {{1400,12}};
const Note ch_eat[]   = {{1568,26}};
const Note ch_lvl[]   = {{659,55},{0,6},{880,55},{0,6},{1175,130}};
const Note ch_over[]  = {{440,110},{0,10},{392,110},{0,10},{330,110},{0,14},{262,260}};

// --- Classic: the System beep idiom. One flat tone for nearly everything, no
// melody, no fanfare. Deny is a semitone apart from itself, which beats.
const Note cl_tick[] = {{1200,6}};
const Note cl_sel[] = {{1200,8}};
const Note cl_back[] = {{1000,8}};
const Note cl_deny[] = {{800,12}};
const Note cl_boot[] = {{1200,12}};
const Note cl_eat[]   = {{1760,18}};
const Note cl_lvl[]   = {{880,55},{0,8},{1760,110}};
const Note cl_over[]  = {{880,90},{0,10},{659,90},{0,10},{440,260}};

// --- Arcade: short, bright, fast. Triples where the others use pairs.
const Note ar_tick[] = {{1200,6}};
const Note ar_sel[] = {{1600,8}};
const Note ar_back[] = {{1200,8}};
const Note ar_deny[] = {{900,12}};
const Note ar_boot[] = {{1600,12}};
const Note ar_eat[]   = {{2093,16},{0,3},{2637,26}};
const Note ar_lvl[]   = {{1046,38},{0,4},{1318,38},{0,4},{1568,38},{0,4},{2093,120}};
const Note ar_over[]  = {{523,100},{0,8},{494,100},{0,8},{466,100},{0,8},{440,300}};

// --- Soft: for using the thing next to somebody. It asks for oct = -1, which
// puts every phrase an octave below resonance where the piezo is far less
// efficient — quieter than the volume control alone can make it, and still
// crisp, because it is the same short notes rather than a smaller duty cycle.
//
// Its pitches are written as ratios of resonance rather than as absolute Hz.
// That is what makes the offset exact: centring leaves them where they are, so
// oct = -1 is one octave and not one octave plus whatever rounding the tune
// happened to carry. It also survives the 4 kHz substitute part unchanged.
constexpr uint16_t R = BUZZ_RESONANCE_HZ;
const Note so_tick[] = {{1200,6}};
const Note so_sel[] = {{900,8}};
const Note so_back[] = {{750,8}};
const Note so_deny[] = {{600,12}};
const Note so_boot[] = {{1000,12}};
const Note so_eat[]   = {{R*4/3,16}};
const Note so_lvl[]   = {{R*9/8,40},{0,6},{R*4/3,40},{0,6},{R*3/2,90}};
const Note so_over[]  = {{R*4/3,90},{0,8},{R*6/5,90},{0,8},{R,220}};

#define SEQ(a) { a, (uint8_t)(sizeof(a) / sizeof(Note)) }

const Pack PACKS[] = {
  { "Chime",    0, { SEQ(ch_tick), SEQ(ch_sel), SEQ(ch_back), SEQ(ch_deny),
                     SEQ(ch_boot), SEQ(ch_eat), SEQ(ch_lvl),  SEQ(ch_over) } },
  { "Classic",  0, { SEQ(cl_tick), SEQ(cl_sel), SEQ(cl_back), SEQ(cl_deny),
                     SEQ(cl_boot), SEQ(cl_eat), SEQ(cl_lvl),  SEQ(cl_over) } },
  { "Arcade",   0, { SEQ(ar_tick), SEQ(ar_sel), SEQ(ar_back), SEQ(ar_deny),
                     SEQ(ar_boot), SEQ(ar_eat), SEQ(ar_lvl),  SEQ(ar_over) } },
  { "Soft",    -1, { SEQ(so_tick), SEQ(so_sel), SEQ(so_back), SEQ(so_deny),
                     SEQ(so_boot), SEQ(so_eat), SEQ(so_lvl),  SEQ(so_over) } },
};

#undef SEQ

constexpr uint8_t NPACKS = sizeof(PACKS) / sizeof(PACKS[0]);
static uint8_t packIdx = 0;

}  // namespace

// The pack name is drawn on a settings row against a right margin, so it has
// to stay short enough not to collide with the label beside it.
static_assert(NPACKS <= 8, "the pack row walks these with one wheel; keep it short");

void setPack(uint8_t i) { packIdx = (i < NPACKS) ? i : 0; }
uint8_t pack() { return packIdx; }
uint8_t packCount() { return NPACKS; }
const char* packName(uint8_t i) { return PACKS[i < NPACKS ? i : 0].name; }

void sfx(uint8_t id, uint8_t cat) {
  AudioLock lock(audioMutex);
  if (id >= SFX_COUNT) return;
  const Pack& p = PACKS[packIdx];
  const uint8_t category = cat ? cat : SFX_CAT[id];
  if (id <= SFX_BOOT) {
    if (!audible(category) || !clickTimer || !ready) return;
    const int64_t now = esp_timer_get_time();
    if (id == SFX_TICK) {
      if (seq || sounding || now < clickReadyUs) return;
    } else if (clickActive && activeUiId != SFX_TICK) {
      // Rapid button repeats cannot stretch a pulse into a sustained tone.
      return;
    }
    cancelClick();
    seq = nullptr;
    phraseEven = false;
    output(0);
    if (loud) loud = false;                  // a click cuts the alarm off at its own level
    activeUiId = id;
    // UI pitches are literal, deliberately below resonance. App melodies
    // retain each pack's normal octave placement through play().
    const Note n = p.s[id].n[0];
    const int64_t duration = id == SFX_TICK ? CLICK_US : (int64_t)n.ms * 1000;
    clickEndUs = now + duration;
    clickActive = true;
    output(id == SFX_TICK ? TICK_HZ : n.hz);
    if (esp_timer_start_once(clickTimer, duration) != ESP_OK) {
      clickActive = false;
      output(0);
    }
    return;
  }
  play(p.s[id].n, p.s[id].len, category, p.oct);
}

static const Note* dbgSeq = nullptr;
static uint8_t dbgLen = 0;
uint8_t debugPhrase(uint8_t pack, uint8_t id) {
  AudioLock lock(audioMutex);
  if (pack >= NPACKS || id >= SFX_COUNT) return 0;
  stop();
  const Pack& p = PACKS[pack];
  dbgSeq = p.s[id].n;
  dbgLen = p.s[id].len;
  int8_t k = (int8_t)(shiftFor(dbgSeq, dbgLen) + p.oct);
  if (k >  6) k =  6;
  if (k < -6) k = -6;
  prepare(dbgSeq, dbgLen, k);
  return dbgLen;
}
uint16_t debugHold(uint8_t i, bool even) {
  AudioLock lock(audioMutex);
  if (!dbgSeq || i >= dbgLen) return 0;
  uint16_t f = shifted(dbgSeq[i].hz, seqShift);
  if (!f) { output(0); return 0; }
  output(f, even ? trimFor(f) : 0);
  return f;
}
float debugTrim(uint8_t i) {
  AudioLock lock(audioMutex);
  if (!dbgSeq || i >= dbgLen) return 0;
  return trimFor(shifted(dbgSeq[i].hz, seqShift));
}

}  // namespace Buzzer
