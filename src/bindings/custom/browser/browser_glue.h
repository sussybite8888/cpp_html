// Glue the browser manifests name: constructors of browser events (constructed events are untrusted, DOM §2.5).
#pragma once

#include "browser/media_query_list.h"

namespace web::bindings::browserglue {

inline RefPtr<browser::MediaQueryListEvent> constructMediaQueryListEvent(const String& type,
                                                                         const browser::MediaQueryListEvent::Init& init) {
  RefPtr<browser::MediaQueryListEvent> event = browser::MediaQueryListEvent::create(AtomicString(type), init);
  event->setTrusted(false);
  return event;
}

}  // namespace web::bindings::browserglue
