// Document.createEvent's interface table (DOM §4.5) and the hook other modules use to supply interfaces the dom module
// does not own (DeviceMotionEvent and DeviceOrientationEvent come from webapi-device-stubs).
#pragma once

#include "base/string.h"
#include "dom/event.h"

namespace web::dom {

// Returns an event for `interfaceName` (ASCII case-insensitive, legacy aliases included) with the createEvent
// defaults (empty type, bubbles/cancelable false, untrusted), or null when the name is not in the table.
RefPtr<Event> createEventForInterface(StringView interfaceName);

// Replaces the factory for a lowercase interface name in the table (Chrome's table entries that live in other modules).
using CreateEventFactory = RefPtr<Event> (*)();
void registerCreateEventInterface(const char* lowercaseName, CreateEventFactory factory);

}  // namespace web::dom
