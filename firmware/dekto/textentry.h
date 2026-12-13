// textentry.h — the on-device keyboard.
//
// The OS has no way to pass an argument to a screen or get one back: an App is
// six function pointers and one runs at a time. So text entry is a screen plus
// this little handshake — the caller points it at a buffer, opens it, and picks
// the result up in its own enter() when the screen pops back.
#pragma once
#include "os.h"

namespace TextEntry {

// `buf` is filled in place and must outlive the screen (a file-scope array, not
// a stack one). `cap` includes the terminator. The buffer is used as it stands,
// so clear it yourself for a fresh field. `right` is shown in the top bar's
// right half — the network name, when asking for its passphrase.
void request(const char* title, const char* right, char* buf, uint8_t cap);

// True once, if a result is waiting. Sets *accepted to false when the user
// backed out rather than committing.
bool take(bool* accepted);

}  // namespace TextEntry

extern const App app_textentry;
