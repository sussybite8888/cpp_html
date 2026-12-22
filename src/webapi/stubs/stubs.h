// Deterministic denial stubs (ARCHITECTURE.md §19, docs/design/webapi.md §1 "stubs"). The answers are the ones headless
// Chrome 159 gives, as captured by tests/probes/webapi-device-stubs/ (stubs.js, stubs.chrome.json, names.chrome.json):
//   Permissions.query -> PermissionStatus with the Chrome status.name and state from kPermissionTable (stubs.cpp), the
//     state being "denied" in an insecure context (except storage-access, "prompt");
//     names Chrome does not accept reject TypeError, and push without userVisibleOnly rejects NotSupportedError;
//   Geolocation -> GeolocationPositionError code 1 (PERMISSION_DENIED) delivered on a task;
//   Notification "denied", maxActions 2, constructible (no notification is shown);
//   navigator.vibrate -> false; navigator.clipboard exists only in secure contexts (Clipboard API §5.1);
//   Clipboard.readText/read reject NotAllowedError; writeText goes through the installed clipboard hook;
//   Element.requestFullscreen rejects TypeError, Document.exitFullscreen rejects TypeError, fullscreenElement is null;
//   requestPointerLock rejects NotAllowedError (Pointer Lock §3.1); screen.orientation: landscape-primary, angle 0,
//   lock() rejects NotSupportedError (Screen Orientation §4.3), unlock() is a no-op;
//   DeviceMotionEvent / DeviceOrientationEvent are real Events whose sensor members are null (no sensors).
// Owner: webapi-device-stubs. The JS bindings are in stubs_bindings.cpp; createEvent factories are registered by
// registerDeviceEventInterfaces(), which runs from a static initializer in stubs.cpp and may be called again.
#pragma once

#include <functional>
#include <optional>

#include "base/event_loop.h"
#include "dom/execution_context.h"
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

 private:
  PermissionStatus(String name, PermissionState state) : name_(std::move(name)), state_(state) {}
  String name_;
  PermissionState state_;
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

// Geolocation API §5: every request calls the error callback with PERMISSION_DENIED (code 1) on a task.
class Geolocation final : public RefCounted<Geolocation>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Geolocation> create(dom::ExecutionContext& context);
  void getCurrentPosition(RefPtr<PositionErrorCallback> errorCallback);
  long watchPosition(RefPtr<PositionErrorCallback> errorCallback);
  void clearWatch(long) {}

 private:
  dom::ExecutionContext* context_ = nullptr;
  long nextWatchId_ = 1;
};

// Notifications API §4 NotificationPermission.
enum class NotificationPermission : uint8_t { Default, Granted, Denied };

// Notifications API §4: permission is always "denied"; the constructor succeeds and shows nothing (Chrome 159).
class Notification final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Notification> create(dom::ExecutionContext&, const String& title) {
    return adoptRef(new Notification(title));
  }
  const String& title() const { return title_; }
  static NotificationPermission permission() { return NotificationPermission::Denied; }
  static RefPtr<Promise> requestPermission();
  static unsigned long maxActions() { return 2; }

 private:
  explicit Notification(String title) : title_(std::move(title)) {}
  String title_;
};

// Clipboard API §5: the object exists only in secure contexts (navigator.clipboard is [SecureContext]).
class Clipboard final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Clipboard> create() { return adoptRef(new Clipboard()); }
  RefPtr<Promise> readText();                // rejects NotAllowedError
  RefPtr<Promise> writeText(const String&);  // through the installed clipboard hook
  RefPtr<Promise> read();                    // rejects NotAllowedError
  RefPtr<Promise> write(bool hasItems);      // resolves for an empty item list; ClipboardItem is not implemented
  // Installed by the browser (status-w4) to Editor::setClipboardText; without a hook writeText drops the text.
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

 private:
  ScreenOrientation() = default;
};
RefPtr<Promise> rejectOrientationLock();

// Installs the DeviceMotionEvent and DeviceOrientationEvent factories in dom's createEvent table (DOM §4.5). Idempotent.
void registerDeviceEventInterfaces();

}  // namespace web::webapi
