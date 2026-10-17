// Cookies (RFC 6265bis, draft-ietf-httpbis-rfc6265bis): Set-Cookie parsing, storage, matching, SameSite,
// Secure/HttpOnly, expiry/max-age, path/domain defaults, cookie prefixes, a compact embedded public-suffix list
// for the common multi-label suffixes (ARCHITECTURE.md §12 documents the deviation from a full PSL), and
// document.cookie get/set semantics. In-memory only (no persistence).
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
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

// How a request relates to the "site for cookies" (RFC 6265bis §5.2 "same-site" / §5.8.3 step 1.3).
enum class SiteContext : uint8_t {
  SameSite,                 // every URL in the chain is same-site with the initiator: all cookies
  CrossSiteSafeTopLevel,    // top-level navigation with a safe method: SameSite=Lax (and None) cookies
  CrossSiteUnsafeTopLevel,  // top-level navigation with an unsafe method: Lax-by-default cookies <= 2 min old only
  CrossSite,                // everything else: SameSite=None only
};

class CookieJar {
 public:
  static constexpr size_t kMaxCookiesPerDomain = 180, kMaxCookies = 3000;  // Chrome's limits
  static constexpr double kMaxLifetimeMs = 400.0 * 24 * 3600 * 1000;       // Chrome caps Expires/Max-Age at 400 days

  // Stores a Set-Cookie header value received from `url` (RFC 6265bis §5.7). Returns false if rejected.
  bool setCookieFromHeader(const url::URL& url, const std::string& setCookie, bool fromHttp);
  bool setCookieFromHeader(const url::URL& url, const std::string& setCookie, bool fromHttp, SiteContext context);
  // Cookie header value for a request (§5.8.3); empty if none. `sameSiteContext` true = SiteContext::SameSite.
  std::string cookieHeader(const url::URL& url, bool sameSiteContext, bool forHttp) const;
  std::string cookieHeader(const url::URL& url, SiteContext context, bool forHttp) const;
  // document.cookie
  std::string documentCookie(const url::URL& documentUrl) const;
  bool setDocumentCookie(const url::URL& documentUrl, const std::string& value);
  void clear();
  size_t size() const { return cookies_.size(); }
  const std::vector<Cookie>& all() const { return cookies_; }
  // Test hook: replaces the wall clock (ms since epoch).
  void setClock(std::function<double()> clock) { clock_ = std::move(clock); }

 private:
  double now() const;
  bool expired(const Cookie& c, double t) const { return c.expires != 0 && c.expires <= t; }
  void evict();
  mutable std::vector<Cookie> cookies_;
  std::function<double()> clock_;
};

// --- shared helpers (also used by the cache and CORS code) ----------------------------------------------------
// "Cookie date" parsing (§5.1.1, also accepts every HTTP-date format of RFC 9110 §5.6.7); ms since the epoch.
std::optional<double> parseHttpDate(std::string_view s);
std::string formatHttpDate(double msSinceEpoch);  // IMF-fixdate
bool domainMatches(std::string_view host, std::string_view cookieDomain);  // §5.1.3
bool pathMatches(std::string_view requestPath, std::string_view cookiePath);  // §5.1.4
std::string defaultCookiePath(std::string_view uriPath);                  // §5.1.4
// Compact public-suffix approximation: number of labels in the public suffix of `host` (>= 1).
size_t publicSuffixLabels(std::string_view host);
bool isPublicSuffix(std::string_view host);
// Registrable domain (eTLD+1) or empty when `host` is a public suffix, an IP address or a single label.
std::string registrableDomain(std::string_view host);
// Schemeful same-site (scheme equal and the registrable domains, or hosts if none, equal).
bool isSameSite(const url::URL& a, const url::URL& b);
// Secure Contexts "potentially trustworthy" origin: https, wss, file, or a loopback / .localhost host.
bool isPotentiallyTrustworthy(const url::URL& u);

}  // namespace web::loader
