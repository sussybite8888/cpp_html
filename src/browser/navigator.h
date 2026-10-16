// Navigator (HTML §8.9.1: NavigatorID, NavigatorLanguage, NavigatorOnLine, NavigatorCookies, NavigatorPlugins,
// NavigatorContentUtils, NavigatorConcurrentHardware; WebDriver's webdriver) with Chrome's macOS identity
// (ARCHITECTURE.md §15). Partials of other packages (storage, locks, clipboard, permissions, sendBeacon) are free
// functions in webapi. Owner after wave 0: browser-core.
#pragma once

#include <vector>

#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"

namespace web::browser {

class Navigator final : public RefCounted<Navigator>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Navigator> create(String userAgent) { return makeRef<Navigator>(std::move(userAgent)); }
  explicit Navigator(String userAgent) : userAgent_(std::move(userAgent)) {}
  static String defaultUserAgent();  // ARCHITECTURE.md §15

  String appCodeName() const { return "Mozilla"; }
  String appName() const { return "Netscape"; }
  String appVersion() const;  // userAgent without the leading "Mozilla/"
  String platform() const { return "MacIntel"; }
  String product() const { return "Gecko"; }
  String productSub() const { return "20030107"; }
  const String& userAgent() const { return userAgent_; }
  String vendor() const { return "Google Inc."; }
  String vendorSub() const { return String::emptyString(); }
  String language() const { return "en-US"; }
  std::vector<String> languages() const { return {"en-US"}; }  // FrozenArray
  bool onLine() const { return true; }
  bool cookieEnabled() const { return true; }
  bool pdfViewerEnabled() const { return true; }
  bool javaEnabled() const { return false; }
  unsigned hardwareConcurrency() const { return 8; }
  bool webdriver() const { return false; }
  unsigned maxTouchPoints() const { return 0; }

 private:
  String userAgent_;
};

}  // namespace web::browser
