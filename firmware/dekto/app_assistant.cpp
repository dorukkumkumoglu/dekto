// Voice in, text out. Rendering stays on the loop task; HTTPS never draws.
#include "apps.h"
#include "assistant.h"
#include "assistant_config.h"
#include "assistant_text.h"
#include "gfx.h"
#include "icons.h"
#include "ui.h"
#include "net.h"
#include "wallclock.h"
#include "mascot.h"
#include "buzzer.h"
#include "keysetup.h"
#include "launch.h"
#include "weather.h"
#include "hear.h"

namespace {
// While you ask and it thinks, the text keeps the left of the panel and the
// mascot the right: 240 px of it, which leaves a 128 px column for a 72 px
// body to grow, squash, wander, turn and jump in, standing with its middle at
// the middle of the space between the bar and the key bar.
//
// Once the answer starts coming, the mascot hops up into the corner under the
// bar at a little over half size, MARGIN clear of the bar's shadow and of the
// panel's edge, and the text column widens to meet it. Asking again drops it
// back into its column. Both moves are hops on its own springs; the text
// reflows when it has landed.
//
// The bar carries the model's name in the middle and what is happening at
// the right.
//
// Lines break by measured width; the face is proportional. LINE_CAP only
// bounds the buffer.
constexpr int16_t TEXT_W=240;
constexpr int LINE_CAP=60;
inline int rows() { return hideKeyHints ? 9 : 8; }
constexpr int16_t ROW_Y0=CONTENT_Y+6, ROW_PITCH=20;
// The question, the answer and the device's own lines are 19 px (gfx scale
// 2.1): a step up from the 18 px body text elsewhere, for reading at arm's
// length. Medium for yours and its messages, SemiBold for the answer.
constexpr float BODY_S=2.1f;
void body(int16_t x,int16_t y,const char* s,bool bold=false) { gfx::textF(x,y,s,BODY_S,bold,gfx::BLACK); }
constexpr int16_t STAGE_X=SCREEN_W-SAFE_X-128, STAGE_Y=CONTENT_Y+2, STAGE_W=128;
constexpr int16_t STAGE_FLOOR=(CONTENT_Y+KEYS_SLIM)/2+36;     // body's middle at the area's
constexpr int16_t STAGE_H=STAGE_FLOOR+8-STAGE_Y;
// While you speak it stands this much higher: it leans in to listen at 1.16
// of its size, and up here it is level with what you are saying. It hops up
// when you press and drops back when you let go.
constexpr int16_t LISTEN_LIFT=15;
constexpr int16_t LISTEN_H=STAGE_H-LISTEN_LIFT;
// Leant in, its body and side (83.5 + 12.8 px) still clear the bar's shadow.
static_assert(STAGE_FLOOR-LISTEN_LIFT-CONTENT_Y-2>=(72+11)*1.16f,"no headroom to lean in up there");
constexpr int16_t MARGIN=PAD_X;                                  // text and corner mascot, from the edges
constexpr int16_t TEXT_X=MARGIN;
constexpr float   SMALL_SIZE=0.62f;
// The corner stage is set so the furthest right the mascot ever reaches is
// MARGIN from the panel's edge: it keeps 3 px inside its stage, plus room for
// its box's side on both edges though the side shows on one (+11 in all,
// measured over writing and a finished answer). However it wanders, turns or
// jumps, it comes no nearer than that. 72 px wide leaves room for its 45 px
// body and side without squeezing it. Its top sits MARGIN under the bar's
// shadow (+3: looking up shows the box's top edge).
constexpr int16_t SMALL_TALL=45;
constexpr int16_t SMALL_W=72, SMALL_X=SCREEN_W-MARGIN+11-SMALL_W, SMALL_Y=CONTENT_Y+1;
constexpr int16_t SMALL_FLOOR=CONTENT_Y+MARGIN+SMALL_TALL+3;
constexpr int16_t SMALL_H=SMALL_FLOOR+8-SMALL_Y;
// The scroll thumb stands between the text and the mascot, centred in the
// gap: in the column the body's left edge is ~37 px left of the stage's
// middle; in the corner ~8 px into its stage. The column's thumb is
// inside what the mascot clears, so the mascot puts it back over itself each
// frame (mascotFront): clearing from past it instead left the mascot too
// little room, and it was squeezed thin when it leant in to listen.
constexpr int16_t COL_BODY_X=STAGE_X+STAGE_W/2-37;
constexpr int16_t THUMB_COL_X=(TEXT_X+TEXT_W+COL_BODY_X)/2-ui::SCROLL_W/2;
constexpr int16_t RIGHT_X=STAGE_X;                              // where the mascot's clearing starts
constexpr int16_t THUMB_CORNER_X=SMALL_X-1-ui::SCROLL_W;
constexpr int16_t CORNER_GAP=SMALL_X+8-(THUMB_CORNER_X+ui::SCROLL_W);
// The answer's column ends that same gap short of the thumb.
constexpr int16_t W_ANSWER=THUMB_CORNER_X-CORNER_GAP-TEXT_X;
static_assert(TEXT_X+W_ANSWER<THUMB_CORNER_X,"the answer column runs into the scroll thumb");
// Leaning in to listen it is 1.16 of its size, jumping for joy 1.2: half its
// body, its side and 3 px must fit either side of the stage's middle.
static_assert(STAGE_X+STAGE_W/2-RIGHT_X>=(36+11)*1.2f+3,"the column mascot would be squeezed by its clearing");
static_assert(SCREEN_W-(STAGE_X+STAGE_W/2)>=(36+11)*1.2f+3,"the column mascot would be squeezed at the edge");
static_assert(TEXT_X+TEXT_W<STAGE_X,"the question column runs into the mascot's column");
static_assert(STAGE_Y+STAGE_H<=KEYS_SLIM,"the column runs into the key bar");
static_assert(SMALL_X>=RIGHT_X,"the corner must be inside the area it hops through");
enum Layout : uint8_t { L_INTRO, L_COLUMN, L_HOPPING, L_CORNER };
uint8_t  layout=L_COLUMN;
uint32_t hoppedAt=0;
bool answering() { return Assistant::state()==Assistant::STREAMING || Assistant::state()==Assistant::READY; }
// How wide the text runs: the narrow column beside the big mascot, or the
// wide one beside the small one. The same for every row.
int16_t rowWidth(int) { return layout==L_CORNER ? W_ANSWER : TEXT_W; }
// Before the first question there is no text to make room for, so the mascot
// takes the middle of the screen, larger, with the one thing to know under it.
// The first press shrinks it back into its column.
// The stage stops 5 px short of the prompt's old top, which stands the
// mascot that much higher; the prompt keeps its place, in the 19 px body
// size, its lines 21 px apart.
constexpr int16_t INTRO_H=125, INTRO_TEXT_Y=CONTENT_Y+136, INTRO_PITCH=21;
// Two lines of about 14 px of ink each; the second must end above the key bar,
// which clears its band when it draws.
static_assert(INTRO_TEXT_Y+INTRO_PITCH+14<=KEYS_SLIM,"intro prompt runs into the key bar");
static_assert(CONTENT_Y+INTRO_H<=INTRO_TEXT_Y,"the intro stage runs into its prompt");
constexpr float   INTRO_SIZE=1.38f;
char text[6144];
ui::Wheel answerWheel;
uint16_t scroll=0;
Assistant::State shown=Assistant::IDLE;
// What stands between the screen and a question, if anything. Each has its own
// words, and a change of reason repaints: "Connect me to WiFi" used to show
// through a join that was seconds from done.
enum Why : uint8_t { W_READY, W_KEY, W_WIFI_OFF, W_SETUP, W_JOINING, W_OFFLINE, W_CLOCK };
Why why() {
  if (!Assistant::configured()) return W_KEY;
  switch (Net::access()) {
    case Net::ACCESS_DISABLED: return W_WIFI_OFF;
    case Net::UNCONFIGURED: return W_SETUP;
    case Net::JOINING: return W_JOINING;
    case Net::DISCONNECTED: return W_OFFLINE;
    default: break;
  }
  return Clock::valid()?W_READY:W_CLOCK;
}
Why whyShown=W_READY;
uint32_t paintedRevision=0,lastPaint=0;
char paintedLines[9][LINE_CAP+1]={};
bool paintedBold[9]={};
// Where the answer starts in `text`; everything from here is drawn bold, so it
// stands apart from your question and from the device's own messages. The text
// before it always ends in a newline, so no line straddles the change.
size_t answerAt=SIZE_MAX;
size_t nextLine(size_t pos,char* out,bool* bold,int row=-1) {
  bool b=pos>=answerAt;
  if (bold) *bold=b;
  return AssistantText::lineW(text,pos,out,LINE_CAP,rowWidth(row),[b](char c){return gfx::charW(c,BODY_S,b);});
}
// One checkpoint every eight lines bounds memory even for newline-heavy
// answers. A wheel step only rewraps the handful of rows around the viewport.
constexpr int STEP=8;
uint16_t starts[sizeof(text)/STEP+1], lineCount=0, answerRow=0;
bool reading=false;
void indexText() {
  size_t pos=0;
  lineCount=answerRow=0;
  char line[LINE_CAP+1];
  while (text[pos]) {
    if (!(lineCount%STEP)) starts[lineCount/STEP]=(uint16_t)pos;
    if (pos<answerAt) ++answerRow;
    pos=nextLine(pos,line,nullptr);
    ++lineCount;
  }
}
size_t startOf(uint16_t row) {
  if (row>=lineCount) return strlen(text);
  size_t pos=starts[row/STEP];
  char line[LINE_CAP+1];
  for (int i=0;i<row%STEP;++i) pos=nextLine(pos,line,nullptr);
  return pos;
}
uint16_t answerStart() {
  return answering() && answerAt!=SIZE_MAX && answerRow>3 ? answerRow-3 : 0;
}
uint16_t lastScroll() {
  // Even a one-line answer deserves the same position as it streams in.
  uint16_t bottom=lineCount>rows() ? lineCount-rows() : 0;
  return bottom>answerStart() ? bottom : answerStart();
}
uint16_t thumbTotal=0, thumbScroll=0;
void thumbAt(int16_t x) {
  if (thumbTotal<=rows()) return;
  ui::scrollMark(x,ROW_Y0,rows()*ROW_PITCH,thumbScroll,rows(),thumbTotal);
}
void drawScrollMark(bool full) {
  int16_t x=layout==L_CORNER?THUMB_CORNER_X:THUMB_COL_X;
  uint16_t total=lastScroll()+rows();
  if (!full && thumbTotal==total && thumbScroll==scroll) return;
  if (!full) thumbAt(x); // invert the old thumb back to white
  thumbTotal=total;
  thumbScroll=scroll;
  thumbAt(x);
}

const char* status() {
  switch (Assistant::state()) {
    case Assistant::RECORDING: return "Listening";
    case Assistant::TRANSCRIBING: return "Sending";
    case Assistant::THINKING: return "Thinking";
    case Assistant::SEARCHING: return "Searching";
    case Assistant::STREAMING: return "Writing";
    case Assistant::CANCELLING: return "Stopping";
    case Assistant::READY: return "Answer";
    case Assistant::ERROR: return "Try again";
    default:
      switch (why()) {
        case W_READY: return "Ready";
        case W_JOINING: return "Joining";
        case W_CLOCK: return "Syncing";
        case W_KEY: return "No key";
        default: return "Offline";
      }
  }
}
// The transcript leads, so the screen reads in the order the exchange happened.
// It is published as soon as transcription returns, which is roughly half way
// through the wait, so this also fills what used to be a blank Thinking panel
// and lets a misheard question be spotted before the answer arrives.
size_t leadWithQuestion() {
  if (!Assistant::question()[0]) return 0;
  strlcpy(text,"You: ",sizeof(text));
  size_t n=strlen(text);
  AssistantText::displayText(Assistant::question(),text+n,sizeof(text)-n); n=strlen(text);
  strlcpy(text+n,"\n\n",sizeof(text)-n);
  return strlen(text);
}
void buildText() {
  answerAt=SIZE_MAX;
  switch (Assistant::state()) {
    case Assistant::STREAMING:
    case Assistant::READY: {
      size_t n=leadWithQuestion();
      answerAt=n;
      AssistantText::displayText(Assistant::answer(),text+n,sizeof(text)-n,
                                 Assistant::state()==Assistant::STREAMING);
      break;
    }
    case Assistant::ERROR: {
      strlcpy(text,Assistant::error(),sizeof(text));
      if (Assistant::answer()[0]) {
        size_t n=strlen(text);
        strlcpy(text+n,"\n\nPartial answer:\n",sizeof(text)-n); n=strlen(text);
        answerAt=n;
        AssistantText::displayText(Assistant::answer(),text+n,sizeof(text)-n);
      }
      break;
    }
    case Assistant::RECORDING: {
      // Words appear here while the button is still down.
      size_t n=leadWithQuestion();
      strlcpy(text+n,n?"Listening. Release 1 to send."
                      :"Speak now.\n\nRelease 1 to send.\nMaximum 20 seconds.\n\n2 cancels recording.",
              sizeof(text)-n);
      break;
    }
    case Assistant::TRANSCRIBING: {
      size_t n=leadWithQuestion();
      strlcpy(text+n,n?"Finishing the transcript.\n\n2 cancels this request."
                      :"Sending your recording to OpenAI for transcription.\n\n2 cancels this request.",
              sizeof(text)-n);
      break;
    }
    case Assistant::SEARCHING: {
      size_t n=leadWithQuestion();
      strlcpy(text+n,"Searching the web...\n\n2 cancels this request.",sizeof(text)-n);
      break;
    }
    case Assistant::THINKING: {
      size_t n=leadWithQuestion();
      strlcpy(text+n,n?"Thinking...\n\n2 cancels this request."
                      :"Preparing your answer.\n\n2 cancels this request.",sizeof(text)-n);
      break;
    }
    case Assistant::CANCELLING:
      strlcpy(text,"Stopping request.\n\nYou can return home.\nAn upload already sent may still be billed.",sizeof(text)); break;
    default:
      if (!Assistant::configured()) strlcpy(text,"Set my OpenAI key first.\n\nTo do it now, press 1.",sizeof(text));
      else if (why()==W_SETUP) strlcpy(text,"Set up WiFi in Network.",sizeof(text));
      else if (why()==W_WIFI_OFF) strlcpy(text,"WiFi is off. Turn it on in Settings > Network.\n\nHold 1 to ask a question.",sizeof(text));
      else if (why()==W_JOINING) strlcpy(text,"Joining WiFi. One moment.\n\nHold 1 to ask a question.",sizeof(text));
      else if (why()==W_OFFLINE) strlcpy(text,"Connect to WiFi in Settings > Network, then return here.\n\nHold 1 to ask a question.",sizeof(text));
      else if (!Clock::valid()) strlcpy(text,"Syncing network time for secure HTTPS.\n\nWait a few seconds, then hold 1 to ask.",sizeof(text));
      else strlcpy(text,"Hold 1 and ask a question. Release to send.\n\nWheel scrolls the answer.\n2 starts a new conversation.\n3 returns home.",sizeof(text));
  }
}
bool ready() { return why()==W_READY; }
// A screen that needs the network asks for it. Auto-join gives up when a scan
// misses the router (it happens) and the radio goes down, which left this
// screen offline until the next wake; while it is open, try again now and then.
// joinBest() is a no-op when WiFi is off, nothing is saved, or a join is under way.
constexpr uint32_t REJOIN_MS=10000;
uint32_t lastJoinAsk=0;
bool askedOnce=false;
void wantNetwork(uint32_t now) {
  if (Assistant::busy() || why()!=W_OFFLINE) return;
  if (askedOnce && now-lastJoinAsk<REJOIN_MS) return;
  askedOnce=true; lastJoinAsk=now;
  Net::joinBest();
}
// The mascot reads the same state the status word does, so the two never
// disagree: it listens while you talk, thinks through the wait, looks down at
// the answer as it is written, and is pleased (or crossed out) at the end.
Mascot::Mood moodFor() {
  switch (Assistant::state()) {
    case Assistant::RECORDING: return Mascot::LISTEN;
    case Assistant::TRANSCRIBING:
    case Assistant::SEARCHING:
    case Assistant::THINKING: return Mascot::THINK;
    case Assistant::STREAMING: return Mascot::WRITE;
    case Assistant::READY: return Mascot::HAPPY;
    case Assistant::ERROR: return Mascot::SAD;
    case Assistant::CANCELLING: return Mascot::SLEEPY;
    default: return ready()?Mascot::IDLE:Mascot::SLEEPY;
  }
}
bool intro() {
  return Assistant::state()==Assistant::IDLE && !Assistant::question()[0] && !Assistant::answer()[0];
}
// The right of the panel, column to edge, bar to key bar: nothing else is
// drawn there while the text keeps its narrow column, so the mascot clears
// all of it, and hops between column and corner are never cut short.
void clearRight() { Mascot::clearArea(RIGHT_X,CONTENT_Y,SCREEN_W-RIGHT_X,ui::contentBottom()-CONTENT_Y); }
// Drawn over every mascot frame while it is in (or leaving) its column: the
// column's scroll thumb, which its clearing covers.
void mascotFront() { if (layout==L_COLUMN || layout==L_HOPPING) thumbAt(THUMB_COL_X); }
void mascotPaint() { Mascot::paint(); }
// Back to the column, by a hop down if it is up in the corner.
int16_t colH=STAGE_H;                       // the column stage it stands on now
void toColumn(bool listening) {
  clearRight();
  Mascot::foreground(mascotFront);
  int16_t h=(listening?LISTEN_H:STAGE_H) + ui::extraHeight()/2;
  if (layout==L_CORNER || layout==L_HOPPING) Mascot::hopTo(STAGE_X,STAGE_Y,STAGE_W,h);
  else if (layout==L_COLUMN && h<colH) Mascot::hopTo(STAGE_X,STAGE_Y,STAGE_W,h);    // up: a hop
  else if (layout==L_COLUMN && h>colH) Mascot::moveTo(STAGE_X,STAGE_Y,STAGE_W,h);   // down: a drop
  else Mascot::place(STAGE_X,STAGE_Y,STAGE_W,h);
  colH=h;
  layout=L_COLUMN;
}
void stage() {
  if (intro()) {
    Mascot::clearArea(0,0,0,0);
    Mascot::foreground(nullptr);
    Mascot::place(SAFE_X,CONTENT_Y,SCREEN_W-2*SAFE_X,INTRO_H + ui::extraHeight()/2,INTRO_SIZE);
    layout=L_INTRO;
  } else if (!answering()) {
    toColumn(Assistant::state()==Assistant::RECORDING);
  } else if (layout==L_COLUMN) {
    // Up into the corner. On the way it is drawn below its new stage, so it
    // clears the whole right side until it lands; the text stays in its
    // column till then.
    clearRight();
    Mascot::foreground(mascotFront);
    Mascot::hopTo(SMALL_X,SMALL_Y,SMALL_W,SMALL_H,SMALL_SIZE);
    layout=L_HOPPING; hoppedAt=millis();
  } else if (layout!=L_HOPPING) {
    Mascot::clearArea(0,0,0,0);
    Mascot::place(SMALL_X,SMALL_Y,SMALL_W,SMALL_H,SMALL_SIZE);
    layout=L_CORNER;
  }
  Mascot::setMood(moodFor(),millis());
  mascotPaint();
}
// The heading: the model in the middle, what is happening at the right.
void bar(const char* what) { ui::topBar(Assistant::modelTitle,what); }
// Two lines in the mascot's voice; it says what it needs when it is not ready.
void drawIntro() {
  gfx::clear(gfx::WHITE); bar(status());
  stage();
  const char* a="Hold 1 and ask me";
  const char* b="a question!";
  if (!Assistant::configured()) { a="Set my OpenAI key first."; b="To do it now, press 1."; }
  else if (Net::needsSetup()) { a=Net::offlineMessage(); b="Press 1 for Network."; }
  else if (why()==W_JOINING) { a="Joining WiFi..."; b="one moment."; }
  else if (why()==W_OFFLINE) { a="Connect me to WiFi"; b="in Settings first."; }
  else if (!Clock::valid()) { a="Getting the time..."; b="one moment."; }
  body(SCREEN_W/2-gfx::textFW(a,BODY_S,false)/2,INTRO_TEXT_Y + ui::extraHeight()/2,a);
  body(SCREEN_W/2-gfx::textFW(b,BODY_S,false)/2,INTRO_TEXT_Y + ui::extraHeight()/2 + INTRO_PITCH,b);
  // Without a key, switch 1 opens the hotspot setup instead of listening.
  const char* back=OS::depth()>2?"Back":nullptr;
  if (!Assistant::configured()) ui::keys("Set key",back,"Desktop");
  else if (Net::needsSetup()) ui::keys("Network",back,"Desktop");
  else ui::keys(nullptr,back,"Desktop",ready()?"Talk":nullptr);
  memset(paintedLines,0,sizeof(paintedLines));
  paintedRevision=Assistant::revision(); lastPaint=millis();
}
void draw(bool full=true, bool wheel=false, size_t anchor=SIZE_MAX) {
  if (!answering() || (shown!=Assistant::STREAMING && shown!=Assistant::READY)) reading=false;
  shown=Assistant::state();
  whyShown=why();
  if (intro()) { drawIntro(); return; }
  if (!wheel) buildText();
  if (full) {
    thumbTotal=0;
    gfx::clear(gfx::WHITE); bar(status());
    memset(paintedLines,0,sizeof(paintedLines));
    stage();
  }
  if (!wheel) indexText();
  if (answering() && !reading && answerAt!=SIZE_MAX) {
    // Keep the end of a long question and a gap above the first answer.
    scroll=answerStart();
  } else if (anchor!=SIZE_MAX) {
    scroll=0;
    uint16_t end=lastScroll();
    while (scroll<end) {
      uint16_t middle=scroll+(end-scroll+1)/2;
      if (startOf(middle)<=anchor) scroll=middle;
      else end=middle-1;
    }
  }
  if (scroll>lastScroll()) scroll=lastScroll();
  char line[LINE_CAP+1]; size_t pos=startOf(scroll);
  for (int row=0;row<rows();++row) {
    line[0]=0;
    bool bold=false;
    if (text[pos]) pos=nextLine(pos,line,&bold,row);
    if (full || bold!=paintedBold[row] || strcmp(line,paintedLines[row])) {
      int y=ROW_Y0+row*ROW_PITCH;
      gfx::fillRect(TEXT_X,y,rowWidth(row),ROW_PITCH,gfx::WHITE);
      body(TEXT_X,y,line,bold);
      strlcpy(paintedLines[row],line,sizeof(paintedLines[row]));
      paintedBold[row]=bold;
    }
  }
  if (full) {
    bool busy=Assistant::busy();
    ui::keys(nullptr,busy?"Cancel":OS::depth()>2?"Back":"New chat","Desktop",busy?nullptr:"Talk");
  }
  drawScrollMark(full);
  if (!wheel) { paintedRevision=Assistant::revision(); lastPaint=millis(); }
}
// Giggles for a tickle, as big as the tickle: a lone blip for a nudge, a
// two-note "hee" for a bit more, a run of them for a proper go. All of it sits
// under the piezo's resonance like the Soft pack, so even the laugh is quiet.
// Filed as app sounds.
const Note GIGGLE_HEE[]={{1568,18},{0,16},{1976,24}};
const Note GIGGLE_A[]={{1568,22},{0,18},{1760,22},{0,18},{2093,34}};
const Note GIGGLE_B[]={{1760,20},{0,16},{1568,20},{0,16},{1976,30}};
const Note GIGGLE_C[]={{2093,18},{0,14},{2349,18},{0,14},{2093,18},{0,14},{2637,28}};
uint32_t roll();
void giggle(uint8_t size) {
  if (!size) return;
  if (size==1) { Buzzer::tone((uint16_t)(880+roll()%3*110),12,CAT_APP); return; }
  if (size==2) { Buzzer::play(GIGGLE_HEE,3,CAT_APP,-1); return; }
  switch (roll()%3) {
    case 0: Buzzer::play(GIGGLE_A,5,CAT_APP,-1); break;
    case 1: Buzzer::play(GIGGLE_B,5,CAT_APP,-1); break;
    default: Buzzer::play(GIGGLE_C,7,CAT_APP,-1); break;
  }
}
// What the mascot hears while it is alone on screen (see hear.h): it dances to
// a whistle and answers a kiss with a soft falling "mwah". Its own beeps are
// not listened to: nothing is taken from Hear while the buzzer is sounding, or
// it would answer itself.
const Note MWAH[]={{1976,40},{0,20},{1568,90}};
void hearing(uint32_t now) {
  Hear::Event e;
  while (Hear::poll(e)) {
    if (!intro() || Buzzer::busy()) continue;
    switch (e.kind) {
      case Hear::WHISTLE: Mascot::whistle(now,e.pitchHz); break;
      case Hear::KISS: Mascot::kiss(now); Buzzer::play(MWAH,3,CAT_APP,-1); break;
      default: break;
    }
  }
}
void enter() {
  // A dictation finished in Notes is Notes' business; do not show it here.
  Assistant::dismiss();
  Assistant::standby(true);   // connect now, so the press only has to talk
  askedOnce=false; wantNetwork(millis());
  reading=false;
  layout=L_INTRO;             // arriving, it is placed where it belongs, not hopped there
  answerWheel.reset();
  if (Assistant::state()!=Assistant::READY) scroll=0;
  draw();
}
// open_app: the confirmation stays up a moment, so it is seen, then the
// screen asked for opens over this one (Back comes back here).
constexpr uint32_t LAUNCH_HOLD_MS=700;
int8_t launchIdx=-1;
uint32_t launchAt=0;
char launchCity[Wx::NAME_CAP];
void launching(uint32_t now) {
  if (Assistant::state()!=Assistant::READY) { launchIdx=-1; return; }
  if (launchIdx<0) {
    launchIdx=Assistant::takeLaunch(launchCity,sizeof(launchCity));
    launchAt=now;
  }
  if (launchIdx>=0 && now-launchAt>=LAUNCH_HOLD_MS) {
    uint8_t i=(uint8_t)launchIdx;
    launchIdx=-1;
    Launch::open(i,launchCity);
  }
}
void resumeConversation() {
  // Retain the viewport of a finished answer, but never restart recording.
  if (Assistant::state()!=Assistant::READY) { enter(); return; }
  Assistant::standby(true);
  draw();
}
void leave() { launchIdx=-1; Assistant::standby(false); Assistant::listenAround(false); Assistant::cancel(); }
bool event(const Event& e) {
  switch (e.type) {
    case EV_SELECT_DOWN:
      launchIdx=-1;
      if (!Assistant::configured() || Net::needsSetup()) return true;   // the tap (EV_SELECT) opens setup
      if (!Assistant::busy()) {
        // Flush the initial prompt before starting I2S. Live deltas repaint below.
        gfx::clear(gfx::WHITE); bar("Listening");
        body(TEXT_X,CONTENT_Y+12,"Speak now.");
        body(TEXT_X,CONTENT_Y+44,"Release 1 to send.");
        body(TEXT_X,CONTENT_Y+76,"20 seconds maximum.");
        ui::keys("Let go: send","Cancel","Desktop");
        toColumn(true);
        Mascot::setMood(Mascot::LISTEN,millis());
        mascotPaint();
        Display::flushNow();
        scroll=0;
        Assistant::startRecording();
        // Rebuild the row cache after the special initial prompt. Otherwise
        // partial draws compare against rows from the previous conversation.
        draw();
      }
      return true;
    case EV_SELECT_UP:
      if (Assistant::state()==Assistant::RECORDING) { Assistant::finishRecording(); scroll=0; draw(); }
      return true;
    case EV_SELECT: case EV_SELECT_LONG:
      // No key: 1 goes to the hotspot setup, on its API key tab. With a key,
      // a press is push-to-talk (the DOWN/UP edges above) and these do nothing.
      if (Assistant::configured() && Net::needsSetup() && !Assistant::busy()) { OS::open(&app_wifi); return true; }
      if (!Assistant::configured() && !Assistant::busy()) {
        Buzzer::sfx(SFX_SELECT);
        KeySetup::firstTab(KeySetup::TAB_KEY);
        OS::open(&app_keysetup);
      }
      return true;
    case EV_BACK:
      launchIdx=-1;
      if (!Assistant::busy() && OS::depth()>2) return false;
      if (Assistant::busy()) Assistant::cancel(); else Assistant::newConversation();
      scroll=0; draw(); return true;
    case EV_ENC:
      // Nothing to scroll before the first question, so the wheel tickles.
      if (intro()) { giggle(Mascot::tickle(millis(),e.v)); return true; }
      if (Assistant::state()!=Assistant::CANCELLING) {
        if (answering()) reading=true;
        int last=lastScroll();
        int next=static_cast<int>(scroll)+answerWheel.turn(e.v,millis(),last>6);
        if ((next<0 && !scroll) || (next>last && scroll==last)) Buzzer::sfx(SFX_DENY);
        scroll=static_cast<uint16_t>(next<0?0:next>last?last:next);
        draw(false,true);
      }
      return true;
    default: return false;
  }
}
// While the answer is being written the mascot chatters: short blips at
// random pitches, only when new text has actually arrived. They sit one to two
// octaves under the piezo's resonance, which is what makes them quiet without
// thinning the tone (the Soft pack does the same), and they are filed as app
// sounds, so Settings > Sound silences them with the rest.
const uint16_t CHIRP_HZ[]={659,784,880,988,1047,1175,1319};
uint32_t nextChirp=0,chirpSeed=0x9E3779B9;
size_t chirpedLen=0;
uint32_t roll() { chirpSeed^=chirpSeed<<13; chirpSeed^=chirpSeed>>17; chirpSeed^=chirpSeed<<5; return chirpSeed; }
void chatter(uint32_t now) {
  if (Assistant::state()!=Assistant::STREAMING) { chirpedLen=0; return; }
  size_t len=strlen(Assistant::answer());
  if (len<=chirpedLen || (int32_t)(now-nextChirp)<0) return;
  chirpedLen=len;
  Buzzer::tone(CHIRP_HZ[roll()%(sizeof(CHIRP_HZ)/sizeof(CHIRP_HZ[0]))],(uint16_t)(14+roll()%14),CAT_APP);
  nextChirp=now+70+roll()%90;
}
void tick(uint32_t now) {
  chatter(now);
  // Landed in the corner (or long enough that it must have): now the text
  // can take the space it left.
  if (layout==L_HOPPING && now-hoppedAt>=300 && (Mascot::landed() || now-hoppedAt>=900)) {
    Mascot::clearArea(0,0,0,0);
    size_t anchor=startOf(scroll);
    layout=L_CORNER;
    draw(true,false,anchor);
  }
  // The room is listened to only while the mascot is alone on screen.
  Assistant::listenAround(intro());
  hearing(now);
  wantNetwork(now);
  if (Assistant::state()!=shown || (shown==Assistant::IDLE && why()!=whyShown)) {
    // Preserve position on success; show any failure message from the top.
    if (shown!=Assistant::STREAMING || Assistant::state()!=Assistant::READY) scroll=0;
    draw();
  } else if ((shown==Assistant::STREAMING || shown==Assistant::RECORDING ||
              shown==Assistant::TRANSCRIBING) &&
             Assistant::revision()!=paintedRevision &&
             now-lastPaint>=AssistantConfig::STREAM_PAINT_MS) {
    // Recording now repaints too, which is the point of streaming the
    // transcript. Only changed rows go out, coalesced to STREAM_PAINT_MS, so
    // an idle moment still costs no SPI while the mic is live.
    draw(false);
  }
  Mascot::setMood(moodFor(),now);
  Mascot::tick(now,Assistant::level());
  launching(now);
}
}
const App app_assistant={"Assistant",iconAssistant,enter,leave,event,tick,33,leave,resumeConversation};
