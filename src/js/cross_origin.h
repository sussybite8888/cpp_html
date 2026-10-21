// Cross-origin WindowProxy and Location objects (docs/design/js.md §4,
// HTML §7.2.3). Internal header (src/js, src/bindings).
//
// CrossOriginWindowProxy and CrossOriginLocation are exotic classes whose
// get/set/defineProperty/getOwnPropertyNames allow only the HTML §7.2.3.1
// CrossOriginProperties (window: window, self, location, close, closed,
// focus, blur, frames, length, top, opener, parent, postMessage and the
// indexed frames; location: href (set), replace) and throw SecurityError
// otherwise. They are created per (accessing realm, target Window), cached on
// the target realm (create() returns the cached object), and returned by
// contentWindow, window.parent/top/frames[i] and location across origins;
// same-origin access returns the target global directly. js declares and
// implements them (cross_origin.cpp); browser-navigation decides when to use
// them and provides the child navigables (js::setWindowNamedFrames,
// window_properties.h).
#pragma once

#include "base/script_wrappable.h"
#include "js/quickjs_interop.h"

namespace web::js {

class CrossOriginWindowProxy {
 public:
  // A new proxy (new reference) through which `accessingRealm` sees the
  // global of `targetRealm`.
  static JSValue create(Realm& accessingRealm, Realm& targetRealm);
  static bool is(JSValueConst value);
  static Realm* targetRealm(JSValueConst proxy);  // null when not a proxy or the target is gone
};

class CrossOriginLocation {
 public:
  static JSValue create(Realm& accessingRealm, ScriptWrappable& targetLocation);
  static bool is(JSValueConst value);
  static ScriptWrappable* target(JSValueConst proxy);
};

// True for the property names HTML §7.2.3.1 allows on a cross-origin object.
bool isCrossOriginWindowProperty(const char* name);
bool isCrossOriginLocationProperty(const char* name);

}  // namespace web::js
