// Cookies (RFC 6265bis): Set-Cookie parsing, storage, matching, SameSite,
// Secure/HttpOnly, expiry/max-age, path/domain defaults, cookie prefixes,
// public-suffix check (a compact embedded PSL for the common suffixes), and
// document.cookie get/set semantics. In-memory only (no persistence).
#pragma once

#include <string>
#include <vector>

#include "url/url.h"

namespace web::loader {

struct Cookie {
  std::string name, value, domain, path;
  double expires = 0;  // ms since epoch; 0 = session
  bool hostOnly = true, secure = false, httpOnly = false;
  enum class SameSite : uint8_t { None, Lax, Strict, Unspecified } sameSite = SameSite::Unspecified;
  double creationTime = 0, lastAccess = 0;
};

class CookieJar {
 public:
  // Stores a Set-Cookie header value received from `url`. Returns false if rejected.
  bool setCookieFromHeader(const url::URL& url, const std::string& setCookie, bool fromHttp);
  // Cookie header value for a request (RFC 6265 §5.4); empty if none.
  std::string cookieHeader(const url::URL& url, bool sameSiteContext, bool forHttp) const;
  // document.cookie
  std::string documentCookie(const url::URL& documentUrl) const;
  bool setDocumentCookie(const url::URL& documentUrl, const std::string& value);
  void clear();
  const std::vector<Cookie>& all() const { return cookies_; }

 private:
  std::vector<Cookie> cookies_;
};

}  // namespace web::loader
