// Hooks that lower layers use to reach the JS promise bridge without depending on js (ARCHITECTURE.md section 6.6).
#pragma once

#include "base/promise.h"

namespace web::dom {

// HTML section 8.1.7.3 "mark a promise as handled" for a rejected promise a script has not seen yet (Chrome marks a
// failed FontFace.loaded this way): the JS promise it bridges to is created with a rejection handler already
// attached, so reading it without a catch raises no unhandledrejection. No-op without JS.
using PromiseHandledHook = void (*)(Promise&);
void setPromiseHandledHook(PromiseHandledHook hook);
void markPromiseHandled(Promise& promise);

}  // namespace web::dom
