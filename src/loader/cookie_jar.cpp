// CookieJar: RFC 6265bis (https://httpwg.org/http-extensions/draft-ietf-httpbis-rfc6265bis.html).
#include "loader/cookie_jar.h"

#include <algorithm>
#include <cstdio>
#include <unordered_set>

#include "base/string_utils.h"
#include "base/time.h"

namespace web::loader {
namespace {

bool isWsp(char c) { return c == ' ' || c == '\t'; }
std::string_view trimWsp(std::string_view s) {
  while (!s.empty() && isWsp(s.front())) s.remove_prefix(1);
  while (!s.empty() && isWsp(s.back())) s.remove_suffix(1);
  return s;
}
// §5.6 step 1: CTL characters other than HTAB make the whole header invalid.
bool hasCtl(std::string_view s) {
  for (unsigned char c : s)
    if ((c < 0x20 && c != '\t') || c == 0x7f) return true;
  return false;
}
bool startsWithNoCase(std::string_view s, std::string_view prefix) {
  return s.size() >= prefix.size() && equalIgnoringASCIICase(s.substr(0, prefix.size()), prefix);
}
bool isIPHost(std::string_view h) {
  if (h.empty()) return false;
  if (h.front() == '[') return true;
  return std::all_of(h.begin(), h.end(), [](char c) { return isASCIIDigit(static_cast<unsigned char>(c)) || c == '.'; });
}
size_t labelCount(std::string_view h) { return static_cast<size_t>(std::count(h.begin(), h.end(), '.')) + 1; }

// Days since 1970-01-01 of a proleptic Gregorian date (Howard Hinnant's algorithm).
int64_t daysFromCivil(int64_t y, int m, int d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int64_t yoe = y - era * 400;
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}
void civilFromDays(int64_t z, int64_t& y, int& m, int& d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const int64_t doe = z - era * 146097;
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  y = yoe + era * 400;
  const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int64_t mp = (5 * doy + 2) / 153;
  d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
  y += m <= 2;
}

// Parses 1*max digits at the start of `t`; the rest must be empty or start with a non-digit (§5.1.1 grammar).
bool leadingNumber(std::string_view t, size_t minDigits, size_t maxDigits, int& out, std::string_view& rest) {
  size_t n = 0;
  int v = 0;
  while (n < t.size() && n < maxDigits && isASCIIDigit(static_cast<unsigned char>(t[n]))) v = v * 10 + (t[n++] - '0');
  if (n < minDigits || (n < t.size() && isASCIIDigit(static_cast<unsigned char>(t[n])))) return false;
  out = v;
  rest = t.substr(n);
  return true;
}

// Common multi-label public suffixes (a compact stand-in for publicsuffix.org's list; every unlisted TLD counts as a
// one-label suffix as the PSL's default "*" rule says).
const std::unordered_set<std::string_view>& suffixSet() {
  static const std::unordered_set<std::string_view> set = {
      "co.uk", "org.uk", "ac.uk", "gov.uk", "me.uk", "ltd.uk", "plc.uk", "net.uk", "sch.uk",
      "com.au", "net.au", "org.au", "edu.au", "gov.au", "co.nz", "org.nz", "net.nz", "govt.nz", "ac.nz",
      "co.jp", "ne.jp", "or.jp", "ac.jp", "go.jp", "co.kr", "or.kr", "co.in", "net.in", "org.in", "gov.in", "ac.in",
      "com.cn", "net.cn", "org.cn", "gov.cn", "edu.cn", "com.hk", "com.tw", "com.sg", "com.my", "com.ph", "com.vn",
      "com.br", "net.br", "org.br", "gov.br", "com.mx", "com.ar", "com.co", "com.pe", "com.ve", "com.tr", "com.ua",
      "co.za", "org.za", "co.il", "org.il", "co.id", "co.th", "co.ke", "com.ng", "com.eg", "com.sa", "com.pl",
      "github.io", "gitlab.io", "herokuapp.com", "appspot.com", "blogspot.com", "cloudfront.net", "azurewebsites.net",
      "netlify.app", "vercel.app", "pages.dev", "workers.dev", "web.app", "firebaseapp.com", "s3.amazonaws.com",
      "myshopify.com", "wordpress.com", "fly.dev", "onrender.com", "glitch.me", "repl.co", "now.sh", "surge.sh",
      "ngrok.io", "ngrok-free.app", "cloudflare.net", "compute.amazonaws.com", "elasticbeanstalk.com",
      "dev.azure.com", "azureedge.net", "trafficmanager.net", "github.dev", "codespaces.new", "pythonanywhere.com"};
  return set;
}

struct Parsed {
  Cookie cookie;
  std::optional<double> maxAgeSeconds, expiresMs;
  std::string domainAttr;
  bool hasPath = false;
};

// §5.6 "parsing" of a set-cookie-string; false = ignore the whole header.
bool parseSetCookie(std::string_view s, Parsed& out) {
  if (hasCtl(s)) return false;
  size_t semi = s.find(';');
  std::string_view nvp = s.substr(0, semi);
  std::string_view attrs = semi == std::string_view::npos ? std::string_view() : s.substr(semi + 1);
  size_t eq = nvp.find('=');
  std::string_view name, value;
  if (eq == std::string_view::npos)
    value = trimWsp(nvp);  // 6265bis: no "=" means an empty name
  else {
    name = trimWsp(nvp.substr(0, eq));
    value = trimWsp(nvp.substr(eq + 1));
  }
  if (name.empty() && value.empty()) return false;
  if (name.size() + value.size() > 4096) return false;
  if (name.empty() && (startsWithNoCase(value, "__Host-") || startsWithNoCase(value, "__Secure-"))) return false;
  out.cookie.name = std::string(name);
  out.cookie.value = std::string(value);
  while (!attrs.empty()) {
    size_t next = attrs.find(';');
    std::string_view av = attrs.substr(0, next);
    attrs = next == std::string_view::npos ? std::string_view() : attrs.substr(next + 1);
    size_t aeq = av.find('=');
    std::string an = toASCIILowerString(trimWsp(av.substr(0, aeq)));
    std::string_view avv = aeq == std::string_view::npos ? std::string_view() : trimWsp(av.substr(aeq + 1));
    if (avv.size() > 1024) continue;  // 6265bis §5.6: oversized attribute values are ignored
    if (an == "expires") {
      if (auto d = parseHttpDate(avv)) out.expiresMs = *d;
    } else if (an == "max-age") {
      size_t i = avv.size() && avv[0] == '-' ? 1 : 0;
      bool ok = i < avv.size();
      for (size_t k = i; k < avv.size(); ++k) ok = ok && isASCIIDigit(static_cast<unsigned char>(avv[k]));
      if (ok) {
        double v = 0;
        for (size_t k = i; k < avv.size() && v < 1e15; ++k) v = v * 10 + (avv[k] - '0');
        out.maxAgeSeconds = i ? -v : v;
      }
    } else if (an == "domain") {
      if (!avv.empty()) {
        if (avv.front() == '.') avv.remove_prefix(1);
        out.domainAttr = toASCIILowerString(avv);
      }
    } else if (an == "path") {
      if (!avv.empty() && avv.front() == '/') {
        out.cookie.path = std::string(avv);
        out.hasPath = true;
      }
    } else if (an == "secure") {
      out.cookie.secure = true;
    } else if (an == "httponly") {
      out.cookie.httpOnly = true;
    } else if (an == "samesite") {
      std::string v = toASCIILowerString(avv);
      out.cookie.sameSite = v == "strict" ? Cookie::SameSite::Strict
                            : v == "lax"  ? Cookie::SameSite::Lax
                            : v == "none" ? Cookie::SameSite::None
                                          : Cookie::SameSite::Unspecified;
    }
  }
  return true;
}

bool sameKey(const Cookie& a, const Cookie& b) {
  return a.name == b.name && a.domain == b.domain && a.path == b.path && a.hostOnly == b.hostOnly;
}

}  // namespace

// --- helpers ---------------------------------------------------------------------------------------------------

std::optional<double> parseHttpDate(std::string_view s) {
  bool foundTime = false, foundDay = false, foundMonth = false, foundYear = false;
  int hour = 0, minute = 0, second = 0, day = 0, month = 0, year = 0;
  static const char* kMonths[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
  auto isDelim = [](unsigned char c) {
    return c == 0x09 || (c >= 0x20 && c <= 0x2F) || (c >= 0x3B && c <= 0x40) || (c >= 0x5B && c <= 0x60) || (c >= 0x7B && c <= 0x7E);
  };
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && isDelim(static_cast<unsigned char>(s[i]))) ++i;
    size_t start = i;
    while (i < s.size() && !isDelim(static_cast<unsigned char>(s[i]))) ++i;
    std::string_view tok = s.substr(start, i - start);
    if (tok.empty()) continue;
    std::string_view rest;
    int a, b, c;
    if (!foundTime && leadingNumber(tok, 1, 2, a, rest) && !rest.empty() && rest[0] == ':' &&
        leadingNumber(rest.substr(1), 1, 2, b, rest) && !rest.empty() && rest[0] == ':' &&
        leadingNumber(rest.substr(1), 1, 2, c, rest)) {
      foundTime = true;
      hour = a, minute = b, second = c;
    } else if (!foundDay && leadingNumber(tok, 1, 2, a, rest)) {
      foundDay = true;
      day = a;
    } else if (!foundMonth && tok.size() >= 3) {
      for (int m = 0; m < 12; ++m)
        if (equalIgnoringASCIICase(tok.substr(0, 3), kMonths[m])) {
          foundMonth = true;
          month = m + 1;
          break;
        }
    } else if (!foundYear && leadingNumber(tok, 2, 4, a, rest)) {
      foundYear = true;
      year = a;
    }
  }
  if (!(foundTime && foundDay && foundMonth && foundYear)) return std::nullopt;
  if (year >= 70 && year <= 99) year += 1900;
  else if (year >= 0 && year <= 69) year += 2000;
  if (day < 1 || day > 31 || year < 1601 || hour > 23 || minute > 59 || second > 59) return std::nullopt;
  static const int kDays[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (day > kDays[month - 1]) return std::nullopt;
  int64_t days = daysFromCivil(year, month, day);
  return static_cast<double>(days * 86400 + hour * 3600 + minute * 60 + second) * 1000.0;
}

std::string formatHttpDate(double ms) {
  int64_t secs = static_cast<int64_t>(ms / 1000.0);
  if (ms < 0 && static_cast<double>(secs) * 1000.0 != ms) --secs;
  int64_t days = secs >= 0 ? secs / 86400 : -((-secs + 86399) / 86400);
  int64_t rem = secs - days * 86400;
  int64_t y;
  int m, d;
  civilFromDays(days, y, m, d);
  static const char* kWd[] = {"Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed"};
  static const char* kMon[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  char buf[48];
  std::snprintf(buf, sizeof buf, "%s, %02d %s %04d %02d:%02d:%02d GMT", kWd[((days % 7) + 7) % 7], d, kMon[m - 1], static_cast<int>(y),
                static_cast<int>(rem / 3600), static_cast<int>(rem % 3600 / 60), static_cast<int>(rem % 60));
  return buf;
}

// §5.1.3
bool domainMatches(std::string_view host, std::string_view domain) {
  if (host == domain) return true;
  if (host.size() <= domain.size() || isIPHost(host)) return false;
  return host.substr(host.size() - domain.size()) == domain && host[host.size() - domain.size() - 1] == '.';
}

// §5.1.4
bool pathMatches(std::string_view requestPath, std::string_view cookiePath) {
  if (requestPath == cookiePath) return true;
  if (requestPath.size() > cookiePath.size() && requestPath.substr(0, cookiePath.size()) == cookiePath)
    return (!cookiePath.empty() && cookiePath.back() == '/') || requestPath[cookiePath.size()] == '/';
  return false;
}

std::string defaultCookiePath(std::string_view uriPath) {
  if (uriPath.empty() || uriPath[0] != '/') return "/";
  size_t last = uriPath.rfind('/');
  return last == 0 ? "/" : std::string(uriPath.substr(0, last));
}

size_t publicSuffixLabels(std::string_view host) {
  const auto& set = suffixSet();
  size_t n = labelCount(host);
  size_t pos = 0;
  for (size_t k = n; k >= 1; --k) {  // longest suffix first: drop leading labels one at a time
    if (set.count(host.substr(pos))) return k;
    size_t dot = host.find('.', pos);
    if (dot == std::string_view::npos) break;
    pos = dot + 1;
  }
  return 1;
}

bool isPublicSuffix(std::string_view host) { return !host.empty() && !isIPHost(host) && labelCount(host) <= publicSuffixLabels(host); }

std::string registrableDomain(std::string_view host) {
  if (host.empty() || isIPHost(host)) return "";
  size_t want = publicSuffixLabels(host) + 1, n = labelCount(host);
  if (n < want) return "";
  size_t pos = 0;
  for (size_t skip = n - want; skip > 0; --skip) pos = host.find('.', pos) + 1;
  return std::string(host.substr(pos));
}

bool isSameSite(const url::URL& a, const url::URL& b) {
  if (a.scheme() != b.scheme()) return false;
  std::string ha = a.hostname(), hb = b.hostname();
  std::string ra = registrableDomain(ha), rb = registrableDomain(hb);
  return (ra.empty() ? ha : ra) == (rb.empty() ? hb : rb);
}

bool isPotentiallyTrustworthy(const url::URL& u) {
  const std::string& s = u.scheme();
  if (s == "https" || s == "wss" || s == "file") return true;
  std::string h = u.hostname();
  return h == "localhost" || h == "[::1]" || h.rfind("127.", 0) == 0 || (h.size() > 10 && h.compare(h.size() - 10, 10, ".localhost") == 0);
}

// --- CookieJar -------------------------------------------------------------------------------------------------

double CookieJar::now() const { return clock_ ? clock_() : wallClockNow(); }

bool CookieJar::setCookieFromHeader(const url::URL& url, const std::string& header, bool fromHttp) {
  return setCookieFromHeader(url, header, fromHttp, SiteContext::SameSite);
}

// RFC 6265bis §5.7 "storage model".
bool CookieJar::setCookieFromHeader(const url::URL& url, const std::string& header, bool fromHttp, SiteContext context) {
  if (!(url.isHttpFamily() || url.scheme() == "ws" || url.scheme() == "wss") || !url.host()) return false;
  Parsed p;
  if (!parseSetCookie(header, p)) return false;
  Cookie& c = p.cookie;
  const std::string host = url.hostname();
  const bool secureOrigin = isPotentiallyTrustworthy(url);
  const double t = now();
  // Domain attribute (steps 4-6). Single-label hosts and public suffixes only accept the exact host (host-only).
  if (!p.domainAttr.empty()) {
    if (isIPHost(host) || isPublicSuffix(p.domainAttr)) {
      if (p.domainAttr != host) return false;
    } else if (!domainMatches(host, p.domainAttr)) {
      return false;
    } else {
      c.domain = p.domainAttr;
      c.hostOnly = false;
    }
  }
  if (c.hostOnly) c.domain = host;
  if (!p.hasPath) c.path = defaultCookiePath(url.pathname());
  // Expiry: Max-Age beats Expires; both capped at 400 days (Chrome).
  bool expiredNow = false;
  if (p.maxAgeSeconds) {
    if (*p.maxAgeSeconds <= 0) expiredNow = true;
    else c.expires = t + std::min(*p.maxAgeSeconds * 1000.0, kMaxLifetimeMs);
  } else if (p.expiresMs) {
    if (*p.expiresMs <= t) expiredNow = true;
    else c.expires = std::min(*p.expiresMs, t + kMaxLifetimeMs);
  }
  if (c.secure && !secureOrigin) return false;  // "secure cookies from an insecure scheme" (§5.7 step 12 / Chrome)
  if (c.httpOnly && !fromHttp) return false;    // step 13
  if (c.sameSite == Cookie::SameSite::None && !c.secure) return false;  // Chrome: SameSite=None requires Secure
  // SameSite cookies are only accepted from a same-site context (step 14); Lax/default also from safe top-level navigations.
  if (c.sameSite != Cookie::SameSite::None) {
    bool ok = context == SiteContext::SameSite ||
              (context == SiteContext::CrossSiteSafeTopLevel && c.sameSite != Cookie::SameSite::Strict);
    if (!ok) return false;
  }
  // Prefixes (6265bis §4.1.3), case-insensitive.
  if (startsWithNoCase(c.name, "__Secure-") && !(c.secure && secureOrigin)) return false;
  if (startsWithNoCase(c.name, "__Host-") && !(c.secure && secureOrigin && c.hostOnly && c.path == "/" && p.domainAttr.empty()))
    return false;
  // Step 11: an insecure origin must not overwrite or shadow a Secure cookie ("leave Secure cookies alone").
  if (!secureOrigin)
    for (const Cookie& e : cookies_)
      if (e.secure && !expired(e, t) && e.name == c.name && (domainMatches(c.domain, e.domain) || domainMatches(e.domain, c.domain)) &&
          pathMatches(c.path, e.path))
        return false;
  c.creationTime = c.lastAccess = t;
  for (auto it = cookies_.begin(); it != cookies_.end(); ++it) {
    if (!sameKey(*it, c)) continue;
    if (it->httpOnly && !fromHttp) return false;  // step 20.2: non-HTTP APIs cannot replace HttpOnly cookies
    c.creationTime = it->creationTime;
    cookies_.erase(it);
    break;
  }
  if (expiredNow) return true;  // deletion request
  cookies_.push_back(std::move(c));
  evict();
  return true;
}

// Purges expired cookies, then the least recently used ones, to honour the per-domain and total caps (§5.7 step 22 / Chrome).
void CookieJar::evict() {
  const double t = now();
  auto isExpired = [&](const Cookie& c) { return expired(c, t); };
  auto domainKey = [](const Cookie& c) { std::string r = registrableDomain(c.domain); return r.empty() ? c.domain : r; };
  std::string key = domainKey(cookies_.back());
  auto evictOldest = [&](auto pred) {
    auto victim = cookies_.end();
    for (auto it = cookies_.begin(); it != cookies_.end(); ++it)
      if (pred(*it) && (victim == cookies_.end() || it->lastAccess < victim->lastAccess)) victim = it;
    if (victim != cookies_.end()) cookies_.erase(victim);
  };
  size_t inDomain = static_cast<size_t>(std::count_if(cookies_.begin(), cookies_.end(), [&](const Cookie& c) { return domainKey(c) == key; }));
  if (inDomain > kMaxCookiesPerDomain || cookies_.size() > kMaxCookies) {
    cookies_.erase(std::remove_if(cookies_.begin(), cookies_.end(), isExpired), cookies_.end());
    inDomain = static_cast<size_t>(std::count_if(cookies_.begin(), cookies_.end(), [&](const Cookie& c) { return domainKey(c) == key; }));
  }
  while (inDomain-- > kMaxCookiesPerDomain) evictOldest([&](const Cookie& c) { return domainKey(c) == key; });
  while (cookies_.size() > kMaxCookies) evictOldest([](const Cookie&) { return true; });
}

std::string CookieJar::cookieHeader(const url::URL& url, bool sameSiteContext, bool forHttp) const {
  return cookieHeader(url, sameSiteContext ? SiteContext::SameSite : SiteContext::CrossSite, forHttp);
}

// §5.8.3 "retrieval model".
std::string CookieJar::cookieHeader(const url::URL& url, SiteContext context, bool forHttp) const {
  if (!(url.isHttpFamily() || url.scheme() == "ws" || url.scheme() == "wss") || !url.host()) return "";
  const std::string host = url.hostname(), path = url.pathname();
  const bool secure = isPotentiallyTrustworthy(url);
  const double t = now();
  std::vector<Cookie*> matches;
  for (Cookie& c : cookies_) {
    if (expired(c, t)) continue;
    if (c.hostOnly ? c.domain != host : !domainMatches(host, c.domain)) continue;
    if (!pathMatches(path, c.path)) continue;
    if (c.secure && !secure) continue;
    if (c.httpOnly && !forHttp) continue;
    switch (context) {
      case SiteContext::SameSite: break;
      case SiteContext::CrossSiteSafeTopLevel:
        if (c.sameSite == Cookie::SameSite::Strict) continue;
        break;
      case SiteContext::CrossSiteUnsafeTopLevel:  // Chrome's Lax+POST mitigation: unspecified cookies younger than 2 minutes
        if (c.sameSite != Cookie::SameSite::None && !(c.sameSite == Cookie::SameSite::Unspecified && t - c.creationTime < 120000)) continue;
        break;
      case SiteContext::CrossSite:
        if (c.sameSite != Cookie::SameSite::None) continue;
        break;
    }
    matches.push_back(&c);
  }
  // Longer paths first, then earlier creation times (§5.8.3 step 2).
  std::stable_sort(matches.begin(), matches.end(), [](const Cookie* a, const Cookie* b) {
    if (a->path.size() != b->path.size()) return a->path.size() > b->path.size();
    return a->creationTime < b->creationTime;
  });
  std::string out;
  for (Cookie* c : matches) {
    c->lastAccess = t;
    if (!out.empty()) out += "; ";
    if (!c->name.empty()) out += c->name + "=";
    out += c->value;
  }
  return out;
}

std::string CookieJar::documentCookie(const url::URL& u) const { return cookieHeader(u, SiteContext::SameSite, false); }
bool CookieJar::setDocumentCookie(const url::URL& u, const std::string& value) { return setCookieFromHeader(u, value, false, SiteContext::SameSite); }
void CookieJar::clear() { cookies_.clear(); }

}  // namespace web::loader
