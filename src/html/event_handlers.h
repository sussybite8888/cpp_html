// Event handler IDL attributes and content attributes (HTML §8.1.8.1 "Event handlers", §8.1.8.2 "Event handlers on
// elements, Document objects, and Window objects").
//
// An event handler is a named slot of an event target holding a callable (or null). Setting it to a non-null value
// "activates" it: one listener is added to the target, at that moment, and later value changes do not move it
// (docs: the handler occupies the position where it was first set). Setting null "deactivates" it: the listener is
// removed. EventHandlerMap implements that for any EventTarget; HTMLElement, SVG and MathML elements, Document and the
// Window-reflecting body/frameset handlers use it.
#pragma once

#include <map>

#include "base/atomic_string.h"
#include "dom/event_target.h"

namespace web::dom {
class Document;
class Element;
struct AttributeModification;
}  // namespace web::dom

namespace web::html {

// HTML §8.1.8.2: the GlobalEventHandlers (html.idl) of the EventHandler / OnErrorEventHandler types, and the
// WindowEventHandlers. X(name) is the event type; the IDL attribute is on<name>.
#define HTML_GLOBAL_EVENT_HANDLERS(X)                                                                                  \
  X(abort) X(auxclick) X(beforeinput) X(beforematch) X(beforetoggle) X(blur) X(cancel) X(canplay) X(canplaythrough)    \
  X(change) X(click) X(close) X(command) X(contextlost) X(contextmenu) X(contextrestored) X(copy) X(cuechange) X(cut)  \
  X(dblclick) X(drag) X(dragend) X(dragenter) X(dragleave) X(dragover) X(dragstart) X(drop) X(durationchange)          \
  X(emptied) X(ended) X(error) X(focus) X(formdata) X(input) X(invalid) X(keydown) X(keypress) X(keyup) X(load)        \
  X(loadeddata) X(loadedmetadata) X(loadstart) X(mousedown) X(mouseenter) X(mouseleave) X(mousemove) X(mouseout)      \
  X(mouseover) X(mouseup) X(paste) X(pause) X(play) X(playing) X(progress) X(ratechange) X(reset) X(resize)           \
  X(scroll) X(scrollend) X(securitypolicyviolation) X(seeked) X(seeking) X(select) X(slotchange) X(stalled)           \
  X(submit) X(suspend) X(timeupdate) X(toggle) X(volumechange) X(waiting) X(webkitanimationend)                       \
  X(webkitanimationiteration) X(webkitanimationstart) X(webkittransitionend) X(wheel)

#define HTML_WINDOW_EVENT_HANDLERS(X)                                                                                  \
  X(afterprint) X(beforeprint) X(beforeunload) X(hashchange) X(languagechange) X(message) X(messageerror) X(offline)   \
  X(online) X(pagehide) X(pagereveal) X(pageshow) X(pageswap) X(popstate) X(rejectionhandled) X(storage)              \
  X(unhandledrejection) X(unload)

// GlobalEventHandlers partials of other specifications that Chrome exposes: Pointer Events, Touch Events, CSS
// Animations/Transitions and the Selection API.
#define HTML_EXTRA_GLOBAL_EVENT_HANDLERS(X)                                                                            \
  X(pointerover) X(pointerenter) X(pointerdown) X(pointermove) X(pointerrawupdate) X(pointerup) X(pointercancel)       \
  X(pointerout) X(pointerleave) X(gotpointercapture) X(lostpointercapture) X(touchstart) X(touchend) X(touchmove)     \
  X(touchcancel) X(animationstart) X(animationiteration) X(animationend) X(animationcancel) X(transitionrun)           \
  X(transitionstart) X(transitionend) X(transitioncancel) X(selectstart) X(selectionchange)

// Declares `dom::EventListener* on<name>()` and `void setOn<name>(RefPtr<dom::EventListener>)` in a class that has
// attributeEventHandler / setAttributeEventHandler (the generated bindings call exactly these names).
#define HTML_DECLARE_EVENT_HANDLER_ACCESSOR(name)                                                                      \
  dom::EventListener* on##name() { return attributeEventHandler(AtomicString(#name)); }                                \
  void setOn##name(RefPtr<dom::EventListener> listener) { setAttributeEventHandler(AtomicString(#name), std::move(listener)); }

// The event types that have an event handler content attribute on HTML elements (global and, for body/frameset,
// window event handlers), without the "on" prefix.
bool isGlobalEventHandlerType(const AtomicString& type);
bool isWindowEventHandlerType(const AtomicString& type);
// HTML §8.1.8.2 "Window-reflecting body element event handler set": body/frameset handlers of these types are the
// Window's: onblur, onerror, onfocus, onload, onresize, onscroll and every WindowEventHandlers member.
bool isWindowReflectingHandlerType(const AtomicString& type);

class EventHandlerMap {
 public:
  EventHandlerMap();
  ~EventHandlerMap();
  EventHandlerMap(const EventHandlerMap&) = delete;
  EventHandlerMap& operator=(const EventHandlerMap&) = delete;
  // "The current value of the event handler": the callable listener, or null.
  dom::EventListener* get(const AtomicString& type) const;
  // Sets the value. `target` is where the activation listener is added or removed (null: only stored).
  void set(dom::EventTarget* target, const AtomicString& type, RefPtr<dom::EventListener> value);
  void trace(JSTracer& tracer) const;

 private:
  class Slot;
  std::map<AtomicString, RefPtr<Slot>> slots_;
};

// The handlers shared by the Window and the body/frameset elements of `document` (installed on its window event
// target). browser::Window's own on<event> accessors read and write this map (contract request).
EventHandlerMap& windowEventHandlers(dom::Document& document);

// HTML §8.1.8.1 "event handler content attributes": the attribute-change steps for `on<type>`. A new non-null value
// sets an uncompiled handler (ScriptHost::createAttributeEventHandler) when scripting is enabled; removal sets null.
// Returns true when `mod` was an event handler content attribute of `element`.
bool processEventHandlerContentAttribute(dom::Element& element, const dom::AttributeModification& mod,
                                         const std::function<void(const AtomicString&, RefPtr<dom::EventListener>)>& set);

}  // namespace web::html
