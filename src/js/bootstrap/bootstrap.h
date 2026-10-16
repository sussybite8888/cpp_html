// Wave-0 bootstrap globals (docs/design/js.md §10, WORKPLAN §1.3: owned by
// js-runtime-gc after wave 0, kept until browser-core and
// webapi-observers-perf supersede them).
//
// Installed by Realm creation after the generated registry; each name is
// defined only when the registry has not defined it already:
//   window, self (Window realms; `globalThis` is the ECMAScript intrinsic),
//   setTimeout / clearTimeout / setInterval / clearInterval on
//     ExecutionContext::timers() (dom::DOMTimerManager, HTML §8.6),
//   queueMicrotask (HTML §8.1.7.2; superseded by js_script.json),
//   console with every Console Standard method, writing to stderr.
// Internal header.
#pragma once

#include <string>

#include "js/quickjs_interop.h"

namespace web::js {

void installBootstrapGlobals(Realm& realm);
// Drops the per-realm console state (counters, timers, group depth); called
// when the realm is torn down.
void releaseBootstrapState(Realm& realm);

namespace bootstrap {
void installWindowAliases(Realm& realm, JSContext* ctx, JSValueConst global);
void installTimers(Realm& realm, JSContext* ctx, JSValueConst global);
void installConsole(Realm& realm, JSContext* ctx, JSValueConst global);
void installQueueMicrotask(Realm& realm, JSContext* ctx, JSValueConst global);
// Console output sink (stderr by default; html_render forwards to
// PageClient::consoleMessage). `level`: 0 log/info/debug, 1 warn, 2 error.
// `text` is one formatted line (with the group indentation).
using ConsoleSink = void (*)(int level, const std::string& text, void* data);
void setConsoleSink(ConsoleSink sink, void* data);
// True if `global` (or its prototype chain) already has `name`, installed by
// the registry, in which case the bootstrap leaves it alone.
bool isDefined(JSContext* ctx, JSValueConst global, const char* name);
}  // namespace bootstrap

}  // namespace web::js
