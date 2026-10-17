#include "loader/http/cors.h"

#include <algorithm>

#include "base/string_utils.h"
#include "loader/http/http_util.h"

namespace web::loader {
namespace {
bool listHas(const std::vector<std::string>& list, std::string_view v, bool caseInsensitive) {
  for (const std::string& s : list)
    if (caseInsensitive ? equalIgnoringASCIICase(s, v) : s == v) return true;
  return false;
}
std::string preflightKey(const std::string& origin, const url::URL& url, bool cred) {
  return origin + "|" + url.serialize(true) + (cred ? "|1" : "|0");
}
}  // namespace

bool isCorsSafelistedMethod(std::string_view m) { return m == "GET" || m == "HEAD" || m == "POST"; }

// §2.2 "CORS-safelisted request-header" (with the "CORS-unsafe request-header byte" set).
bool isCorsSafelistedRequestHeader(std::string_view name, std::string_view value) {
  if (value.size() > 128) return false;
  auto unsafeByte = [](unsigned char c) {
    return (c < 0x20 && c != 0x09) || c == 0x7f || std::string_view("\"():<>?@[\\]{}").find(static_cast<char>(c)) != std::string_view::npos;
  };
  auto digits = [](std::string_view s) { return std::all_of(s.begin(), s.end(), [](unsigned char c) { return isASCIIDigit(c); }); };
  if (name == "accept") return !std::any_of(value.begin(), value.end(), unsafeByte);
  if (name == "accept-language" || name == "content-language")
    return std::all_of(value.begin(), value.end(), [](unsigned char c) { return isASCIIAlphanumeric(c) || std::string_view(" *,-.;=").find(static_cast<char>(c)) != std::string_view::npos; });
  if (name == "content-type") {
    if (std::any_of(value.begin(), value.end(), unsafeByte)) return false;
    std::string essence, charset;
    parseContentType(std::string(value), essence, charset);
    return essence == "application/x-www-form-urlencoded" || essence == "multipart/form-data" || essence == "text/plain";
  }
  if (name == "range") {  // a single "bytes=N-" / "bytes=N-M" range
    if (value.substr(0, 6) != "bytes=") return false;
    std::string_view r = value.substr(6);
    size_t dash = r.find('-');
    return dash != 0 && dash != std::string_view::npos && digits(r.substr(0, dash)) && digits(r.substr(dash + 1));
  }
  return false;
}

std::vector<std::string> corsUnsafeRequestHeaderNames(const HttpHeaders& headers) {
  std::vector<std::string> unsafe;
  size_t safelistedBytes = 0;
  for (const auto& [name, value] : headers.list) {
    if (isCorsSafelistedRequestHeader(name, value)) safelistedBytes += name.size() + value.size();
    else unsafe.push_back(name);
  }
  if (safelistedBytes > 1024)  // §2.2 "CORS-unsafe request-header names" step 3: oversize safelisted headers become unsafe
    for (const auto& [name, value] : headers.list)
      if (isCorsSafelistedRequestHeader(name, value)) unsafe.push_back(name);
  std::sort(unsafe.begin(), unsafe.end());
  unsafe.erase(std::unique(unsafe.begin(), unsafe.end()), unsafe.end());
  return unsafe;
}

bool needsCorsPreflight(const std::string& method, const HttpHeaders& headers) {
  return !isCorsSafelistedMethod(method) || !corsUnsafeRequestHeaderNames(headers).empty();
}

bool corsCheck(const HttpHeaders& response, const std::string& origin, bool credentialsInclude) {
  std::vector<std::string> acao = response.getAll("access-control-allow-origin");
  if (acao.size() != 1) return false;  // absent or several values (which never equal an origin)
  if (!credentialsInclude && acao[0] == "*") return true;
  if (acao[0] != origin) return false;
  if (!credentialsInclude) return true;
  std::vector<std::string> acac = response.getAll("access-control-allow-credentials");
  return acac.size() == 1 && acac[0] == "true";
}

PreflightOutcome evaluatePreflight(int status, const HttpHeaders& response, const std::string& origin, bool cred, const std::string& method,
                                   const std::vector<std::string>& unsafeHeaders) {
  PreflightOutcome out;
  if (!corsCheck(response, origin, cred) || status < 200 || status > 299) return out;
  for (const std::string& m : splitCommaList(response.get("access-control-allow-methods").value_or(""))) out.methods.push_back(m);
  for (const std::string& h : splitCommaList(response.get("access-control-allow-headers").value_or(""))) out.headers.push_back(toASCIILowerString(h));
  bool wildcardMethods = !cred && listHas(out.methods, "*", false);
  if (!isCorsSafelistedMethod(method) && !wildcardMethods && !listHas(out.methods, method, false)) return out;
  bool wildcardHeaders = !cred && listHas(out.headers, "*", false);
  for (const std::string& h : unsafeHeaders)  // "authorization" is never covered by the wildcard (§4.8 step 11)
    if (!listHas(out.headers, h, true) && !(wildcardHeaders && h != "authorization")) return out;
  if (auto age = response.get("access-control-max-age")) {
    std::string a = *age;
    if (!a.empty() && std::all_of(a.begin(), a.end(), [](unsigned char c) { return isASCIIDigit(c); })) {
      double v = 0;
      for (char c : a) v = std::min(v * 10 + (c - '0'), 1e9);
      out.maxAgeSeconds = v;
    }
  }
  out.maxAgeSeconds = std::min(out.maxAgeSeconds, 7200.0);  // Chrome's cap
  out.ok = true;
  return out;
}

void PreflightCache::store(const std::string& origin, const url::URL& url, bool cred, const PreflightOutcome& o, double nowMs) {
  if (o.maxAgeSeconds <= 0) return;
  if (entries_.size() > 1024) entries_.clear();
  entries_[preflightKey(origin, url, cred)] = Entry{o, nowMs + o.maxAgeSeconds * 1000.0};
}

bool PreflightCache::allows(const std::string& origin, const url::URL& url, bool cred, const std::string& method,
                            const std::vector<std::string>& unsafeHeaders, double nowMs) {
  auto it = entries_.find(preflightKey(origin, url, cred));
  if (it == entries_.end()) return false;
  if (it->second.expiresMs <= nowMs) {
    entries_.erase(it);
    return false;
  }
  const PreflightOutcome& o = it->second.outcome;
  if (!isCorsSafelistedMethod(method) && !(!cred && listHas(o.methods, "*", false)) && !listHas(o.methods, method, false)) return false;
  bool wildcard = !cred && listHas(o.headers, "*", false);
  for (const std::string& h : unsafeHeaders)
    if (!listHas(o.headers, h, true) && !(wildcard && h != "authorization")) return false;
  return true;
}

HttpHeaders corsFilteredHeaders(const HttpHeaders& response, bool cred) {
  static const char* kSafe[] = {"cache-control", "content-language", "content-length", "content-type", "expires", "last-modified", "pragma"};
  std::vector<std::string> exposed;
  for (const std::string& h : splitCommaList(response.get("access-control-expose-headers").value_or(""))) exposed.push_back(toASCIILowerString(h));
  bool wildcard = !cred && listHas(exposed, "*", false);
  HttpHeaders out;
  for (const auto& [name, value] : response.list) {
    bool ok = std::find_if(std::begin(kSafe), std::end(kSafe), [&](const char* k) { return name == k; }) != std::end(kSafe) || listHas(exposed, name, false) ||
              (wildcard && name != "set-cookie" && name != "set-cookie2");
    if (ok) out.list.emplace_back(name, value);
  }
  return out;
}

}  // namespace web::loader
