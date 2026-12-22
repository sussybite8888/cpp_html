// Deterministic denial stubs (ARCHITECTURE.md §19, docs/design/webapi.md §1 "stubs"). The answers are the ones headless
// Chrome 159 gives, as captured by tests/probes/webapi-device-stubs/ (stubs.js, stubs.chrome.json, names.chrome.json):
//   Permissions.query -> PermissionStatus with the Chrome status.name and state from kPermissionTable (stubs.cpp), the
//     state being "denied" in an insecure context (except storage-access, "prompt");
//     names Chrome does not accept reject TypeError, and push without userVisibleOnly rejects NotSupportedError;
//   Geolocation -> GeolocationPositionError code 1 (PERMISSION_DENIED) delivered on a task;
//   Notification "denied", maxActions 2, constructible: nothing is shown and, as in Chrome, an "error" event is queued
//     because the permission is not granted; requestPermission also calls the legacy callback;
//   navigator.vibrate -> false; navigator.clipboard exists only in secure contexts (Clipboard API §5.1);
//   Clipboard.readText/read reject NotAllowedError; writeText goes through the installed clipboard hook;
//   Element.requestFullscreen rejects TypeError, Document.exitFullscreen rejects TypeError, fullscreenElement is null;
//   document.fullscreen false, fullscreenEnabled true where there is a browsing context, exitPointerLock() a no-op;
//   requestPointerLock rejects NotAllowedError (Pointer Lock §3.1); screen.orientation: landscape-primary, angle 0,
//   lock() rejects NotSupportedError (Screen Orientation §4.3), unlock() is a no-op;
//   DeviceMotionEvent / DeviceOrientationEvent are real Events; with no sensors, the members of a created event are
//     null (interval 0) and a constructed one reports its init dictionary.
// Behaviour of the members: members.chrome.json.
// Owner: webapi-device-stubs. The JS bindings are in stubs_bindings.cpp; createEvent factories are registered by
// registerDeviceEventInterfaces(), which runs from a static initializer in stubs.cpp and may be called again.
#pragma once

#include <functional>
#include <optional>
#include <set>

#include "base/event_loop.h"
#include "dom/execution_context.h"
#include "html/event_handlers.h"
#include "webapi/webapi_types.h"

namespace web::webapi {

enum class PermissionState : uint8_t { Granted, Denied, Prompt };

// Permissions §3 PermissionName as Chrome 159 accepts it (names outside the table reject TypeError).
bool isPermissionName(StringView name);

// PermissionStatus: `name` is Chrome's status.name for the queried permission (e.g. "video_capture" for "camera").
class PermissionStatus final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<PermissionStatus> create(String name, PermissionState state) {
    return adoptRef(new PermissionStatus(std::move(name), state));
  }
  PermissionState state() const { return state_; }
  const String& name() const { return name_; }

  // onchange is accepted and stored; the state of a stub permission never changes, so nothing fires it.
  dom::EventListener* attributeEventHandler(const AtomicString& type) override { return handlers_.get(type); }
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
    handlers_.set(this, type, std::move(listener));
  }
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(change)
  void traceJS(JSTracer& tracer) const override {
    dom::EventTarget::traceJS(tracer);
    handlers_.trace(tracer);
  }

 private:
  PermissionStatus(String name, PermissionState state) : name_(std::move(name)), state_(state) {}
  String name_;
  PermissionState state_;
  html::EventHandlerMap handlers_;
};

// Permissions §5.1 query(permissionDesc). The descriptor is read by the custom binding (stubs_bindings.cpp), which
// passes the converted `name` and `userVisibleOnly` here.
class Permissions final : public RefCounted<Permissions>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Permissions> create(dom::ExecutionContext&) { return makeRef<Permissions>(); }
  // `secureContext` selects the state column: Chrome reports "denied" for most names in an insecure context (only
  // storage-access is "prompt" there), and the table's own state in a secure one.
  static RefPtr<Promise> queryName(const String& name, bool userVisibleOnly = false, bool secureContext = false);
};

// Geolocation API §6.2 GeolocationPositionError.
class GeolocationPositionError final : public RefCounted<GeolocationPositionError>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  GeolocationPositionError(unsigned short code, String message) : code_(code), message_(std::move(message)) {}
  unsigned short code() const { return code_; }
  const String& message() const { return message_; }

 private:
  unsigned short code_;
  String message_;
};

// Geolocation API §5 PositionErrorCallback, as a native callback (the JS adapter lives in stubs_bindings.cpp).
class PositionErrorCallback : public RefCounted<PositionErrorCallback> {
 public:
  virtual ~PositionErrorCallback() = default;
  virtual void call(RefPtr<GeolocationPositionError> error) = 0;
};

// Geolocation API §5: every request calls the error callback with PERMISSION_DENIED (code 1) on a task. A request
// made after the context is destroyed (a detached document) is ignored.
class Geolocation final : public RefCounted<Geolocation>,
                          public ScriptWrappable,
                          public dom::ContextDestroyedObserver {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Geolocation> create(dom::ExecutionContext& context);
  ~Geolocation() override;
  void getCurrentPosition(RefPtr<PositionErrorCallback> errorCallback);
  long watchPosition(RefPtr<PositionErrorCallback> errorCallback);
  // §5.3 clearWatch(): the watch's queued callback no longer runs.
  void clearWatch(long watchId) { pendingWatches_.erase(watchId); }
  void contextDestroyed(dom::ExecutionContext&) override;

 private:
  // Queues the denial for one request; watchId 0 is a one-shot request.
  void deny(long watchId, RefPtr<PositionErrorCallback> errorCallback);

  dom::ExecutionContext* context_ = nullptr;  // null once destroyed
  long nextWatchId_ = 1;
  std::set<long> pendingWatches_;  // watches whose callback is queued and not cleared
};

// Notifications API §4 NotificationPermission.
enum class NotificationPermission : uint8_t { Default, Granted, Denied };

// Notifications API §2 NotificationDirection.
enum class NotificationDirection : uint8_t { Auto, Ltr, Rtl };

// The NotificationOptions members this stub reports back (the others are ignored).
struct NotificationOptions {
  String body = String::emptyString();
  NotificationDirection dir = NotificationDirection::Auto;
  String lang = String::emptyString();
  String tag = String::emptyString();
  String icon = String::emptyString();  // as given; create() resolves it against the context's base URL
};

// Notifications API §4 NotificationPermissionCallback, as a native callback (the JS adapter is in stubs_bindings.cpp).
class NotificationPermissionCallback : public RefCounted<NotificationPermissionCallback> {
 public:
  virtual ~NotificationPermissionCallback() = default;
  virtual void call(const String& permission) = 0;
};

// Notifications API §4: permission is always "denied"; the constructor succeeds, shows nothing and queues the "error"
// event of the "not granted" step (Chrome 159). close() has nothing to close.
class Notification final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Notification> create(dom::ExecutionContext& context, const String& title,
                                     NotificationOptions options = {});
  const String& title() const { return title_; }
  const String& body() const { return options_.body; }
  NotificationDirection dir() const { return options_.dir; }
  const String& lang() const { return options_.lang; }
  const String& tag() const { return options_.tag; }
  const String& icon() const { return options_.icon; }
  void close() {}
  static NotificationPermission permission() { return NotificationPermission::Denied; }
  // Resolves "denied". With a legacy callback, a task calls it first and then resolves the promise.
  static RefPtr<Promise> requestPermission(dom::ExecutionContext* context = nullptr,
                                           RefPtr<NotificationPermissionCallback> callback = nullptr);
  static unsigned long maxActions() { return 2; }

  dom::EventListener* attributeEventHandler(const AtomicString& type) override { return handlers_.get(type); }
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
    handlers_.set(this, type, std::move(listener));
  }
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(click)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(show)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(error)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(close)
  void traceJS(JSTracer& tracer) const override {
    dom::EventTarget::traceJS(tracer);
    handlers_.trace(tracer);
  }
  // The wrapper (and so its listeners) stays alive until the queued "error" event has been dispatched.
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return errorPending_; }

 private:
  Notification(String title, NotificationOptions options) : title_(std::move(title)), options_(std::move(options)) {}
  String title_;
  NotificationOptions options_;
  html::EventHandlerMap handlers_;
  bool errorPending_ = false;
};

// Clipboard API §5: the object exists only in secure contexts (navigator.clipboard is [SecureContext]).
class Clipboard final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Clipboard> create() { return adoptRef(new Clipboard()); }
  RefPtr<Promise> readText();                // rejects NotAllowedError
  RefPtr<Promise> writeText(const String&);  // through the installed clipboard hook, else rejects NotAllowedError
  RefPtr<Promise> read();                    // rejects NotAllowedError
  RefPtr<Promise> write(bool hasItems);      // resolves for an empty item list; ClipboardItem is not implemented
  // To be installed by the browser (status-w4) with Editor::setClipboardText; without a hook writeText rejects.
  static void setWriteHook(std::function<void(const String&)> hook);

 private:
  Clipboard() = default;
};

// Vibration API §4.1: always false (no vibration hardware).
inline bool vibrate() { return false; }

// Fullscreen API §4.1 requestFullscreen(): without user activation Chrome rejects with TypeError "Permissions check
// failed"; this engine never grants activation to a fullscreen request.
RefPtr<Promise> rejectFullscreenRequest();
// Fullscreen API §4.2 exitFullscreen(): no fullscreen element, so TypeError "Document not active" (Chrome 159).
RefPtr<Promise> rejectExitFullscreenRequest();
// Pointer Lock §3.1 requestPointerLock(): NotAllowedError, a user gesture is required (Chrome 159 message).
RefPtr<Promise> rejectPointerLockRequest();

// Screen Orientation §2.1 OrientationType.
enum class OrientationType : uint8_t { PortraitPrimary, PortraitSecondary, LandscapePrimary, LandscapeSecondary };

// Screen Orientation §4: the device reports landscape-primary at angle 0 and refuses locks.
class ScreenOrientation final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<ScreenOrientation> create() { return adoptRef(new ScreenOrientation()); }
  OrientationType type() const { return OrientationType::LandscapePrimary; }
  unsigned short angle() const { return 0; }
  // §4.3 lock(): an unknown OrientationLockType rejects TypeError; every valid type rejects NotSupportedError.
  RefPtr<Promise> lock(const String& orientation);
  void unlock() {}
  static bool isOrientationLockType(StringView value);

  // onchange is accepted and stored; the orientation never changes.
  dom::EventListener* attributeEventHandler(const AtomicString& type) override { return handlers_.get(type); }
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
    handlers_.set(this, type, std::move(listener));
  }
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(change)
  void traceJS(JSTracer& tracer) const override {
    dom::EventTarget::traceJS(tracer);
    handlers_.trace(tracer);
  }

 private:
  ScreenOrientation() = default;
  html::EventHandlerMap handlers_;
};
RefPtr<Promise> rejectOrientationLock();

// Installs the DeviceMotionEvent and DeviceOrientationEvent factories in dom's createEvent table (DOM §4.5). Idempotent.
void registerDeviceEventInterfaces();

}  // namespace web::webapi
