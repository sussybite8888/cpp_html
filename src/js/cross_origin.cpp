// Cross-origin WindowProxy / Location objects (docs/design/js.md §4, HTML
// §7.2.3). Owner after wave 0: js-runtime-gc (exotic classes) on
// browser-navigation's request. Wave 0: the HTML §7.2.3.1
// CrossOriginProperties tables are real; the exotic objects are not created
// yet (create() returns undefined, is() is false), so callers fall back to
// same-origin access.
#if CPP_HTML_ENABLE_JS

#include "js/cross_origin.h"

#include <cstring>

namespace web::js {

JSValue CrossOriginWindowProxy::create(Realm&, Realm&) { return JS_UNDEFINED; }
bool CrossOriginWindowProxy::is(JSValueConst) { return false; }
Realm* CrossOriginWindowProxy::targetRealm(JSValueConst) { return nullptr; }

JSValue CrossOriginLocation::create(Realm&, ScriptWrappable&) { return JS_UNDEFINED; }
bool CrossOriginLocation::is(JSValueConst) { return false; }
ScriptWrappable* CrossOriginLocation::target(JSValueConst) { return nullptr; }

// HTML §7.2.3.1 CrossOriginProperties(O), Window case (indexed frames are
// array-index names and are allowed by the caller).
bool isCrossOriginWindowProperty(const char* name) {
  static const char* const kNames[] = {"window", "self",   "location", "close",  "closed",     "focus",
                                       "blur",   "frames", "length",   "top",    "opener",     "parent",
                                       "postMessage", nullptr};
  for (const char* const* n = kNames; *n; ++n) {
    if (std::strcmp(*n, name) == 0) return true;
  }
  return false;
}

// HTML §7.2.3.1, Location case: href (setter only) and replace. "then" and
// the well-known symbols of CrossOriginPropertyFallback (§7.2.3.2) are the
// exotic get's concern.
bool isCrossOriginLocationProperty(const char* name) {
  return std::strcmp(name, "href") == 0 || std::strcmp(name, "replace") == 0;
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
