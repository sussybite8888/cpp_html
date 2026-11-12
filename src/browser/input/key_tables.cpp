// Key tables (UI Events KeyboardEvent code Values §3, key Values §3, UI Events §7 legacy keyCode): the US layout, with
// Chrome's Windows virtual key codes (ui/events/keycodes/dom/dom_code_data.inc and keyboard_codes_posix.h).
#include "browser/input/key_tables.h"

#include <array>
#include <cstring>

namespace web::browser::keys {

namespace {

constexpr uint8_t kStd = 0, kLeft = 1, kRight = 2, kNumpad = 3;

// clang-format off
constexpr KeyInfo kKeys[] = {
  // Writing system keys (code Values §3.1.1).
  {"KeyA", 65, "a", "A", kStd}, {"KeyB", 66, "b", "B", kStd}, {"KeyC", 67, "c", "C", kStd}, {"KeyD", 68, "d", "D", kStd},
  {"KeyE", 69, "e", "E", kStd}, {"KeyF", 70, "f", "F", kStd}, {"KeyG", 71, "g", "G", kStd}, {"KeyH", 72, "h", "H", kStd},
  {"KeyI", 73, "i", "I", kStd}, {"KeyJ", 74, "j", "J", kStd}, {"KeyK", 75, "k", "K", kStd}, {"KeyL", 76, "l", "L", kStd},
  {"KeyM", 77, "m", "M", kStd}, {"KeyN", 78, "n", "N", kStd}, {"KeyO", 79, "o", "O", kStd}, {"KeyP", 80, "p", "P", kStd},
  {"KeyQ", 81, "q", "Q", kStd}, {"KeyR", 82, "r", "R", kStd}, {"KeyS", 83, "s", "S", kStd}, {"KeyT", 84, "t", "T", kStd},
  {"KeyU", 85, "u", "U", kStd}, {"KeyV", 86, "v", "V", kStd}, {"KeyW", 87, "w", "W", kStd}, {"KeyX", 88, "x", "X", kStd},
  {"KeyY", 89, "y", "Y", kStd}, {"KeyZ", 90, "z", "Z", kStd},
  {"Digit1", 49, "1", "!", kStd}, {"Digit2", 50, "2", "@", kStd}, {"Digit3", 51, "3", "#", kStd},
  {"Digit4", 52, "4", "$", kStd}, {"Digit5", 53, "5", "%", kStd}, {"Digit6", 54, "6", "^", kStd},
  {"Digit7", 55, "7", "&", kStd}, {"Digit8", 56, "8", "*", kStd}, {"Digit9", 57, "9", "(", kStd},
  {"Digit0", 48, "0", ")", kStd},
  {"Minus", 189, "-", "_", kStd}, {"Equal", 187, "=", "+", kStd}, {"BracketLeft", 219, "[", "{", kStd},
  {"BracketRight", 221, "]", "}", kStd}, {"Backslash", 220, "\\", "|", kStd}, {"Semicolon", 186, ";", ":", kStd},
  {"Quote", 222, "'", "\"", kStd}, {"Backquote", 192, "`", "~", kStd}, {"Comma", 188, ",", "<", kStd},
  {"Period", 190, ".", ">", kStd}, {"Slash", 191, "/", "?", kStd}, {"IntlBackslash", 226, "\\", "|", kStd},
  {"Space", 32, " ", " ", kStd},
  // Functional keys (§3.1.2).
  {"Enter", 13, "Enter", "Enter", kStd}, {"Tab", 9, "Tab", "Tab", kStd}, {"Backspace", 8, "Backspace", "Backspace", kStd},
  {"Escape", 27, "Escape", "Escape", kStd}, {"CapsLock", 20, "CapsLock", "CapsLock", kStd},
  {"ShiftLeft", 16, "Shift", "Shift", kLeft}, {"ShiftRight", 16, "Shift", "Shift", kRight},
  {"ControlLeft", 17, "Control", "Control", kLeft}, {"ControlRight", 17, "Control", "Control", kRight},
  {"AltLeft", 18, "Alt", "Alt", kLeft}, {"AltRight", 18, "Alt", "Alt", kRight},
  {"MetaLeft", 91, "Meta", "Meta", kLeft}, {"MetaRight", 93, "Meta", "Meta", kRight},
  {"ContextMenu", 93, "ContextMenu", "ContextMenu", kStd}, {"Fn", 0, "Fn", "Fn", kStd},
  // Control pad and arrow pad (§3.2, §3.3).
  {"Insert", 45, "Insert", "Insert", kStd}, {"Delete", 46, "Delete", "Delete", kStd},
  {"Home", 36, "Home", "Home", kStd}, {"End", 35, "End", "End", kStd},
  {"PageUp", 33, "PageUp", "PageUp", kStd}, {"PageDown", 34, "PageDown", "PageDown", kStd},
  {"ArrowLeft", 37, "ArrowLeft", "ArrowLeft", kStd}, {"ArrowUp", 38, "ArrowUp", "ArrowUp", kStd},
  {"ArrowRight", 39, "ArrowRight", "ArrowRight", kStd}, {"ArrowDown", 40, "ArrowDown", "ArrowDown", kStd},
  {"PrintScreen", 44, "PrintScreen", "PrintScreen", kStd}, {"ScrollLock", 145, "ScrollLock", "ScrollLock", kStd},
  {"Pause", 19, "Pause", "Pause", kStd},
  // Numpad (§3.4); Chrome reports the NumLock-on values.
  {"NumLock", 144, "NumLock", "NumLock", kNumpad},
  {"Numpad0", 96, "0", "0", kNumpad}, {"Numpad1", 97, "1", "1", kNumpad}, {"Numpad2", 98, "2", "2", kNumpad},
  {"Numpad3", 99, "3", "3", kNumpad}, {"Numpad4", 100, "4", "4", kNumpad}, {"Numpad5", 101, "5", "5", kNumpad},
  {"Numpad6", 102, "6", "6", kNumpad}, {"Numpad7", 103, "7", "7", kNumpad}, {"Numpad8", 104, "8", "8", kNumpad},
  {"Numpad9", 105, "9", "9", kNumpad},
  {"NumpadAdd", 107, "+", "+", kNumpad}, {"NumpadSubtract", 109, "-", "-", kNumpad},
  {"NumpadMultiply", 106, "*", "*", kNumpad}, {"NumpadDivide", 111, "/", "/", kNumpad},
  {"NumpadDecimal", 110, ".", ".", kNumpad}, {"NumpadEnter", 13, "Enter", "Enter", kNumpad},
  {"NumpadEqual", 187, "=", "=", kNumpad},
  // Function keys (§3.5).
  {"F1", 112, "F1", "F1", kStd}, {"F2", 113, "F2", "F2", kStd}, {"F3", 114, "F3", "F3", kStd}, {"F4", 115, "F4", "F4", kStd},
  {"F5", 116, "F5", "F5", kStd}, {"F6", 117, "F6", "F6", kStd}, {"F7", 118, "F7", "F7", kStd}, {"F8", 119, "F8", "F8", kStd},
  {"F9", 120, "F9", "F9", kStd}, {"F10", 121, "F10", "F10", kStd}, {"F11", 122, "F11", "F11", kStd},
  {"F12", 123, "F12", "F12", kStd},
};
// clang-format on

bool equalsAscii(StringView a, const char* b) {
  size_t n = std::strlen(b);
  if (a.size() != n) return false;
  for (size_t i = 0; i < n; ++i)
    if (a[i] != static_cast<unsigned char>(b[i])) return false;
  return true;
}

}  // namespace

const KeyInfo* infoForCode(StringView code) {
  if (code.empty()) return nullptr;
  for (const KeyInfo& k : kKeys)
    if (equalsAscii(code, k.code)) return &k;
  return nullptr;
}

const KeyInfo* infoForKey(StringView key, bool* shifted) {
  if (key.empty()) return nullptr;
  // The main block before the numpad: "1" is Digit1, not Numpad1 (the order of kKeys).
  for (const KeyInfo& k : kKeys) {
    if (equalsAscii(key, k.key)) {
      if (shifted) *shifted = false;
      return &k;
    }
  }
  for (const KeyInfo& k : kKeys) {
    if (equalsAscii(key, k.shiftedKey)) {
      if (shifted) *shifted = true;
      return &k;
    }
  }
  return nullptr;
}

int legacyKeyCodeFor(StringView key, StringView code) {
  if (const KeyInfo* k = infoForCode(code)) return k->keyCode;
  if (key.size() == 1) {
    char16_t c = key[0];
    if (c >= u'a' && c <= u'z') return c - u'a' + 'A';
    if ((c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9')) return c;
  }
  if (const KeyInfo* k = infoForKey(key)) return k->keyCode;
  return 0;
}

unsigned locationFor(StringView code) {
  const KeyInfo* k = infoForCode(code);
  return k ? k->location : 0;
}

String keyForCode(StringView code, bool shift) {
  const KeyInfo* k = infoForCode(code);
  if (!k) return String("Unidentified");
  return String(shift ? k->shiftedKey : k->key);
}

bool isModifierKey(StringView key) {
  static const char* const kModifiers[] = {"Shift", "Control", "Alt", "Meta", "AltGraph", "CapsLock", "Fn", "FnLock",
                                           "Hyper", "NumLock", "ScrollLock", "Super", "Symbol", "SymbolLock"};
  for (const char* m : kModifiers)
    if (equalsAscii(key, m)) return true;
  return false;
}

// UI Events key Values §2: a key attribute value is either a named key (more than one character, starting with an
// upper-case letter: "Enter", "F1") or the character string the key produces (one grapheme, possibly a surrogate pair).
bool isPrintableKey(StringView key) {
  if (key.empty()) return false;
  if (key.size() == 1) return key[0] >= 0x20 && key[0] != 0x7f;
  if (key.size() == 2 && key[0] >= 0xD800 && key[0] <= 0xDBFF && key[1] >= 0xDC00 && key[1] <= 0xDFFF) return true;
  for (char16_t c : key)
    if (!((c >= u'A' && c <= u'Z') || (c >= u'a' && c <= u'z') || (c >= u'0' && c <= u'9'))) return true;
  return false;
}

}  // namespace web::browser::keys
