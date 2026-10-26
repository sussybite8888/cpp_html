// Document.createEvent's interface table (DOM §4.5 createEvent step 2 plus Chrome 156's actual list).
// Owner: dom-event-interfaces.
//
// The DOM Standard lists the legacy names below; Chrome supports a subset (no TouchEvent, PointerEvent, WheelEvent,
// InputEvent, ProgressEvent ... and no "KeyEvents"), and the table follows Chrome, captured by
// tests/probes/dom-event-interfaces/createevent.js. Matching is ASCII case-insensitive (step 2).
#include "dom/events/create_event.h"

#include <algorithm>
#include <vector>

#include "dom/events/more_events.h"
#include "dom/events/ui_events.h"

namespace web::dom {

namespace {

// Interfaces implemented in other modules that Chrome's table lists: an Event that reports the interface name until
// the owning module registers its own factory.
class NamedLegacyEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO_AS(Event);

 public:
  NamedLegacyEvent(const char* name) : Event(AtomicString(""), EventInit{}), name_(name) {}
  const char* interfaceName() const override { return name_; }

 private:
  const char* name_;
};

AtomicString emptyType() { return AtomicString(""); }

struct Entry {
  const char* name;  // lowercase
  CreateEventFactory factory;
};

// Every event is created with an empty type and the default (false) flags; createEvent steps 4-6 are applied by
// the caller.
std::vector<Entry>& table() {
  static std::vector<Entry> t = {
      {"event", [] { return RefPtr<Event>(makeRef<Event>(emptyType())); }},
      {"events", [] { return RefPtr<Event>(makeRef<Event>(emptyType())); }},
      {"htmlevents", [] { return RefPtr<Event>(makeRef<Event>(emptyType())); }},
      {"svgevents", [] { return RefPtr<Event>(makeRef<Event>(emptyType())); }},
      {"customevent", [] { return RefPtr<Event>(makeRef<CustomEvent>(emptyType(), EventInit{})); }},
      {"uievent", [] { return RefPtr<Event>(UIEvent::create(emptyType())); }},
      {"uievents", [] { return RefPtr<Event>(UIEvent::create(emptyType())); }},
      {"mouseevent", [] { return RefPtr<Event>(MouseEvent::create(emptyType())); }},
      {"mouseevents", [] { return RefPtr<Event>(MouseEvent::create(emptyType())); }},
      {"keyboardevent", [] { return RefPtr<Event>(KeyboardEvent::create(emptyType())); }},
      {"focusevent", [] { return RefPtr<Event>(FocusEvent::create(emptyType())); }},
      {"compositionevent", [] { return RefPtr<Event>(CompositionEvent::create(emptyType())); }},
      {"textevent", [] { return RefPtr<Event>(makeRef<TextEvent>(emptyType(), UIEvent::Init{})); }},
      {"devicemotionevent", [] { return RefPtr<Event>(makeRef<NamedLegacyEvent>("DeviceMotionEvent")); }},
      {"deviceorientationevent", [] { return RefPtr<Event>(makeRef<NamedLegacyEvent>("DeviceOrientationEvent")); }},
      {"dragevent", [] { return RefPtr<Event>(makeRef<DragEvent>(emptyType(), DragEvent::Init{})); }},
      {"hashchangeevent", [] { return RefPtr<Event>(HashChangeEvent::create(emptyType())); }},
      {"messageevent", [] { return RefPtr<Event>(MessageEvent::create(emptyType())); }},
      {"storageevent", [] { return RefPtr<Event>(StorageEvent::create(emptyType())); }},
      {"beforeunloadevent", [] { return RefPtr<Event>(makeRef<BeforeUnloadEvent>(emptyType(), EventInit{})); }},
      {"transitionevent", [] { return RefPtr<Event>(TransitionEvent::create(emptyType())); }},
  };
  return t;
}

}  // namespace

void registerCreateEventInterface(const char* lowercaseName, CreateEventFactory factory) {
  for (Entry& e : table()) {
    if (String(e.name) == lowercaseName) {
      e.factory = factory;
      return;
    }
  }
  table().push_back({lowercaseName, factory});
}

RefPtr<Event> createEventForInterface(StringView interfaceName) {
  String name = String(interfaceName).toLowerASCII();
  for (const Entry& e : table()) {
    if (!(name == String(e.name))) continue;
    RefPtr<Event> event = e.factory();
    // DOM §4.5 createEvent steps 4-6: the event is not trusted and starts uninitialized.
    if (event) event->setTrusted(false);
    return event;
  }
  return nullptr;
}

}  // namespace web::dom
