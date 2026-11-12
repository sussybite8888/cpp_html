// SDL2 input mapping. See sdl_input.h.
#include "browser/interactive/sdl_input.h"

#include <cmath>
#include <cstring>

#include "browser/input/key_tables.h"

namespace web::browser::sdlinput {

uint32_t modifiersFrom(uint16_t mod) {
  uint32_t m = 0;
  if (mod & KMOD_SHIFT) m |= kModifierShift;
  if (mod & KMOD_CTRL) m |= kModifierControl;
  if (mod & KMOD_ALT) m |= kModifierAlt;
  if (mod & KMOD_GUI) m |= kModifierMeta;
  return m;
}

bool hasPrimaryModifier(uint16_t mod) {
#ifdef __APPLE__
  return (mod & KMOD_GUI) != 0;
#else
  return (mod & KMOD_CTRL) != 0;
#endif
}

const char* codeForScancode(SDL_Scancode sc) {
  static const char* const kLetters[26] = {"KeyA", "KeyB", "KeyC", "KeyD", "KeyE", "KeyF", "KeyG", "KeyH", "KeyI",
                                           "KeyJ", "KeyK", "KeyL", "KeyM", "KeyN", "KeyO", "KeyP", "KeyQ", "KeyR",
                                           "KeyS", "KeyT", "KeyU", "KeyV", "KeyW", "KeyX", "KeyY", "KeyZ"};
  static const char* const kDigits[10] = {"Digit1", "Digit2", "Digit3", "Digit4", "Digit5",
                                          "Digit6", "Digit7", "Digit8", "Digit9", "Digit0"};
  static const char* const kFunction[24] = {"F1",  "F2",  "F3",  "F4",  "F5",  "F6",  "F7",  "F8",  "F9",  "F10", "F11", "F12",
                                            "F13", "F14", "F15", "F16", "F17", "F18", "F19", "F20", "F21", "F22", "F23", "F24"};
  static const char* const kPad[10] = {"Numpad1", "Numpad2", "Numpad3", "Numpad4", "Numpad5",
                                       "Numpad6", "Numpad7", "Numpad8", "Numpad9", "Numpad0"};
  const int s = static_cast<int>(sc);
  if (s >= SDL_SCANCODE_A && s <= SDL_SCANCODE_Z) return kLetters[s - SDL_SCANCODE_A];
  if (s >= SDL_SCANCODE_1 && s <= SDL_SCANCODE_0) return kDigits[s - SDL_SCANCODE_1];
  if (s >= SDL_SCANCODE_F1 && s <= SDL_SCANCODE_F12) return kFunction[s - SDL_SCANCODE_F1];
  if (s >= SDL_SCANCODE_F13 && s <= SDL_SCANCODE_F24) return kFunction[12 + s - SDL_SCANCODE_F13];
  if (s >= SDL_SCANCODE_KP_1 && s <= SDL_SCANCODE_KP_0) return kPad[s - SDL_SCANCODE_KP_1];
  switch (sc) {
    case SDL_SCANCODE_RETURN: return "Enter";
    case SDL_SCANCODE_ESCAPE: return "Escape";
    case SDL_SCANCODE_BACKSPACE: return "Backspace";
    case SDL_SCANCODE_TAB: return "Tab";
    case SDL_SCANCODE_SPACE: return "Space";
    case SDL_SCANCODE_MINUS: return "Minus";
    case SDL_SCANCODE_EQUALS: return "Equal";
    case SDL_SCANCODE_LEFTBRACKET: return "BracketLeft";
    case SDL_SCANCODE_RIGHTBRACKET: return "BracketRight";
    case SDL_SCANCODE_BACKSLASH:
    case SDL_SCANCODE_NONUSHASH: return "Backslash";
    case SDL_SCANCODE_SEMICOLON: return "Semicolon";
    case SDL_SCANCODE_APOSTROPHE: return "Quote";
    case SDL_SCANCODE_GRAVE: return "Backquote";
    case SDL_SCANCODE_COMMA: return "Comma";
    case SDL_SCANCODE_PERIOD: return "Period";
    case SDL_SCANCODE_SLASH: return "Slash";
    case SDL_SCANCODE_NONUSBACKSLASH: return "IntlBackslash";
    case SDL_SCANCODE_CAPSLOCK: return "CapsLock";
    case SDL_SCANCODE_PRINTSCREEN: return "PrintScreen";
    case SDL_SCANCODE_SCROLLLOCK: return "ScrollLock";
    case SDL_SCANCODE_PAUSE: return "Pause";
    case SDL_SCANCODE_INSERT: return "Insert";
    case SDL_SCANCODE_HOME: return "Home";
    case SDL_SCANCODE_PAGEUP: return "PageUp";
    case SDL_SCANCODE_DELETE: return "Delete";
    case SDL_SCANCODE_END: return "End";
    case SDL_SCANCODE_PAGEDOWN: return "PageDown";
    case SDL_SCANCODE_RIGHT: return "ArrowRight";
    case SDL_SCANCODE_LEFT: return "ArrowLeft";
    case SDL_SCANCODE_DOWN: return "ArrowDown";
    case SDL_SCANCODE_UP: return "ArrowUp";
    case SDL_SCANCODE_NUMLOCKCLEAR: return "NumLock";
    case SDL_SCANCODE_KP_DIVIDE: return "NumpadDivide";
    case SDL_SCANCODE_KP_MULTIPLY: return "NumpadMultiply";
    case SDL_SCANCODE_KP_MINUS: return "NumpadSubtract";
    case SDL_SCANCODE_KP_PLUS: return "NumpadAdd";
    case SDL_SCANCODE_KP_ENTER: return "NumpadEnter";
    case SDL_SCANCODE_KP_PERIOD: return "NumpadDecimal";
    case SDL_SCANCODE_KP_EQUALS: return "NumpadEqual";
    case SDL_SCANCODE_APPLICATION: return "ContextMenu";
    case SDL_SCANCODE_LCTRL: return "ControlLeft";
    case SDL_SCANCODE_LSHIFT: return "ShiftLeft";
    case SDL_SCANCODE_LALT: return "AltLeft";
    case SDL_SCANCODE_LGUI: return "MetaLeft";
    case SDL_SCANCODE_RCTRL: return "ControlRight";
    case SDL_SCANCODE_RSHIFT: return "ShiftRight";
    case SDL_SCANCODE_RALT: return "AltRight";
    case SDL_SCANCODE_RGUI: return "MetaRight";
    default: return nullptr;
  }
}

String stringFromUtf8(const char* utf8) { return utf8 ? String::fromUtf8(std::string(utf8)) : String::emptyString(); }

namespace {

String stringFromCodePoint(uint32_t cp) {
  std::u16string s;
  if (cp >= 0x10000) {
    cp -= 0x10000;
    s.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
    s.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
  } else {
    s.push_back(static_cast<char16_t>(cp));
  }
  return String(StringView(s.data(), s.size()));
}

// The key value: the layout's character when the keycode is one, else the US table's name for the code.
String keyValue(const SDL_Keysym& k, const char* code, uint32_t modifiers) {
  const keys::KeyInfo* info = code ? keys::infoForCode(String(code).view()) : nullptr;
  const bool shift = modifiers & kModifierShift;
  const uint32_t sym = static_cast<uint32_t>(k.sym);
  if (sym >= 'a' && sym <= 'z') {
    const bool upper = shift != ((k.mod & KMOD_CAPS) != 0);
    return stringFromCodePoint(upper ? sym - 'a' + 'A' : sym);
  }
  if (sym >= 0x20 && sym < 0x7f) {
    // The US layout shifts digits and punctuation as the table says; another layout's shifted symbol is unknown here.
    if (shift && info && static_cast<uint32_t>(static_cast<unsigned char>(info->key[0])) == sym && info->key[1] == 0)
      return String(info->shiftedKey);
    return stringFromCodePoint(sym);
  }
  if (sym >= 0x80 && sym < 0x110000 && !(sym & SDLK_SCANCODE_MASK)) return stringFromCodePoint(sym);
  if (info) return String(shift ? info->shiftedKey : info->key);
  return code ? String(code) : String("Unidentified");  // F13 to F24: the key is named as the code
}

}  // namespace

bool typesCharacter(const PlatformKeyEvent& e) {
  if (e.key.isEmpty() || !keys::isPrintableKey(e.key.view())) return false;
  return !keys::isModifierKey(e.key.view());
}

PlatformKeyEvent keyEvent(const SDL_KeyboardEvent& e) {
  PlatformKeyEvent out;
  const char* code = codeForScancode(e.keysym.scancode);
  out.modifiers = modifiersFrom(e.keysym.mod);
  out.code = code ? String(code) : String::emptyString();
  out.key = keyValue(e.keysym, code, out.modifiers);
  out.legacyKeyCode = keys::legacyKeyCodeFor(out.key.view(), out.code.view());
  if (out.legacyKeyCode == 0 && e.keysym.scancode >= SDL_SCANCODE_F13 && e.keysym.scancode <= SDL_SCANCODE_F24)
    out.legacyKeyCode = 124 + (e.keysym.scancode - SDL_SCANCODE_F13);  // VK_F13 to VK_F24
  out.location = keys::locationFor(out.code.view());
  out.repeat = e.repeat != 0;
  if (e.type == SDL_KEYUP) {
    out.type = PlatformKeyEvent::Up;
    return out;
  }
  const bool command = out.modifiers & (kModifierControl | kModifierMeta);
  if (out.key == "Enter") {
    out.type = PlatformKeyEvent::Down;
    out.text = String("\r");
  } else if (typesCharacter(out) && !command) {
    out.type = PlatformKeyEvent::RawDown;  // SDL_TEXTINPUT follows with the text
  } else {
    out.type = PlatformKeyEvent::Down;
  }
  return out;
}

PlatformKeyEvent textEvent(const char* utf8, const PlatformKeyEvent* preceding, uint32_t modifiers) {
  PlatformKeyEvent out;
  out.type = PlatformKeyEvent::Char;
  out.text = stringFromUtf8(utf8);
  out.key = out.text;
  out.modifiers = modifiers;
  if (preceding) {
    out.code = preceding->code;
    out.legacyKeyCode = preceding->legacyKeyCode;
    out.location = preceding->location;
    out.repeat = preceding->repeat;
  }
  return out;
}

int pointerButton(uint8_t b) {
  switch (b) {
    case SDL_BUTTON_LEFT: return 0;
    case SDL_BUTTON_MIDDLE: return 1;
    case SDL_BUTTON_RIGHT: return 2;
    case SDL_BUTTON_X1: return 3;
    case SDL_BUTTON_X2: return 4;
    default: return 0;
  }
}

int buttonBit(uint8_t b) {
  switch (b) {
    case SDL_BUTTON_LEFT: return 1;
    case SDL_BUTTON_RIGHT: return 2;
    case SDL_BUTTON_MIDDLE: return 4;
    case SDL_BUTTON_X1: return 8;
    case SDL_BUTTON_X2: return 16;
    default: return 0;
  }
}

int buttonsFrom(uint32_t state) {
  int out = 0;
  for (uint8_t b : {SDL_BUTTON_LEFT, SDL_BUTTON_MIDDLE, SDL_BUTTON_RIGHT, SDL_BUTTON_X1, SDL_BUTTON_X2})
    if (state & SDL_BUTTON(b)) out |= buttonBit(b);
  return out;
}

PlatformWheelEvent WheelMapper::map(const SDL_MouseWheelEvent& e, gfx::Point position, int buttons, uint32_t modifiers, double) {
  double dx = e.preciseX, dy = e.preciseY;
  if (!std::isfinite(dx)) dx = 0;
  if (!std::isfinite(dy)) dy = 0;
  // SDL's wheel path (non-precise) always yields whole numbers, rounded away from zero: those are lines, however fast they
  // come. A trackpad's pixel deltas arrive scaled by SDL (0.1 on Cocoa), so they are fractional unless they happen to land on a
  // whole number; those few are indistinguishable from a notch and count as lines.
  auto fractional = [](double v) { return std::fabs(v - std::round(v)) > 0.001; };
  const bool precise = fractional(dx) || fractional(dy);
  PlatformWheelEvent out;
  out.position = position;
  const double scale = precise ? kPreciseScale : 1.0;
  out.deltaX = dx * scale;  // SDL: positive x is right, as the DOM
  out.deltaY = -dy * scale;  // SDL: positive y is away from the user (up); the DOM's positive deltaY scrolls down
  out.precise = precise;
  out.modifiers = modifiers;
  out.buttons = buttons;
  return out;
}

CursorChoice cursorFor(StringView keyword) {
  struct Entry {
    const char* name;
    SDL_SystemCursor cursor;
  };
  static const Entry kTable[] = {
      {"pointer", SDL_SYSTEM_CURSOR_HAND},         {"grab", SDL_SYSTEM_CURSOR_HAND},          {"grabbing", SDL_SYSTEM_CURSOR_HAND},
      {"text", SDL_SYSTEM_CURSOR_IBEAM},           {"vertical-text", SDL_SYSTEM_CURSOR_IBEAM}, {"wait", SDL_SYSTEM_CURSOR_WAIT},
      {"progress", SDL_SYSTEM_CURSOR_WAITARROW},   {"crosshair", SDL_SYSTEM_CURSOR_CROSSHAIR}, {"cell", SDL_SYSTEM_CURSOR_CROSSHAIR},
      {"move", SDL_SYSTEM_CURSOR_SIZEALL},         {"all-scroll", SDL_SYSTEM_CURSOR_SIZEALL}, {"not-allowed", SDL_SYSTEM_CURSOR_NO},
      {"no-drop", SDL_SYSTEM_CURSOR_NO},           {"e-resize", SDL_SYSTEM_CURSOR_SIZEWE},    {"w-resize", SDL_SYSTEM_CURSOR_SIZEWE},
      {"ew-resize", SDL_SYSTEM_CURSOR_SIZEWE},     {"col-resize", SDL_SYSTEM_CURSOR_SIZEWE},  {"n-resize", SDL_SYSTEM_CURSOR_SIZENS},
      {"s-resize", SDL_SYSTEM_CURSOR_SIZENS},      {"ns-resize", SDL_SYSTEM_CURSOR_SIZENS},   {"row-resize", SDL_SYSTEM_CURSOR_SIZENS},
      {"ne-resize", SDL_SYSTEM_CURSOR_SIZENESW},   {"sw-resize", SDL_SYSTEM_CURSOR_SIZENESW}, {"nesw-resize", SDL_SYSTEM_CURSOR_SIZENESW},
      {"nw-resize", SDL_SYSTEM_CURSOR_SIZENWSE},   {"se-resize", SDL_SYSTEM_CURSOR_SIZENWSE}, {"nwse-resize", SDL_SYSTEM_CURSOR_SIZENWSE},
  };
  CursorChoice choice;
  if (keyword.size() == 4 && keyword[0] == 'n' && keyword[1] == 'o' && keyword[2] == 'n' && keyword[3] == 'e') {
    choice.hidden = true;
    return choice;
  }
  for (const Entry& e : kTable)
    if (keyword.size() == std::strlen(e.name)) {
      bool same = true;
      for (size_t i = 0; i < keyword.size() && same; ++i) same = keyword[i] == static_cast<unsigned char>(e.name[i]);
      if (same) {
        choice.cursor = e.cursor;
        return choice;
      }
    }
  return choice;  // default, auto (resolved by the window), help, context-menu, alias, copy, zoom-*, none of which SDL has
}

}  // namespace web::browser::sdlinput
