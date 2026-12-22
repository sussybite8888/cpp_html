// Deterministic denial stubs (ARCHITECTURE.md §19, docs/design/webapi.md §1 "stubs"). Every answer is fixed and matches
// headless Chrome 157 as captured by tests/probes/webapi-device-stubs/stubs.js (stubs.chrome.json):
//   Permissions.query -> PermissionStatus "denied" (unknown names reject TypeError, Permissions spec §5.1 step 2);
//   Geolocation -> error code 1 (PERMISSION_DENIED) on a task; Notification "denied", maxActions 2, constructible;
//   navigator.vibrate -> false; navigator.clipboard exists only in secure contexts (HTML §8.3.4 / Clipboard API §5.1),
//   readText/read/write reject NotAllowedError, writeText goes to the browser's in-process clipboard hook;
//   Element.requestFullscreen rejects TypeError, document.exitFullscreen rejects TypeError, fullscreenElement is null;
//   requestPointerLock rejects NotAllowedError (Pointer Lock §3.1); screen.orientation: landscape-primary angle 0,
//   lock() rejects NotSupportedError (Screen Orientation §4.3), unlock() is a no-op;
//   DeviceMotionEvent / DeviceOrientationEvent are real Events whose sensor members are null (no sensors).
// Owner: webapi-device-stubs. The createEvent factories are registered by registerDeviceEventInterfaces(), which runs
// from a static initializer in stubs.cpp and may be called again (idempotent).
#pragma once

#include <functional>
#include <optional>

#include "base/event_loop.h"
#include "dom/execution_context.h"
#include "js/value.h"
#include "webapi/webapi_types.h"

namespace web::dom {
class Element;
}

namespace web::webapi {

enum class PermissionState : uint8_t { Granted, Denied, Prompt };

// Permissions §3 (the PermissionName enum as Chrome 157 exposes it).
bool isPermissionName(StringView name);

class PermissionStatus final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<PermissionStatus> create(String name) { return adoptRef(new PermissionStatus(std::move(name))); }
  PermissionState state() const { return PermissionState::Denied; }
  const String& name() const { return name_; }

 private:
  explicit PermissionStatus(String name) : name_(std::move(name)) {}
  String name_;
};

// Permissions §5.1 query(permissionDesc): the descriptor is an IDL `object` (ScriptValue); its `name` member is the
// PermissionName. An unknown or missing name rejects with TypeError; a known name resolves with a "denied" status.
class Permissions final : public RefCounted<Permissions>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Permissions> create(dom::ExecutionContext&) { return makeRef<Permissions>(); }
  RefPtr<Promise> query(const js::ScriptValue& permissionDesc);
  // The query core for an already-converted `name` (used by query and by hosts without a JS realm).
  static RefPtr<Promise> queryName(const String& name);
};

// Geolocation API §5: every request calls the error callback with PERMISSION_DENIED (code 1).
class PositionErrorCallback : public RefCounted<PositionErrorCallback> {
 public:
  virtual ~PositionErrorCallback() = default;
  virtual void call(unsigned short code, const String& message) = 0;
};
class Geolocation final : public RefCounted<Geolocation>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Geolocation> create(dom::ExecutionContext& context);
  void getCurrentPosition(RefPtr<RefCountedBase> successCallback, RefPtr<PositionErrorCallback> errorCallback);
  long watchPosition(RefPtr<RefCountedBase> successCallback, RefPtr<PositionErrorCallback> errorCallback);
  void clearWatch(long) {}

 private:
  dom::ExecutionContext* context_ = nullptr;
  long nextWatchId_ = 1;
};

// Notifications API §4: permission is always "denied"; the constructor succeeds and shows nothing (Chrome 157).
class Notification final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Notification> create(dom::ExecutionContext&, const String& title) {
    return adoptRef(new Notification(title));
  }
  const String& title() const { return title_; }
  static String permission() { return "denied"; }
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
  static bool isExposed(dom::ExecutionContext& context) { return context.isSecureContext(); }
  RefPtr<Promise> readText();                // rejects NotAllowedError
  RefPtr<Promise> writeText(const String&);  // through the installed clipboard hook
  RefPtr<Promise> read();                    // rejects NotAllowedError
  RefPtr<Promise> write();                   // rejects NotAllowedError
  static void setWriteHook(std::function<void(const String&)> hook);

 private:
  Clipboard() = default;
};

// Vibration API §4.1: always false (no vibration hardware).
inline bool vibrate(dom::ExecutionContext&) { return false; }

// Fullscreen API §4.1 requestFullscreen(): without user activation Chrome rejects with TypeError "Permissions check
// failed"; this engine never grants activation to a fullscreen request.
RefPtr<Promise> rejectFullscreenRequest();
// Fullscreen API §4.2 exitFullscreen(): no fullscreen element, so TypeError "Document not active" (Chrome 157).
RefPtr<Promise> rejectExitFullscreenRequest();
// Document.fullscreenElement (Fullscreen API §4.1): never set, so null.
inline dom::Element* fullscreenElement() { return nullptr; }
// Pointer Lock §3.1 requestPointerLock(): NotAllowedError, a user gesture is required (Chrome 157 message).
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
  // §4.3 lock(): an unknown OrientationLockType rejects TypeError (WebIDL §3.2: argument conversion failures of a
  // promise-returning operation reject); every valid type rejects NotSupportedError.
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
