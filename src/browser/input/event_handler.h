// Platform input to DOM events (docs/design/browser.md §7): Pointer Events 3 and UI Events from platform events (SDL in
// html_view, DOM events in html_web, synthetic events from html_render --input and the cpp_html_test hook).
//
//   * Mouse: hit testing through paint::hitTest; pointer and mouse boundary events (over/out/enter/leave, Blink's
//     BoundaryEventDispatcher), pointerdown/up/move before the compatibility mouse events, chorded buttons, click on the
//     nearest common ancestor, auxclick, dblclick, contextmenu, pointer capture (Pointer Events 3 §10), implicit frame
//     capture while a press that started in an iframe lasts, the hover and active chains, mouse focus, cursor.
//   * Wheel: WheelEvent, then ScrollManager::scrollByWheel unless cancelled.
//   * Keyboard: keydown, keypress (character keys and Enter), keyup with the platform's key/code and the legacy codes;
//     default actions (Tab navigation, Space/Enter activation, arrow/page/home/end scrolling, Escape close requests,
//     text insertion and editing keys through the Editor, select and radio-group arrows, access keys).
//   * Composition: compositionstart/update/end and the Editor's insertion of the committed text.
//   * User activation (HTML §6.4.3) and light dismiss of popovers and dialogs before trusted pointerdown/pointerup.
// Every frame has an EventHandler; the main frame's receives platform input and routes it into child frames.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "base/ref_counted.h"
#include "base/string.h"
#include "gfx/geometry.h"

namespace web {
class ExceptionState;
}
namespace web::dom {
class Document;
class Element;
class Event;
class EventTarget;
class Node;
}  // namespace web::dom

namespace web::browser {

class Frame;

enum Modifier : uint32_t { kModifierShift = 1, kModifierControl = 2, kModifierAlt = 4, kModifierMeta = 8 };

struct PlatformMouseEvent {
  enum Type : uint8_t { Move, Down, Up, Enter, Leave } type = Move;
  gfx::Point position;  // CSS px in the frame's viewport
  int button = 0;       // 0 main, 1 auxiliary, 2 secondary, 3 back, 4 forward (MouseEvent.button)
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
  int buttons = 0;  // addition: the buttons held during the wheel (MouseEvent.buttons)
};
struct PlatformKeyEvent {
  // RawDown is a keydown that produces no keypress even with text (CDP's rawKeyDown); Down with text is followed by
  // the keypress for that text (Chrome splits CDP's keyDown into RawKeyDown and Char).
  enum Type : uint8_t { Down, Up, Char, RawDown } type = Down;
  String key;   // KeyboardEvent.key
  String code;  // KeyboardEvent.code
  int legacyKeyCode = 0;
  String text;  // characters produced (Down with text, Char)
  bool repeat = false;
  bool isComposing = false;
  uint32_t modifiers = 0;
  unsigned location = 0;  // addition: KeyboardEvent.location
};
struct PlatformCompositionEvent {
  enum Type : uint8_t { Start, Update, End } type = Start;
  String data;
};

// Mouse text selection belongs to the Editor (browser-editing): it installs these hooks, which the EventHandler calls
// for the default action of an uncancelled mousedown, the moves while the button is held, and the mouseup.
class MouseSelectionHooks {
 public:
  virtual ~MouseSelectionHooks() = default;
  virtual void mousePressed(Frame&, dom::Node* target, gfx::Point position, int clickCount, uint32_t modifiers) = 0;
  virtual void mouseDragged(Frame&, gfx::Point position) = 0;
  virtual void mouseReleased(Frame&, gfx::Point position) = 0;
};

class EventHandler {
 public:
  explicit EventHandler(Frame& frame);
  ~EventHandler();
  EventHandler(const EventHandler&) = delete;
  EventHandler& operator=(const EventHandler&) = delete;

  // Each returns whether the page consumed the event (a listener cancelled it or a default action ran).
  bool handleMouse(const PlatformMouseEvent&);
  bool handleWheel(const PlatformWheelEvent&);
  // A wheel the compositor already scrolled by (docs/design/compositor.md §5): the event is dispatched as not cancelable,
  // as Chrome sends a wheel to the main thread when every listener on its path is passive, and nothing scrolls here.
  void dispatchCompositorWheel(const PlatformWheelEvent&);
  bool handleKey(const PlatformKeyEvent&);
  bool handleComposition(const PlatformCompositionEvent&);
  // Hover after layout or scrolling moved content under a still mouse (Blink's fake mouse move): boundary events and
  // the hover chain only, from a task (never inside the lifecycle).
  // Content scrolled under a still mouse: Blink moves the hover state with a fake mouse move once scrolling pauses (100 ms
  // after the last scroll), not on every scroll frame, so a scroll restyles and repaints nothing by itself.
  void updateHoverAfterScroll();
  void updateHoverAfterLayout();
  // Addition: the hover update updateHoverAfterLayout asked for, run by the next rendering update (§8.4 step 3).
  void runPendingHoverUpdate();

  Frame& frame() const { return frame_; }

  // --- additions (browser-input-focus) ---------------------------------------------------------------------------------
  // The document went away (navigation or detach): pointer state, capture and pending tasks are dropped.
  void documentDetached();
  // Pointer Events 3 §10.1 (Element.setPointerCapture / releasePointerCapture / hasPointerCapture).
  void setPointerCapture(dom::Element&, int pointerId, ExceptionState&);
  void releasePointerCapture(dom::Element&, int pointerId, ExceptionState&);
  bool hasPointerCapture(const dom::Element&, int pointerId) const;
  bool isMousePressed() const { return buttons_ != 0; }
  gfx::Point lastMousePosition() const { return lastMousePosition_; }
  dom::Element* elementUnderMouse() const;
  static void setMouseSelectionHooks(MouseSelectionHooks*);
  static constexpr int kMousePointerId = 1;

 private:
  bool handleWheelInternal(const PlatformWheelEvent&, bool scrolledByCompositor);
  // Mouse
  bool dispatchMouseInFrame(const PlatformMouseEvent&, RefPtr<dom::Element> target);
  void leaveFrame(const PlatformMouseEvent&);
  void leaveSubframe(const PlatformMouseEvent&);  // the child frame the mouse was in loses it
  void updateBoundary(dom::Element* newTarget, const PlatformMouseEvent&, int pointerButton);
  RefPtr<dom::Element> hitTest(gfx::Point position, Frame** childFrame, gfx::Point* childPosition);
  bool dispatchPointerEvent(const char* type, dom::Element& target, const PlatformMouseEvent&, int button, int buttons,
                            bool cancelable, dom::Element* related = nullptr);
  bool dispatchMouseEvent(const char* type, dom::EventTarget& target, const PlatformMouseEvent&, int button, int buttons,
                          int detail, bool cancelable, dom::EventTarget* related = nullptr, bool pointerEvent = false);
  void processPendingPointerCapture(const PlatformMouseEvent&);
  dom::Element* captureTarget() const;
  void dispatchClick(dom::Element& releaseTarget, const PlatformMouseEvent&);
  void updateCursor(dom::Element* target);
  void focusLabeledControl(dom::Element& clicked);
  void beforeTrustedPointerEvent(dom::Event& event, bool down);
  void notifyUserActivation();
  // Keyboard
  RefPtr<dom::Element> keyboardTarget();
  bool dispatchKeyEvent(const char* type, dom::EventTarget& target, const PlatformKeyEvent&, unsigned keyCode,
                        unsigned charCode, const String& key);
  bool keydownDefault(const PlatformKeyEvent&, dom::Element* target);
  bool keypressDefault(const PlatformKeyEvent&, dom::Element* target, const String& text);
  bool keyupDefault(const PlatformKeyEvent&, dom::Element* target);
  bool handleAccessKey(const PlatformKeyEvent&);
  bool arrowInSelect(const PlatformKeyEvent&, dom::Element& target);
  bool arrowInRadioGroup(const PlatformKeyEvent&, dom::Element& target);
  void simulatedClick(dom::Element& target);

  Frame& frame_;
  gfx::Point lastMousePosition_;
  bool mouseInside_ = false, hasMousePosition_ = false;
  int buttons_ = 0;  // the buttons held, as the last event reported them
  RefPtr<dom::Element> elementUnderMouse_;   // the last target of boundary events in this frame
  std::vector<RefPtr<dom::Element>> elementUnderMouseChain_;  // its flat-tree ancestors when it became the target
  Frame* subframeUnderMouse_ = nullptr;      // the child frame the mouse was last routed into
  Frame* capturingSubframe_ = nullptr;       // a press began in this child frame: it gets the mouse until release
  RefPtr<dom::Element> mousePressTarget_;    // the pointerdown/mousedown target (click synthesis)
  int mousePressButton_ = -1;
  int clickCount_ = 0;                       // the click count of that press (mouseup detail, click)
  bool preventMouseEvents_ = false;          // a cancelled pointerdown suppresses mouse events until all buttons are up
  bool selecting_ = false;                   // the selection hooks saw a press
  RefPtr<dom::Element> pendingCapture_, capture_;  // Pointer Events 3: the pending and the active capture target override
  RefPtr<dom::Element> spaceActivationTarget_;     // keydown Space set :active on it; keyup clicks it
  bool fakeMoveQueued_ = false;
  uint64_t hoverAfterScrollTimer_ = 0;  // the deferred hover update (an EventLoop TimerId) , re-armed by each scroll
  bool composing_ = false;
  bool suppressKeypress_ = false;  // the keydown default handled the key (no keypress follows)
  String lastCursor_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace web::browser
