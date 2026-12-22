// Deterministic denial stubs. Owner: webapi-device-stubs. Behaviour and messages: see stubs.h and
// tests/probes/webapi-device-stubs/stubs.chrome.json (Chrome 157, insecure context unless noted).
#include "webapi/stubs/stubs.h"

#include <algorithm>
#include <array>
#include <string_view>

#include "base/event_loop.h"
#include "dom/events/create_event.h"
#include "dom/execution_context.h"
#include "webapi/stubs/device_events.h"

namespace web::webapi {

namespace {

// True when `value` (UTF-16) spells one of the ASCII table entries exactly.
template <class Table>
bool inAsciiTable(StringView value, const Table& table) {
  for (std::string_view known : table) {
    if (value.size() == known.size() &&
        std::equal(value.begin(), value.end(), known.begin(),
                   [](char16_t a, char b) { return a == static_cast<char16_t>(static_cast<unsigned char>(b)); })) {
      return true;
    }
  }
  return false;
}

RefPtr<Promise> rejected(DOMExceptionCode code, const char* message) {
  RefPtr<Promise> p = Promise::create();
  p->rejectWithDOMException(code, message);
  return p;
}

RefPtr<Promise> rejectedWithTypeError(const char* message) {
  ExceptionState es;
  es.throwTypeError(String(message));
  return Promise::rejected(PromiseRejection::from(es));
}

std::function<void(const String&)>& writeHook() {
  static auto* hook = new std::function<void(const String&)>();
  return *hook;
}

// Permissions §3: the PermissionName enumeration (the names Chrome 157 accepts).
constexpr std::array kPermissionNames = {
    "accelerometer",      "ambient-light-sensor", "background-fetch",   "background-sync",    "bluetooth",
    "camera",             "captured-surface-control", "clipboard-read", "clipboard-write",   "compute-pressure",
    "device-info",        "display-capture",     "file-system-access", "fullscreen",         "geolocation",
    "gyroscope",          "hid",                 "idle-detection",     "keyboard-lock",      "local-fonts",
    "magnetometer",       "microphone",         "midi",               "nfc",
    "notifications",      "payment-handler",     "persistent-storage", "pointer-lock",       "push",
    "screen-wake-lock",   "serial",              "speaker-selection",  "storage-access",     "top-level-storage-access",
    "usb",                "window-management",   "window-placement",   "xr-spatial-tracking"};

// ScreenOrientation §4.3: the OrientationLockType enumeration.
constexpr std::array kOrientationLockTypes = {
    "any",          "natural",          "landscape",          "portrait",
    "portrait-primary", "portrait-secondary", "landscape-primary", "landscape-secondary"};

}  // namespace

bool isPermissionName(StringView name) { return inAsciiTable(name, kPermissionNames); }

RefPtr<Promise> Permissions::query(const String& name, ExceptionState& es) {
  // Permissions §5.1 step 2: a name that is not a PermissionName rejects with TypeError (WebIDL §3.2 conversion).
  if (!isPermissionName(name)) {
    es.throwTypeError(String::fromUtf8(
        std::string("Failed to execute 'query' on 'Permissions': Failed to read the 'name' property from "
                    "'PermissionDescriptor': The provided value '") +
        name.toUtf8() + "' is not a valid enum value of type PermissionName."));
    return Promise::rejected(PromiseRejection::from(es));
  }
  RefPtr<PermissionStatus> status = PermissionStatus::create(name);
  return Promise::resolved(PromiseValue(WrappableRef::of(status.get())));
}

RefPtr<Geolocation> Geolocation::create(dom::ExecutionContext& context) {
  auto g = makeRef<Geolocation>();
  g->context_ = &context;
  return g;
}

// Geolocation §6.4 "call back with error": queued as a task, PERMISSION_DENIED. Chrome refuses insecure origins with
// the same code and a different message before it consults the permission.
void Geolocation::getCurrentPosition(RefPtr<RefCountedBase>, RefPtr<PositionErrorCallback> errorCallback) {
  if (!errorCallback || !context_) return;
  const char* message = context_->isSecureContext() ? "User denied Geolocation"
                                                   : "Only secure origins are allowed (see: https://goo.gl/Y0ZkNV).";
  context_->eventLoop().postTask(TaskSource::UserInteraction,
                                 [errorCallback, message] { errorCallback->call(1, message); },
                                 &context_->taskGroup());
}

long Geolocation::watchPosition(RefPtr<RefCountedBase> success, RefPtr<PositionErrorCallback> errorCallback) {
  getCurrentPosition(std::move(success), std::move(errorCallback));
  return nextWatchId_++;
}

RefPtr<Promise> Notification::requestPermission() { return Promise::resolved(PromiseValue(String("denied"))); }

RefPtr<Promise> Clipboard::readText() { return rejected(DOMExceptionCode::NotAllowedError, "Read permission denied."); }
RefPtr<Promise> Clipboard::read() { return rejected(DOMExceptionCode::NotAllowedError, "Read permission denied."); }
RefPtr<Promise> Clipboard::write() { return rejected(DOMExceptionCode::NotAllowedError, "Write permission denied."); }
RefPtr<Promise> Clipboard::writeText(const String& text) {
  if (writeHook()) writeHook()(text);
  return Promise::resolved(PromiseValue());
}
void Clipboard::setWriteHook(std::function<void(const String&)> hook) { writeHook() = std::move(hook); }

RefPtr<Promise> rejectFullscreenRequest() {
  return rejectedWithTypeError("Permissions check failed");
}
RefPtr<Promise> rejectExitFullscreenRequest() {
  return rejectedWithTypeError("Failed to execute 'exitFullscreen' on 'Document': Document not active");
}
RefPtr<Promise> rejectPointerLockRequest() {
  return rejected(DOMExceptionCode::NotAllowedError, "A user gesture is required to request Pointer Lock.");
}

bool ScreenOrientation::isOrientationLockType(StringView value) { return inAsciiTable(value, kOrientationLockTypes); }

RefPtr<Promise> ScreenOrientation::lock(const String& orientation, ExceptionState& es) {
  if (!isOrientationLockType(orientation)) {
    es.throwTypeError(String::fromUtf8(std::string("Failed to execute 'lock' on 'ScreenOrientation': The provided value '") +
                                       orientation.toUtf8() + "' is not a valid enum value of type OrientationLockType."));
    return Promise::rejected(PromiseRejection::from(es));
  }
  return rejectOrientationLock();
}

RefPtr<Promise> rejectOrientationLock() {
  return rejected(DOMExceptionCode::NotSupportedError, "screen.orientation.lock() is not available on this device.");
}

DeviceOrientationEvent::DeviceOrientationEvent(const AtomicString& type, const Init& init)
    : Event(type, init), alpha_(init.alpha), beta_(init.beta), gamma_(init.gamma), absolute_(init.absolute) {}

DeviceMotionEvent::DeviceMotionEvent(const AtomicString& type, const Init& init)
    : Event(type, init),
      acceleration_(init.acceleration),
      accelerationIncludingGravity_(init.accelerationIncludingGravity),
      rotationRate_(init.rotationRate),
      interval_(init.interval) {}

void registerDeviceEventInterfaces() {
  dom::registerCreateEventInterface("devicemotionevent", [] {
    return RefPtr<dom::Event>(makeRef<DeviceMotionEvent>(AtomicString(""), DeviceMotionEvent::Init{}));
  });
  dom::registerCreateEventInterface("deviceorientationevent", [] {
    return RefPtr<dom::Event>(makeRef<DeviceOrientationEvent>(AtomicString(""), DeviceOrientationEvent::Init{}));
  });
}

namespace {
// Static initialiser: createEvent('DeviceMotionEvent') works from the first document on. The dom table is a
// function-local static, so this does not depend on static initialisation order.
[[maybe_unused]] const bool kDeviceEventsRegistered = (registerDeviceEventInterfaces(), true);
}  // namespace

}  // namespace web::webapi
