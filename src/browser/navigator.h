// Navigator (HTML §8.9.1: NavigatorID, NavigatorLanguage, NavigatorOnLine, NavigatorCookies, NavigatorPlugins,
// NavigatorContentUtils, NavigatorConcurrentHardware; WebDriver's webdriver; User-Agent Client Hints' userAgentData;
// HTML §6.4.4 userActivation) with Chrome's macOS identity (ARCHITECTURE.md §15, values captured in
// tests/probes/browser-core/). Partials of other packages (storage, locks, clipboard, permissions, sendBeacon) are
// free functions in webapi. Owner after wave 0: browser-core.
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "js/value.h"

namespace web::browser {

// HTML §6.4.3 "last activation timestamp" and "last history-action activation timestamp" of a Window, in loop seconds;
// shared with navigator.userActivation, which can outlive the Window (a stale reference keeps answering).
struct UserActivationState {
  static constexpr double kNever = -1e300;
  static constexpr double kTransientDurationSeconds = 5;  // HTML: "transient activation duration" (Chrome: 5 s)
  double lastActivation = kNever;
  double lastHistoryAction = kNever;
  bool hasBeenActive() const { return lastActivation != kNever; }
  bool isActive() const;  // uses EventLoop::current()'s clock
  bool hasHistoryActionActivation() const { return hasBeenActive() && lastActivation != lastHistoryAction; }
};

// HTML §6.4.4 UserActivation.
class UserActivation final : public RefCounted<UserActivation>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit UserActivation(std::shared_ptr<UserActivationState> state) : state_(std::move(state)) {}
  bool hasBeenActive() const { return state_->hasBeenActive(); }
  bool isActive() const { return state_->isActive(); }

 private:
  std::shared_ptr<UserActivationState> state_;
};

// HTML §8.9.1.5 NavigatorPlugins with PDF viewer support: the fixed list every browser reports.
class Plugin;
class MimeType final : public RefCounted<MimeType>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  MimeType(String type, Plugin& plugin) : type_(std::move(type)), plugin_(&plugin) {}
  const String& type() const { return type_; }
  String description() const { return "Portable Document Format"; }
  String suffixes() const { return "pdf"; }
  Plugin* enabledPlugin() const { return plugin_; }

 private:
  String type_;
  Plugin* plugin_;  // the arrays below keep every entry alive together
};

class Plugin final : public RefCounted<Plugin>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit Plugin(String name) : name_(std::move(name)) {}
  const String& name() const { return name_; }
  String description() const { return "Portable Document Format"; }
  String filename() const { return "internal-pdf-viewer"; }
  unsigned length() const { return static_cast<unsigned>(mimeTypes_.size()); }
  MimeType* item(unsigned index) const { return index < mimeTypes_.size() ? mimeTypes_[index].get() : nullptr; }
  MimeType* namedItem(const String& name) const;
  std::vector<String> supportedPropertyNames() const;
  void setMimeTypes(std::vector<RefPtr<MimeType>> types) { mimeTypes_ = std::move(types); }

 private:
  String name_;
  std::vector<RefPtr<MimeType>> mimeTypes_;
};

class MimeTypeArray final : public RefCounted<MimeTypeArray>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit MimeTypeArray(std::vector<RefPtr<MimeType>> types) : types_(std::move(types)) {}
  unsigned length() const { return static_cast<unsigned>(types_.size()); }
  MimeType* item(unsigned index) const { return index < types_.size() ? types_[index].get() : nullptr; }
  MimeType* namedItem(const String& name) const;
  std::vector<String> supportedPropertyNames() const;

 private:
  std::vector<RefPtr<MimeType>> types_;
};

class PluginArray final : public RefCounted<PluginArray>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit PluginArray(std::vector<RefPtr<Plugin>> plugins) : plugins_(std::move(plugins)) {}
  void refresh() {}
  unsigned length() const { return static_cast<unsigned>(plugins_.size()); }
  Plugin* item(unsigned index) const { return index < plugins_.size() ? plugins_[index].get() : nullptr; }
  Plugin* namedItem(const String& name) const;
  std::vector<String> supportedPropertyNames() const;

 private:
  std::vector<RefPtr<Plugin>> plugins_;
};

// User-Agent Client Hints §4.
struct NavigatorUABrandVersion {
  std::optional<String> brand, version;
};
struct UALowEntropyJSON {
  std::optional<std::vector<NavigatorUABrandVersion>> brands;
  std::optional<bool> mobile;
  std::optional<String> platform;
};
class NavigatorUAData final : public RefCounted<NavigatorUAData>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static std::vector<NavigatorUABrandVersion> lowEntropyBrands();
  static std::vector<NavigatorUABrandVersion> fullVersionList();
  std::vector<NavigatorUABrandVersion> brands() const { return lowEntropyBrands(); }
  bool mobile() const { return false; }
  String platform() const { return "macOS"; }
  UALowEntropyJSON toJSON() const;
};

class Navigator final : public RefCounted<Navigator>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Navigator> create(String userAgent, std::shared_ptr<UserActivationState> activation = nullptr) {
    return makeRef<Navigator>(std::move(userAgent), std::move(activation));
  }
  Navigator(String userAgent, std::shared_ptr<UserActivationState> activation);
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
  std::vector<String> languages() const { return {"en-US", "en"}; }  // Chrome's default list
  // HTML §8.9.1.2: the FrozenArray is the same object until the languages change, which they never do here.
  js::ValueHandle& languagesArray() { return languagesArray_; }
  void traceJS(JSTracer& tracer) const override { languagesArray_.trace(tracer); }
  bool onLine() const { return true; }
  bool cookieEnabled() const { return true; }
  bool pdfViewerEnabled() const { return true; }
  bool javaEnabled() const { return false; }
  unsigned hardwareConcurrency() const { return 8; }
  bool webdriver() const { return false; }  // ARCHITECTURE.md §15 (Chrome under CDP says true; pages must not see it)
  int maxTouchPoints() const { return 0; }
  // HTML §8.9.1.3: the checks of "register a protocol handler"; the handler itself is never used (no external
  // protocols in this engine), so valid registrations are accepted and dropped.
  void registerProtocolHandler(const String& scheme, const String& url, ExceptionState&);
  void unregisterProtocolHandler(const String& scheme, const String& url, ExceptionState&);
  PluginArray& plugins();
  MimeTypeArray& mimeTypes();
  NavigatorUAData& userAgentData();
  UserActivation& userActivation();

 private:
  void ensurePlugins();
  String userAgent_;
  std::shared_ptr<UserActivationState> activation_;
  js::ValueHandle languagesArray_;
  RefPtr<UserActivation> userActivationObject_;
  RefPtr<NavigatorUAData> uaData_;
  RefPtr<PluginArray> plugins_;
  RefPtr<MimeTypeArray> mimeTypes_;
  std::vector<RefPtr<Plugin>> allPlugins_;
  std::vector<RefPtr<MimeType>> allMimeTypes_;
};

}  // namespace web::browser
