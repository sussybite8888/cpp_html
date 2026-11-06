#include "dom/promise_hooks.h"

namespace web::dom {

namespace {
PromiseHandledHook gHandledHook = nullptr;
}  // namespace

void setPromiseHandledHook(PromiseHandledHook hook) { gHandledHook = hook; }
void markPromiseHandled(Promise& promise) {
  if (gHandledHook) gHandledHook(promise);
}

}  // namespace web::dom
