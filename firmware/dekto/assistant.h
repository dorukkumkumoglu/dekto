// Direct OpenAI conversation. All public calls run on the Arduino loop task.
#pragma once
#include <stdint.h>
#include <stddef.h>
namespace Assistant {
enum State : uint8_t { IDLE, RECORDING, TRANSCRIBING, THINKING, STREAMING, READY, ERROR, CANCELLING,
                       SEARCHING };   // the model is searching the web, before it writes
// CHAT is a conversation turn. NOTE is dictation for the Notes app: the
// transcript is the note, sent to the model only when it is too long and has to
// be condensed, or when it may say when to be reminded (AssistantText::
// mentionsTime), which the model then gives apart from the words. A NOTE turn
// never touches the chat history and never saves anything itself; the caller
// reads note() and noteAt() and decides where it goes.
enum Mode : uint8_t { CHAT, NOTE };
void begin();
void tick(uint32_t now);           // capture, worker completion, USB provisioning
State state();
bool busy();
bool configured();
// Saves a new API key, from USB (AI SET) or the setup hotspot (keysetup.cpp).
// Refused while a turn is running, and when the key is not shaped like an
// OpenAI key. The key is never echoed back by anything.
enum SaveResult : uint8_t { SAVE_OK, SAVE_BUSY, SAVE_INVALID, SAVE_FAILED };
SaveResult setKey(const char* key);
// Removes the saved key (USB AI CLEAR, Settings > AI > Remove API key, the setup
// page). Refused while a turn is running. Does not revoke it at OpenAI.
bool clearKey();
bool startRecording(Mode m=CHAT); // caller paints/flushed listening screen first
Mode mode();                      // of the current or last turn
void finishRecording();           // starts asynchronous upload
void cancel();                    // discards pending result; worker exits cooperatively
void newConversation();           // idle only
const char* answer();             // stable main-task copy; UTF-8
const char* question();
uint32_t revision();             // changes when main-task text changes
const char* error();              // fixed, credential-free messages
const char* note();               // NOTE turn, READY: the dictated note, uncleaned
uint32_t noteAt();                // NOTE turn, READY: when to remind, UTC epoch; 0 if no time was said
void dismiss();                   // idle NOTE turn: forget it; chat history untouched
// A chat turn that asked to open something (open_app): its Launch index, once,
// and the Weather city it named; -1 when there is none.
int8_t takeLaunch(char* city, size_t cap);
uint8_t level();                  // 0..255 microphone level while recording or listening around
// The microphone open for its level only: nothing is kept, nothing is sent.
// For the intro screen, so the mascot can hear the room. Recording takes the
// microphone over from it; switch it back on afterwards if it is still wanted.
void listenAround(bool on);
// Opens the connections a turn needs before it is asked for, and keeps them
// open: for a screen where a question is likely. Off closes them. Re-arms by
// itself after each turn while on, and waits for WiFi and the clock.
void standby(bool on);

// Settings > AI. Saved in the "assistant" NVS namespace, applied from the next
// turn. modelTitle is the chosen model's name, kept current for the app title.
extern char modelTitle[24];
const char* model();
uint8_t modelIndex();
void setModel(uint8_t i);
bool webSearch();
void setWebSearch(bool on);
uint8_t transcription();               // index into AssistantConfig::LIVE_DELAYS
void setTranscription(uint8_t i);
bool keepConnected();                  // standby on the Assistant screen
void setKeepConnected(bool on);
// The four above back to their defaults; the key is kept. False while a
// question is running (nothing changes then).
bool resetSettings();
bool settingsDefault();

// Is the key good? A free request to OpenAI (the chosen model's metadata),
// in the background; keyStatus() reports CHECKING until it is back.
enum KeyStatus : uint8_t { KEY_UNCHECKED, KEY_NONE, KEY_CHECKING, KEY_OK, KEY_REJECTED,
                           KEY_NO_ACCESS, KEY_NO_MODEL, KEY_LIMITED, KEY_OFFLINE, KEY_ERROR };
void checkKey();                       // no-op during a turn
KeyStatus keyStatus();
const char* keyStatusWord(KeyStatus s);
}
