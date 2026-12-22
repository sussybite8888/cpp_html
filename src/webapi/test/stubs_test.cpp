// Deterministic denial stubs (webapi/stubs): the answers and rejections of docs/design/webapi.md §1 "stubs", as
// captured from headless Chrome 159 in tests/probes/webapi-device-stubs/ (stubs.chrome.json, names.chrome.json).
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "dom/document.h"
#include "dom/events/create_event.h"
#include "framework/test.h"
#include "webapi/stubs/device_events.h"
#include "webapi/stubs/stubs.h"

using namespace web;
using namespace web::webapi;

namespace {

RefPtr<dom::Document> documentAt(const char* url) {
  return dom::Document::createHTML(url::URL::parse(std::string_view(url)));
}

bool rejectedWith(const Promise& p, ExceptionState::Kind kind) {
  return p.state() == Promise::State::Rejected && p.rejection().kind == kind;
}

bool rejectedWithDOM(const Promise& p, DOMExceptionCode code) {
  return p.state() == Promise::State::Rejected && p.rejection().kind == ExceptionState::Kind::DOMException &&
         p.rejection().code == code;
}

// The status of a fulfilled permissions query.
PermissionStatus* fulfilledStatus(const Promise& p) {
  if (p.state() != Promise::State::Fulfilled || !std::holds_alternative<WrappableRef>(p.value())) return nullptr;
  return static_cast<PermissionStatus*>(std::get<WrappableRef>(p.value()).object);
}

struct ErrorRecorder : PositionErrorCallback {
  std::vector<std::string> calls;
  void call(RefPtr<GeolocationPositionError> error) override {
    calls.push_back(std::to_string(error->code()) + ":" + error->message().toUtf8());
  }
};

}  // namespace

// Permissions §5.1: the table is Chrome 159's (names.chrome.json), in a top-level secure context.
TEST(WebapiStubs, PermissionsQueryMatchesChromeStatusNames) {
  struct Case {
    const char* name;
    const char* statusName;
    PermissionState state;
  };
  const Case cases[] = {
      {"camera", "video_capture", PermissionState::Prompt},
      {"microphone", "audio_capture", PermissionState::Prompt},
      {"clipboard-read", "clipboard_read", PermissionState::Prompt},
      {"clipboard-write", "clipboard_write", PermissionState::Granted},
      {"accelerometer", "sensors", PermissionState::Granted},
      {"magnetometer", "sensors", PermissionState::Granted},
      {"persistent-storage", "durable_storage", PermissionState::Prompt},
      {"payment-handler", "payment_handler", PermissionState::Granted},
      {"background-sync", "background_sync", PermissionState::Granted},
      {"storage-access", "storage-access", PermissionState::Granted},
      {"local-network-access", "local-network-access", PermissionState::Prompt},
      {"geolocation", "geolocation", PermissionState::Prompt},
      {"notifications", "notifications", PermissionState::Prompt},
  };
  for (const Case& c : cases) {
    RefPtr<Promise> p = Permissions::queryName(String::fromUtf8(c.name), false, true);
    PermissionStatus* status = fulfilledStatus(*p);
    ASSERT_TRUE(status != nullptr) << c.name;
    EXPECT_EQ(status->name().toUtf8(), std::string(c.statusName)) << c.name;
    EXPECT_TRUE(status->state() == c.state) << c.name;
  }
}

TEST(WebapiStubs, PermissionsQueryRejectsNamesChromeRejects) {
  // Not PermissionName values: TypeError.
  for (const char* name : {"usb", "bluetooth", "hid", "serial", "sensors", "clipboard_read", ""}) {
    EXPECT_TRUE(rejectedWith(*Permissions::queryName(String::fromUtf8(name)), ExceptionState::Kind::TypeError)) << name;
  }
  // Names Chrome knows but refuses in this build: TypeError.
  EXPECT_TRUE(rejectedWith(*Permissions::queryName(String("ambient-light-sensor")), ExceptionState::Kind::TypeError));
  EXPECT_TRUE(rejectedWith(*Permissions::queryName(String("fullscreen")), ExceptionState::Kind::TypeError));
  EXPECT_TRUE(rejectedWith(*Permissions::queryName(String("nfc")), ExceptionState::Kind::TypeError));
  EXPECT_TRUE(rejectedWith(*Permissions::queryName(String("speaker-selection")), ExceptionState::Kind::TypeError));
  // push needs userVisibleOnly:true (NotSupportedError otherwise); with it the notifications status resolves.
  EXPECT_TRUE(rejectedWithDOM(*Permissions::queryName(String("push")), DOMExceptionCode::NotSupportedError));
  RefPtr<Promise> pushQuery = Permissions::queryName(String("push"), true, true);
  PermissionStatus* push = fulfilledStatus(*pushQuery);
  ASSERT_TRUE(push != nullptr);
  EXPECT_EQ(push->name().toUtf8(), std::string("notifications"));
  // Insecure contexts: every state is "denied" except storage-access, which is "prompt" (names_insecure.chrome.json).
  RefPtr<Promise> cameraQuery = Permissions::queryName(String("camera"));
  PermissionStatus* camera = fulfilledStatus(*cameraQuery);
  ASSERT_TRUE(camera != nullptr);
  EXPECT_TRUE(camera->state() == PermissionState::Denied);
  RefPtr<Promise> storageQuery = Permissions::queryName(String("storage-access"));
  PermissionStatus* storage = fulfilledStatus(*storageQuery);
  ASSERT_TRUE(storage != nullptr);
  EXPECT_TRUE(storage->state() == PermissionState::Prompt);
  EXPECT_TRUE(isPermissionName(std::u16string_view(u"camera")));
  EXPECT_FALSE(isPermissionName(std::u16string_view(u"usb")));
}

TEST(WebapiStubs, GeolocationReportsPermissionDeniedInASecureContext) {
  RefPtr<dom::Document> doc = documentAt("https://example.com/");
  RefPtr<Geolocation> geo = Geolocation::create(*doc);
  auto errors = makeRef<ErrorRecorder>();
  geo->getCurrentPosition(errors);
  EXPECT_TRUE(errors->calls.empty());  // a task, never a synchronous callback
  doc->eventLoop().runUntilIdle(10);
  ASSERT_EQ(errors->calls.size(), 1u);
  EXPECT_EQ(errors->calls[0], std::string("1:User denied Geolocation"));
}

TEST(WebapiStubs, GeolocationInsecureOriginsGetChromeMessage) {
  RefPtr<dom::Document> doc = documentAt("http://example.com/");
  RefPtr<Geolocation> geo = Geolocation::create(*doc);
  auto errors = makeRef<ErrorRecorder>();
  long id = geo->watchPosition(errors);
  EXPECT_EQ(id, 1L);
  EXPECT_EQ(geo->watchPosition(errors), 2L);  // ids count up per watch
  doc->eventLoop().runUntilIdle(10);
  ASSERT_EQ(errors->calls.size(), 2u);
  EXPECT_EQ(errors->calls[0], std::string("1:Only secure origins are allowed (see: https://goo.gl/Y0ZkNV)."));
  geo->clearWatch(id);  // no-op, must not crash
}

TEST(WebapiStubs, NotificationIsDeniedAndConstructible) {
  RefPtr<dom::Document> doc = documentAt("https://example.com/");
  EXPECT_TRUE(Notification::permission() == NotificationPermission::Denied);
  EXPECT_EQ(Notification::maxActions(), 2ul);
  RefPtr<Notification> n = Notification::create(*doc, String("hello"));
  EXPECT_EQ(n->title().toUtf8(), std::string("hello"));
  RefPtr<Promise> p = Notification::requestPermission();
  ASSERT_TRUE(p->state() == Promise::State::Fulfilled);
  ASSERT_TRUE(std::holds_alternative<String>(p->value()));
  EXPECT_EQ(std::get<String>(p->value()).toUtf8(), std::string("denied"));
}

TEST(WebapiStubs, VibrateIsFalse) { EXPECT_FALSE(vibrate()); }

TEST(WebapiStubs, ClipboardExistsOnlyInSecureContexts) {
  EXPECT_TRUE(documentAt("https://example.com/")->isSecureContext());
  EXPECT_FALSE(documentAt("http://example.com/")->isSecureContext());
}

TEST(WebapiStubs, ClipboardRejectsWithChromeMessagesAndWriteUsesTheHook) {
  RefPtr<Clipboard> clipboard = Clipboard::create();
  RefPtr<Promise> readText = clipboard->readText();
  EXPECT_TRUE(rejectedWithDOM(*readText, DOMExceptionCode::NotAllowedError));
  EXPECT_EQ(readText->rejection().message.toUtf8(),
            std::string("Failed to execute 'readText' on 'Clipboard': Read permission denied."));
  EXPECT_TRUE(rejectedWithDOM(*clipboard->read(), DOMExceptionCode::NotAllowedError));
  // An empty item list resolves (Chrome 159 resolves write([])); a non-empty one rejects, ClipboardItem is not built.
  EXPECT_TRUE(clipboard->write(false)->state() == Promise::State::Fulfilled);
  EXPECT_TRUE(rejectedWithDOM(*clipboard->write(true), DOMExceptionCode::NotAllowedError));
  std::string written;
  Clipboard::setWriteHook([&written](const String& text) { written = text.toUtf8(); });
  RefPtr<Promise> p = clipboard->writeText(String("copied"));
  EXPECT_TRUE(p->state() == Promise::State::Fulfilled);
  EXPECT_EQ(written, std::string("copied"));
  // No hook installed: writeText rejects, as Chrome 159 does (stubs_secure.chrome.json).
  Clipboard::setWriteHook(nullptr);
  EXPECT_TRUE(rejectedWithDOM(*clipboard->writeText(String("dropped")), DOMExceptionCode::NotAllowedError));
}

TEST(WebapiStubs, FullscreenAndPointerLockReject) {
  EXPECT_TRUE(rejectedWith(*rejectFullscreenRequest(), ExceptionState::Kind::TypeError));
  EXPECT_TRUE(rejectedWith(*rejectExitFullscreenRequest(), ExceptionState::Kind::TypeError));
  EXPECT_TRUE(rejectedWithDOM(*rejectPointerLockRequest(), DOMExceptionCode::NotAllowedError));
}

TEST(WebapiStubs, ScreenOrientationReportsLandscapeAndRefusesLocks) {
  RefPtr<ScreenOrientation> o = ScreenOrientation::create();
  EXPECT_TRUE(o->type() == OrientationType::LandscapePrimary);
  EXPECT_EQ(static_cast<int>(o->angle()), 0);
  EXPECT_TRUE(rejectedWithDOM(*o->lock(String("landscape")), DOMExceptionCode::NotSupportedError));
  EXPECT_TRUE(rejectedWith(*o->lock(String("sideways")), ExceptionState::Kind::TypeError));
  EXPECT_TRUE(ScreenOrientation::isOrientationLockType(std::u16string_view(u"portrait-secondary")));
  EXPECT_FALSE(ScreenOrientation::isOrientationLockType(std::u16string_view(u"Landscape")));
  o->unlock();
}

TEST(WebapiStubs, DeviceEventsAreCreatedThroughCreateEvent) {
  registerDeviceEventInterfaces();  // idempotent
  RefPtr<dom::Event> motion = dom::createEventForInterface(std::u16string_view(u"DeviceMotionEvent"));
  ASSERT_TRUE(motion != nullptr);
  EXPECT_EQ(std::string(motion->interfaceName()), std::string("DeviceMotionEvent"));
  RefPtr<dom::Event> orient = dom::createEventForInterface(std::u16string_view(u"deviceorientationevent"));
  ASSERT_TRUE(orient != nullptr);
  EXPECT_EQ(std::string(orient->interfaceName()), std::string("DeviceOrientationEvent"));
  auto* o = static_cast<DeviceOrientationEvent*>(orient.get());
  EXPECT_FALSE(o->alpha().has_value());
  EXPECT_FALSE(o->absolute());
  EXPECT_EQ(orient->type().toUtf8(), std::string(""));
}

TEST(WebapiStubs, DeviceOrientationInitCarriesValues) {
  DeviceOrientationEvent::Init init;
  init.alpha = 1.5;
  init.absolute = true;
  DeviceOrientationEvent e(AtomicString("deviceorientation"), init);
  ASSERT_TRUE(e.alpha().has_value());
  EXPECT_TRUE(*e.alpha() == 1.5);
  EXPECT_FALSE(e.beta().has_value());
  EXPECT_TRUE(e.absolute());
}

TEST(WebapiStubs, DeviceMotionDefaultsAreNull) {
  DeviceMotionEvent e(AtomicString("devicemotion"));
  EXPECT_TRUE(e.acceleration() == nullptr);
  EXPECT_TRUE(e.accelerationIncludingGravity() == nullptr);
  EXPECT_TRUE(e.rotationRate() == nullptr);
  EXPECT_FALSE(e.interval().has_value());
}
