#include "html/event_handlers.h"

#include <set>

#include "dom/document.h"
#include "dom/element.h"

namespace web::html {

namespace {

const std::set<AtomicString>& typeSet(int which) {
  static const std::set<AtomicString> global = [] {
    std::set<AtomicString> s;
#define ADD(name) s.insert(AtomicString(#name));
    HTML_GLOBAL_EVENT_HANDLERS(ADD)
#undef ADD
#define ADD(name) s.insert(AtomicString(#name));
    HTML_EXTRA_GLOBAL_EVENT_HANDLERS(ADD)
#undef ADD
    return s;
  }();
  static const std::set<AtomicString> window = [] {
    std::set<AtomicString> s;
#define ADD(name) s.insert(AtomicString(#name));
    HTML_WINDOW_EVENT_HANDLERS(ADD)
#undef ADD
    return s;
  }();
  static const std::set<AtomicString> reflecting = [] {
    // HTML §8.1.8.2: the Window-reflecting body element event handler set.
    std::set<AtomicString> s = window;
    for (const char* t : {"blur", "error", "focus", "load", "resize", "scroll"}) s.insert(AtomicString(t));
    return s;
  }();
  return which == 0 ? global : which == 1 ? window : reflecting;
}

}  // namespace

bool isGlobalEventHandlerType(const AtomicString& type) { return typeSet(0).count(type) != 0; }
bool isWindowEventHandlerType(const AtomicString& type) { return typeSet(1).count(type) != 0; }
bool isWindowReflectingHandlerType(const AtomicString& type) { return typeSet(2).count(type) != 0; }

// The listener a map adds to its target: forwards to the current value. One per activated handler, so replacing the
// value never changes the handler's position among the target's listeners (HTML §8.1.8.1 "activate an event handler").
class EventHandlerMap::Slot final : public dom::EventListener {
 public:
  void handleEvent(dom::EventTarget& currentTarget, dom::Event& event) override {
    RefPtr<dom::EventListener> value = value_;  // the handler may replace itself while running
    if (value) value->handleEvent(currentTarget, event);
  }
  bool isAttributeHandler() const override { return true; }
  void traceJS(JSTracer& tracer) const override {
    if (value_) value_->traceJS(tracer);
  }
  RefPtr<dom::EventListener> value_;
  dom::EventTarget* target_ = nullptr;  // where the listener is registered (raw: the target owns the slot)
};

EventHandlerMap::EventHandlerMap() = default;
EventHandlerMap::~EventHandlerMap() = default;

dom::EventListener* EventHandlerMap::get(const AtomicString& type) const {
  auto it = slots_.find(type);
  return it == slots_.end() ? nullptr : it->second->value_.get();
}

void EventHandlerMap::set(dom::EventTarget* target, const AtomicString& type, RefPtr<dom::EventListener> value) {
  auto it = slots_.find(type);
  if (!value) {
    // "Deactivate an event handler": remove the listener; the slot is dropped with it.
    if (it == slots_.end()) return;
    RefPtr<Slot> slot = it->second;
    if (slot->target_ && slot->target_ == target) slot->target_->removeEventListener(type, *slot, false);
    slots_.erase(it);
    return;
  }
  if (it == slots_.end()) it = slots_.emplace(type, adoptRef(new Slot())).first;
  Slot& slot = *it->second;
  slot.value_ = std::move(value);
  if (!slot.target_ && target) {
    slot.target_ = target;
    target->addEventListener(type, RefPtr<dom::EventListener>(&slot), false);
  }
}

void EventHandlerMap::trace(JSTracer& tracer) const {
  // A slot registered on a target is traced by that target's listener list (EventTarget::traceJS); reporting it here
  // too would double-count the JS value and corrupt the collector's trial deletion.
  for (const auto& [type, slot] : slots_)
    if (!slot->target_) slot->traceJS(tracer);
}

namespace {
// The map of the Window-reflecting handlers; a Document supplement.
class WindowHandlers final : public RefCounted<WindowHandlers> {
 public:
  EventHandlerMap map;
};
const void* windowHandlersKey() {
  static const char key = 0;
  return &key;
}
}  // namespace

EventHandlerMap& windowEventHandlers(dom::Document& document) {
  auto* existing = static_cast<WindowHandlers*>(document.supplement(windowHandlersKey()));
  if (existing) return existing->map;
  RefPtr<WindowHandlers> created = makeRef<WindowHandlers>();
  document.setSupplement(windowHandlersKey(), created);
  return created->map;
}

bool processEventHandlerContentAttribute(dom::Element& element, const dom::AttributeModification& mod,
                                         const std::function<void(const AtomicString&, RefPtr<dom::EventListener>)>& set) {
  const AtomicString& local = mod.name.localName();
  if (local.length() <= 2 || local[0] != 'o' || local[1] != 'n' || !mod.name.namespaceURI().isNull()) return false;
  AtomicString type(local.string().substring(2));
  if (!isGlobalEventHandlerType(type) && !isWindowEventHandlerType(type)) return false;
  // HTML §8.1.8.1 "event handler content attributes", attribute change steps: null removes the handler value; a new
  // value creates an uncompiled handler when scripting is enabled for the node document (else leaves it unchanged).
  if (mod.newValue.isNull()) {
    set(type, nullptr);
  } else if (dom::ScriptHost* host = element.document().scriptHost(); host && element.document().scriptingEnabled()) {
    // The parser does not record attribute positions: handler bodies are reported from line 1.
    set(type, host->createAttributeEventHandler(element, type, mod.newValue.string(), element.document().url(), 1));
  }
  return true;
}

}  // namespace web::html
