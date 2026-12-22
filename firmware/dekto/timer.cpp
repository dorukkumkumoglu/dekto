// timer.cpp - see timer.h.
#include "timer.h"
#include "settings.h"
#include "wallclock.h"
#include <stdio.h>

#ifndef RTC_DATA_ATTR
#define RTC_DATA_ATTR   // off-target
#endif

namespace Timer {
namespace {

constexpr uint32_t MAGIC = 0x71AE0001;

// Survive deep sleep, not a power cycle; a cold boot finds the timer idle.
RTC_DATA_ATTR uint32_t rtcMagic = 0;
RTC_DATA_ATTR uint8_t  rtcState = IDLE;
RTC_DATA_ATTR uint64_t rtcEnd = 0;       // monoMs() it runs out at, while running
RTC_DATA_ATTR uint32_t rtcLeft = 0;      // ms left, while paused
RTC_DATA_ATTR uint32_t rtcRunFor = 0;    // seconds this run was started for
uint32_t ranFor = 0;                     // what started() took, for the ring screen

void run(uint32_t ms) {
  rtcEnd = Clock::monoMs() + ms;
  rtcState = RUNNING;
}

}  // namespace

void begin() {
  if (rtcMagic != MAGIC) {
    rtcMagic = MAGIC;
    rtcState = IDLE;
    rtcEnd = 0;
    rtcLeft = rtcRunFor = 0;
  }
  // A running end further off than any timer can be is not one of ours.
  if (rtcState == RUNNING && rtcEnd > Clock::monoMs() + (uint64_t)MAX_S * 1000) rtcState = IDLE;
  if (rtcState > PAUSED) rtcState = IDLE;
}

State    state()  { return (State)rtcState; }
uint32_t length() { return timerSec; }

void setLength(uint32_t s) {
  if (s < 1) s = 1;
  if (s > MAX_S) s = MAX_S;
  if (s == timerSec) return;
  timerSec = (uint16_t)s;
  settingsMarkDirty();
}

void start() {
  rtcRunFor = timerSec;
  run(timerSec * 1000UL);
}

void start(uint32_t s) {
  setLength(s);
  start();
}

void extend(uint32_t s) {
  rtcRunFor = s;
  run(s * 1000UL);
}

void pause() {
  if (rtcState != RUNNING) return;
  rtcLeft = leftMs();
  rtcState = PAUSED;
}

void resume() {
  if (rtcState != PAUSED) return;
  run(rtcLeft);
}

void reset() { rtcState = IDLE; }

uint32_t leftMs() {
  if (rtcState == PAUSED) return rtcLeft;
  if (rtcState != RUNNING) return timerSec * 1000UL;
  uint64_t now = Clock::monoMs();
  return now >= rtcEnd ? 0 : (uint32_t)(rtcEnd - now);
}

uint32_t runMs() { return rtcState == IDLE ? 0 : rtcRunFor * 1000UL; }

void figures(uint32_t ms, char* out, size_t cap) {
  uint32_t s = (ms + 999) / 1000;
  if (s > MAX_S) s = MAX_S;
  snprintf(out, cap, "%02u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

bool due() { return rtcState == RUNNING && Clock::monoMs() >= rtcEnd; }

void started() {
  ranFor = rtcRunFor;
  rtcState = IDLE;
}

uint32_t rang() { return ranFor; }

int32_t secondsLeft() {
  if (rtcState != RUNNING) return -1;
  return (int32_t)((leftMs() + 999) / 1000);
}

}  // namespace Timer
