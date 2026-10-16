// UI event classes (UI Events, HTML §8.1.8).
// Owner: dom-event-interfaces (split verbatim from src/dom/dom_stubs.cpp by w0-existing).
#include <algorithm>
#include "base/string_utils.h"
#include "dom/abort_controller.h"
#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/custom_elements.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/events/ui_events.h"
#include "dom/mutation_observer.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "dom/traversal_api.h"
#include "generated/dom/attribute_names.h"

namespace web::dom {

// --- UI events --------------------------------------------------------------------------------------------

namespace {
MouseEvent::OffsetResolver g_offsetResolver = nullptr;
}

void UIEvent::initUIEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, int detail) {
  initEvent(type, bubbles, cancelable);
  view_ = view;
  detail_ = detail;
}

MouseEvent::MouseEvent(const AtomicString& type, const Init& init)
    : UIEvent(type, init), screenX_(init.screenX), screenY_(init.screenY), clientX_(init.clientX), clientY_(init.clientY),
      movementX_(init.movementX), movementY_(init.movementY), mods_(init), button_(init.button), buttons_(init.buttons),
      relatedTarget_(init.relatedTarget) {}

double MouseEvent::pageX() const { return clientX_ + pageOffsetX_; }
double MouseEvent::pageY() const { return clientY_ + pageOffsetY_; }
double MouseEvent::offsetX() const { return g_offsetResolver ? g_offsetResolver(*this).first : pageX(); }
double MouseEvent::offsetY() const { return g_offsetResolver ? g_offsetResolver(*this).second : pageY(); }
void MouseEvent::setOffsetResolver(OffsetResolver r) { g_offsetResolver = r; }

bool MouseEvent::getModifierState(const String& key) const {
  if (key == "Control") return mods_.ctrlKey;
  if (key == "Shift") return mods_.shiftKey;
  if (key == "Alt") return mods_.altKey;
  if (key == "Meta") return mods_.metaKey;
  if (key == "AltGraph") return mods_.modifierAltGraph;
  if (key == "CapsLock") return mods_.modifierCapsLock;
  if (key == "Fn") return mods_.modifierFn;
  if (key == "NumLock") return mods_.modifierNumLock;
  return false;
}

void MouseEvent::initMouseEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, int detail, double sx, double sy,
                                double cx, double cy, bool ctrl, bool alt, bool shift, bool meta, short button, EventTarget* related) {
  initUIEvent(type, bubbles, cancelable, view, detail);
  screenX_ = sx;
  screenY_ = sy;
  clientX_ = cx;
  clientY_ = cy;
  mods_.ctrlKey = ctrl;
  mods_.altKey = alt;
  mods_.shiftKey = shift;
  mods_.metaKey = meta;
  button_ = button;
  relatedTarget_ = related;
}

void MouseEvent::traceJS(JSTracer& tracer) const { UIEvent::traceJS(tracer); }

PointerEvent::PointerEvent(const AtomicString& type, const Init& init) : MouseEvent(type, init), init_(init) {}

bool KeyboardEvent::getModifierState(const String& key) const {
  if (key == "Control") return init_.ctrlKey;
  if (key == "Shift") return init_.shiftKey;
  if (key == "Alt") return init_.altKey;
  if (key == "Meta") return init_.metaKey;
  return false;
}

void KeyboardEvent::initKeyboardEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, const String& key,
                                      unsigned location, bool ctrl, bool alt, bool shift, bool meta) {
  initUIEvent(type, bubbles, cancelable, view, 0);
  init_.key = key;
  init_.location = location;
  init_.ctrlKey = ctrl;
  init_.altKey = alt;
  init_.shiftKey = shift;
  init_.metaKey = meta;
}

void InputEvent::traceJS(JSTracer& tracer) const {
  UIEvent::traceJS(tracer);
  tracer.trace(init_.dataTransfer);
}

void ErrorEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(init_.error);
}

void PopStateEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(state_);
}

MessageEvent::MessageEvent(const AtomicString& type, const Init& init)
    : Event(type, init), data_(init.data), origin_(init.origin), lastEventId_(init.lastEventId), source_(init.source) {
  for (const auto& port : init.ports) ports_.emplace_back(port);
}

std::vector<EventTarget*> MessageEvent::ports() const {
  std::vector<EventTarget*> out;
  for (const auto& port : ports_) out.push_back(port.get());
  return out;
}

void MessageEvent::initMessageEvent(const AtomicString& type, bool bubbles, bool cancelable, JSValueSlot data, const String& origin,
                                    const String& lastEventId, EventTarget* source, std::vector<RefPtr<EventTarget>> ports) {
  if (dispatchFlag()) return;
  initEvent(type, bubbles, cancelable);
  data_ = std::move(data);
  origin_ = origin;
  lastEventId_ = lastEventId;
  source_ = source;
  ports_.clear();
  for (auto& port : ports) ports_.emplace_back(std::move(port));
}

void MessageEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(data_);
  tracer.trace(source_);
  for (const auto& port : ports_) tracer.trace(port);
}

void PromiseRejectionEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(promise_);
  tracer.trace(reason_);
}

}  // namespace web::dom
