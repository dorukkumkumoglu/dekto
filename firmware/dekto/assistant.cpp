#include "assistant.h"
#include "assistant_config.h"
#include "assistant_text.h"
#include "assistant_sse.h"
#include "config.h"
#include "input.h"
#include "power.h"
#include "net.h"
#include "wallclock.h"
#include "buzzer.h"
#include "notes.h"
#include "hear.h"
#include "weather.h"
#include "launch.h"
#include "alarm.h"
#include "timer.h"
#include "remind.h"
#include "settings.h"
#include "display.h"
#include "os.h"
#include "apps.h"
#include "crash.h"
#include <Preferences.h>
#include <atomic>
#include <new>
#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "mbedtls/base64.h"
#include "cJSON.h"
#include "ws.h"

namespace Assistant {
namespace {
using namespace AssistantConfig;
constexpr size_t KEY_CAP=512, QUESTION_CAP=1536, ANSWER_CAP=4096, BODY_CAP=32768;
constexpr size_t PCM_CAP=SAMPLE_RATE*RECORD_SECONDS*2;
char apiKey[KEY_CAP] = {};
char lastQuestion[QUESTION_CAP] = {}, lastAnswer[ANSWER_CAP] = {}, lastError[128] = {};
struct Turn { char question[QUESTION_CAP]; char answer[ANSWER_CAP]; };
// 17 KB of text that is only ever read to build a request: PSRAM, allocated in
// begin(). Internal RAM is what TLS needs, two connections' worth during a turn.
Turn* history=nullptr;
int historyCount=0;
State current=IDLE;
// Set by the loop task before the worker starts, read by the worker after.
Mode turnMode=CHAT;
char lastNote[256]={};
uint32_t lastNoteAt=0;
uint8_t micLevel=0;
bool ambientOn=false;
uint8_t ambientLevel=0;
uint32_t ambientSince=0, ambientRetryAt=0;
i2s_chan_handle_t mic=nullptr;
bool micEnabled=false, claim=false, workerActive=false;
uint8_t* wav=nullptr;
// Written by the loop task, read by the live worker while recording is
// still in progress. Release on the producer, acquire on the consumer.
std::atomic<size_t> pcmBytes{0};
uint32_t recordAt=0, lastSampleAt=0;
uint32_t peak=0;
std::atomic<bool> cancelled{false}, done{false};
std::atomic<State> phase{IDLE};
// Worker owns these until done.store(release). Main never reads them early.
char workQuestion[QUESTION_CAP], workAnswer[ANSWER_CAP], workError[128];
bool workOK=false;
// A save_note call, carried out of the stream as text only. The worker never
// touches Notes: the list belongs to the loop task, which saves it after
// done, judges the limits itself and writes the confirmation.
char workNote[256];
bool workNoteSeen=false;
uint32_t workNoteAt=0;            // a NOTE turn's reminder time, UTC; 0 when none was said
// The other device tools, carried out the same way: weather_city calls (one
// per city; parallel calls are allowed so "add Rome and Oslo" is one turn) and
// one open_app. Applied on the loop task after done; the city list in the
// request is read by the worker, which is safe because only the loop task
// changes it, and never while a turn is running.
constexpr uint8_t CITY_OPS=4;
struct CityOp { bool add; char name[Wx::NAME_CAP]; float lat,lon; };
CityOp workCities[CITY_OPS];
uint8_t workCityCount=0;
int8_t workLaunch=-1;
char workLaunchCity[Wx::NAME_CAP];
int8_t pendingLaunch=-1;
char pendingLaunchCity[Wx::NAME_CAP];
// set_alarm: NO_ALARM when not called, ALARM_OFF, or the minute of the day.
constexpr int16_t NO_ALARM=-2, ALARM_OFF=-1, ALARM_BAD=-3;
int16_t workAlarm=NO_ALARM;
// set_timer: NO_TIMER when not called, TIMER_CANCEL, or the seconds to run.
constexpr int32_t NO_TIMER=-2, TIMER_CANCEL=-1;
int32_t workTimer=NO_TIMER;
// add_reminder and remove_reminder, a few of each in one turn ("remind me at
// 5 and at 7"). The time is parsed on the worker (pure arithmetic); 0 is one
// that could not be read. Removals are by the number in the list it was shown.
constexpr uint8_t REMIND_OPS=4;
struct RemindAdd { uint32_t at; char text[128]; };
RemindAdd workRemAdd[REMIND_OPS];
uint8_t workRemAddCount=0;
int16_t workRemDel[REMIND_OPS];
uint8_t workRemDelCount=0;
// set_volume: one per turn. The level is read only for VOL_SET; -1 is one
// that was missing or not a whole number.
enum : uint8_t { VOL_NONE, VOL_SET, VOL_UP, VOL_DOWN, VOL_MUTE, VOL_UNMUTE };
uint8_t workVol=VOL_NONE;
int8_t workVolLevel=-1;
bool toolSeen() {
  return workNoteSeen || workCityCount || workLaunch>=0 || workAlarm!=NO_ALARM || workTimer!=NO_TIMER ||
    workRemAddCount || workRemDelCount || workVol!=VOL_NONE;
}
// "7:30" or "07:30" to 450; -1 for anything else.
int16_t parseHhmm(const char* t) {
  if (!t) return -1;
  int h=0,m=0,n=0;
  if (sscanf(t,"%d:%d%n",&h,&m,&n)!=2 || t[n] || h<0 || h>23 || m<0 || m>59) return -1;
  return (int16_t)(h*60+m);
}
// A time the model gave, as local wall time, to UTC by the offset that day has.
uint32_t localTime(const char* t) {
  uint32_t wall=Remind::parse(t,0);
  return wall?Clock::toUtc(wall):0;
}
std::atomic<size_t> publishedBytes{0};
size_t copiedBytes=0;
bool questionPublished=false;
// Live transcription. The deltas accumulate in workQuestion append-only, so the
// loop task can copy a published prefix safely. The corrected final transcript
// is a wholesale replacement, so it gets its own write-once buffer instead of
// overwriting one the loop task may be reading.
char workFinal[QUESTION_CAP];
std::atomic<bool> audioDone{false},shortAudio{false},finalReady{false};
std::atomic<size_t> questionBytes{0};
size_t copiedQuestion=0;
// Live-path diagnostics. The live path is deliberately quiet so a failure costs
// latency instead of the question, which also means a silent failure looks
// exactly like success. This is how you tell them apart. Nothing from the
// Authorization header is ever recorded here.
enum LiveStage : uint8_t {
  LIVE_NONE=0,LIVE_NOMEM,LIVE_CONNECT_FAIL,LIVE_SEND_FAIL,LIVE_INBOX_FAIL,
  LIVE_STREAMING,LIVE_NO_FINAL,LIVE_OK
};
std::atomic<uint8_t> liveStage{LIVE_NONE};
std::atomic<uint16_t> liveEvents{0},liveAppends{0};
std::atomic<uint32_t> liveFirstDeltaMs{0},liveDeltasBeforeRelease{0};
uint32_t liveStartedAt=0;
uint32_t liveFirstPublishMs=0;
char liveNote[96]={};
void note(const char* text) { strlcpy(liveNote,text?text:"",sizeof(liveNote)); }
const char* stageName(uint8_t s) {
  switch (s) {
    case LIVE_NOMEM: return "scratch alloc failed";
    case LIVE_CONNECT_FAIL: return "websocket connect/handshake failed";
    case LIVE_SEND_FAIL: return "session.update send failed";
    case LIVE_INBOX_FAIL: return "inbox alloc failed";
    case LIVE_STREAMING: return "streamed audio, no transcript";
    case LIVE_NO_FINAL: return "deltas but no final transcript";
    case LIVE_OK: return "ok";
    default: return "not attempted";
  }
}
const char* finalQuestion() {
  return finalReady.load(std::memory_order_acquire)?workFinal:workQuestion;
}
uint32_t textRevision=0,requestAt=0;
bool boosted=false;
// Settings > AI, loaded in begin(). Read by the worker when a turn starts;
// only changed from the settings screen, never during a turn.
uint8_t modelIdx=MODEL_DEFAULT,delayIdx=LIVE_DELAY_DEFAULT;
bool searchOn=WEB_SEARCH_DEFAULT,keepOn=KEEP_CONNECTED_DEFAULT;
std::atomic<uint8_t> keyState{KEY_UNCHECKED};
TaskHandle_t workerHandle=nullptr,warmHandle=nullptr,standbyHandle=nullptr;   // see begin()
// Where a turn's time goes, all from the button coming up except warmMs. The
// answer's own split: sentMs when its request was on the wire, responseMs
// when the server's headers came back, firstTextMs at the first word. So
// firstText - sent is the model, sent - transcription is connection setup.
enum WarmResult : uint8_t { WARM_NONE, WARM_READY, WARM_FAILED, WARM_STALE };
struct Timing {
  uint32_t transcriptionMs=0,sentMs=0,responseMs=0,firstTextMs=0,totalMs=0;
  uint32_t warmMs=0;          // from the start of recording to a warm connection
  uint8_t warm=WARM_NONE;
  uint32_t warmFree=0,warmLargest=0;   // internal heap just before the warm-up's TLS
  uint8_t standby=0;          // bit 0: socket from standby, bit 1: answer connection from standby
  uint8_t searches=0;         // web searches the model ran this turn
  uint32_t searchMs=0;        // when the first began, from the button coming up
};
Timing workTiming,lastTiming;

// netFail: the turn was refused for want of WiFi or the clock, not for anything
// the user did. tick() clears it once both are there, so "Joining WiFi" is not
// left on screen over a connection that has since come up.
bool netFail=false;
void fail(const char* text) { strlcpy(lastError,text,sizeof(lastError)); current=ERROR; netFail=false; }
// A failure while recording has to stop the worker too, and the turn ends as a
// cancelled one does, which used to put the screen back to idle and take the
// message with it. Kept here until the worker has stopped; see tick().
char abortError[128]={};
void failWaiting(const char* text) { fail(text); netFail=true; }
void workFail(const char* text) { strlcpy(workError,text,sizeof(workError)); }
void acquire() { if (!claim) { Power::suppress(true); claim=true; } }
// A turn runs with the CPU at full speed and the radio out of modem sleep,
// from the first sample to the last word. One flag for both claims.
void release() {
  if (boosted) { Power::boost(false); Net::stayAwake(false); boosted=false; }
  if (claim) { Power::suppress(false); claim=false; }
  Input::markActivity();
}
void stopMic() {
  if (mic) {
    if (micEnabled) i2s_channel_disable(mic);
    i2s_del_channel(mic); mic=nullptr; micEnabled=false;
  }
}
void freeAudio() { if (wav) { free(wav); wav=nullptr; } pcmBytes.store(0); }
bool openMic() {
  i2s_chan_config_t cc=I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO,I2S_ROLE_MASTER);
  cc.dma_desc_num=8; cc.dma_frame_num=256;
  bool ok=i2s_new_channel(&cc,nullptr,&mic)==ESP_OK;
  if (ok) {
    i2s_std_config_t sc={};
    sc.clk_cfg=I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE);
    sc.slot_cfg=I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,I2S_SLOT_MODE_MONO);
    sc.slot_cfg.slot_mask=I2S_STD_SLOT_LEFT;
    sc.gpio_cfg.mclk=I2S_GPIO_UNUSED; sc.gpio_cfg.bclk=static_cast<gpio_num_t>(PIN_MIC_SCK);
    sc.gpio_cfg.ws=static_cast<gpio_num_t>(PIN_MIC_WS); sc.gpio_cfg.dout=I2S_GPIO_UNUSED;
    sc.gpio_cfg.din=static_cast<gpio_num_t>(PIN_MIC_SD);
    ok=i2s_channel_init_std_mode(mic,&sc)==ESP_OK;
    if (ok) { ok=i2s_channel_enable(mic)==ESP_OK; micEnabled=ok; }
  }
  if (!ok) stopMic();
  return ok;
}
// The room: a level from peak-to-peak of whatever DMA has collected, so a DC
// offset cannot read as noise, and every sample through Hear, which tells a
// whistle and a kiss apart. Nothing is kept. The first quarter second
// after the mic starts is its own settling and is ignored.
void hearRoom(uint32_t now) {
  if (!ambientOn || !mic) return;
  int32_t raw[256];
  int16_t pcm[256];
  int32_t lo=INT32_MAX, hi=INT32_MIN;
  for (int pass=0;pass<4;++pass) {
    size_t got=0;
    if (i2s_channel_read(mic,raw,sizeof(raw),&got,0)!=ESP_OK || !got) break;
    size_t n=got/sizeof(int32_t);
    for (size_t i=0;i<n;++i) {
      int32_t s=raw[i]>>16;
      if (s<lo) lo=s;
      if (s>hi) hi=s;
      pcm[i]=static_cast<int16_t>(s);   // Hear applies the gain itself, unclipped
    }
    if (now-ambientSince>250) Hear::feed(pcm,n);
  }
  uint32_t heard=0;
  if (hi>lo && now-ambientSince>250) heard=static_cast<uint32_t>(hi-lo)/2*MIC_GAIN/64;
  if (heard>255) heard=255;
  ambientLevel=heard>ambientLevel?static_cast<uint8_t>(heard):static_cast<uint8_t>(ambientLevel*3/4);
}

bool validKey(const char* key) {
  size_t n=strlen(key);
  if (n<20 || n>=KEY_CAP || strncmp(key,"sk-",3)) return false;
  for (size_t i=0;i<n;++i) {
    char c=key[i];
    if (!((c>='a' && c<='z') || (c>='A' && c<='Z') ||
          (c>='0' && c<='9') || c=='-' || c=='_')) return false;
  }
  return true;
}
// AI SOUND: the buzzer measured with the device's own mic, for tuning the
// volume table and the sound packs. Each level plays a steady tone at each
// frequency of a sixth-octave sweep; the mic hears it a few centimetres away.
// Printed per tone, all in dB re the mic's full scale: the fundamental, the
// 2nd and 3rd harmonics (Goertzel on a Hann window, peak-searched over +-1%
// since LEDC rounds the frequency), the whole signal's RMS, and the peak, so
// clipping shows. Blocking, about 45 s: the screen freezes and sound plays
// whatever the settings, which are put back after.
float goertzelDb(const float* x,size_t n,float hz) {
  float best=-200;
  for (int s=-2;s<=2;++s) {
    float w=2*PI*hz*(1+0.005f*s)/SAMPLE_RATE, c=2*cosf(w), s1=0, s2=0;
    for (size_t i=0;i<n;++i) { float s0=x[i]+c*s1-s2; s2=s1; s1=s0; }
    float pw=s1*s1+s2*s2-c*s1*s2;
    float amp=2*sqrtf(pw>0?pw:0)/(n*0.5f);                  // Hann's coherent gain is 0.5
    float db=20*log10f(amp/8388608.0f+1e-12f);
    if (db>best) best=db;
  }
  return best;
}
// One capture: n samples, DC removed, peak and RMS in dBFS, then windowed.
bool capture(float* x,size_t n,float& rmsDb,float& peakDb) {
  int32_t raw[256];
  size_t have=0;
  while (have<n) {
    size_t got=0;
    if (i2s_channel_read(mic,raw,sizeof(raw),&got,200)!=ESP_OK || !got) return false;
    for (size_t i=0;i<got/sizeof(int32_t) && have<n;++i) x[have++]=(float)(raw[i]>>8);
  }
  double mean=0; for (size_t i=0;i<n;++i) mean+=x[i]; mean/=n;
  double sq=0; float pk=0;
  for (size_t i=0;i<n;++i) {
    x[i]-=(float)mean; sq+=(double)x[i]*x[i];
    if (fabsf(x[i])>pk) pk=fabsf(x[i]);
    x[i]*=0.5f-0.5f*cosf(2*PI*i/(n-1));
  }
  rmsDb=20*log10f((float)sqrt(sq/n)/8388608.0f+1e-12f);
  peakDb=20*log10f(pk/8388608.0f+1e-12f);
  return true;
}
void flushMic(uint32_t ms) {
  int32_t raw[256];
  uint32_t until=millis()+ms;
  while ((int32_t)(millis()-until)<0) { size_t got=0; i2s_channel_read(mic,raw,sizeof(raw),&got,20); }
}
// "AI SOUND EVEN <level>": every pack's three melodies, each note held and
// measured twice, at the level's plain drive and evened out, so the spread
// between a phrase's notes can be compared.
void soundEven(const char* args) {
  if (mic) { Serial.println("AI ERR mic busy; leave the Assistant screen"); return; }
  unsigned lvl=0;
  if (!args || sscanf(args,"%u",&lvl)!=1 || lvl<1 || lvl>VOL_MAX) { Serial.println("AI ERR level"); return; }
  constexpr size_t N=4096;
  float* x=static_cast<float*>(heap_caps_malloc(N*sizeof(float),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
  if (!x || !openMic()) { free(x); Serial.println("AI ERR mic"); return; }
  Serial.printf("SND START even level=%u\n",lvl);
  flushMic(400);
  Buzzer::stop();
  Buzzer::setEnabled(true);
  Buzzer::setVolume((uint8_t)lvl);
  float rms,pk;
  for (uint8_t pack=0;pack<Buzzer::packCount();++pack)
    for (uint8_t id=SFX_EAT;id<=SFX_GAMEOVER;++id) {
      uint8_t n=Buzzer::debugPhrase(pack,id);
      for (uint8_t i=0;i<n;++i)
        for (int even=0;even<2;++even) {
          Input::markActivity();
          uint16_t hz=Buzzer::debugHold(i,even);
          if (!hz) break;
          flushMic(80);
          bool ok=capture(x,N,rms,pk);
          Buzzer::stop();
          Buzzer::debugPhrase(pack,id);                // stop() ends the phrase; set it up again
          if (!ok) { Serial.println("SND ERR read"); break; }
          Serial.printf("SND EVEN pack=%s id=%u note=%u hz=%u even=%d trim=%.1f f1=%.1f\n",
            Buzzer::packName(pack),(unsigned)id,(unsigned)i,(unsigned)hz,even,
            even?Buzzer::debugTrim(i):0.0f,goertzelDb(x,N,hz));
          delay(60);
        }
    }
  stopMic();
  free(x);
  Buzzer::stop();
  Buzzer::setVolume(cfg.volume);
  Buzzer::setEnabled(cfg.sound);
  Serial.println("SND DONE");
}
// With arguments, "AI SOUND <from> <to> <step> <level>": a linear sweep in Hz
// at one level, for pinning the resonance and the response near it.
void soundSweep(const char* args) {
  if (mic) { Serial.println("AI ERR mic busy; leave the Assistant screen"); return; }
  constexpr size_t N=4096;                                 // 171 ms at 24 kHz, 5.9 Hz bins
  float* x=static_cast<float*>(heap_caps_malloc(N*sizeof(float),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
  if (!x || !openMic()) { free(x); Serial.println("AI ERR mic"); return; }
  Serial.printf("SND START rate=%u n=%u levels=%u\n",(unsigned)SAMPLE_RATE,(unsigned)N,(unsigned)VOL_MAX);
  flushMic(400);                                           // the mic's own start-up
  float rms,pk;
  if (capture(x,N,rms,pk)) Serial.printf("SND QUIET all=%.1f peak=%.1f\n",rms,pk);
  Buzzer::stop();
  Buzzer::setEnabled(true);
  unsigned from=0,to=0,step=0,only=0;
  bool linear=args && sscanf(args,"%u %u %u %u",&from,&to,&step,&only)==4 &&
    from>=100 && to<=11000 && from<to && step>=1 && only>=1 && only<=VOL_MAX;
  for (uint8_t lvl=linear?only:1;lvl<=(linear?only:VOL_MAX);++lvl) {
    Buzzer::setVolume(lvl);
    for (int k=0;k<=1000;++k) {                            // default: 200 Hz to 9.6 kHz, sixth octaves
      float hz=linear?(float)(from+k*step):200*powf(2,k/6.0f);
      if (hz>(linear?(float)to:9600.0f)) break;
      Input::markActivity();
      Buzzer::tone((uint16_t)lroundf(hz),5000,CAT_ALERT);
      flushMic(80);                                        // the piezo settles, DMA catches up
      bool ok=capture(x,N,rms,pk);
      Buzzer::stop();
      if (!ok) { Serial.println("SND ERR read"); break; }
      float f1=goertzelDb(x,N,hz);
      float h2=2*hz<SAMPLE_RATE/2?goertzelDb(x,N,2*hz):-200;
      float h3=3*hz<SAMPLE_RATE/2?goertzelDb(x,N,3*hz):-200;
      Serial.printf("SND lvl=%u hz=%u f1=%.1f h2=%.1f h3=%.1f all=%.1f peak=%.1f\n",
        (unsigned)lvl,(unsigned)lroundf(hz),f1,h2,h3,rms,pk);
      delay(60);
    }
  }
  stopMic();
  free(x);
  Buzzer::setVolume(cfg.volume);
  Buzzer::setEnabled(cfg.sound);
  Serial.println("SND DONE");
}
// Bounded line protocol. Key is never echoed, printed, or returned by STATUS.
void serialTick() {
  static char line[KEY_CAP+16];
  static size_t used=0;
  static bool overflow=false;
  static uint32_t lastByte=0;
  if (used && millis()-lastByte>10000) { memset(line,0,sizeof(line)); used=0; overflow=false; }
  for (int budget=0;budget<64 && Serial.available();++budget) {
    char c=static_cast<char>(Serial.read()); lastByte=millis(); Input::markActivity();
    if (c=='\r') continue;
    if (c!='\n') {
      if (used+1<sizeof(line)) line[used++]=c; else overflow=true;
      continue;
    }
    line[used]=0;
    if (overflow) Serial.println("AI ERR command too long");
    else if (!strcmp(line,"AI STATUS")) Serial.println(apiKey[0]?"AI READY":"AI MISSING");
    else if (!strcmp(line,"AI LIVE")) {
      Serial.printf("AI LIVE stage=%s events=%u appends=%u note=%s\n",
        stageName(liveStage.load()),static_cast<unsigned>(liveEvents.load()),
        static_cast<unsigned>(liveAppends.load()),liveNote[0]?liveNote:"-");
      Serial.printf("AI LIVE first_delta_ms=%lu deltas_before_release=%lu first_publish_ms=%lu\n",
        static_cast<unsigned long>(liveFirstDeltaMs.load()),
        static_cast<unsigned long>(liveDeltasBeforeRelease.load()),
        static_cast<unsigned long>(liveFirstPublishMs));
    }
    else if (!strcmp(line,"AI HEAR")) {
      // Prints each sound the mascot hears, with the numbers it was judged on.
      Hear::setDebug(Hear::debug()?0:1);
      Serial.println(Hear::debug()?"AI HEAR ON":"AI HEAR OFF");
    }
    else if (!strcmp(line,"AI HEAR RAW")) {
      // ...and every loud frame too, heard as something or not: for tuning.
      Hear::setDebug(2);
      Serial.println("AI HEAR RAW");
    }
    else if (!strcmp(line,"AI TIMING")) {
      static const char* const WARM[]={"none","ready","failed","stale-retried"};
      Serial.printf("AI TIMING transcription_ms=%lu sent_ms=%lu response_ms=%lu first_text_ms=%lu total_ms=%lu\n",
        static_cast<unsigned long>(lastTiming.transcriptionMs),static_cast<unsigned long>(lastTiming.sentMs),
        static_cast<unsigned long>(lastTiming.responseMs),
        static_cast<unsigned long>(lastTiming.firstTextMs),static_cast<unsigned long>(lastTiming.totalMs));
      static const char* const SB[]={"none","socket","answer","socket+answer"};
      Serial.printf("AI TIMING searches=%u first_search_ms=%lu\n",static_cast<unsigned>(lastTiming.searches),
        static_cast<unsigned long>(lastTiming.searchMs));
      Serial.printf("AI TIMING standby=%s warm=%s warm_ready_ms=%lu (from recording start) internal_free=%lu largest=%lu\n",
        SB[lastTiming.standby&3],WARM[lastTiming.warm<4?lastTiming.warm:0],static_cast<unsigned long>(lastTiming.warmMs),
        static_cast<unsigned long>(lastTiming.warmFree),static_cast<unsigned long>(lastTiming.warmLargest));
    }
    // Test hooks for the animations: open an app, press keys, read the
    // panel's frame timing (Display::printStats).
    else if (!strcmp(line,"AI CRASH")) Crash::print();
    else if (!strcmp(line,"AI FPS")) Display::printStats();
    else if (!strcmp(line,"AI BATT")) {
      // The gauge, and its pin as it is now: 32 readings, their spread wide
      // when nothing drives the pin (a divider wire off).
      uint32_t lo = 99999, hi = 0, sum = 0;
      for (int i = 0; i < 32; i++) {
        uint32_t mv = analogReadMilliVolts(PIN_VBAT);
        if (mv < lo) lo = mv;
        if (mv > hi) hi = mv;
        sum += mv;
        delay(1);
      }
      char use[24]; Power::useText(use, sizeof(use));
      Serial.printf("AI BATT pin_mv=%u min=%u max=%u battery_mv=%u gauge_mv=%u percent=%u use=%s\n",
        static_cast<unsigned>(sum/32), static_cast<unsigned>(lo), static_cast<unsigned>(hi),
        static_cast<unsigned>(sum/32*VBAT_DIVIDER), static_cast<unsigned>(Power::volts()*1000),
        static_cast<unsigned>(Power::percent()), use);
    }
    else if (!strncmp(line,"AI OPEN ",8)) {
      const char* n = line+8;
      const App* a = !strcmp(n,"CLOCK") ? &app_clock : !strcmp(n,"WEATHER") ? &app_weather :
                     !strcmp(n,"SETTINGS") ? &app_settings : !strcmp(n,"NEWS") ? &app_news :
                     !strcmp(n,"ABOUT") ? &app_system : nullptr;
      if (!a) Serial.println("AI ERR app");
      else { OS::home(); OS::open(a); Serial.println("AI OPENED"); }
    }
    else if (!strncmp(line,"AI EV ",6)) {
      char name[12] = {0}; int v = 0;
      sscanf(line+6, "%11s %d", name, &v);
      uint8_t t = !strcmp(name,"ENC") ? EV_ENC : !strcmp(name,"SELECT") ? EV_SELECT :
                  !strcmp(name,"BACK") ? EV_BACK : !strcmp(name,"HOME") ? EV_HOME : EV_NONE;
      if (t == EV_NONE) Serial.println("AI ERR event");
      else { Input::inject(t, (int8_t)v); Serial.println("AI EV OK"); }
    }
    else if (!strcmp(line,"AI MEM")) {
      Serial.printf("AI MEM internal free=%u largest=%u min_ever=%u psram_free=%u\n",
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
      // How close each task has come to the end of its stack, ever: what is
      // left at the worst moment. Small numbers mean grow it, big ones trim it.
      Serial.printf("AI MEM stack_unused worker=%u warm=%u standby=%u\n",
        workerHandle?static_cast<unsigned>(uxTaskGetStackHighWaterMark(workerHandle)):0,
        warmHandle?static_cast<unsigned>(uxTaskGetStackHighWaterMark(warmHandle)):0,
        standbyHandle?static_cast<unsigned>(uxTaskGetStackHighWaterMark(standbyHandle)):0);
    }
    else if (!strcmp(line,"AI KEYS")) {
      // The switches as the pins see them (0 = pressed: each is pulled up and
      // shorted to ground) and as the debouncer has them, for "is it the
      // button or the code".
      Serial.printf("AI KEYS raw sw1=%d sw2=%d sw3=%d encA=%d encB=%d  down sw1=%d sw2=%d sw3=%d\n",
        digitalRead(PIN_SW1),digitalRead(PIN_SW2),digitalRead(PIN_SW3),
        digitalRead(PIN_ENC_A),digitalRead(PIN_ENC_B),
        Input::switchDown(0),Input::switchDown(1),Input::switchDown(2));
    }
    else if (!strcmp(line,"AI KEYS WATCH")) {
      // Every raw switch edge and wheel click as it happens, until AI KEYS OFF.
      Input::setTrace([](const char* m) { Serial.print("AI KEYS "); Serial.println(m); });
      Serial.println("AI KEYS WATCH ON");
    }
    else if (!strcmp(line,"AI KEYS OFF")) { Input::setTrace(nullptr); Serial.println("AI KEYS WATCH OFF"); }
    else if (!strcmp(line,"AI NET")) {
      // What the network module thinks, for "it says connect WiFi but it is".
      Serial.printf("AI NET %s radio=%s ssid=%s\n",Net::statusWord(),
        Net::radioUp()?"up":"down",Net::state()==Net::ONLINE?Net::ssid():"-");
    }
    else if (busy()) Serial.println("AI ERR busy; cancel and wait");
    else if (!strcmp(line,"AI SOUND")) soundSweep(nullptr);
    else if (!strncmp(line,"AI SOUND EVEN ",14)) soundEven(line+14);
    else if (!strncmp(line,"AI SOUND ",9)) soundSweep(line+9);
    else if (!strcmp(line,"AI CLEAR")) Serial.println(clearKey()?"AI CLEARED":"AI ERR storage");
    else if (!strncmp(line,"AI SET ",7) && validKey(line+7)) {
      Serial.println(setKey(line+7)==SAVE_OK?"AI SAVED":"AI ERR storage");
    } else Serial.println("AI ERR command");
    memset(line,0,sizeof(line)); used=0; overflow=false;
  }
}

struct Json {
  cJSON* p;
  explicit Json(cJSON* v):p(v) {}
  ~Json() { cJSON_Delete(p); }
};
const char* stringAt(const cJSON* p,const char* key) {
  const cJSON* v=cJSON_GetObjectItemCaseSensitive(p,key);
  return cJSON_IsString(v)?v->valuestring:nullptr;
}
struct Stream {
  size_t used=0;
  int output=-1,content=-1;
  bool complete=false;
};
bool streamEvent(const char* data,void* context) {
  Stream& s=*static_cast<Stream*>(context);
  if (!strcmp(data,"[DONE]")) return true; // success requires response.completed
  Json event(cJSON_Parse(data));
  const char* type=stringAt(event.p,"type");
  if (!type) { workFail("Invalid stream event. Please try again."); return false; }
  if (s.complete) return true;
  // A web search in progress: matched by prefix, and by the output item
  // below, so a renamed event still shows. Text deltas end the wait on screen.
  if (!strncmp(type,"response.web_search_call.",25)) {
    if (!workTiming.searchMs) workTiming.searchMs=millis()-requestAt;
    phase.store(strstr(type,".completed")?THINKING:SEARCHING);
    return true;
  }
  if (!strcmp(type,"response.output_item.added")) {
    const char* kind=stringAt(cJSON_GetObjectItemCaseSensitive(event.p,"item"),"type");
    if (kind && !strcmp(kind,"web_search_call")) {
      if (!workTiming.searchMs) workTiming.searchMs=millis()-requestAt;
      phase.store(SEARCHING);
    }
    return true;
  }
  if (!strcmp(type,"response.output_text.delta") || !strcmp(type,"response.refusal.delta")) {
    const char* delta=stringAt(event.p,"delta");
    cJSON* output=cJSON_GetObjectItemCaseSensitive(event.p,"output_index");
    cJSON* content=cJSON_GetObjectItemCaseSensitive(event.p,"content_index");
    if (!delta || !cJSON_IsNumber(output) || !cJSON_IsNumber(content)) {
      workFail("Invalid text stream. Please try again."); return false;
    }
    bool separate=s.output!=output->valueint || s.content!=content->valueint;
    if (!AssistantSse::append(workAnswer,sizeof(workAnswer),s.used,delta,separate)) {
      workFail("Answer too long. Ask for a shorter answer."); return false;
    }
    if (delta[0]) {
      s.output=output->valueint; s.content=content->valueint;
      if (!workTiming.firstTextMs) workTiming.firstTextMs=millis()-requestAt;
      // Append-only buffer: never rewrite published bytes or copy its live NUL.
      publishedBytes.store(s.used,std::memory_order_release);
    }
  } else if (!strcmp(type,"response.output_item.done")) {
    // A function call arrives whole here, arguments and all, so the deltas
    // that build it up are not worth following.
    const cJSON* item=cJSON_GetObjectItemCaseSensitive(event.p,"item");
    const char* kind=stringAt(item,"type");
    const char* name=stringAt(item,"name");
    if (kind && !strcmp(kind,"web_search_call")) {
      if (workTiming.searches<255) ++workTiming.searches;
      phase.store(THINKING);
    }
    if (kind && name && !strcmp(kind,"function_call") && !strcmp(name,"save_note") && !workNoteSeen) {
      const char* raw=stringAt(item,"arguments");
      Json args(cJSON_Parse(raw?raw:""));
      const char* note=stringAt(args.p,"text");
      // Over-long text is kept long (up to the buffer) so the loop task can
      // refuse it by length rather than save a silently clipped note.
      strlcpy(workNote,note?note:"",sizeof(workNote));
      const char* when=stringAt(args.p,"time");
      workNoteAt=when && when[0]?localTime(when):0;
      workNoteSeen=true;
    }
    if (kind && name && !strcmp(kind,"function_call") && !strcmp(name,"weather_city") && workCityCount<CITY_OPS) {
      const char* raw=stringAt(item,"arguments");
      Json args(cJSON_Parse(raw?raw:""));
      const char* action=stringAt(args.p,"action");
      const char* city=stringAt(args.p,"name");
      const cJSON* lat=cJSON_GetObjectItemCaseSensitive(args.p,"latitude");
      const cJSON* lon=cJSON_GetObjectItemCaseSensitive(args.p,"longitude");
      if (action && city && city[0]) {
        CityOp& op=workCities[workCityCount++];
        op.add=!strcmp(action,"add");
        strlcpy(op.name,city,sizeof(op.name));
        op.lat=cJSON_IsNumber(lat)?(float)lat->valuedouble:NAN;
        op.lon=cJSON_IsNumber(lon)?(float)lon->valuedouble:NAN;
      }
    }
    if (kind && name && !strcmp(kind,"function_call") && !strcmp(name,"set_alarm") && workAlarm==NO_ALARM) {
      const char* raw=stringAt(item,"arguments");
      Json args(cJSON_Parse(raw?raw:""));
      const char* action=stringAt(args.p,"action");
      if (action && !strcmp(action,"off")) workAlarm=ALARM_OFF;
      else { int16_t m=parseHhmm(stringAt(args.p,"time")); workAlarm=m<0?ALARM_BAD:m; }
    }
    if (kind && name && !strcmp(kind,"function_call") && !strcmp(name,"set_timer") && workTimer==NO_TIMER) {
      const char* raw=stringAt(item,"arguments");
      Json args(cJSON_Parse(raw?raw:""));
      const char* action=stringAt(args.p,"action");
      const cJSON* secs=cJSON_GetObjectItemCaseSensitive(args.p,"seconds");
      if (action && !strcmp(action,"cancel")) workTimer=TIMER_CANCEL;
      else workTimer=cJSON_IsNumber(secs)&&secs->valuedouble>0&&secs->valuedouble<1e6?(int32_t)(secs->valuedouble+0.5):0;
    }
    if (kind && name && !strcmp(kind,"function_call") && !strcmp(name,"add_reminder") && workRemAddCount<REMIND_OPS) {
      const char* raw=stringAt(item,"arguments");
      Json args(cJSON_Parse(raw?raw:""));
      const char* text=stringAt(args.p,"text");
      RemindAdd& op=workRemAdd[workRemAddCount++];
      op.at=localTime(stringAt(args.p,"time"));
      strlcpy(op.text,text?text:"",sizeof(op.text));
    }
    if (kind && name && !strcmp(kind,"function_call") && !strcmp(name,"remove_reminder") && workRemDelCount<REMIND_OPS) {
      const char* raw=stringAt(item,"arguments");
      Json args(cJSON_Parse(raw?raw:""));
      const cJSON* n=cJSON_GetObjectItemCaseSensitive(args.p,"number");
      workRemDel[workRemDelCount++]=cJSON_IsNumber(n)&&n->valuedouble>=1&&n->valuedouble<=99?(int16_t)n->valuedouble:0;
    }
    if (kind && name && !strcmp(kind,"function_call") && !strcmp(name,"set_volume") && workVol==VOL_NONE) {
      const char* raw=stringAt(item,"arguments");
      Json args(cJSON_Parse(raw?raw:""));
      const char* action=stringAt(args.p,"action");
      const cJSON* lv=cJSON_GetObjectItemCaseSensitive(args.p,"level");
      workVol=!action?VOL_SET:!strcmp(action,"up")?VOL_UP:!strcmp(action,"down")?VOL_DOWN:
        !strcmp(action,"mute")?VOL_MUTE:!strcmp(action,"unmute")?VOL_UNMUTE:VOL_SET;
      workVolLevel=cJSON_IsNumber(lv)&&lv->valuedouble>=0&&lv->valuedouble<=VOL_MAX&&
        lv->valuedouble==(int)lv->valuedouble?(int8_t)lv->valuedouble:-1;
    }
    if (kind && name && !strcmp(kind,"function_call") && !strcmp(name,"open_app") && workLaunch<0) {
      const char* raw=stringAt(item,"arguments");
      Json args(cJSON_Parse(raw?raw:""));
      workLaunch=Launch::find(stringAt(args.p,"target"));
      const char* city=stringAt(args.p,"city");
      strlcpy(workLaunchCity,city?city:"",sizeof(workLaunchCity));
    }
  } else if (!strcmp(type,"response.completed")) {
    const cJSON* response=cJSON_GetObjectItemCaseSensitive(event.p,"response");
    const char* status=stringAt(response,"status");
    // A turn that only saved a note has no text of its own, and that is a
    // complete answer: the device writes the confirmation.
    if (!status || strcmp(status,"completed") || (!s.used && !toolSeen())) {
      workFail("OpenAI returned no complete answer."); return false;
    }
    s.complete=true;
  } else if (!strcmp(type,"response.incomplete")) {
    workFail("Answer stopped early. Ask for a shorter answer."); return false;
  } else if (!strcmp(type,"response.failed") || !strcmp(type,"error")) {
    workFail("OpenAI could not finish. Please try again."); return false;
  }
  return true;
}
// ------------------------------------------------------------ live transcription
// One socket, one parser and one inbox, global because a socket opened ahead
// of the press (standby, below) is handed to the turn that uses it, and a
// parser carries partial frames between reads: a new one on the same socket
// would lose them.
struct Live {
  Ws::Client* ws=nullptr;
  size_t used=0;
  bool completed=false,failed=false;
};
Ws::Client liveWs;
Live live;
char* liveInbox=nullptr;                 // PSRAM, allocated once
alignas(Ws::Parser) uint8_t parserMem[sizeof(Ws::Parser)];
Ws::Parser* liveParser=nullptr;
bool liveEvent(uint8_t op,const char* data,size_t len,void* ctx) {
  Live& l=*static_cast<Live*>(ctx);
  if (op==Ws::OP_PING) return l.ws->pong(data,len);   // 5.5.3, echo the payload
  if (op==Ws::OP_CLOSE) return false;
  if (op!=Ws::OP_TEXT) return true;
  (void)len;                                        // parser terminates text for us
  Json event(cJSON_Parse(data));
  const char* type=stringAt(event.p,"type");
  if (!type) return true;                           // the session narrates more than we need
  liveEvents.fetch_add(1);
  if (strcmp(type,"conversation.item.input_audio_transcription.delta")) note(type);
  if (!strcmp(type,"conversation.item.input_audio_transcription.delta")) {
    const char* delta=stringAt(event.p,"delta");
    if (!delta) return true;
    if (delta[0]) {
      if (!liveFirstDeltaMs.load()) liveFirstDeltaMs.store(millis()-liveStartedAt);
      if (!audioDone.load(std::memory_order_acquire)) liveDeltasBeforeRelease.fetch_add(1);
    }
    if (!AssistantSse::append(workQuestion,sizeof(workQuestion),l.used,delta,false)) {
      workFail("Question too long. Ask a shorter one."); l.failed=true; return false;
    }
    questionBytes.store(l.used,std::memory_order_release);
  } else if (!strcmp(type,"conversation.item.input_audio_transcription.completed")) {
    const char* full=stringAt(event.p,"transcript");
    if (full && full[0] && strlen(full)<sizeof(workFinal)) {
      strlcpy(workFinal,full,sizeof(workFinal));
      finalReady.store(true,std::memory_order_release);
    }
    l.completed=true;
  } else if (!strcmp(type,"error")) {
    // The server's own words are what make a wrong session shape diagnosable.
    const cJSON* detail=cJSON_GetObjectItemCaseSensitive(event.p,"error");
    const char* msg=stringAt(detail,"message");
    note(msg&&msg[0]?msg:"error event with no message");
    workFail("Transcription refused. Check key, billing and network."); l.failed=true; return false;
  }
  return true;
}
// Connects, configures the transcription session and gets a fresh parser.
// Whoever calls it owns liveWs until it is closed or handed on.
LiveStage liveOpen() {
  if (!liveInbox) liveInbox=static_cast<char*>(heap_caps_malloc(LIVE_INBOX,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
  if (!liveInbox) return LIVE_INBOX_FAIL;
  live=Live(); live.ws=&liveWs;
  bool ok=false;
  {
    char headers[KEY_CAP+32];
    int hn=snprintf(headers,sizeof(headers),"Authorization: Bearer %s\r\n",apiKey);
    ok=hn>0 && hn<static_cast<int>(sizeof(headers)) &&
       liveWs.connect(LIVE_HOST,443,LIVE_PATH,headers,IO_TIMEOUT_MS);
    memset(headers,0,sizeof(headers));
  }
  if (!ok) return LIVE_CONNECT_FAIL;
  char update[384];
  int n=snprintf(update,sizeof(update),
    "{\"type\":\"session.update\",\"session\":{\"type\":\"transcription\","
    "\"audio\":{\"input\":{\"format\":{\"type\":\"audio/pcm\",\"rate\":%u},"
    "\"transcription\":{\"model\":\"%s\",\"delay\":\"%s\"},\"turn_detection\":null}}}}",
    static_cast<unsigned>(SAMPLE_RATE),LIVE_MODEL,LIVE_DELAYS[delayIdx]);
  if (n<=0 || n>=static_cast<int>(sizeof(update)) ||
      !liveWs.sendText(update,static_cast<size_t>(n))) { liveWs.close(); return LIVE_SEND_FAIL; }
  liveParser=new (parserMem) Ws::Parser(liveInbox,LIVE_INBOX,liveEvent,&live);
  return LIVE_STREAMING;
}
// Streams the recording as it is captured, on the standby socket when there is
// one. Returns false to mean "fall back to the whole-file HTTP transcription",
// which is why every failure here is quiet.
bool liveTranscribe(char* scratch,size_t scratchCap) {
  if (!liveWs.up()) {
    LiveStage opened=liveOpen();
    if (opened!=LIVE_STREAMING) { liveStage.store(opened); return false; }
  }
  // A standby session may have narrated itself while it waited; this turn's
  // transcript starts empty either way.
  live.used=0; live.completed=false; live.failed=false;
  liveStage.store(LIVE_STREAMING);
  Ws::Client& ws=liveWs;
  Ws::Parser& parser=*liveParser;

  constexpr size_t CHUNK=SAMPLE_RATE*2*LIVE_CHUNK_MS/1000;
  static const char PREFIX[]="{\"type\":\"input_audio_buffer.append\",\"audio\":\"";
  constexpr size_t PLEN=sizeof(PREFIX)-1;
  size_t sent=0;
  bool good=true;
  while (good && !cancelled.load()) {
    size_t have=pcmBytes.load(std::memory_order_acquire);
    bool finished=audioDone.load(std::memory_order_acquire);
    size_t pending=have-sent;
    if (pending>=CHUNK || (finished && pending)) {
      size_t take=pending>CHUNK?CHUNK:pending;
      size_t olen=0;
      if (mbedtls_base64_encode(reinterpret_cast<unsigned char*>(scratch)+PLEN,
                                scratchCap-PLEN-3,&olen,wav+44+sent,take)!=0) { good=false; break; }
      memcpy(scratch,PREFIX,PLEN);
      memcpy(scratch+PLEN+olen,"\"}",2);
      if (!ws.sendText(scratch,PLEN+olen+2)) { good=false; break; }
      liveAppends.fetch_add(1); sent+=take;
    } else if (finished) break;
    // Poll without waiting while a chunk is already due; the audio matters more.
    if (!ws.pump(parser,pending>=CHUNK?0:5)) { good=false; break; }
    if (live.failed) { good=false; break; }
  }
  if (good && !cancelled.load()) {
    static const char COMMIT[]="{\"type\":\"input_audio_buffer.commit\"}";
    good=ws.sendText(COMMIT,sizeof(COMMIT)-1);
  }
  uint32_t waited=millis();
  while (good && !live.completed && !live.failed && !cancelled.load() &&
         millis()-waited<LIVE_FINAL_MS) {
    if (!ws.pump(parser,50)) break;
  }
  ws.close();
  // A transcript that arrived is usable even if the socket died on the way out.
  bool have=finalReady.load(std::memory_order_acquire) || (live.completed && workQuestion[0]);
  if (have) liveStage.store(LIVE_OK);
  else if (liveStage.load()==LIVE_STREAMING && questionBytes.load()) liveStage.store(LIVE_NO_FINAL);
  return have;
}

struct Receive {
  char* body=nullptr;         // null and not SSE: the body is read and dropped
  size_t used=0;
  AssistantSse::Decoder* sse=nullptr;
  bool failed=false,streamType=false;
  uint32_t sentAt=0,headersAt=0;   // millis(): request on the wire, first response header
};
esp_err_t httpEvent(esp_http_client_event_t* event) {
  auto* r=static_cast<Receive*>(event->user_data);
  if (!r || r->failed) return ESP_OK;
  if (event->event_id==HTTP_EVENT_HEADERS_SENT && !r->sentAt) r->sentAt=millis();
  if (event->event_id==HTTP_EVENT_ON_HEADER && !r->headersAt) r->headersAt=millis();
  if (event->event_id==HTTP_EVENT_ON_HEADER && r->sse &&
      !strcasecmp(event->header_key,"Content-Type")) {
    r->streamType=!strncasecmp(event->header_value,"text/event-stream",17);
  }
  if (event->event_id!=HTTP_EVENT_ON_DATA || cancelled.load() ||
      esp_http_client_get_status_code(event->client)!=200) return ESP_OK;
  size_t n=static_cast<size_t>(event->data_len);
  if (!r->body && !r->sse) { r->used+=n; return ESP_OK; }
  if (r->sse) {
    // Bound the whole stream separately from its one-event scratch buffer.
    if (!r->streamType || n>1024*1024-r->used) {
      workFail("Unexpected or oversized text stream."); r->failed=true;
    } else if (!r->sse->feed(static_cast<const char*>(event->data),n)) {
      // Preserve detailed semantic error when available; framing failures have
      // the generic stream message set before starting the request.
      r->failed=true;
    }
  } else if (n>=BODY_CAP-r->used) {
    workFail("API response too large."); r->failed=true;
  } else {
    memcpy(r->body+r->used,event->data,n); r->body[r->used+n]=0;
  }
  r->used+=n;
  return ESP_OK;
}
struct Client {
  esp_http_client_handle_t h=nullptr;
  bool warm=false;            // opened by the warm-up and not used for a request yet
  ~Client() { if (h) esp_http_client_cleanup(h); }
};
struct Part { const void* data; size_t size; };
// One async HTTP handle for both calls. perform() delivers bytes immediately to
// httpEvent; it never waits for a user-sized read buffer to fill before publishing.
// Connection reuse is opportunistic (server may close it). No request replay,
// except once for a warm connection that went stale (see below).
bool post(Client& c,const char* url,const char* type,const Part* parts,size_t count,Receive& receive) {
  uint32_t started=millis();
  if (!c.h) {
    esp_http_client_config_t cfg={};
    cfg.url=url; cfg.method=HTTP_METHOD_POST; cfg.timeout_ms=IO_TIMEOUT_MS;
    cfg.crt_bundle_attach=esp_crt_bundle_attach;
    cfg.disable_auto_redirect=true; cfg.buffer_size=2048; cfg.buffer_size_tx=2048;
    cfg.is_async=true; cfg.event_handler=httpEvent;
    c.h=esp_http_client_init(&cfg);
  } else if (esp_http_client_set_url(c.h,url)!=ESP_OK ||
             esp_http_client_set_method(c.h,HTTP_METHOD_POST)!=ESP_OK) {
    workFail("Could not prepare next request."); return false;
  }
  if (!c.h) { workFail("Not enough memory for HTTPS."); return false; }
  const bool firstOnWarm=c.warm;
  c.warm=false;
  char auth[KEY_CAP+8]; snprintf(auth,sizeof(auth),"Bearer %s",apiKey);
  esp_err_t a=esp_http_client_set_header(c.h,"Authorization",auth);
  memset(auth,0,sizeof(auth));
  if (a!=ESP_OK || esp_http_client_set_header(c.h,"Content-Type",type)!=ESP_OK ||
      esp_http_client_set_header(c.h,"Accept",receive.sse?"text/event-stream":"application/json")!=ESP_OK) {
    workFail("Could not prepare HTTPS request."); return false;
  }
  size_t length=0;
  for (size_t i=0;i<count;++i) length+=parts[i].size;
  // Async perform needs a contiguous body that lives until it returns. Audio
  // multipart uses a short-lived PSRAM copy, freed before answer generation.
  char* joined=nullptr;
  const char* payload=static_cast<const char*>(parts[0].data);
  if (count>1) {
    joined=static_cast<char*>(heap_caps_malloc(length,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if (!joined) { workFail("Not enough PSRAM for upload."); return false; }
    size_t pos=0;
    for (size_t i=0;i<count;++i) { memcpy(joined+pos,parts[i].data,parts[i].size); pos+=parts[i].size; }
    payload=joined;
  }
  esp_http_client_set_user_data(c.h,&receive);
  esp_err_t result=esp_http_client_set_post_field(c.h,payload,static_cast<int>(length));
  if (result==ESP_OK) {
    do {
      if (cancelled.load() || millis()-started>=REQUEST_TIMEOUT_MS || receive.failed) break;
      result=esp_http_client_perform(c.h);
      if (result==ESP_ERR_HTTP_EAGAIN) vTaskDelay(1);
    } while (result==ESP_ERR_HTTP_EAGAIN);
  }
  // Prevent cleanup callbacks referencing the stack or the freed request body.
  esp_http_client_set_user_data(c.h,nullptr);
  esp_http_client_set_post_field(c.h,nullptr,0);
  free(joined);
  // A warm connection can go stale while the user talks: the server closes an
  // idle keep-alive and the first write after it finds the socket dead. No
  // header came back, so no answer was started for it; send it once more on a
  // fresh connection. Only ever for the warm connection's first request, so a
  // request is never sent more than twice. (A server that took the request and
  // then dropped the socket before answering would make it two requests.)
  if (firstOnWarm && !receive.failed && !receive.headersAt && !cancelled.load() &&
      millis()-started<REQUEST_TIMEOUT_MS) {
    esp_http_client_cleanup(c.h); c.h=nullptr;
    workTiming.warm=WARM_STALE;
    receive.used=0; receive.sentAt=0;
    return post(c,url,type,parts,count,receive);
  }
  if (receive.failed) return false;
  if (cancelled.load() || millis()-started>=REQUEST_TIMEOUT_MS) {
    workFail("Request cancelled or timed out."); return false;
  }
  int code=esp_http_client_get_status_code(c.h);
  if (code!=200) {
    if (code==401) workFail("API key rejected. Set a new one: Settings, AI, Hotspot API setup.");
    else if (code==403) workFail("API access denied. Check project permissions.");
    else if (code==429) workFail("API quota or rate limit. Check billing; retry later.");
    else if (code==400 || code==404) workFail("API rejected request/model. Check configuration.");
    else if (code>=500) workFail("OpenAI unavailable. Try again later.");
    else workFail("HTTPS failed. Check WiFi and clock; try again.");
    return false;
  }
  if (result!=ESP_OK) { workFail("Connection interrupted. Please try again."); return false; }
  return receive.used>0;
}

// ---------------------------------------------------------------- warm-up
// The answer's HTTPS connection, opened before it is needed: the same trick the
// live transcription socket plays. Without it the connection and its TLS
// handshake started only once the transcript was in, seconds after the button
// came up. A cheap GET of the chat model's own metadata does it (no tokens,
// nothing billed) and leaves a kept-alive connection to adopt.
//
// Any HTTP answer at all means TCP and TLS are up, which is the point. On
// failure `c` is left without a connection, so the caller connects as before.
bool warmGet(Client& c,const std::atomic<bool>* stop) {
  if (!c.h) {
    char url[128];
    snprintf(url,sizeof(url),"https://api.openai.com/v1/models/%s",MODELS[modelIdx]);
    esp_http_client_config_t cfg={};
    cfg.url=url; cfg.method=HTTP_METHOD_GET; cfg.timeout_ms=IO_TIMEOUT_MS;
    cfg.crt_bundle_attach=esp_crt_bundle_attach;
    cfg.disable_auto_redirect=true; cfg.buffer_size=2048; cfg.buffer_size_tx=2048;
    cfg.is_async=true; cfg.event_handler=httpEvent;
    c.h=esp_http_client_init(&cfg);
    if (!c.h) { c.warm=false; return false; }
  }
  char auth[KEY_CAP+8]; snprintf(auth,sizeof(auth),"Bearer %s",apiKey);
  esp_err_t r=esp_http_client_set_header(c.h,"Authorization",auth);
  memset(auth,0,sizeof(auth));
  Receive discard;                       // no body buffer: read and dropped
  esp_http_client_set_user_data(c.h,&discard);
  uint32_t started=millis();
  if (r==ESP_OK) do {
    if ((stop && stop->load()) || millis()-started>=IO_TIMEOUT_MS) { r=ESP_FAIL; break; }
    r=esp_http_client_perform(c.h);
    if (r==ESP_ERR_HTTP_EAGAIN) vTaskDelay(1);
  } while (r==ESP_ERR_HTTP_EAGAIN);
  esp_http_client_set_user_data(c.h,nullptr);
  c.warm=r==ESP_OK && discard.headersAt;
  if (!c.warm) { esp_http_client_cleanup(c.h); c.h=nullptr; }
  return c.warm;
}

// Per turn, when standby had no connection to hand over: a task beside the
// worker, second in line for memory. It waits for the live socket to be up (or
// to have given up) before it connects, so on a tight heap it is the warm-up
// that fails, never the transcript.
Client warmClient;                       // the worker adopts it after warmDone
std::atomic<bool> warmDone{true};
std::atomic<uint8_t> warmResult{WARM_NONE};
uint32_t warmAt=0,warmFree=0,warmLargest=0;

// The three tasks a turn uses (worker, warm-up, standby) are created once, in
// begin(), and wait for a notification instead of being created per turn, and
// their stacks (16 + 8 + 12 KB) live in PSRAM.
//
// Created per turn, each needed a fresh 16 KB block out of an internal heap
// that TLS buffers and JSON were chopping up: after a few turns with standby
// the largest free block was 16,372 bytes, "Not enough memory for request
// task". Kept permanently in internal RAM they stopped fragmenting it but left
// too little beside two TLS connections, and the WiFi driver, which allocates
// its packet buffers there too, began dropping the connection (8 KB was the
// low point). In PSRAM they cost internal RAM nothing. The rule for a PSRAM
// stack is that the task must not write flash itself (the cache is off while
// flash is written); none of these does: notes and settings are saved on the
// loop task. (The handles are declared at the top, for AI MEM.)

void warmRun() {
  while (!cancelled.load() && !audioDone.load(std::memory_order_acquire) &&
         liveStage.load()==LIVE_NONE) delay(10);
  warmFree=heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  warmLargest=heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  bool ok=!cancelled.load() && warmGet(warmClient,&cancelled);
  warmAt=millis()-liveStartedAt;
  warmResult.store(ok?WARM_READY:WARM_FAILED);
  warmDone.store(true,std::memory_order_release);
}
// The warm-up task's second job, outside turns: the key check for Settings >
// AI. The same free GET; OpenAI's status code says what is wrong, if anything.
void keyRun() {
  Client c;
  int code=warmGet(c,nullptr)?esp_http_client_get_status_code(c.h):0;
  keyState.store(code==200?KEY_OK:code==401?KEY_REJECTED:code==403?KEY_NO_ACCESS:
                 code==404?KEY_NO_MODEL:code==429?KEY_LIMITED:code==0?KEY_OFFLINE:KEY_ERROR);
}
constexpr uint32_t JOB_WARM=1,JOB_KEY=2;
void warmLoop(void*) {
  for (;;) {
    uint32_t jobs=0;
    xTaskNotifyWait(0,UINT32_MAX,&jobs,portMAX_DELAY);
    if (jobs&JOB_WARM) warmRun();
    if (jobs&JOB_KEY) keyRun();
  }
}

// Worker side. By the time the button is up it has nearly always finished;
// waiting for it beats opening a second connection beside it.
void adoptWarm(Client& c) {
  while (!warmDone.load(std::memory_order_acquire)) delay(5);
  c.h=warmClient.h; c.warm=warmClient.warm;
  warmClient.h=nullptr; warmClient.warm=false;
  workTiming.warm=warmResult.load(); workTiming.warmMs=warmAt;
  workTiming.warmFree=warmFree; workTiming.warmLargest=warmLargest;
}
void dropWarm() {
  while (!warmDone.load(std::memory_order_acquire)) delay(5);
  if (warmClient.h) { esp_http_client_cleanup(warmClient.h); warmClient.h=nullptr; }
  warmClient.warm=false;
}

// ---------------------------------------------------------------- standby
// While the Assistant screen is open, both connections a turn needs are opened
// before the press, not after it: the transcription socket (configured, idle,
// answering the server's pings) and the answer's HTTPS connection (refreshed
// every SB_REFRESH_MS with the same free GET, so the server never sees it idle
// long enough to close it). A press hands both to the worker, which starts
// streaming audio at once. Without it a short question was over before its
// socket was up (~2 s), and the answer's handshake then ran over the
// transcript wait.
//
// The cost is two TLS connections (~80 KB of internal RAM) and a little radio
// time while the screen is open; leaving the screen closes them. A socket the
// server drops is reopened a few times, then left for the press to open.
//
// The task owns liveWs and sbHttp until sbDone; the CPU and radio claims stay
// on the main task (their counters are not thread-safe).
constexpr uint32_t SB_REFRESH_MS=25000, SB_RETRY_MS=5000;
constexpr uint8_t SB_RETRIES=3;
std::atomic<bool> sbStop{false},sbDone{true},sbSettled{false};
std::atomic<bool> sbHandover{false};     // with sbStop: keep what is open for the worker
bool sbWanted=false,sbRunning=false,sbBoosted=false;   // main task only
Client sbHttp;

void standbyRun() {
  // Neither connect is interrupted once started: a press during one would
  // only make the worker start the same handshake again.
  liveOpen();
  if (!sbStop.load()) warmGet(sbHttp,nullptr);
  sbSettled.store(true);
  uint32_t lastGet=millis(),lastTry=millis();
  uint8_t retries=0;
  while (!sbStop.load()) {
    if (liveWs.up()) {
      if (!liveWs.pump(*liveParser,50) || live.failed) liveWs.close();
    } else {
      delay(50);
      if (retries<SB_RETRIES && millis()-lastTry>=SB_RETRY_MS && !sbStop.load()) {
        lastTry=millis(); ++retries; liveOpen();
      }
    }
    if (!sbStop.load() && millis()-lastGet>=SB_REFRESH_MS) { lastGet=millis(); warmGet(sbHttp,nullptr); }
  }
  if (!sbHandover.load()) {
    liveWs.close();
    if (sbHttp.h) { esp_http_client_cleanup(sbHttp.h); sbHttp.h=nullptr; }
    sbHttp.warm=false;
  }
  sbDone.store(true,std::memory_order_release);
}
void standbyLoop(void*) { for (;;) { ulTaskNotifyTake(pdTRUE,portMAX_DELAY); standbyRun(); } }
void standbyHandOver() {                 // main task, at the press
  if (!sbRunning || sbStop.load()) return;
  sbHandover.store(true); sbStop.store(true);
}
void standbyTearDown() {                 // main task, leaving the screen
  if (!sbRunning || sbStop.load()) return;
  sbHandover.store(false); sbStop.store(true);
}
bool standbyCanRun();                    // defined with the public calls below
void standbyTick() {
  if (sbBoosted && (sbSettled.load() || sbDone.load())) {
    Power::boost(false); Net::stayAwake(false); sbBoosted=false;
  }
  if (sbRunning && sbDone.load(std::memory_order_acquire)) sbRunning=false;
  if (sbWanted && !sbRunning && standbyCanRun()) {
    sbStop.store(false); sbHandover.store(false); sbSettled.store(false); sbDone.store(false);
    // The user may press within a second or two of opening the screen: connect
    // at full speed and without beacon waits, then idle at the normal clock.
    if (!standbyHandle) { sbDone.store(true); sbWanted=false; return; }   // turns connect as before
    Power::boost(true); Net::stayAwake(true); sbBoosted=true;
    sbRunning=true;
    xTaskNotifyGive(standbyHandle);
  }
}

bool addMessage(cJSON* input,const char* role,const char* text) {
  cJSON* m=cJSON_CreateObject();
  if (!m) return false;
  if (!cJSON_AddStringToObject(m,"role",role) || !cJSON_AddStringToObject(m,"content",text) ||
      !cJSON_AddItemToArray(input,m)) { cJSON_Delete(m); return false; }
  return true;
}
// The limit is stated to the model from Notes::TEXT_MAX, but not trusted: a
// model counts characters badly, and Notes::add() refuses what does not fit.
// With `withTime` (a NOTE turn) it also asks when to remind, as add_reminder does.
bool addNoteTool(cJSON* req,bool withTime=false) {
  char what[200],field[160];
  snprintf(what,sizeof(what),"Save a short note to the device's Notes app. Only when the user "
    "asks to note, write down or remember something. At most %u characters.",
    static_cast<unsigned>(Notes::TEXT_MAX));
  snprintf(field,sizeof(field),"The note itself, at most %u characters, ASCII or Turkish letters, "
    "condensed, without a 'note:' prefix.",static_cast<unsigned>(Notes::TEXT_MAX));
  cJSON* tools=cJSON_AddArrayToObject(req,"tools");
  cJSON* tool=cJSON_CreateObject();
  if (!tools || !tool) { cJSON_Delete(tool); return false; }
  if (!cJSON_AddItemToArray(tools,tool)) { cJSON_Delete(tool); return false; }
  cJSON* params=cJSON_AddObjectToObject(tool,"parameters");
  cJSON* props=cJSON_AddObjectToObject(params,"properties");
  cJSON* text=cJSON_AddObjectToObject(props,"text");
  cJSON* required=cJSON_AddArrayToObject(params,"required");
  cJSON* name=cJSON_CreateString("text");
  if (!name || !cJSON_AddItemToArray(required,name)) { cJSON_Delete(name); return false; }
  if (withTime) {
    cJSON* time=cJSON_AddObjectToObject(props,"time");
    cJSON* tname=cJSON_CreateString("time");
    if (!time || !tname || !cJSON_AddItemToArray(required,tname)) { cJSON_Delete(tname); return false; }
    if (!cJSON_AddStringToObject(time,"type","string") ||
        !cJSON_AddStringToObject(time,"description","When to remind, in local time: YYYY-MM-DD HH:MM, "
          "24-hour, such as 2026-12-15 09:30. Work it out from the current local date and time; for "
          "\"in 20 minutes\", add to the current time. An empty string if no time was said.")) return false;
  }
  return cJSON_AddStringToObject(tool,"type","function") &&
    cJSON_AddStringToObject(tool,"name","save_note") &&
    cJSON_AddStringToObject(tool,"description",what) &&
    cJSON_AddBoolToObject(tool,"strict",true) &&
    cJSON_AddStringToObject(params,"type","object") &&
    cJSON_AddBoolToObject(params,"additionalProperties",false) &&
    cJSON_AddStringToObject(text,"type","string") &&
    cJSON_AddStringToObject(text,"description",field) &&
    cJSON_AddBoolToObject(req,"parallel_tool_calls",true);
}
// A strict function tool with string or number fields, all required (strict
// mode requires every field to be listed). `enumOf` limits the first field.
cJSON* addFunction(cJSON* req,const char* name,const char* what) {
  cJSON* tools=cJSON_GetObjectItemCaseSensitive(req,"tools");
  cJSON* tool=cJSON_CreateObject();
  if (!cJSON_IsArray(tools) || !tool) { cJSON_Delete(tool); return nullptr; }
  if (!cJSON_AddItemToArray(tools,tool)) { cJSON_Delete(tool); return nullptr; }
  cJSON* params=cJSON_AddObjectToObject(tool,"parameters");
  if (!cJSON_AddStringToObject(tool,"type","function") || !cJSON_AddStringToObject(tool,"name",name) ||
      !cJSON_AddStringToObject(tool,"description",what) || !cJSON_AddBoolToObject(tool,"strict",true) ||
      !params || !cJSON_AddStringToObject(params,"type","object") ||
      !cJSON_AddBoolToObject(params,"additionalProperties",false) ||
      !cJSON_AddObjectToObject(params,"properties") || !cJSON_AddArrayToObject(params,"required")) return nullptr;
  return params;
}
cJSON* addField(cJSON* params,const char* field,const char* type,const char* what) {
  cJSON* f=cJSON_AddObjectToObject(cJSON_GetObjectItemCaseSensitive(params,"properties"),field);
  cJSON* name=cJSON_CreateString(field);
  if (!f || !name || !cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(params,"required"),name)) {
    cJSON_Delete(name); return nullptr;
  }
  if (!cJSON_AddStringToObject(f,"type",type) || !cJSON_AddStringToObject(f,"description",what)) return nullptr;
  return f;
}
bool addEnum(cJSON* field,const char* const* values,uint8_t n) {
  cJSON* e=cJSON_AddArrayToObject(field,"enum");
  if (!e) return false;
  for (uint8_t i=0;i<n;++i) {
    cJSON* v=cJSON_CreateString(values[i]);
    if (!v || !cJSON_AddItemToArray(e,v)) { cJSON_Delete(v); return false; }
  }
  return true;
}
bool addDeviceTools(cJSON* req) {
  cJSON* p=addFunction(req,"weather_city","Add a city to the device's Weather app, or remove one. "
    "Up to 10 cities. One call per city.");
  static const char* const ACTIONS[]={"add","remove"};
  cJSON* f;
  if (!p || !(f=addField(p,"action","string","add or remove")) || !addEnum(f,ACTIONS,2) ||
      !addField(p,"name","string","The city's usual name, short, in its own spelling (Turkish "
        "letters allowed), without the country unless needed to tell it apart.") ||
      !addField(p,"latitude","number","The city centre's latitude in degrees; 0 when removing.") ||
      !addField(p,"longitude","number","The city centre's longitude in degrees; 0 when removing.")) return false;
  static const char* const ALARM_ACTIONS[]={"set","off"};
  p=addFunction(req,"set_alarm","Set the device's one daily alarm to a time, which also turns it on, "
    "or turn it off. Only when the user asks for an alarm, to be woken, or to turn the alarm off.");
  if (!p || !(f=addField(p,"action","string","set or off")) || !addEnum(f,ALARM_ACTIONS,2) ||
      !addField(p,"time","string","For set: the local time to ring, 24-hour HH:MM, such as 07:30 or 22:05. "
        "For a time from now (\"in 20 minutes\"), add it to the current time you were given. "
        "Empty string for off.")) return false;
  static const char* const TIMER_ACTIONS[]={"start","cancel"};
  p=addFunction(req,"set_timer","Start the device's one countdown timer, which replaces one already "
    "running, or cancel it. Only when the user asks for a timer or a countdown.");
  if (!p || !(f=addField(p,"action","string","start or cancel")) || !addEnum(f,TIMER_ACTIONS,2) ||
      !addField(p,"seconds","number","For start: the length in whole seconds, 1 to 5999 (99 minutes 59 "
        "seconds). 0 for cancel.")) return false;
  p=addFunction(req,"add_reminder","Set a reminder: saved as a note in the Notes app with a time, "
    "which the device rings for. Only when the user asks to be reminded of something at a time, or in "
    "some time. One call per reminder.");
  if (!p || !addField(p,"text","string","What to remind of, short (up to 100 characters), in the user's "
        "language, without 'remind me to': for example 'Call the bank'.") ||
      !addField(p,"time","string","When, in local time: YYYY-MM-DD HH:MM, 24-hour, such as "
        "2026-12-15 09:30. Work it out from the current local date and time you were given; for "
        "\"in 20 minutes\", add to the current time.")) return false;
  p=addFunction(req,"remove_reminder","Take the time off a reminder, by its number in the list of "
    "reminders you were given; its note stays in Notes. One call per reminder.");
  if (!p || !addField(p,"number","number","The reminder's number in that list, from 1.")) return false;
  static const char* const VOL_ACTIONS[]={"set","up","down","mute","unmute"};
  p=addFunction(req,"set_volume","Change the device's sound volume, or mute or unmute it. Only when "
    "the user asks for it louder, quieter, at a level, muted or unmuted.");
  if (!p || !(f=addField(p,"action","string","set: to a level; up or down: one level louder or "
        "quieter; mute: all sound off; unmute: sound back on.")) || !addEnum(f,VOL_ACTIONS,5) ||
      !addField(p,"level","number","For set: 1 Faint, 2 Quiet, 3 Medium, 4 Loud "
        "(\"half\" is 3, \"max\" is 4). 0 for the other actions.")) return false;
  p=addFunction(req,"open_app","Open an app or screen on the device, or a Settings row. "
    "Only when the user asks to open, show, launch or go to one.");
  const char* ids[Launch::COUNT];
  for (uint8_t i=0;i<Launch::COUNT;++i) ids[i]=Launch::TARGETS[i].id;
  return p && (f=addField(p,"target","string","What to open.")) && addEnum(f,ids,Launch::COUNT) &&
    addField(p,"city","string","For weather only: one of the Weather app's cities to show, "
      "or an empty string.");
}
// OpenAI's own web search, next to save_note in the tools array; the model
// decides when to use it (tool_choice stays "auto").
bool addSearchTool(cJSON* req) {
  cJSON* tools=cJSON_GetObjectItemCaseSensitive(req,"tools");
  cJSON* tool=cJSON_CreateObject();
  if (!cJSON_IsArray(tools) || !tool) { cJSON_Delete(tool); return false; }
  if (!cJSON_AddItemToArray(tools,tool)) { cJSON_Delete(tool); return false; }
  cJSON* where=cJSON_AddObjectToObject(tool,"user_location");
  // Home is Weather's first city. Its country is not known, only its time
  // zone, which tells one London from another; the default city has both.
  const char* city=Wx::cityNameUtf8(0);
  const char* zone=Clock::zoneName();
  const bool standard=!strcmp(city,SEARCH_CITY);
  if (standard) zone=SEARCH_TIMEZONE;
  return cJSON_AddStringToObject(tool,"type","web_search") &&
    cJSON_AddStringToObject(tool,"search_context_size",SEARCH_CONTEXT) && where &&
    cJSON_AddStringToObject(where,"type","approximate") &&
    (!standard || cJSON_AddStringToObject(where,"country",SEARCH_COUNTRY)) &&
    cJSON_AddStringToObject(where,"city",city) &&
    (!*zone || cJSON_AddStringToObject(where,"timezone",zone));
}
// `condense` is a NOTE turn whose transcript was too long or may name a time:
// no history, its own instructions, and save_note forced rather than offered.
bool ask(Client& client,char* body,Mode m) {
  const bool condense=m!=CHAT;
  Json req(cJSON_CreateObject());
  if (!req.p) return false;
  cJSON* input=cJSON_AddArrayToObject(req.p,"input");
  if (!input || !cJSON_AddStringToObject(req.p,"model",MODELS[modelIdx]) ||
      !cJSON_AddStringToObject(req.p,"instructions",condense?NOTE_INSTRUCTIONS:INSTRUCTIONS) ||
      !cJSON_AddBoolToObject(req.p,"store",false) || !cJSON_AddBoolToObject(req.p,"stream",true) ||
      !cJSON_AddNumberToObject(req.p,"max_output_tokens",MAX_OUTPUT_TOKENS)) return false;
  {
    // Without this the model reasons at medium and can spend the whole output
    // budget before writing a visible character.
    cJSON* reasoning=cJSON_AddObjectToObject(req.p,"reasoning");
    if (!reasoning || !cJSON_AddStringToObject(reasoning,"effort",REASONING_EFFORT)) return false;
  }
  if (!addNoteTool(req.p,condense)) return false;
  if (!condense && !addDeviceTools(req.p)) return false;
  if (searchOn && !condense && !addSearchTool(req.p)) return false;
  if (condense) {
    cJSON* choice=cJSON_AddObjectToObject(req.p,"tool_choice");
    if (!cJSON_AddStringToObject(choice,"type","function") ||
        !cJSON_AddStringToObject(choice,"name","save_note")) return false;
  }
  if (condense) {
    // The time a reminder is worked out from.
    char now[80],d[16],hm[8],iso[20];
    Clock::dateStr(d,sizeof(d)); Clock::hhmm(hm,sizeof(hm));
    Remind::isoStr(Clock::epoch(),Clock::utcOffset(),iso,sizeof(iso));
    snprintf(now,sizeof(now),"Local time now: %s %s (%s).",d,hm,iso);
    if (!addMessage(input,"developer",now)) return false;
  }
  for (int i=0;i<(condense||!history?0:historyCount);++i) {
    if (!addMessage(input,"user",history[i].question) || !addMessage(input,"assistant",history[i].answer)) return false;
  }
  if (!condense) {
    // What the device holds now, so "remove Paris" and "show London" name a
    // city that is there.
    char cities[Wx::CITY_MAX*Wx::NAME_CAP+48]="The Weather app's cities, in order: ";
    size_t n=strlen(cities);
    Wx::cityList(cities+n,sizeof(cities)-n);
    if (!addMessage(input,"developer",cities)) return false;
    // The time and the alarm, so "wake me in 8 hours" and "is my alarm on"
    // have something to work from. Read on the worker: plain values the loop
    // task changes only between turns.
    char now[320],t[8],d[16],hm[8],iso[20],tm[64],snd[48];
    Alarm::timeStr(Alarm::minute(),t,sizeof(t));
    // The timer, so "how long is left" has an answer.
    uint32_t left=(Timer::leftMs()+999)/1000;
    switch (Timer::state()) {
      case Timer::RUNNING: snprintf(tm,sizeof(tm),"running, %u min %u s left",(unsigned)(left/60),(unsigned)(left%60)); break;
      case Timer::PAUSED:  snprintf(tm,sizeof(tm),"paused, %u min %u s left",(unsigned)(left/60),(unsigned)(left%60)); break;
      default:             snprintf(tm,sizeof(tm),"not running"); break;
    }
    // The sound, so "a bit louder" and "is it muted" start from the truth.
    snprintf(snd,sizeof(snd)," Sound: %s, volume %u of %u (%s).",cfg.sound?"on":"muted",
      (unsigned)cfg.volume,(unsigned)VOL_MAX,Buzzer::volumeName(cfg.volume));
    if (Clock::localValid()) {
      Clock::dateStr(d,sizeof(d)); Clock::hhmm(hm,sizeof(hm));
      Remind::isoStr(Clock::epoch(),Clock::utcOffset(),iso,sizeof(iso));
      snprintf(now,sizeof(now),"Local time now: %s %s (%s). The alarm: %s, %s. The timer: %s.",
        d,hm,iso,t,Alarm::on()?"on":"off",tm);
    } else {
      snprintf(now,sizeof(now),"The device's clock is not set, so reminders cannot be set. The alarm: %s, "
        "%s. The timer: %s.",t,Alarm::on()?"on":"off",tm);
    }
    strlcat(now,snd,sizeof(now));
    if (!addMessage(input,"developer",now)) return false;
    // The reminders, numbered, so "what are my reminders" and "remove the
    // second one" work. Changed only on the loop task; a reminder ringing
    // mid-turn can at worst shift the numbers by one, and each entry is read
    // within its own fixed buffer.
    static char rems[Remind::MAX*(Remind::TEXT_MAX+28)+64];
    size_t rn=strlcpy(rems,Remind::count()?"Reminders (notes with a time), soonest first:":"Reminders: none.",sizeof(rems));
    for (uint8_t i=0;i<Remind::count() && rn<sizeof(rems);++i) {
      char when[20];
      if (Clock::localValid()) Remind::isoStr(Remind::at(i),Clock::utcOffset(Remind::at(i)),when,sizeof(when));
      else strlcpy(when,"time unknown",sizeof(when));
      rn+=snprintf(rems+rn,sizeof(rems)-rn," %u. %s %.*s.",(unsigned)(i+1),when,(int)Remind::TEXT_MAX,Remind::text(i));
    }
    if (!addMessage(input,"developer",rems)) return false;
  }
  if (!addMessage(input,"user",finalQuestion())) return false;
  char* encoded=cJSON_PrintUnformatted(req.p);
  if (!encoded) return false;
  Part part={encoded,strlen(encoded)};
  Stream stream;
  AssistantSse::Decoder decoder(body,BODY_CAP,streamEvent,&stream);
  Receive receive;
  receive.sse=&decoder;
  workFail("Invalid or interrupted answer stream. Try again.");
  bool ok=post(client,"https://api.openai.com/v1/responses","application/json",&part,1,receive);
  if (receive.sentAt) workTiming.sentMs=receive.sentAt-requestAt;
  if (receive.headersAt) workTiming.responseMs=receive.headersAt-requestAt;
  cJSON_free(encoded);
  return ok && stream.complete;
}
void workerRun() {
  workOK=false; workQuestion[0]=workAnswer[0]=workFinal[0]=workNote[0]=0; workNoteSeen=false; workNoteAt=0;
  workCityCount=0; workLaunch=-1; workLaunchCity[0]=0; workAlarm=NO_ALARM;
  workTimer=NO_TIMER; workRemAddCount=workRemDelCount=0; workVol=VOL_NONE; workVolLevel=-1;
  workFail("Could not process response (format or memory).");
  // Started when recording starts, not when the button comes up: the TLS
  // handshake and session setup then happen while the user is still talking,
  // and the transcript streams back as they speak.
  // Standby was told at the press. It stops between reads, leaves what it has
  // open, and exits; a connect it was in the middle of is finished first.
  while (!sbDone.load(std::memory_order_acquire)) delay(5);
  liveEvents.store(0); liveAppends.store(0); liveNote[0]=0;
  liveStage.store(liveWs.up()?LIVE_STREAMING:LIVE_NONE);
  workTiming.standby=(liveWs.up()?1:0)|(sbHttp.h?2:0);
  if (sbHttp.h) {
    warmClient.h=sbHttp.h; warmClient.warm=sbHttp.warm; sbHttp.h=nullptr; sbHttp.warm=false;
    warmAt=0; warmFree=warmLargest=0;
    warmResult.store(WARM_READY); warmDone.store(true,std::memory_order_release);
  } else {
    // Without its task the turn simply connects late, as it used to.
    if (warmHandle) {
      warmResult.store(WARM_NONE); warmDone.store(false);
      xTaskNotify(warmHandle,JOB_WARM,eSetBits);
    } else { warmResult.store(WARM_FAILED); warmDone.store(true,std::memory_order_release); }
  }
  bool haveQuestion=false;
  {
    char* scratch=static_cast<char*>(heap_caps_malloc(LIVE_SCRATCH,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if (scratch) { haveQuestion=liveTranscribe(scratch,LIVE_SCRATCH); free(scratch); }
    else liveStage.store(LIVE_NOMEM);
  }
  // The fallback needs the whole recording, so wait for the button either way.
  while (!audioDone.load(std::memory_order_acquire) && !cancelled.load()) delay(5);

  char* body=static_cast<char*>(heap_caps_malloc(BODY_CAP,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
  if (!body) workFail("Not enough memory for response.");
  else if (shortAudio.load()) workFail("Too short or silent. Hold 1 and speak again.");
  else if (!cancelled.load()) {
    Client client; // shared by transcription and Responses; closed at end of turn
    adoptWarm(client);
    Receive receive; receive.body=body;
    if (!haveQuestion) {
      // Live transcription did not produce a transcript. Send the recording the
      // old way rather than losing the question.
      phase.store(TRANSCRIBING);
      char prefix[512];
      int n=snprintf(prefix,sizeof(prefix),
        "--DektoAudioBoundary\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\n%s\r\n"
        // No response_format: gpt-transcribe's docs do not list one, and its
        // default answer is already JSON with the `text` read below.
        "--DektoAudioBoundary\r\nContent-Disposition: form-data; name=\"file\"; filename=\"question.wav\"\r\n"
        "Content-Type: audio/wav\r\n\r\n",TRANSCRIBE_MODEL);
      const char tail[]="\r\n--DektoAudioBoundary--\r\n";
      AssistantText::wavHeader(wav,pcmBytes.load(),SAMPLE_RATE);
      Part parts[]={{prefix,static_cast<size_t>(n)},{wav,pcmBytes.load()+44},{tail,sizeof(tail)-1}};
      if (n>0 && n<static_cast<int>(sizeof(prefix)) &&
          post(client,"https://api.openai.com/v1/audio/transcriptions",
               "multipart/form-data; boundary=DektoAudioBoundary",parts,3,receive)) {
        Json transcript(cJSON_Parse(body));
        const char* text=stringAt(transcript.p,"text");
        if (text && text[0] && strlen(text)<sizeof(workQuestion)) {
          // Keep already-published live prefixes immutable during fallback.
          strlcpy(workFinal,text,sizeof(workFinal));
          finalReady.store(true,std::memory_order_release); haveQuestion=true;
        } else workFail("No usable transcript. Try a shorter recording.");
      }
    }
    workTiming.transcriptionMs=millis()-requestAt;
    if (haveQuestion && !cancelled.load()) {
      phase.store(THINKING);
      // Dictation that already fits and names no time is the note as spoken:
      // no model call, no cost, no chance of it being reworded.
      char fits[Notes::TEXT_MAX+1];
      if (turnMode==NOTE && Notes::clean(finalQuestion(),fits,sizeof(fits))<=Notes::TEXT_MAX &&
          !AssistantText::mentionsTime(finalQuestion())) {
        strlcpy(workNote,finalQuestion(),sizeof(workNote)); workNoteSeen=true; workOK=true;
      } else workOK=ask(client,body,turnMode);
    }
  }
  if (body) free(body);
  dropWarm();                    // not adopted (short, cancelled, no memory): close it
  liveWs.close();                // normally closed already; a standby socket a failed turn never used
  workTiming.totalMs=millis()-requestAt;
  // Release/acquire publishes all worker writes. No globals are accessed after this.
  done.store(true,std::memory_order_release);
}
void workerLoop(void*) { for (;;) { ulTaskNotifyTake(pdTRUE,portMAX_DELAY); workerRun(); } }

// cJSON's allocations go to PSRAM. Every SSE event and every transcription
// event is parsed into a tree of small allocations, thousands a turn; in
// internal RAM they were scattered between the TLS buffers that need 16 KB in
// one piece. PSRAM is slower, and for a few hundred bytes of JSON that is
// immaterial. Applies to every cJSON user in the firmware (the weather too).
void* jsonAlloc(size_t n) {
  void* p=heap_caps_malloc(n,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  return p?p:malloc(n);
}
void jsonFree(void* p) { free(p); }

// The confirmation goes into the answer, so it is on screen and also in the
// history the next turn is sent with: the model learns whether it worked.
void appendLine(const char* line) {
  size_t n=strlen(lastAnswer);
  if (n) { strlcpy(lastAnswer+n,"\n\n",sizeof(lastAnswer)-n); n=strlen(lastAnswer); }
  strlcpy(lastAnswer+n,line,sizeof(lastAnswer)-n);
}
void saveNote() {
  char line[256];
  Notes::Result r=Notes::add(workNote,Clock::epoch());
  if (r==Notes::OK) {
    // The note as the model wrote it, UTF-8: this line joins the answer, which
    // is drawn through displayText and sent back as history. It fitted, so it
    // is short; the precision only bounds it.
    snprintf(line,sizeof(line),"Saved to Notes: %.*s",static_cast<int>(sizeof(line)-20),workNote);
    Buzzer::sfx(SFX_SELECT,CAT_ALERT);
  } else {
    snprintf(line,sizeof(line),"Not saved. %s.%s",Notes::why(r),
      r==Notes::TOO_LONG?" Try a shorter note.":r==Notes::FULL?" Delete one in Notes.":"");
    Buzzer::sfx(SFX_DENY,CAT_ALERT);
  }
  appendLine(line);
}
// set_volume, the way the Sound settings screen does it: the live level, the
// saved settings, and a tone at the new level so you hear what you got. Off
// is the master switch (mute), so unmuting comes back to the level you had.
void applyVolume(char* line,size_t cap) {
  uint8_t v=cfg.volume;
  bool on=cfg.sound,ok=true;
  switch (workVol) {
    case VOL_MUTE:   on=false; break;
    case VOL_UNMUTE: on=true; if (!v) v=VOL_MAX/2; break;
    case VOL_UP:
      if (!on || !v) { on=true; if (!v) v=1; }
      else if (v<VOL_MAX) ++v;
      else { snprintf(line,cap,"The volume is already at its loudest, %s.",Buzzer::volumeName(v)); ok=false; }
      break;
    case VOL_DOWN:
      if (v>1) --v;
      else { snprintf(line,cap,"The volume is already at its quietest. Say mute to turn sound off."); ok=false; }
      break;
    default:
      if (workVolLevel<0) { snprintf(line,cap,"Could not set the volume. Say a level from 1 to 4."); ok=false; }
      else if (!workVolLevel) on=false;
      else { v=(uint8_t)workVolLevel; on=true; }
      break;
  }
  if (!ok) { Buzzer::sfx(SFX_DENY,CAT_ALERT); appendLine(line); return; }
  bool changed=v!=cfg.volume || on!=cfg.sound;
  cfg.volume=v; cfg.sound=on;
  Buzzer::setVolume(v);
  Buzzer::setEnabled(on);
  if (changed) settingsMarkDirty();
  if (!on) snprintf(line,cap,"Sound off.");
  else snprintf(line,cap,"Volume %s, %u of %u.",Buzzer::volumeName(v),(unsigned)v,(unsigned)VOL_MAX);
  Buzzer::sfx(SFX_SELECT,CAT_ALERT);       // at the new level; silent when muted
  appendLine(line);
}
// The other tools' results, each a line of its own under the answer.
void applyTools() {
  char line[96];
  for (uint8_t i=0;i<workCityCount;++i) {
    const CityOp& op=workCities[i];
    Wx::CityResult r=op.add?Wx::addCity(op.name,op.lat,op.lon):Wx::removeCity(op.name);
    switch (r) {
      case Wx::CITY_OK:        snprintf(line,sizeof(line),op.add?"Added %s to Weather.":"Removed %s from Weather.",op.name); break;
      case Wx::CITY_FULL:      snprintf(line,sizeof(line),"Weather holds 10 cities. Remove one to add %s.",op.name); break;
      case Wx::CITY_EXISTS:    snprintf(line,sizeof(line),"%s is already in Weather.",op.name); break;
      case Wx::CITY_NOT_FOUND: snprintf(line,sizeof(line),"%s is not in Weather.",op.name); break;
      case Wx::CITY_LAST:      snprintf(line,sizeof(line),"Weather needs one city, so %s stays.",op.name); break;
      default:                 snprintf(line,sizeof(line),"Could not add %s.",op.name); break;
    }
    Buzzer::sfx(r==Wx::CITY_OK?SFX_SELECT:SFX_DENY,CAT_ALERT);
    appendLine(line);
  }
  if (workAlarm!=NO_ALARM) {
    char t[8],when[40];
    if (workAlarm==ALARM_OFF) {
      Alarm::setOn(false);
      snprintf(line,sizeof(line),"Alarm off.");
      Buzzer::sfx(SFX_SELECT,CAT_ALERT);
    } else if (workAlarm==ALARM_BAD) {
      snprintf(line,sizeof(line),"Could not set the alarm. Say a time like 7:30.");
      Buzzer::sfx(SFX_DENY,CAT_ALERT);
    } else {
      Alarm::set((uint16_t)workAlarm);
      Alarm::timeStr((uint16_t)workAlarm,t,sizeof(t));
      Alarm::status(when,sizeof(when));
      if (Clock::localValid()) snprintf(line,sizeof(line),"Alarm set for %s. %s.",t,when);
      else snprintf(line,sizeof(line),"Alarm set for %s. The clock is not set yet: connect WiFi once.",t);
      Buzzer::sfx(SFX_SELECT,CAT_ALERT);
    }
    appendLine(line);
  }
  if (workTimer!=NO_TIMER) {
    if (workTimer==TIMER_CANCEL) {
      bool was=Timer::state()!=Timer::IDLE;
      Timer::reset();
      strlcpy(line,was?"Timer cancelled.":"No timer was running.",sizeof(line));
      Buzzer::sfx(SFX_SELECT,CAT_ALERT);
    } else if (workTimer<1 || workTimer>(int32_t)Timer::MAX_S) {
      snprintf(line,sizeof(line),"Could not set the timer. It runs from 1 second to 99 minutes 59 seconds.");
      Buzzer::sfx(SFX_DENY,CAT_ALERT);
    } else {
      uint32_t m=(uint32_t)workTimer/60, sec=(uint32_t)workTimer%60;
      char len[24],end[8];
      if (m && sec) snprintf(len,sizeof(len),"%u min %u s",(unsigned)m,(unsigned)sec);
      else if (m)   snprintf(len,sizeof(len),"%u min",(unsigned)m);
      else          snprintf(len,sizeof(len),"%u s",(unsigned)sec);
      Timer::start((uint32_t)workTimer);
      if (Clock::localValid()) {
        Remind::timeStr(Clock::epoch()+(uint32_t)workTimer,Clock::utcOffset(),end,sizeof(end));
        snprintf(line,sizeof(line),"Timer set for %s. Rings at %s.",len,end);
      } else {
        snprintf(line,sizeof(line),"Timer set for %s.",len);
      }
      Buzzer::sfx(SFX_SELECT,CAT_ALERT);
    }
    appendLine(line);
  }
  if (workVol!=VOL_NONE) applyVolume(line,sizeof(line));
  // Removals first, by the numbers in the list the model was shown, highest
  // first so the lower numbers still mean what they did.
  for (uint8_t i=0;i<workRemDelCount;++i)
    for (uint8_t j=i+1;j<workRemDelCount;++j)
      if (workRemDel[j]>workRemDel[i]) { int16_t x=workRemDel[i]; workRemDel[i]=workRemDel[j]; workRemDel[j]=x; }
  for (uint8_t i=0;i<workRemDelCount;++i) {
    int16_t n=workRemDel[i];
    if (i && n==workRemDel[i-1]) continue;
    char hm[8]="",day[16]="";
    if (Clock::localValid() && n>=1 && n<=Remind::count()) {
      Remind::timeStr(Remind::at((uint8_t)(n-1)),Clock::utcOffset(Remind::at((uint8_t)(n-1))),hm,sizeof(hm));
      Remind::dayStr(Remind::at((uint8_t)(n-1)),Clock::epoch(),Clock::utcOffset(Remind::at((uint8_t)(n-1))),day,sizeof(day));
    }
    Remind::Result r=n>=1?Remind::remove((uint8_t)(n-1)):Remind::MISSING;
    if (r==Remind::OK && !*hm) snprintf(line,sizeof(line),"Removed the reminder. Its note stays in Notes.");
    else if (r==Remind::OK) snprintf(line,sizeof(line),"Removed the reminder for %s %s. Its note stays in Notes.",day,hm);
    else if (r==Remind::MISSING) snprintf(line,sizeof(line),"There is no reminder %d.",(int)n);
    else snprintf(line,sizeof(line),"Could not remove it. %s",Remind::why(r));
    Buzzer::sfx(r==Remind::OK?SFX_SELECT:SFX_DENY,CAT_ALERT);
    appendLine(line);
  }
  for (uint8_t i=0;i<workRemAddCount;++i) {
    const RemindAdd& op=workRemAdd[i];
    Remind::Result r=op.at?Remind::add(op.text,op.at):Remind::PAST;
    if (r==Remind::OK) {
      char hm[8],day[16];
      Remind::timeStr(op.at,Clock::utcOffset(op.at),hm,sizeof(hm));
      Remind::dayStr(op.at,Clock::epoch(),Clock::utcOffset(op.at),day,sizeof(day));
      // "today" and "tomorrow" read as words in a sentence; a date as it is.
      if (!strcmp(day,"Today") || !strcmp(day,"Tomorrow")) day[0]=(char)(day[0]-'A'+'a');
      snprintf(line,sizeof(line),"Reminder set for %s %s, in Notes.",day,hm);
    } else if (!op.at) {
      snprintf(line,sizeof(line),"Could not set the reminder. Say a time like tomorrow at 9.");
    } else {
      snprintf(line,sizeof(line),"Could not set the reminder. %s",Remind::why(r));
    }
    Buzzer::sfx(r==Remind::OK?SFX_SELECT:SFX_DENY,CAT_ALERT);
    appendLine(line);
  }
  if (workLaunch>=0) {
    pendingLaunch=workLaunch;
    strlcpy(pendingLaunchCity,workLaunchCity,sizeof(pendingLaunchCity));
    snprintf(line,sizeof(line),"Opening %s.",Launch::TARGETS[workLaunch].title);
    appendLine(line);
  }
}
}

void begin() {
  cJSON_Hooks hooks={jsonAlloc,jsonFree};
  cJSON_InitHooks(&hooks);
  // Stacks in PSRAM (see the note above workerHandle); internal RAM only if
  // that fails, which it should not.
  auto spawn=[](TaskFunction_t fn,const char* name,uint32_t stack,TaskHandle_t* h) {
    if (xTaskCreateWithCaps(fn,name,stack,nullptr,1,h,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)!=pdPASS)
      xTaskCreate(fn,name,stack,nullptr,1,h);
  };
  spawn(workerLoop,"openai",16384,&workerHandle);
  spawn(warmLoop,"openai-warm",8192,&warmHandle);
  spawn(standbyLoop,"openai-standby",12288,&standbyHandle);
  history=static_cast<Turn*>(heap_caps_calloc(HISTORY_TURNS,sizeof(Turn),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
  Preferences p;
  if (p.begin("assistant",true)) {
    p.getString("key",apiKey,sizeof(apiKey));
    modelIdx=p.getUChar("model",MODEL_DEFAULT);
    delayIdx=p.getUChar("delay",LIVE_DELAY_DEFAULT);
    searchOn=p.getBool("search",WEB_SEARCH_DEFAULT);
    keepOn=p.getBool("keep",KEEP_CONNECTED_DEFAULT);
    p.end();
  }
  if (modelIdx>=MODEL_COUNT) modelIdx=MODEL_DEFAULT;
  if (delayIdx>=LIVE_DELAY_COUNT) delayIdx=LIVE_DELAY_DEFAULT;
  strlcpy(modelTitle,MODELS[modelIdx],sizeof(modelTitle));
  if (!validKey(apiKey)) memset(apiKey,0,sizeof(apiKey));
}
bool configured() { return apiKey[0]!=0; }
SaveResult setKey(const char* key) {
  if (busy()) return SAVE_BUSY;
  if (!key || !validKey(key)) return SAVE_INVALID;
  Preferences p;
  bool ok=p.begin("assistant",false);
  if (ok) { ok=p.putString("key",key)==strlen(key); p.end(); }
  if (!ok) return SAVE_FAILED;
  strlcpy(apiKey,key,sizeof(apiKey)); newConversation(); keyState.store(KEY_UNCHECKED);
  return SAVE_OK;
}
bool clearKey() {
  if (busy()) return false;
  Preferences p;
  bool ok=p.begin("assistant",false);
  if (ok) { ok=!p.isKey("key") || p.remove("key"); p.end(); }
  if (!ok) return false;
  // The status goes with the key: it used to stay at the last check's answer.
  memset(apiKey,0,sizeof(apiKey)); newConversation(); keyState.store(KEY_NONE);
  return true;
}

// ---------------------------------------------------------------- AI settings
char modelTitle[24]="gpt-5.6-luna";
namespace {
void saveSetting(const char* key,uint8_t v,bool asBool) {
  Preferences p;
  if (!p.begin("assistant",false)) return;
  if (asBool) p.putBool(key,v!=0); else p.putUChar(key,v);
  p.end();
}
}
const char* model() { return MODELS[modelIdx]; }
uint8_t modelIndex() { return modelIdx; }
void setModel(uint8_t i) {
  if (i>=MODEL_COUNT || i==modelIdx || busy()) return;
  modelIdx=i; saveSetting("model",i,false);
  strlcpy(modelTitle,MODELS[i],sizeof(modelTitle));
  keyState.store(KEY_UNCHECKED);           // the check is per model: re-run it
}
bool webSearch() { return searchOn; }
void setWebSearch(bool on) { if (on==searchOn || busy()) return; searchOn=on; saveSetting("search",on,true); }
uint8_t transcription() { return delayIdx; }
void setTranscription(uint8_t i) {
  if (i>=LIVE_DELAY_COUNT || i==delayIdx || busy()) return;
  delayIdx=i; saveSetting("delay",i,false);
}
bool keepConnected() { return keepOn; }
void setKeepConnected(bool on) {
  if (on==keepOn || busy()) return;
  keepOn=on; saveSetting("keep",on,true);
}
bool settingsDefault() {
  return modelIdx==MODEL_DEFAULT && delayIdx==LIVE_DELAY_DEFAULT &&
         searchOn==WEB_SEARCH_DEFAULT && keepOn==KEEP_CONNECTED_DEFAULT;
}
bool resetSettings() {
  if (busy()) return false;
  setModel(MODEL_DEFAULT);
  setWebSearch(WEB_SEARCH_DEFAULT);
  setTranscription(LIVE_DELAY_DEFAULT);
  setKeepConnected(KEEP_CONNECTED_DEFAULT);
  return true;
}
void checkKey() {
  if (busy() || !warmDone.load()) return;  // a turn owns the task and the memory
  if (!configured()) { keyState.store(KEY_NONE); return; }
  if (Net::state()!=Net::ONLINE) { keyState.store(KEY_OFFLINE); Net::joinBest(); return; }
  if (!warmHandle) { keyState.store(KEY_ERROR); return; }
  keyState.store(KEY_CHECKING);
  xTaskNotify(warmHandle,JOB_KEY,eSetBits);
}
KeyStatus keyStatus() { return static_cast<KeyStatus>(keyState.load()); }
const char* keyStatusWord(KeyStatus s) {
  switch (s) {
    case KEY_NONE:      return "Not set";
    case KEY_CHECKING:  return "Checking";
    case KEY_OK:        return "Valid";     // "Working" read as "still checking"
    case KEY_REJECTED:  return "Rejected";
    case KEY_NO_ACCESS: return "No access";
    case KEY_NO_MODEL:  return "No model";
    case KEY_LIMITED:   return "No credit";
    case KEY_OFFLINE:   return "Offline";
    case KEY_ERROR:     return "Error";
    default:            return "-";
  }
}
namespace { bool standbyCanRun() {
  return !busy() && configured() && Net::state()==Net::ONLINE && Clock::valid();
} }
void standby(bool on) {
  sbWanted=on && keepOn;
  if (!on) standbyTearDown();
  standbyTick();
}
State state() { return current; }
bool busy() { return workerActive || current==RECORDING; }
const char* answer() { return lastAnswer; }
const char* question() { return lastQuestion; }
const char* error() { return lastError; }
Mode mode() { return turnMode; }
const char* note() { return lastNote; }
uint32_t noteAt() { return lastNoteAt; }
int8_t takeLaunch(char* city,size_t cap) {
  int8_t i=pendingLaunch;
  pendingLaunch=-1;
  if (cap) strlcpy(city,i>=0?pendingLaunchCity:"",cap);
  return i;
}
uint8_t level() { return current==RECORDING?micLevel:ambientOn?ambientLevel:0; }
void listenAround(bool on) {
  if (on==ambientOn) return;
  if (!on) {
    stopMic(); ambientOn=false; ambientLevel=0;
    Power::suppress(false);          // the mic shares the rail the gauge reads
    return;
  }
  // A mic that would not start is not retried every frame.
  if (busy() || mic || (int32_t)(millis()-ambientRetryAt)<0) return;
  if (!openMic()) { ambientRetryAt=millis()+5000; return; }
  ambientOn=true; ambientSince=millis(); ambientLevel=0;
  Hear::reset();
  Power::suppress(true);
}
void dismiss() {
  if (busy() || turnMode==CHAT) return;
  lastQuestion[0]=lastAnswer[0]=lastNote[0]=lastError[0]=0; lastNoteAt=0;
  turnMode=CHAT; current=IDLE; ++textRevision;
}
uint32_t revision() { return textRevision; }
void newConversation() {
  pendingLaunch=-1;
  if (busy()) return;
  if (history) memset(history,0,sizeof(Turn)*HISTORY_TURNS);
  historyCount=0;
  lastQuestion[0]=lastAnswer[0]=lastError[0]=0; ++textRevision; current=IDLE;
}
bool startRecording(Mode m) {
  pendingLaunch=-1;
  if (busy()) return false;
  turnMode=m;
  lastQuestion[0]=lastAnswer[0]=lastNote[0]=0; lastNoteAt=0; ++textRevision;
  if (!configured()) { fail("Set my OpenAI key first: Settings, AI, Hotspot API setup."); return false; }
  if (Net::state()!=Net::ONLINE) {
    // Not online is often "not online yet": a wake's auto-join takes a few
    // seconds, and a dropped connection rejoins the same way. Start one if
    // nothing is under way (a no-op with nothing saved), and say which it is.
    if (!Net::enabled()) { failWaiting("WiFi is off. Turn it on in Settings > Network."); return false; }
    Net::joinBest();
    bool joining=Net::state()==Net::SCANNING || Net::state()==Net::CONNECTING;
    failWaiting(joining?"Joining WiFi. Try again in a moment.":"Connect WiFi in Settings, then return here.");
    return false;
  }
  if (!Clock::valid()) { failWaiting("Waiting for network time. Try again shortly."); return false; }
  wav=static_cast<uint8_t*>(heap_caps_malloc(PCM_CAP+44,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
  if (!wav) { fail("Enable OPI PSRAM in board settings and rebuild."); return false; }
  listenAround(false);           // the room listener hands the mic over
  acquire(); Buzzer::stop(); pcmBytes.store(0); peak=0;
  bool ok=openMic();
  if (!ok) { stopMic(); freeAudio(); release(); fail("Microphone could not start. Check Mic app."); return false; }
  // A turn now begins here rather than on release, because the worker starts
  // with the recording and streams audio out as it arrives.
  publishedBytes.store(0); copiedBytes=0; questionPublished=false;
  questionBytes.store(0); copiedQuestion=0;
  liveFirstDeltaMs.store(0); liveDeltasBeforeRelease.store(0);
  liveFirstPublishMs=0; liveStartedAt=millis();
  audioDone.store(false); shortAudio.store(false); finalReady.store(false);
  cancelled.store(false); done.store(false); phase.store(RECORDING);
  workTiming={}; requestAt=millis();
  // TLS handshakes and JSON at full speed; packets without a beacon's wait.
  if (!boosted) { Power::boost(true); Net::stayAwake(true); boosted=true; }
  if (!workerHandle) {
    stopMic(); freeAudio(); release();
    fail("Not enough memory for request task."); return false;
  }
  workerActive=true;
  standbyHandOver();
  xTaskNotifyGive(workerHandle);
  recordAt=lastSampleAt=millis(); current=RECORDING; lastError[0]=0;
  return true;
}
void finishRecording() {
  if (current!=RECORDING) return;
  stopMic();
  // Judged here, acted on by the worker: it owns the audio buffer by now.
  if (pcmBytes.load()<SAMPLE_RATE/2 || peak<8) shortAudio.store(true);
  requestAt=millis();          // timings mean "after the button came up"
  phase.store(TRANSCRIBING);
  current=TRANSCRIBING;
  // Released last, so the worker's acquire sees requestAt and the short flag.
  audioDone.store(true,std::memory_order_release);
}
void cancel() {
  pendingLaunch=-1; abortError[0]=0;
  // The worker is streaming out of `wav` during recording, so the buffer is
  // freed by the completion path, never here.
  if (current==RECORDING) { stopMic(); audioDone.store(true,std::memory_order_release); }
  if (workerActive) { cancelled.store(true); current=CANCELLING; }
  else if (current==RECORDING) { freeAudio(); release(); current=IDLE; }
}
namespace { void abortTurn(const char* text) {
  cancel(); fail(text);
  if (workerActive) strlcpy(abortError,text,sizeof(abortError));
} }
void tick(uint32_t now) {
  serialTick();
  if (current==ERROR && netFail && Net::state()==Net::ONLINE && Clock::valid()) {
    netFail=false; lastError[0]=0; current=IDLE; ++textRevision;
  }
  standbyTick();
  hearRoom(now);
  if (busy()) Input::markActivity();
  if (current==RECORDING) {
    int32_t raw[512];
    // One relaxed read and one release store per tick: the live worker only
    // needs to see whole samples, never a half-written one.
    size_t written=pcmBytes.load(std::memory_order_relaxed);
    uint32_t loud=0;
    // Drain DMA in bounded chunks without blocking input or VCOM upkeep.
    for (int pass=0;pass<4 && written<PCM_CAP;++pass) {
      size_t got=0;
      esp_err_t err=i2s_channel_read(mic,raw,sizeof(raw),&got,0);
      if (err!=ESP_OK && err!=ESP_ERR_TIMEOUT) {
        abortTurn("Microphone read failed. Check Mic app."); break;
      }
      if (!got) break;
      lastSampleAt=now;
      for (size_t i=0;i<got/sizeof(int32_t) && written<PCM_CAP;++i) {
        int32_t s=(raw[i]>>16)*MIC_GAIN;
        if (s>32767) s=32767;
        if (s< -32768) s=-32768;
        uint32_t magnitude=static_cast<uint32_t>(s<0?-s:s);
        if (magnitude>peak) peak=magnitude;
        if (magnitude>loud) loud=magnitude;
        AssistantText::put16(wav+44+written,static_cast<uint16_t>(s)); written+=2;
      }
    }
    pcmBytes.store(written,std::memory_order_release);
    // A level for the mascot to listen with: this tick's loudest sample, held
    // a little so it decays rather than flickers between DMA reads.
    uint32_t heard=loud/64; if (heard>255) heard=255;
    micLevel=heard>micLevel?static_cast<uint8_t>(heard):static_cast<uint8_t>(micLevel*3/4);
    // Signed differences: `now` is sampled at the top of the OS loop, but
    // recording starts later in the same iteration, inside dispatch(), after a
    // full panel flush. So these stamps are routinely *newer* than `now`, and
    // an unsigned subtraction wraps to ~4.29e9 and trips every guard at once.
    if (current==RECORDING && (int32_t)(now-lastSampleAt)>2000) abortTurn("No microphone data. Check wiring in Mic app.");
    else if (current==RECORDING && (written>=PCM_CAP || (int32_t)(now-recordAt)>=(int32_t)(RECORD_SECONDS*1000))) finishRecording();
  }
  if (workerActive) {
    if (!cancelled.load()) {
      // The transcript is finished a whole request before the first answer
      // token: measured 2.2 s vs 4.5 s. Waiting for answer bytes to publish it
      // left the screen blank through the half of the wait we could already
      // fill. phase.store(THINKING) in the worker happens after workQuestion is
      // written, so observing THINKING here is what makes that read safe.
      // Live deltas are append-only, so copying a published prefix can never
      // read a byte the worker is still writing.
      size_t q=questionBytes.load(std::memory_order_acquire);
      if (!questionPublished && q>copiedQuestion) {
        if (!liveFirstPublishMs) liveFirstPublishMs=millis()-liveStartedAt;
        memcpy(lastQuestion+copiedQuestion,workQuestion+copiedQuestion,q-copiedQuestion);
        lastQuestion[q]=0; copiedQuestion=q; ++textRevision;
      }
      // At THINKING the worker has stopped touching the transcript, so the
      // corrected final version can replace the deltas wholesale.
      if (!questionPublished && finalReady.load(std::memory_order_acquire)) {
        strlcpy(lastQuestion,finalQuestion(),sizeof(lastQuestion));
        copiedQuestion=strlen(lastQuestion);
        questionPublished=true; ++textRevision;
      }
      size_t available=publishedBytes.load(std::memory_order_acquire);
      if (available>copiedBytes) {
        memcpy(lastAnswer+copiedBytes,workAnswer+copiedBytes,available-copiedBytes);
        lastAnswer[available]=0; copiedBytes=available; ++textRevision;
      }
    }
    if (!done.load(std::memory_order_acquire)) {
      if (!cancelled.load()) current=copiedBytes?STREAMING:phase.load();
      return;
    }
    workerActive=false; lastTiming=workTiming; freeAudio(); release();
    if (cancelled.load()) {
      lastQuestion[0]=lastAnswer[0]=0; ++textRevision;
      if (abortError[0]) { fail(abortError); abortError[0]=0; } else current=IDLE;
      return;
    }
    if (!workOK) { fail(workError); return; }
    strlcpy(lastQuestion,finalQuestion(),sizeof(lastQuestion));
    if (turnMode!=CHAT) {
      // Not saved here and not added to the history: the Notes app owns what
      // happens to it, a new note or a replacement for one.
      if (!workNoteSeen) { fail("Could not make a note of that. Try again."); return; }
      strlcpy(lastNote,workNote,sizeof(lastNote));
      lastNoteAt=workNoteAt;
      lastAnswer[0]=0; ++textRevision; current=READY; return;
    }
    strlcpy(lastAnswer,workAnswer,sizeof(lastAnswer));
    if (workNoteSeen) saveNote();
    applyTools();
    if (history) {
      if (historyCount==HISTORY_TURNS) {
        memmove(history,history+1,sizeof(Turn)*(HISTORY_TURNS-1)); --historyCount;
      }
      strlcpy(history[historyCount].question,lastQuestion,QUESTION_CAP);
      strlcpy(history[historyCount++].answer,lastAnswer,ANSWER_CAP);
    }
    ++textRevision; current=READY;
  }
}
}
