// Platform input to DOM events (docs/design/browser.md §7): Pointer Events 3 and UI Events from platform events
// (SDL in html_view, DOM events in html_web, synthetic events from html_render --input), hit testing through
// paint::hitTest, hover/active chains, click synthesis and default actions. Owner after wave 0:
// browser-input-focus. Wave 0: the event types are declared; EventHandler consumes nothing (returns false).
#pragma once

#include <cstdint>

#include "base/string.h"
#include "gfx/geometry.h"

namespace web::browser {

class Frame;

enum Modifier : uint32_t { kModifierShift = 1, kModifierControl = 2, kModifierAlt = 4, kModifierMeta = 8 };

struct PlatformMouseEvent {
  enum Type : uint8_t { Move, Down, Up, Enter, Leave } type = Move;
  gfx::Point position;  // CSS px in the frame's viewport
  int button = 0;       // 0 main, 1 auxiliary, 2 secondary (MouseEvent.button)
  int buttons = 0;      // bit set (MouseEvent.buttons)
  int clickCount = 0;
  uint32_t modifiers = 0;
  double timeStamp = 0;
};
struct PlatformWheelEvent {
  gfx::Point position;
  double deltaX = 0, deltaY = 0;
  bool precise = false;  // pixel deltas (trackpad) versus lines
  uint32_t modifiers = 0;
};
struct PlatformKeyEvent {
  enum Type : uint8_t { Down, Up, Char } type = Down;
  String key;   // KeyboardEvent.key
  String code;  // KeyboardEvent.code
  int legacyKeyCode = 0;
  String text;  // characters produced (Char events)
  bool repeat = false;
  bool isComposing = false;
  uint32_t modifiers = 0;
};
struct PlatformCompositionEvent {
  enum Type : uint8_t { Start, Update, End } type = Start;
  String data;
};

class EventHandler {
 public:
  explicit EventHandler(Frame& frame) : frame_(frame) {}
  bool handleMouse(const PlatformMouseEvent&);
  bool handleWheel(const PlatformWheelEvent&);
  bool handleKey(const PlatformKeyEvent&);
  bool handleComposition(const PlatformCompositionEvent&);
  void updateHoverAfterLayout();  // hover state after layout/scroll changes (a fake mouse move)

  Frame& frame() const { return frame_; }

 private:
  Frame& frame_;
  gfx::Point lastMousePosition_;
};

}  // namespace web::browser
