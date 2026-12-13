// pd_sound.h — playdate.sound reduced to what a piezo can say: one pitch at a
// time. Synths keep their envelope and LFOs so PDFXR effects still sweep and
// arpeggiate; waveform only matters for noise, which becomes pitch jitter.
#pragma once
#include "pd_lua.h"
#include "pdrt.h"

namespace pdrt {

void openSound(lua_State* L);
void soundSetClock(uint32_t (*ms)());
void soundStopAll();
void soundSample(uint32_t nowMs, Tone* out);

}  // namespace pdrt
