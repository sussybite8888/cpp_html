// Deterministic denial stubs. Owner: webapi-device-stubs. Behaviour and messages: see stubs.h and
// tests/probes/webapi-device-stubs/ (headless Chrome 159; the permission table is names.chrome.json).
#include "webapi/stubs/stubs.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

#include "base/event_loop.h"
#include "dom/events/create_event.h"
#include "dom/execution_context.h"
#include "url/url.h"
#include "webapi/stubs/device_events.h"

namespace web::webapi {

namespace {

enum class Reject : uint8_t { None, TypeError, NotSupportedError };

// One row per PermissionName Chrome 159 accepts, plus the names it rejects with a specific TypeError. `statusName` and
// `state` are what Chrome reports for a top-level secure context; `message` is the text after
// "Failed to execute 'query' on 'Permissions': " for rejected rows.
struct PermissionRow {
  std::string_view name;
  std::string_view statusName;
  PermissionState state;
  Reject reject;
  std::string_view message;
};

constexpr PermissionState G = PermissionState::Granted;
constexpr PermissionState P = PermissionState::Prompt;

constexpr std::array kPermissionTable = {
    PermissionRow{"accelerometer", "sensors", G, Reject::None, ""},
    PermissionRow{"ambient-light-sensor", "", G, Reject::TypeError, "GenericSensorExtraClasses flag is not enabled."},
    PermissionRow{"background-fetch", "background_fetch", G, Reject::None, ""},
    PermissionRow{"background-sync", "background_sync", G, Reject::None, ""},
    PermissionRow{"camera", "video_capture", P, Reject::None, ""},
    PermissionRow{"captured-surface-control", "captured-surface-control", P, Reject::None, ""},
    PermissionRow{"clipboard-read", "clipboard_read", P, Reject::None, ""},
    PermissionRow{"clipboard-write", "clipboard_write", G, Reject::None, ""},
    PermissionRow{"display-capture", "display_capture", P, Reject::None, ""},
    PermissionRow{"fullscreen", "", G, Reject::TypeError, "Fullscreen Permission only supports allowWithoutGesture:true."},
    PermissionRow{"geolocation", "geolocation", P, Reject::None, ""},
    PermissionRow{"gyroscope", "sensors", G, Reject::None, ""},
    PermissionRow{"idle-detection", "idle_detection", P, Reject::None, ""},
    PermissionRow{"keyboard-lock", "keyboard-lock", G, Reject::None, ""},
    PermissionRow{"local-fonts", "local_fonts", P, Reject::None, ""},
    PermissionRow{"local-network-access", "local-network-access", P, Reject::None, ""},
    PermissionRow{"magnetometer", "sensors", G, Reject::None, ""},
    PermissionRow{"microphone", "audio_capture", P, Reject::None, ""},
    PermissionRow{"midi", "midi", P, Reject::None, ""},
    PermissionRow{"nfc", "", G, Reject::TypeError, "Web NFC is not enabled."},
    PermissionRow{"notifications", "notifications", P, Reject::None, ""},
    PermissionRow{"payment-handler", "payment_handler", G, Reject::None, ""},
    PermissionRow{"persistent-storage", "durable_storage", P, Reject::None, ""},
    PermissionRow{"pointer-lock", "pointer-lock", G, Reject::None, ""},
    // push is accepted only with userVisibleOnly:true (queryName's flag); the status is then the notifications one.
    PermissionRow{"push", "notifications", P, Reject::NotSupportedError,
                  "Push Permission without userVisibleOnly:true isn't supported yet."},
    PermissionRow{"screen-wake-lock", "screen_wake_lock", G, Reject::None, ""},
    PermissionRow{"speaker-selection", "", G, Reject::TypeError, "The Speaker Selection API is not enabled."},
    PermissionRow{"storage-access", "storage-access", G, Reject::None, ""},
    PermissionRow{"window-management", "window-management", P, Reject::None, ""},
};

// ScreenOrientation §4.3: the OrientationLockType enumeration.
constexpr std::array kOrientationLockTypes = {
    "any",          "natural",          "landscape",          "portrait",
    "portrait-primary", "portrait-secondary", "landscape-primary", "landscape-secondary"};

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

// Any other name (bluetooth, usb, hid, ...) is not a PermissionName for Chrome 159 and rejects with TypeError.
const PermissionRow* findPermission(StringView name) {
  for (const PermissionRow& row : kPermissionTable) {
    if (name.size() == row.name.size() &&
        std::equal(name.begin(), name.end(), row.name.begin(),
                   [](char16_t a, char b) { return a == static_cast<char16_t>(static_cast<unsigned char>(b)); })) {
      return &row;
    }
  }
  return nullptr;
}

RefPtr<Promise> rejected(DOMExceptionCode code, const std::string& message) {
  RefPtr<Promise> p = Promise::create();
  p->rejectWithDOMException(code, message.c_str());
  return p;
}

RefPtr<Promise> rejectedWithTypeError(const std::string& message) {
  ExceptionState es;
  es.throwTypeError(String::fromUtf8(message));
  return Promise::rejected(PromiseRejection::from(es));
}

std::function<void(const String&)>& writeHook() {
  static auto* hook = new std::function<void(const String&)>();
  return *hook;
}

}  // namespace

bool isPermissionName(StringView name) { return findPermission(name) != nullptr; }

// The state Chrome 159 reports for a row: the table's state in a secure context; in an insecure one everything is
// "denied" except storage-access, which stays "prompt" (names.chrome.json against names_insecure.chrome.json).
PermissionState stateFor(const PermissionRow& row, bool secureContext) {
  if (secureContext) return row.state;
  return row.name == "storage-access" ? PermissionState::Prompt : PermissionState::Denied;
}

RefPtr<Promise> Permissions::queryName(const String& name, bool userVisibleOnly, bool secureContext) {
  const std::string prefix = "Failed to execute 'query' on 'Permissions': ";
  const PermissionRow* row = findPermission(name);
  if (row == nullptr) {
    return rejectedWithTypeError(prefix +
                                 "Failed to read the 'name' property from 'PermissionDescriptor': The provided value '" +
                                 name.toUtf8() + "' is not a valid enum value of type PermissionName.");
  }
  // push resolves only with userVisibleOnly:true (its row is the notifications status).
  if (row->reject == Reject::NotSupportedError && !userVisibleOnly) {
    return rejected(DOMExceptionCode::NotSupportedError, prefix + std::string(row->message));
  }
  if (row->reject == Reject::TypeError) return rejectedWithTypeError(prefix + std::string(row->message));
  RefPtr<PermissionStatus> status =
      PermissionStatus::create(String::fromUtf8(std::string(row->statusName)), stateFor(*row, secureContext));
  return Promise::resolved(PromiseValue(WrappableRef::of(status.get())));
}

RefPtr<Geolocation> Geolocation::create(dom::ExecutionContext& context) {
  auto g = makeRef<Geolocation>();
  if (!context.isContextDestroyed()) {
    g->context_ = &context;
    context.addContextDestroyedObserver(g.get());
  }
  return g;
}

Geolocation::~Geolocation() {
  if (context_) context_->removeContextDestroyedObserver(this);
}

void Geolocation::contextDestroyed(dom::ExecutionContext&) {
  context_ = nullptr;
  pendingWatches_.clear();
}

// Geolocation §6.4 "call back with error": queued as a task, PERMISSION_DENIED. Chrome refuses insecure origins with
// the same code and a different message before it consults the permission.
void Geolocation::deny(long watchId, RefPtr<PositionErrorCallback> errorCallback) {
  const char* message = context_->isSecureContext() ? "User denied Geolocation"
                                                    : "Only secure origins are allowed (see: https://goo.gl/Y0ZkNV).";
  context_->eventLoop().postTask(
      TaskSource::UserInteraction,
      [self = RefPtr<Geolocation>(this), watchId, errorCallback, message] {
        if (watchId != 0 && self->pendingWatches_.erase(watchId) == 0) return;  // cleared before the task ran
        errorCallback->call(makeRef<GeolocationPositionError>(1, String(message)));
      },
      &context_->taskGroup());
}

void Geolocation::getCurrentPosition(RefPtr<PositionErrorCallback> errorCallback) {
  if (errorCallback && context_) deny(0, std::move(errorCallback));
}

long Geolocation::watchPosition(RefPtr<PositionErrorCallback> errorCallback) {
  long id = nextWatchId_++;
  if (errorCallback && context_) {
    pendingWatches_.insert(id);
    deny(id, std::move(errorCallback));
  }
  return id;
}

// Notifications §4 "new Notification()": the options' URLs resolve against the context's base URL (a failed parse is
// the empty string); the permission is not "granted", so a task fires "error" at the object and nothing is shown.
RefPtr<Notification> Notification::create(dom::ExecutionContext& context, const String& title,
                                          NotificationOptions options) {
  if (!options.icon.isEmpty()) {
    url::URL icon = url::URL::parse(StringView(options.icon), &context.baseURL());
    options.icon = icon.isValid() ? String::fromUtf8(icon.serialize()) : String::emptyString();
  }
  RefPtr<Notification> n = adoptRef(new Notification(title, std::move(options)));
  if (!context.isContextDestroyed()) {
    n->errorPending_ = true;
    context.eventLoop().postTask(
        TaskSource::UserInteraction,
        [n] {
          n->errorPending_ = false;
          n->dispatchSimpleEvent(AtomicString("error"));
        },
        &context.taskGroup());
  }
  return n;
}

// Notifications §4.2 requestPermission(): the deprecated callback runs before the promise's reactions (Chrome 159).
RefPtr<Promise> Notification::requestPermission(dom::ExecutionContext* context,
                                                RefPtr<NotificationPermissionCallback> callback) {
  if (!callback || !context || context->isContextDestroyed()) {
    return Promise::resolved(PromiseValue(String("denied")));
  }
  RefPtr<Promise> promise = Promise::create();
  context->eventLoop().postTask(
      TaskSource::UserInteraction,
      [promise, callback] {
        callback->call(String("denied"));
        promise->resolve(PromiseValue(String("denied")));
      },
      &context->taskGroup());
  return promise;
}

RefPtr<Promise> Clipboard::readText() {
  return rejected(DOMExceptionCode::NotAllowedError, "Failed to execute 'readText' on 'Clipboard': Read permission denied.");
}
RefPtr<Promise> Clipboard::read() {
  return rejected(DOMExceptionCode::NotAllowedError, "Failed to execute 'read' on 'Clipboard': Read permission denied.");
}
RefPtr<Promise> Clipboard::write(bool hasItems) {
  if (!hasItems) return Promise::resolved(PromiseValue());
  return rejected(DOMExceptionCode::NotAllowedError, "Failed to execute 'write' on 'Clipboard': Write permission denied.");
}
// Without an installed hook there is no clipboard to write to: Chrome 159 rejects in a secure context too (headless).
RefPtr<Promise> Clipboard::writeText(const String& text) {
  if (!writeHook()) {
    return rejected(DOMExceptionCode::NotAllowedError, "Failed to execute 'writeText' on 'Clipboard': Write permission denied.");
  }
  writeHook()(text);
  return Promise::resolved(PromiseValue());
}
void Clipboard::setWriteHook(std::function<void(const String&)> hook) { writeHook() = std::move(hook); }

RefPtr<Promise> rejectFullscreenRequest() { return rejectedWithTypeError("Permissions check failed"); }
RefPtr<Promise> rejectExitFullscreenRequest() {
  return rejectedWithTypeError("Failed to execute 'exitFullscreen' on 'Document': Document not active");
}
RefPtr<Promise> rejectPointerLockRequest() {
  return rejected(DOMExceptionCode::NotAllowedError, "A user gesture is required to request Pointer Lock.");
}

bool ScreenOrientation::isOrientationLockType(StringView value) { return inAsciiTable(value, kOrientationLockTypes); }

RefPtr<Promise> ScreenOrientation::lock(const String& orientation) {
  if (!isOrientationLockType(orientation)) {
    return rejectedWithTypeError("Failed to execute 'lock' on 'ScreenOrientation': The provided value '" +
                                 orientation.toUtf8() + "' is not a valid enum value of type OrientationLockType.");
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
