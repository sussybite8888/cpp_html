// Navigator. Owner after wave 0: browser-core.
#include "browser/navigator.h"

#include <algorithm>

#include "base/event_loop.h"

namespace web::browser {

namespace {
// The Chrome this engine compares against (tests/probes/browser-core/ua_data.chrome.json).
constexpr const char* kChromeMajor = "156";
constexpr const char* kChromeFull = "156.0.8078.81";
constexpr const char* kGreaseBrand = "Not:A-Brand";
constexpr const char* kGreaseMajor = "8";
constexpr const char* kGreaseFull = "8.0.0.0";

template <class List>
auto* findNamed(const List& list, const String& name, const String& (*nameOf)(const typename List::value_type&)) {
  auto it = std::find_if(list.begin(), list.end(), [&](const auto& e) { return nameOf(e) == name; });
  return it == list.end() ? nullptr : it->get();
}
const String& pluginName(const RefPtr<Plugin>& p) { return p->name(); }
const String& mimeName(const RefPtr<MimeType>& m) { return m->type(); }
template <class List>
std::vector<String> namesOf(const List& list, const String& (*nameOf)(const typename List::value_type&)) {
  std::vector<String> out;
  for (const auto& e : list) out.push_back(nameOf(e));
  return out;
}
}  // namespace

bool UserActivationState::isActive() const {
  EventLoop* loop = EventLoop::current();
  return hasBeenActive() && loop && loop->now() - lastActivation <= kTransientDurationSeconds;
}

Navigator::Navigator(String userAgent, std::shared_ptr<UserActivationState> activation)
    : userAgent_(std::move(userAgent)),
      activation_(activation ? std::move(activation) : std::make_shared<UserActivationState>()) {}

String Navigator::defaultUserAgent() {
  return String::fromUtf8("Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/" +
                          std::string(kChromeMajor) + ".0.0.0 Safari/537.36");
}

// HTML §8.9.1.1 appVersion: the user agent string after "Mozilla/" (Chrome's behaviour).
String Navigator::appVersion() const {
  static const char16_t kPrefix[] = u"Mozilla/";
  return userAgent_.startsWith(kPrefix) ? userAgent_.substring(8) : userAgent_;
}

// HTML §8.9.1.3 "normalize protocol handler parameters", as far as an error is observable: the scheme must be safelisted
// or web+<lowercase letters>, and the URL must contain %s and parse.
void Navigator::registerProtocolHandler(const String& scheme, const String& url, ExceptionState& es) {
  static const char* const kSafelist[] = {"bitcoin", "cabal", "dat", "did", "dweb", "ethereum", "ftp", "ftps", "geo", "gopher",
                                          "im", "ipfs", "ipns", "irc", "ircs", "magnet", "mailto", "matrix", "mms", "news",
                                          "nntp", "openpgp4fpr", "sftp", "sip", "sms", "smsto", "ssb", "ssh", "tel", "urn",
                                          "webcal", "wtai", "xmpp"};
  std::string lower = scheme.toUtf8();
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  bool ok = std::any_of(std::begin(kSafelist), std::end(kSafelist), [&](const char* s) { return lower == s; });
  if (!ok && lower.rfind("web+", 0) == 0 && lower.size() > 4)
    ok = std::all_of(lower.begin() + 4, lower.end(), [](char c) { return c >= 'a' && c <= 'z'; });
  if (!ok) {
    es.throwSecurityError("The scheme '" + scheme + "' doesn't belong to the scheme allowlist.");
    return;
  }
  if (url.toUtf8().find("%s") == std::string::npos)
    es.throwDOMException(DOMExceptionCode::SyntaxError, "The url provided ('" + url + "') does not contain '%s'.");
}

void Navigator::unregisterProtocolHandler(const String& scheme, const String& url, ExceptionState& es) {
  registerProtocolHandler(scheme, url, es);
}

// HTML §8.9.1.5: "the PDF viewer plugins" in the specified order, each with the two PDF MIME types; the arrays share one
// object per MIME type and the enabledPlugin of each is the first plugin.
void Navigator::ensurePlugins() {
  if (plugins_) return;
  for (const char* name : {"PDF Viewer", "Chrome PDF Viewer", "Chromium PDF Viewer", "Microsoft Edge PDF Viewer", "WebKit built-in PDF"})
    allPlugins_.push_back(makeRef<Plugin>(String(name)));
  for (const char* type : {"application/pdf", "text/pdf"}) allMimeTypes_.push_back(makeRef<MimeType>(String(type), *allPlugins_[0]));
  for (const RefPtr<Plugin>& plugin : allPlugins_) plugin->setMimeTypes(allMimeTypes_);
  plugins_ = makeRef<PluginArray>(allPlugins_);
  mimeTypes_ = makeRef<MimeTypeArray>(allMimeTypes_);
}

PluginArray& Navigator::plugins() {
  ensurePlugins();
  return *plugins_;
}
MimeTypeArray& Navigator::mimeTypes() {
  ensurePlugins();
  return *mimeTypes_;
}

MimeType* Plugin::namedItem(const String& name) const { return findNamed(mimeTypes_, name, &mimeName); }
std::vector<String> Plugin::supportedPropertyNames() const { return namesOf(mimeTypes_, &mimeName); }
MimeType* MimeTypeArray::namedItem(const String& name) const { return findNamed(types_, name, &mimeName); }
std::vector<String> MimeTypeArray::supportedPropertyNames() const { return namesOf(types_, &mimeName); }
Plugin* PluginArray::namedItem(const String& name) const { return findNamed(plugins_, name, &pluginName); }
std::vector<String> PluginArray::supportedPropertyNames() const { return namesOf(plugins_, &pluginName); }

UserActivation& Navigator::userActivation() {
  if (!userActivationObject_) userActivationObject_ = makeRef<UserActivation>(activation_);
  return *userActivationObject_;
}

NavigatorUAData& Navigator::userAgentData() {
  if (!uaData_) uaData_ = makeRef<NavigatorUAData>();
  return *uaData_;
}

std::vector<NavigatorUABrandVersion> NavigatorUAData::lowEntropyBrands() {
  auto make = [](const char* brand, const char* version) {
    return NavigatorUABrandVersion{String(brand), String(version)};
  };
  return {make(kGreaseBrand, kGreaseMajor), make("Chromium", kChromeMajor), make("Google Chrome", kChromeMajor)};
}

std::vector<NavigatorUABrandVersion> NavigatorUAData::fullVersionList() {
  auto make = [](const char* brand, const char* version) {
    return NavigatorUABrandVersion{String(brand), String(version)};
  };
  return {make(kGreaseBrand, kGreaseFull), make("Chromium", kChromeFull), make("Google Chrome", kChromeFull)};
}

UALowEntropyJSON NavigatorUAData::toJSON() const { return {brands(), mobile(), platform()}; }

}  // namespace web::browser
