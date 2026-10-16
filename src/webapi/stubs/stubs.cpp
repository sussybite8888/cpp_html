// Deterministic denial stubs. Owner after wave 0: webapi-device-stubs.
#include "webapi/stubs/stubs.h"

#include <memory>

#include "base/event_loop.h"
#include "dom/execution_context.h"

namespace web::webapi {

namespace {
RefPtr<Promise> rejected(DOMExceptionCode code, const char* message) {
  RefPtr<Promise> p = Promise::create();
  p->rejectWithDOMException(code, message);
  return p;
}
std::function<void(const String&)>& writeHook() {
  static auto* hook = new std::function<void(const String&)>();
  return *hook;
}
}  // namespace

RefPtr<Promise> Permissions::query(const String& name) {
  RefPtr<PermissionStatus> status = PermissionStatus::create(name);
  return Promise::resolved(PromiseValue(WrappableRef::of(status.get())));
}

RefPtr<Geolocation> Geolocation::create(dom::ExecutionContext& context) {
  auto g = makeRef<Geolocation>();
  g->context_ = &context;
  return g;
}

// Geolocation §6.4 "call back with error": queued as a task, PERMISSION_DENIED.
void Geolocation::getCurrentPosition(RefPtr<RefCountedBase>, RefPtr<PositionErrorCallback> errorCallback) {
  if (!errorCallback || !context_) return;
  context_->eventLoop().postTask(TaskSource::UserInteraction,
                                 [errorCallback] { errorCallback->call(1, "User denied Geolocation"); },
                                 &context_->taskGroup());
}

long Geolocation::watchPosition(RefPtr<RefCountedBase> success, RefPtr<PositionErrorCallback> errorCallback) {
  getCurrentPosition(std::move(success), std::move(errorCallback));
  return nextWatchId_++;
}

RefPtr<Notification> Notification::create(dom::ExecutionContext&, const String&, ExceptionState& es) {
  es.throwTypeError(String("Failed to construct 'Notification': Illegal constructor."));
  return nullptr;
}

RefPtr<Promise> Clipboard::readText() { return rejected(DOMExceptionCode::NotAllowedError, "Read permission denied."); }
RefPtr<Promise> Clipboard::read() { return rejected(DOMExceptionCode::NotAllowedError, "Read permission denied."); }
RefPtr<Promise> Clipboard::write() { return rejected(DOMExceptionCode::NotAllowedError, "Write permission denied."); }
RefPtr<Promise> Clipboard::writeText(const String& text) {
  if (writeHook()) writeHook()(text);
  return Promise::resolved(PromiseValue());
}
void Clipboard::setWriteHook(std::function<void(const String&)> hook) { writeHook() = std::move(hook); }

RefPtr<Promise> rejectFullscreenRequest() {
  return rejected(DOMExceptionCode::NotSupportedError, "Fullscreen is not supported");
}
RefPtr<Promise> rejectPointerLockRequest() {
  return rejected(DOMExceptionCode::NotSupportedError, "Pointer lock is not supported");
}
RefPtr<Promise> rejectOrientationLock() {
  return rejected(DOMExceptionCode::NotSupportedError, "screen.orientation.lock() is not available on this device.");
}

}  // namespace web::webapi
