// pd_sound.cpp — synths, LFOs and sample players, evaluated on demand.
//
// Nothing here renders audio. A note is a voice with a start time; the host
// asks soundSample() for "the pitch now" as often as it can retune the
// buzzer, and gets the loudest voice after its LFO and envelope. What a
// buzzer should do with it (noise, drones, register) is the host's call.
#include "pd_sound.h"
#include <math.h>
#include <new>
#include <stdlib.h>
#include <string.h>

namespace pdrt {

namespace {

enum : uint8_t { W_SQUARE = 0, W_TRIANGLE, W_SINE, W_NOISE, W_SAWTOOTH, W_POPHASE, W_PODIGITAL, W_POVOSIM };
enum : uint8_t { L_SQUARE = 0, L_TRIANGLE, L_SINE, L_SAMPLEHOLD, L_SAWUP, L_SAWDOWN, L_ARPEGGIO };

struct Lfo {
  uint8_t type = L_SINE;
  float   rate = 1, depth = 1, center = 0, startPhase = 0, delayStart = 0, delayFade = 0;
  int8_t  arp[8] = {};
  uint8_t nArp = 0;
};

struct Synth {
  uint16_t id = 0;
  uint8_t  wave = W_SQUARE;
  float    a = 0, d = 0, s = 1, r = 0, volume = 1;
  bool     hasFm = false, hasAm = false;
  Lfo      fm, am;
};

struct Voice {
  bool     on = false;
  uint16_t synth = 0;
  Synth    p;
  uint32_t start = 0, off = 0;   // off == 0: held until noteOff
  float    hz = 0, vol = 1;
};

constexpr int VOICES = 6;
Voice    voices[VOICES];
uint16_t nextId = 1;
uint32_t (*clockMs)() = nullptr;

constexpr const char* SYNTH_MT = "playdate.sound.synth";
constexpr const char* LFO_MT   = "playdate.sound.lfo";
constexpr const char* SAMPLE_MT = "playdate.sound.sampleplayer";

uint32_t now() { return clockMs ? clockMs() : 0; }

float envelope(const Voice& v, uint32_t t) {
  const Synth& p = v.p;
  auto held = [&](float s) {
    if (s < p.a) return p.a > 0 ? s / p.a : 1.0f;
    s -= p.a;
    if (s < p.d) return 1.0f - (1.0f - p.s) * (p.d > 0 ? s / p.d : 1.0f);
    return p.s;
  };
  float since = (t - v.start) / 1000.0f;
  if (v.off && t >= v.off) {
    float level = held((v.off - v.start) / 1000.0f);
    float rel = (t - v.off) / 1000.0f;
    if (p.r <= 0 || rel >= p.r) return -1;   // finished
    return level * (1.0f - rel / p.r);
  }
  return held(since);
}

float lfoValue(const Lfo& l, float t, uint32_t seed) {
  float tt = t - l.delayStart;
  if (tt < 0) return 0;
  float fade = l.delayFade > 0 ? fminf(1.0f, tt / l.delayFade) : 1.0f;
  if (l.nArp) {
    int i = (int)(tt * l.rate) % l.nArp;
    return l.arp[i] / 12.0f * fade;
  }
  float ph = l.startPhase + tt * l.rate;
  float f = ph - floorf(ph), w;
  switch (l.type) {
    case L_SQUARE:   w = f < 0.5f ? 1.0f : -1.0f; break;
    case L_TRIANGLE: w = f < 0.5f ? 4 * f - 1 : 3 - 4 * f; break;
    case L_SAWUP:    w = 2 * f - 1; break;
    case L_SAWDOWN:  w = 1 - 2 * f; break;
    case L_SAMPLEHOLD: {
      uint32_t h = (uint32_t)floorf(ph) * 2654435761u ^ seed;
      h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
      w = (h & 0xFFFF) / 32767.5f - 1.0f;
      break;
    }
    default:         w = sinf(6.2831853f * f); break;
  }
  return (l.center + l.depth * w) * fade;
}

Synth* checkSynth(lua_State* L, int i) { return (Synth*)luaL_checkudata(L, i, SYNTH_MT); }
Lfo*   checkLfo(lua_State* L, int i)   { return (Lfo*)luaL_checkudata(L, i, LFO_MT); }

float pitchArg(lua_State* L, int i) {
  if (lua_type(L, i) == LUA_TSTRING) {   // "C4", "F#3", "Bb5"
    const char* s = lua_tostring(L, i);
    static const int8_t base[7] = {9, 11, 0, 2, 4, 5, 7};   // A..G
    char c = (char)(s[0] & ~0x20);
    if (c < 'A' || c > 'G') return 440;
    int n = base[c - 'A'];
    s++;
    if (*s == '#') { n++; s++; } else if (*s == 'b') { n--; s++; }
    int oct = *s ? atoi(s) : 4;
    float midi = (float)(n + (oct + 1) * 12);
    return 440.0f * powf(2.0f, (midi - 69) / 12.0f);
  }
  return (float)luaL_checknumber(L, i);
}

void startVoice(const Synth& s, float hz, float vol, float lenSec) {
  // A synth plays one note at a time, as on the device.
  int slot = -1;
  for (int i = 0; i < VOICES; i++) if (voices[i].on && voices[i].synth == s.id) { slot = i; break; }
  if (slot < 0) for (int i = 0; i < VOICES; i++) if (!voices[i].on) { slot = i; break; }
  if (slot < 0) {   // steal the oldest
    slot = 0;
    for (int i = 1; i < VOICES; i++) if (voices[i].start < voices[slot].start) slot = i;
  }
  Voice& v = voices[slot];
  v.on = true; v.synth = s.id; v.p = s;
  v.start = now();
  v.off = lenSec > 0 ? v.start + (uint32_t)(lenSec * 1000) : 0;
  if (v.off == v.start) v.off++;
  v.hz = hz; v.vol = vol * s.volume;
}

// ------------------------------------------------------------ synth
int s_new(lua_State* L) {
  Synth* s = (Synth*)lua_newuserdatauv(L, sizeof(Synth), 0);
  new (s) Synth();
  s->id = nextId++;
  if (!nextId) nextId = 1;
  if (lua_isnumber(L, 1)) s->wave = (uint8_t)lua_tointeger(L, 1);
  luaL_setmetatable(L, SYNTH_MT);
  return 1;
}

int s_setWaveform(lua_State* L) { checkSynth(L, 1)->wave = (uint8_t)luaL_checkinteger(L, 2); return 0; }
int s_setADSR(lua_State* L) {
  Synth* s = checkSynth(L, 1);
  s->a = (float)luaL_checknumber(L, 2); s->d = (float)luaL_checknumber(L, 3);
  s->s = (float)luaL_checknumber(L, 4); s->r = (float)luaL_checknumber(L, 5);
  return 0;
}
int s_setAttack(lua_State* L)  { checkSynth(L, 1)->a = (float)luaL_checknumber(L, 2); return 0; }
int s_setDecay(lua_State* L)   { checkSynth(L, 1)->d = (float)luaL_checknumber(L, 2); return 0; }
int s_setSustain(lua_State* L) { checkSynth(L, 1)->s = (float)luaL_checknumber(L, 2); return 0; }
int s_setRelease(lua_State* L) { checkSynth(L, 1)->r = (float)luaL_checknumber(L, 2); return 0; }
int s_setVolume(lua_State* L)  { checkSynth(L, 1)->volume = (float)luaL_checknumber(L, 2); return 0; }
int s_getVolume(lua_State* L)  { lua_pushnumber(L, checkSynth(L, 1)->volume); return 1; }

int s_setMod(lua_State* L, bool freq) {
  Synth* s = checkSynth(L, 1);
  bool has = !lua_isnoneornil(L, 2);
  if (has) (freq ? s->fm : s->am) = *checkLfo(L, 2);
  (freq ? s->hasFm : s->hasAm) = has;
  return 0;
}
int s_setFrequencyMod(lua_State* L) { return s_setMod(L, true); }
int s_setAmplitudeMod(lua_State* L) { return s_setMod(L, false); }

int s_playNote(lua_State* L) {
  Synth* s = checkSynth(L, 1);
  startVoice(*s, pitchArg(L, 2), (float)luaL_optnumber(L, 3, 1), (float)luaL_optnumber(L, 4, 0));
  return 0;
}
int s_playMIDINote(lua_State* L) {
  Synth* s = checkSynth(L, 1);
  float midi = (float)luaL_checknumber(L, 2);
  startVoice(*s, 440.0f * powf(2.0f, (midi - 69) / 12.0f), (float)luaL_optnumber(L, 3, 1),
             (float)luaL_optnumber(L, 4, 0));
  return 0;
}
int s_noteOff(lua_State* L) {
  Synth* s = checkSynth(L, 1);
  for (Voice& v : voices) if (v.on && v.synth == s->id && !v.off) v.off = now();
  return 0;
}
int s_stop(lua_State* L) {
  Synth* s = checkSynth(L, 1);
  for (Voice& v : voices) if (v.on && v.synth == s->id) v.on = false;
  return 0;
}
int s_isPlaying(lua_State* L) {
  Synth* s = checkSynth(L, 1);
  bool on = false;
  for (Voice& v : voices) on |= v.on && v.synth == s->id;
  lua_pushboolean(L, on);
  return 1;
}
int s_ignore(lua_State*) { return 0; }

// ------------------------------------------------------------ lfo
int l_new(lua_State* L) {
  Lfo* l = (Lfo*)lua_newuserdatauv(L, sizeof(Lfo), 0);
  new (l) Lfo();
  if (lua_isnumber(L, 1)) l->type = (uint8_t)lua_tointeger(L, 1);
  luaL_setmetatable(L, LFO_MT);
  return 1;
}
int l_setType(lua_State* L)       { checkLfo(L, 1)->type = (uint8_t)luaL_checkinteger(L, 2); return 0; }
int l_setRate(lua_State* L)       { checkLfo(L, 1)->rate = (float)luaL_checknumber(L, 2); return 0; }
int l_setDepth(lua_State* L)      { checkLfo(L, 1)->depth = (float)luaL_checknumber(L, 2); return 0; }
int l_setCenter(lua_State* L)     { checkLfo(L, 1)->center = (float)luaL_checknumber(L, 2); return 0; }
int l_setStartPhase(lua_State* L) { checkLfo(L, 1)->startPhase = (float)luaL_checknumber(L, 2); return 0; }
int l_setDelay(lua_State* L) {
  Lfo* l = checkLfo(L, 1);
  l->delayStart = (float)luaL_checknumber(L, 2);
  l->delayFade = (float)luaL_optnumber(L, 3, 0);
  return 0;
}
int l_setArpeggio(lua_State* L) {
  Lfo* l = checkLfo(L, 1);
  int n = lua_gettop(L) - 1;
  l->nArp = 0;
  for (int i = 0; i < n && i < 8; i++) l->arp[l->nArp++] = (int8_t)luaL_checkinteger(L, i + 2);
  if (l->nArp == 1 && l->arp[0] == 0) l->nArp = 0;
  return 0;
}

// ------------------------------------------------------------ samples
// The piezo cannot play a .wav. A sample player is a short, recognisable
// chirp instead, so the moments a game marks with sound are still marked.
struct Sample { uint16_t id; float volume; };

int p_new(lua_State* L) {
  Sample* p = (Sample*)lua_newuserdatauv(L, sizeof(Sample), 0);
  p->id = nextId++;
  p->volume = 1;
  luaL_setmetatable(L, SAMPLE_MT);
  return 1;
}
int p_play(lua_State* L) {
  Sample* p = (Sample*)luaL_checkudata(L, 1, SAMPLE_MT);
  Synth s;
  s.id = p->id; s.a = 0.005f; s.d = 0.08f; s.s = 0.0f; s.r = 0.02f; s.volume = p->volume;
  s.hasFm = true;
  s.fm.nArp = 2; s.fm.arp[0] = 0; s.fm.arp[1] = 7; s.fm.rate = 20;
  startVoice(s, 1318.5f, 1, 0.1f);
  return 0;
}
int p_stop(lua_State* L) {
  Sample* p = (Sample*)luaL_checkudata(L, 1, SAMPLE_MT);
  for (Voice& v : voices) if (v.on && v.synth == p->id) v.on = false;
  return 0;
}
int p_setVolume(lua_State* L) { ((Sample*)luaL_checkudata(L, 1, SAMPLE_MT))->volume = (float)luaL_checknumber(L, 2); return 0; }
int p_isPlaying(lua_State* L) {
  Sample* p = (Sample*)luaL_checkudata(L, 1, SAMPLE_MT);
  bool on = false;
  for (Voice& v : voices) on |= v.on && v.synth == p->id;
  lua_pushboolean(L, on);
  return 1;
}
int p_getLength(lua_State* L) { lua_pushnumber(L, 0.12); return 1; }

int getCurrentTime(lua_State* L) { lua_pushnumber(L, now() / 1000.0); return 1; }

void methods(lua_State* L, const char* mt, const luaL_Reg* fns) {
  luaL_newmetatable(L, mt);
  lua_newtable(L);
  luaL_setfuncs(L, fns, 0);
  lua_setfield(L, -2, "__index");
  lua_pop(L, 1);
}

}  // namespace

void openSound(lua_State* L) {
  soundStopAll();
  static const luaL_Reg synthM[] = {
    {"setWaveform", s_setWaveform}, {"setADSR", s_setADSR}, {"setAttack", s_setAttack},
    {"setDecay", s_setDecay}, {"setSustain", s_setSustain}, {"setRelease", s_setRelease},
    {"setVolume", s_setVolume}, {"getVolume", s_getVolume}, {"setFrequencyMod", s_setFrequencyMod},
    {"setAmplitudeMod", s_setAmplitudeMod}, {"playNote", s_playNote}, {"playMIDINote", s_playMIDINote},
    {"noteOff", s_noteOff}, {"stop", s_stop}, {"isPlaying", s_isPlaying}, {"setLegato", s_ignore},
    {"setFinishCallback", s_ignore}, {"setEnvelopeCurvature", s_ignore}, {nullptr, nullptr},
  };
  static const luaL_Reg lfoM[] = {
    {"setType", l_setType}, {"setRate", l_setRate}, {"setDepth", l_setDepth}, {"setCenter", l_setCenter},
    {"setPhase", l_setStartPhase}, {"setStartPhase", l_setStartPhase}, {"setDelay", l_setDelay},
    {"setArpeggio", l_setArpeggio}, {"setRetrigger", s_ignore}, {"setGlobal", s_ignore}, {nullptr, nullptr},
  };
  static const luaL_Reg sampleM[] = {
    {"play", p_play}, {"stop", p_stop}, {"setVolume", p_setVolume}, {"isPlaying", p_isPlaying},
    {"getLength", p_getLength}, {"setRate", s_ignore}, {"setPaused", s_ignore},
    {"setFinishCallback", s_ignore}, {"setLoopCallback", s_ignore}, {nullptr, nullptr},
  };
  methods(L, SYNTH_MT, synthM);
  methods(L, LFO_MT, lfoM);
  methods(L, SAMPLE_MT, sampleM);

  lua_getglobal(L, "playdate");
  lua_newtable(L);
  static const char* const waves[] = {"kWaveSquare", "kWaveTriangle", "kWaveSine", "kWaveNoise",
                                      "kWaveSawtooth", "kWavePOPhase", "kWavePODigital", "kWavePOVosim"};
  for (int i = 0; i < 8; i++) { lua_pushinteger(L, i); lua_setfield(L, -2, waves[i]); }
  static const char* const lfos[] = {"kLFOSquare", "kLFOTriangle", "kLFOSine", "kLFOSampleAndHold",
                                     "kLFOSawtoothUp", "kLFOSawtoothDown"};
  for (int i = 0; i < 6; i++) { lua_pushinteger(L, i); lua_setfield(L, -2, lfos[i]); }
  lua_pushcfunction(L, getCurrentTime); lua_setfield(L, -2, "getCurrentTime");

  lua_newtable(L); lua_pushcfunction(L, s_new); lua_setfield(L, -2, "new"); lua_setfield(L, -2, "synth");
  lua_newtable(L); lua_pushcfunction(L, l_new); lua_setfield(L, -2, "new"); lua_setfield(L, -2, "lfo");
  lua_newtable(L); lua_pushcfunction(L, p_new); lua_setfield(L, -2, "new"); lua_setfield(L, -2, "sampleplayer");
  lua_newtable(L); lua_pushcfunction(L, p_new); lua_setfield(L, -2, "new"); lua_setfield(L, -2, "fileplayer");
  lua_setfield(L, -2, "sound");
  lua_pop(L, 1);
}

void soundStopAll() {
  for (Voice& v : voices) v.on = false;
}

void soundSample(uint32_t t, Tone* out) {
  *out = Tone{};
  float best = 0;
  for (Voice& v : voices) {
    if (!v.on) continue;
    float env = envelope(v, t);
    if (env < 0) { v.on = false; continue; }
    float since = (t - v.start) / 1000.0f;
    float a = env * v.vol;
    if (v.p.hasAm) {
      float m = lfoValue(v.p.am, since, v.start);
      a *= m < 0 ? 0 : m > 1 ? 1 : m;
    }
    float f = v.hz;
    if (v.p.hasFm) f *= powf(2.0f, lfoValue(v.p.fm, since, v.start ^ 0x9E37u));
    if (a > best) {
      best = a;
      *out = Tone{f, a, v.hz, t - v.start, v.p.wave == W_NOISE};
    }
  }
  if (best <= 0.02f) *out = Tone{};
}

void soundSetClock(uint32_t (*fn)()) { clockMs = fn; }

}  // namespace pdrt
