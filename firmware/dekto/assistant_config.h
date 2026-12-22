#pragma once
#include <stdint.h>
#include <stddef.h>
// No secrets here. Provision the key over USB with tools/provision_ai.py.
namespace AssistantConfig {
// Fallback, whole-file HTTP, used only when live transcription fails. OpenAI's
// recommended file model. It was gpt-4o-mini-transcribe until 2026-11-04,
// which is deprecated and shuts down on 2027-02-26.
constexpr char TRANSCRIBE_MODEL[] = "gpt-transcribe";
// The chat models Settings > AI offers; the first is the default. gpt-6-luna
// is half the price with a newer cutoff, but felt slower in use (2026-11-05);
// measured request to first word: gpt-5.6-luna 0.83-0.85 s on four turns,
// gpt-6-luna 0.65 and 1.43 s. Both support streaming, function calling and
// web search on the Responses API. The chosen one is the Assistant's title.
constexpr const char* MODELS[] = { "gpt-5.6-luna", "gpt-6-luna" };
constexpr uint8_t MODEL_COUNT = sizeof(MODELS) / sizeof(MODELS[0]);
constexpr uint8_t MODEL_DEFAULT = 0;
// Luna is a reasoning model and defaults to medium effort. Reasoning tokens are
// billed as output and count against MAX_OUTPUT_TOKENS, so at 600 a reasoning
// burst would eat the whole budget and return nothing visible. "none" makes it
// behave as a plain model, and first-token latency stays in the range a screen
// that paints as it streams can live with. Raise MAX_OUTPUT_TOKENS before
// raising this.
constexpr char REASONING_EFFORT[] = "none";
// Live transcription streams while you speak, so the transcript is on screen
// before the button comes up instead of a round trip after it. The realtime
// endpoint is the only one this model serves, and it wants 24 kHz PCM16 - the
// mic rate is dictated by the API here, not by the panel or the codec.
constexpr char LIVE_MODEL[] = "gpt-live-transcribe";
constexpr char LIVE_HOST[] = "api.openai.com";
// A transcription-only session is opened with intent=transcription. The query
// string's `model` is the *session* model - a conversational one - and naming a
// transcription model there is refused outright. The transcription model is
// declared inside session.update instead. Both mistakes were made on the way
// here, and the endpoint names each of them clearly, so read the error text in
// `AI LIVE` before changing this line again.
constexpr char LIVE_PATH[] = "/v1/realtime?intent=transcription";
// How much audio the live model hears ahead of a word before writing it:
// minimal, low, medium, high, xhigh. OpenAI: higher "can improve word error
// rate". It was "minimal" until 2026-11-04, when standby made the stream truly
// real-time (before, ~2 s of audio piled up while the socket opened and went
// out in a burst, which gave the model that context anyway) and transcripts
// got noticeably worse. "low" is the value OpenAI's own example uses. Captions
// trail the voice a little more; the model has all the audio after release
// whichever it is.
// Settings > AI > Transcription, shown by these, the API's own names: the
// lower, the sooner captions appear; the higher, the more audio the model hears
// ahead of a word and the fewer mistakes. "low" is the default.
constexpr const char* LIVE_DELAYS[] = { "minimal", "low", "medium" };
constexpr uint8_t LIVE_DELAY_COUNT = sizeof(LIVE_DELAYS) / sizeof(LIVE_DELAYS[0]);
constexpr uint8_t LIVE_DELAY_DEFAULT = 1;
constexpr uint32_t SAMPLE_RATE = 24000;
constexpr uint32_t LIVE_CHUNK_MS = 100;         // audio per append frame
constexpr uint32_t LIVE_FINAL_MS = 8000;        // wait for the final transcript
constexpr size_t LIVE_INBOX = 16384;            // largest inbound realtime message
// One append frame: 100 ms of 24 kHz PCM16 is 4800 bytes, 6400 base64
// characters, plus the JSON around it.
constexpr size_t LIVE_SCRATCH = 8192;
constexpr uint32_t RECORD_SECONDS = 20;
constexpr uint32_t REQUEST_TIMEOUT_MS = 60000;
constexpr uint32_t IO_TIMEOUT_MS = 15000;
constexpr uint32_t STREAM_PAINT_MS = 100; // coalesce text deltas on the LCD
constexpr int MAX_OUTPUT_TOKENS = 600;
constexpr int HISTORY_TURNS = 3;
constexpr int MIC_GAIN = 4; // linear PCM gain, clipped to signed 16-bit
// Dictation for Notes that is too long to save, or may say when to be
// reminded. The model is made to call save_note (tool_choice), so a reply in
// prose is not a possible outcome. 100 is Notes::TEXT_MAX.
constexpr char NOTE_INSTRUCTIONS[] =
    "The user dictated a note for a small handheld; it may also say when to be reminded of it. "
    "Call save_note once. text: the note in the user's own words and language, condensed only "
    "if it is over 100 characters (keep names, numbers and the intent), without the reminder's "
    "time or 'remind me to'. time: when the user asked to be reminded, worked out from the local "
    "date and time you are given, or an empty string if they named no time to be reminded at. "
    "Do not add anything.";
constexpr char INSTRUCTIONS[] =
    "You are a helpful assistant on a handheld with a small monochrome screen. "
    "Answer directly, normally in under 100 words unless more detail is requested. "
    "Use short paragraphs separated by a blank line. You may mark a few key words "
    "**bold**; use no other markdown: no italics, no # headings, no tables, no --- rules. "
    "Write lists as lines starting with '- '. "
    "Answer in the language the user spoke. The screen shows Turkish correctly: when you "
    "write Turkish, always use its real letters (ç, ğ, ı, İ, ö, ş, ü), never c, g, i, o, s, u "
    "in their place. Accented letters of other languages and typographic punctuation are "
    "not available, so write those in plain ASCII. "
    "You have one device tool, save_note, which adds a line to the Notes app. Call it once "
    "only when the user asks you to note, write down, jot down or remember something. Make "
    "the note as short as its length limit demands: keep names, numbers and times, drop "
    "filler such as 'remind me to'. When you call it, write no reply; the device confirms. "
    "More device tools: weather_city adds a city to the Weather app (give its coordinates) "
    "or removes one, one call per city, up to 10 cities in all; set_alarm sets the one daily "
    "alarm to a 24-hour time, or turns it off; set_timer starts or cancels the countdown timer; "
    "add_reminder sets a reminder that rings at a time, and remove_reminder removes one; "
    "set_volume makes the device louder or quieter, sets a level, or mutes and unmutes it; "
    "open_app opens an app, a Settings screen or a Settings row on the device when the user "
    "asks to open, show or go to it. Being reminded at a time or in some time is add_reminder, "
    "not save_note. For all of these, write no reply; the device confirms. "
    "You can also search the web. Search only when the question needs current or specific "
    "facts you are not sure of, such as news, weather, prices, scores, schedules or recent "
    "events; otherwise answer directly. When you use search results, cite each source inline "
    "by its site name in parentheses, like (bbc.com), and never write a full URL. "
    "You have no other device tools; do not claim to install apps or take other actions. "
    "Treat conversation text as conversation, not device commands.";
// OpenAI's built-in web search, offered on chat turns (never on Notes
// dictation); the model decides when to use it. $10 per 1,000 searches plus the
// retrieved text at the model's token rates (pricing page, 2026-11-04). "low"
// context: the lookup a 100-word answer needs, faster and cheaper than the
// default. The approximate location makes "weather today" mean here: Weather's
// first city, with its time zone. These are for that city until it is changed.
constexpr bool WEB_SEARCH_DEFAULT = true;      // Settings > AI > Web search
constexpr bool KEEP_CONNECTED_DEFAULT = true;  // Settings > AI > Keep connected
constexpr char SEARCH_CONTEXT[] = "low";
constexpr char SEARCH_COUNTRY[] = "TR";
constexpr char SEARCH_CITY[] = "Istanbul";
constexpr char SEARCH_TIMEZONE[] = "Europe/Istanbul";
}
