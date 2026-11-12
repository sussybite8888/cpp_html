// Key tables for the EventHandler (UI Events KeyboardEvent key Values, UI Events KeyboardEvent code Values, and the
// legacy keyCode/charCode of UI Events §7 "Legacy key models"): the US layout Chrome assumes for synthetic input, the
// Windows virtual key codes Chrome reports as keyCode, and the key locations. html_view maps SDL scancodes to `code`
// and fills the rest from here; html_render --input passes CDP's fields through (chrome_ref.mjs), and the
// cpp_html_test hook fills what a test leaves out.
#pragma once

#include <cstdint>

#include "base/string.h"

namespace web::browser::keys {

struct KeyInfo {
  const char* code;        // KeyboardEvent.code
  int keyCode;             // Windows virtual key code (KeyboardEvent.keyCode on keydown/keyup)
  const char* key;         // KeyboardEvent.key without Shift
  const char* shiftedKey;  // with Shift (the same for keys Shift does not change)
  uint8_t location;        // KeyboardEvent.location
};

// The entry for a `code` value, or null.
const KeyInfo* infoForCode(StringView code);
// The first entry whose unshifted or shifted key is `key` (a printable key, a named key value), or null.
// `shifted` reports whether the key needs Shift on the US layout.
const KeyInfo* infoForKey(StringView key, bool* shifted = nullptr);
// UI Events §7.3.2: keyCode for keydown/keyup. From the code when known, else from the key (letters and digits map to
// their upper-case ASCII value, as Chrome's DomKeyToKeyboardCode does), else 0.
int legacyKeyCodeFor(StringView key, StringView code);
// KeyboardEvent.location for a code (0 standard, 1 left, 2 right, 3 numpad).
unsigned locationFor(StringView code);
// The key value a code produces on the US layout.
String keyForCode(StringView code, bool shift);
// The modifier keys (UI Events key values "Shift", "Control", "Alt", "Meta", "CapsLock", "AltGraph", "Fn", ...).
bool isModifierKey(StringView key);
// Whether a key value names a single printable character (as opposed to "Enter", "ArrowLeft", "Dead"...).
bool isPrintableKey(StringView key);

}  // namespace web::browser::keys
