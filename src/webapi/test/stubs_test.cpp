// Deterministic denial stubs (webapi/stubs): the answers and rejections of docs/design/webapi.md §1 "stubs", as
// captured from headless Chrome 157 in tests/probes/webapi-device-stubs/stubs.chrome.json.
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

struct ErrorRecorder : PositionErrorCallback {
  std::vector<std::string> calls;
  void call(unsigned short code, const String& message) override {
    calls.push_back(std::to_string(code) + ":" + message.toUtf8());
  }
};

}  // namespace

TEST(WebapiStubs, PermissionsQueryResolvesDenied) {
  RefPtr<Permissions> permissions = Permissions::create(*documentAt("https://example.com/"));
  ExceptionState es;
  RefPtr<Promise> p = permissions->query(String("geolocation"), es);
  ASSERT_TRUE(p->state() == Promise::State::Fulfilled);
  ASSERT_TRUE(std::holds_alternative<WrappableRef>(p->value()));
  auto* status = static_cast<PermissionStatus*>(std::get<WrappableRef>(p->value()).object);
  EXPECT_TRUE(status->state() == PermissionState::Denied);
  EXPECT_EQ(status->name().toUtf8(), std::string("geolocation"));
}

TEST(WebapiStubs, PermissionsQueryRejectsUnknownNames) {
  RefPtr<Permissions> permissions = Permissions::create(*documentAt("https://example.com/"));
  ExceptionState es;
  RefPtr<Promise> p = permissions->query(String("not-a-permission"), es);
  EXPECT_TRUE(rejectedWith(*p, ExceptionState::Kind::TypeError));
  EXPECT_TRUE(isPermissionName(std::u16string_view(u"clipboard-read")));
  EXPECT_FALSE(isPermissionName(std::u16string_view(u"clipboard_read")));
  EXPECT_FALSE(isPermissionName(std::u16string_view(u"")));
}

TEST(WebapiStubs, GeolocationReportsPermissionDeniedInASecureContext) {
  RefPtr<dom::Document> doc = documentAt("https://example.com/");
  RefPtr<Geolocation> geo = Geolocation::create(*doc);
  auto errors = makeRef<ErrorRecorder>();
  geo->getCurrentPosition(nullptr, errors);
  EXPECT_TRUE(errors->calls.empty());  // a task, never a synchronous callback
  doc->eventLoop().runUntilIdle(10);
  ASSERT_EQ(errors->calls.size(), 1u);
  EXPECT_EQ(errors->calls[0], std::string("1:User denied Geolocation"));
}

TEST(WebapiStubs, GeolocationInsecureOriginsGetChromeMessage) {
  RefPtr<dom::Document> doc = documentAt("http://example.com/");
  RefPtr<Geolocation> geo = Geolocation::create(*doc);
  auto errors = makeRef<ErrorRecorder>();
  long id = geo->watchPosition(nullptr, errors);
  EXPECT_EQ(id, 1L);
  EXPECT_EQ(geo->watchPosition(nullptr, errors), 2L);  // ids count up per watch
  doc->eventLoop().runUntilIdle(10);
  ASSERT_EQ(errors->calls.size(), 2u);
  EXPECT_EQ(errors->calls[0], std::string("1:Only secure origins are allowed (see: https://goo.gl/Y0ZkNV)."));
  geo->clearWatch(id);  // no-op, must not crash
}

TEST(WebapiStubs, NotificationIsDeniedAndConstructible) {
  RefPtr<dom::Document> doc = documentAt("https://example.com/");
  EXPECT_EQ(Notification::permission().toUtf8(), std::string("denied"));
  EXPECT_EQ(Notification::maxActions(), 2ul);
  RefPtr<Notification> n = Notification::create(*doc, String("hello"));
  EXPECT_EQ(n->title().toUtf8(), std::string("hello"));
  RefPtr<Promise> p = Notification::requestPermission();
  ASSERT_TRUE(p->state() == Promise::State::Fulfilled);
  ASSERT_TRUE(std::holds_alternative<String>(p->value()));
  EXPECT_EQ(std::get<String>(p->value()).toUtf8(), std::string("denied"));
}

TEST(WebapiStubs, VibrateIsFalse) {
  RefPtr<dom::Document> doc = documentAt("https://example.com/");
  EXPECT_FALSE(vibrate(*doc));
}

TEST(WebapiStubs, ClipboardExistsOnlyInSecureContexts) {
  EXPECT_TRUE(Clipboard::isExposed(*documentAt("https://example.com/")));
  EXPECT_FALSE(Clipboard::isExposed(*documentAt("http://example.com/")));
}

TEST(WebapiStubs, ClipboardReadRejectsAndWriteUsesTheHook) {
  RefPtr<Clipboard> clipboard = Clipboard::create();
  EXPECT_TRUE(rejectedWithDOM(*clipboard->readText(), DOMExceptionCode::NotAllowedError));
  EXPECT_TRUE(rejectedWithDOM(*clipboard->read(), DOMExceptionCode::NotAllowedError));
  EXPECT_TRUE(rejectedWithDOM(*clipboard->write(), DOMExceptionCode::NotAllowedError));
  std::string written;
  Clipboard::setWriteHook([&written](const String& text) { written = text.toUtf8(); });
  RefPtr<Promise> p = clipboard->writeText(String("copied"));
  EXPECT_TRUE(p->state() == Promise::State::Fulfilled);
  EXPECT_EQ(written, std::string("copied"));
  Clipboard::setWriteHook(nullptr);
  EXPECT_TRUE(clipboard->writeText(String("dropped"))->state() == Promise::State::Fulfilled);
}

TEST(WebapiStubs, FullscreenAndPointerLockReject) {
  EXPECT_TRUE(rejectedWith(*rejectFullscreenRequest(), ExceptionState::Kind::TypeError));
  EXPECT_TRUE(rejectedWith(*rejectExitFullscreenRequest(), ExceptionState::Kind::TypeError));
  EXPECT_TRUE(rejectedWithDOM(*rejectPointerLockRequest(), DOMExceptionCode::NotAllowedError));
  EXPECT_TRUE(fullscreenElement() == nullptr);
}

TEST(WebapiStubs, ScreenOrientationReportsLandscapeAndRefusesLocks) {
  RefPtr<ScreenOrientation> o = ScreenOrientation::create();
  EXPECT_TRUE(o->type() == OrientationType::LandscapePrimary);
  EXPECT_EQ(static_cast<int>(o->angle()), 0);
  ExceptionState es;
  EXPECT_TRUE(rejectedWithDOM(*o->lock(String("landscape"), es), DOMExceptionCode::NotSupportedError));
  ExceptionState bad;
  EXPECT_TRUE(rejectedWith(*o->lock(String("sideways"), bad), ExceptionState::Kind::TypeError));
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
  EXPECT_FALSE(e.acceleration().x.has_value());
  EXPECT_FALSE(e.accelerationIncludingGravity().y.has_value());
  EXPECT_FALSE(e.rotationRate().z.has_value());
  EXPECT_FALSE(e.interval().has_value());
}
