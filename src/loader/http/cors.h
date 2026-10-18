// CORS (Fetch Standard, https://fetch.spec.whatwg.org): safelists (§2.2), "CORS check" (§4.9), CORS-preflight fetch
// evaluation (§4.8) and the CORS-preflight cache (§4.9), CORS-exposed header filtering (§3.1.7).
#pragma once

#include <map>
#include <string>
#include <vector>

#include "loader/resource_loader.h"

namespace web::loader {

bool isCorsSafelistedMethod(std::string_view method);  // GET, HEAD, POST
bool isCorsSafelistedRequestHeader(std::string_view lowercaseName, std::string_view value);
// "CORS-unsafe request-header names" (sorted, unique, lowercase).
std::vector<std::string> corsUnsafeRequestHeaderNames(const HttpHeaders& headers);
// Whether a cross-origin request needs a preflight (the "use-CORS-preflight flag" rule of §4.1 main fetch).
bool needsCorsPreflight(const std::string& method, const HttpHeaders& headers);

// §4.9 "CORS check": `origin` is the serialized request origin ("null" for opaque / tainted origins).
bool corsCheck(const HttpHeaders& response, const std::string& origin, bool credentialsInclude);

struct PreflightOutcome {
  bool ok = false;
  std::vector<std::string> methods, headers;  // Access-Control-Allow-Methods / -Headers (headers lowercased)
  double maxAgeSeconds = 5;                   // Chrome caps at 7200
};
// §4.8 steps 7-13 on the OPTIONS response.
PreflightOutcome evaluatePreflight(int status, const HttpHeaders& response, const std::string& origin, bool credentialsInclude,
                                   const std::string& method, const std::vector<std::string>& unsafeHeaders);

class PreflightCache {
 public:
  void store(const std::string& origin, const url::URL& url, bool credentialsInclude, const PreflightOutcome& outcome, double nowMs);
  // True when a live entry already authorises `method` and every header in `unsafeHeaders`.
  bool allows(const std::string& origin, const url::URL& url, bool credentialsInclude, const std::string& method,
              const std::vector<std::string>& unsafeHeaders, double nowMs);
  size_t size() const { return entries_.size(); }
  void clear() { entries_.clear(); }

 private:
  struct Entry { PreflightOutcome outcome; double expiresMs; };
  std::map<std::string, Entry> entries_;
};

// §3.1.7 "CORS-exposed header-name list" applied to a cross-origin response's headers. NOTE: HttpLoad delivers the
// full header set in ResourceResponse.headers; the fetch/XHR layer (webapi) must call this for cross-origin
// (CORS-tainted) responses before exposing headers to script, until ResourceResponse records its tainting.
HttpHeaders corsFilteredHeaders(const HttpHeaders& response, bool credentialsInclude);

}  // namespace web::loader
