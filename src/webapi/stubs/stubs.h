// Deterministic denial stubs (ARCHITECTURE.md §19, docs/design/webapi.md §1 "stubs"): Permissions.query ->
// "denied", Geolocation errors with PERMISSION_DENIED, Notification.permission "denied", navigator.vibrate ->
// false, navigator.clipboard.readText rejects (writeText goes to the browser's in-process clipboard),
// requestFullscreen / requestPointerLock / screen.orientation.lock reject.
// Owner after wave 0: webapi-device-stubs. Wave 0: every answer below is already the final deterministic one,
// except the clipboard write hook, which browser-input-focus installs.
#pragma once

#include <functional>

#include "webapi/webapi_types.h"

namespace web::webapi {

enum class PermissionState : uint8_t { Granted, Denied, Prompt };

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

class Permissions final : public RefCounted<Permissions>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Permissions> create(dom::ExecutionContext&) { return makeRef<Permissions>(); }
  RefPtr<Promise> query(const String& permissionName);  // resolves with a "denied" PermissionStatus
};

// Geolocation API §5: every request calls the error callback with PERMISSION_DENIED (code 1).
class PositionErrorCallback : public RefCounted<PositionErrorCallback> {
 public:
  ~PositionErrorCallback() override = default;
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

class Notification final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static String permission() { return "denied"; }
  static RefPtr<Promise> requestPermission() { return Promise::resolved(PromiseValue(String("denied"))); }
  static unsigned long maxActions() { return 0; }
  // The constructor throws TypeError ("Illegal constructor" in Chrome when permission is denied).
  static RefPtr<Notification> create(dom::ExecutionContext&, const String& title, ExceptionState&);
};

class Clipboard final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Clipboard> create() { return adoptRef(new Clipboard()); }
  RefPtr<Promise> readText();               // rejects NotAllowedError
  RefPtr<Promise> writeText(const String&);  // through the installed clipboard hook
  RefPtr<Promise> read();
  RefPtr<Promise> write();
  static void setWriteHook(std::function<void(const String&)> hook);

 private:
  Clipboard() = default;
};

// navigator.vibrate(): always false (Chrome without a vibration device).
inline bool vibrate(dom::ExecutionContext&) { return false; }
// Element.requestFullscreen(), Element.requestPointerLock(), screen.orientation.lock(): rejected promises.
RefPtr<Promise> rejectFullscreenRequest();
RefPtr<Promise> rejectPointerLockRequest();
RefPtr<Promise> rejectOrientationLock();

}  // namespace web::webapi
