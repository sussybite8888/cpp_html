// SDL2 events to the platform input structs of the EventHandler (docs/design/browser.md §7-§8): keys from scancodes (the
// `code` of UI Events) and keycodes (the layout's `key`), buttons, wheel (lines versus pixels), IME composition, modifiers
// and the CSS cursor to an SDL system cursor. Pure functions over SDL's event structs, so they are tested without a window.
#pragma once

#include <SDL.h>

#include <cstdint>

#include "base/string.h"
#include "browser/input/event_handler.h"

namespace web::browser::sdlinput {

// Modifier bits of an SDL key modifier state (SDL_Keymod) as Modifier bits.
uint32_t modifiersFrom(uint16_t sdlMod);
// True for Command on macOS and Control elsewhere: the modifier of browser shortcuts and editing commands.
bool hasPrimaryModifier(uint16_t sdlMod);
// KeyboardEvent.code of a scancode on the US layout (UI Events code Values); null for scancodes with no code.
const char* codeForScancode(SDL_Scancode);

// SDL_KEYDOWN / SDL_KEYUP. The key is the layout's value (the keycode when printable, the table's name otherwise); a key
// that will also produce SDL_TEXTINPUT is a RawDown (its keypress comes with the text), Enter is a Down with "\r", every
// other key is a plain Down (no keypress); a printable key held with Control or Command produces no text.
PlatformKeyEvent keyEvent(const SDL_KeyboardEvent&);
// SDL_TEXTINPUT: the character event of `utf8`, carrying the code and legacy code of the key that came before it.
PlatformKeyEvent textEvent(const char* utf8, const PlatformKeyEvent* precedingKey, uint32_t modifiers);
// Whether the key value is a character the key types (as opposed to a named key).
bool typesCharacter(const PlatformKeyEvent&);

// MouseEvent.button / MouseEvent.buttons for SDL's button numbers and button state mask.
int pointerButton(uint8_t sdlButton);
int buttonBit(uint8_t sdlButton);
int buttonsFrom(uint32_t sdlButtonState);

// SDL reports wheel deltas in lines for a wheel (whole numbers) and in scaled pixels for a trackpad (fractional) without saying
// which. Cocoa scales a trackpad's pixel deltas by 0.1 (sdl2-compat and SDL2 alike), so a precise delta is multiplied by
// kPreciseScale to get CSS pixels.
class WheelMapper {
 public:
  static constexpr double kPreciseScale = 10;
  // Pixels or lines (PlatformWheelEvent::precise) with the DOM's sign (positive deltaY scrolls down).
  PlatformWheelEvent map(const SDL_MouseWheelEvent&, gfx::Point position, int buttons, uint32_t modifiers, double nowSeconds);
};

// CSS UI 4 §5.1 cursor keywords. `hidden` is `none`.
struct CursorChoice {
  SDL_SystemCursor cursor = SDL_SYSTEM_CURSOR_ARROW;
  bool hidden = false;
};
CursorChoice cursorFor(StringView keyword);

// UTF-8 of an SDL text event as UTF-16 (invalid sequences become U+FFFD).
String stringFromUtf8(const char* utf8);

}  // namespace web::browser::sdlinput
