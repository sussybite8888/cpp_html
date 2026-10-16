// Document.createEvent's interface table (DOM §4.5 createEvent step 2).
// Owner: dom-event-interfaces (wave-0 stub by w0-existing: the interfaces
// declared in events/ui_events.h and event.h, without the legacy aliases
// beyond the ones listed; the owner completes the table).
#include "base/string_utils.h"
#include "dom/element.h"
#include "dom/event.h"
#include "dom/events/ui_events.h"

namespace web::dom {

RefPtr<Event> createEventForInterface(StringView interfaceName) {
  String name = String(interfaceName).toLowerASCII();
  AtomicString empty("");
  RefPtr<Event> event;
  if (name == "event" || name == "events" || name == "htmlevents" || name == "svgevents")
    event = makeRef<Event>(empty);
  else if (name == "customevent")
    event = makeRef<CustomEvent>(empty, EventInit{});
  else if (name == "uievent" || name == "uievents")
    event = makeRef<UIEvent>(empty, UIEvent::Init{});
  else if (name == "mouseevent" || name == "mouseevents")
    event = makeRef<MouseEvent>(empty, MouseEvent::Init{});
  else if (name == "keyboardevent")
    event = makeRef<KeyboardEvent>(empty, KeyboardEvent::Init{});
  else if (name == "focusevent")
    event = makeRef<FocusEvent>(empty, FocusEvent::Init{});
  else if (name == "compositionevent")
    event = makeRef<CompositionEvent>(empty, CompositionEvent::Init{});
  else if (name == "hashchangeevent")
    event = makeRef<HashChangeEvent>(empty, String(), String());
  else if (name == "beforeunloadevent")
    event = makeRef<BeforeUnloadEvent>(empty);
  if (event) {
    // DOM §4.5 createEvent steps 4-6: uninitialized, untrusted.
    event->setTrusted(false);
  }
  return event;
}

}  // namespace web::dom
