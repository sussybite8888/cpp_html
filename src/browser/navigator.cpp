// Navigator. Owner after wave 0: browser-core.
#include "browser/navigator.h"

namespace web::browser {

String Navigator::defaultUserAgent() {
  return "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) "
         "Chrome/155.0.0.0 Safari/537.36";
}

// HTML §8.9.1.1 appVersion: the user agent string after "Mozilla/" (Chrome's behaviour).
String Navigator::appVersion() const {
  static const char16_t kPrefix[] = u"Mozilla/";
  return userAgent_.startsWith(kPrefix) ? userAgent_.substring(8) : userAgent_;
}

}  // namespace web::browser
