#include "loader/http/http_cache.h"

#include <algorithm>

#include "base/string_utils.h"
#include "base/time.h"
#include "loader/cookie_jar.h"
#include "loader/http/http_util.h"

namespace web::loader {
namespace {
constexpr size_t kMaxVariantsPerUrl = 4;
std::string key(const url::URL& u) { return u.serialize(true); }

bool varyMatches(const StoredResponse& r, const HttpHeaders& req) {
  for (const auto& [name, value] : r.vary)
    if (req.get(name).value_or("") != value) return false;
  return true;
}
// Status codes that are cacheable by default (RFC 9110 §15.1 / RFC 9111 §3, also usable with a heuristic).
bool heuristicallyCacheable(int s) {
  return s == 200 || s == 203 || s == 204 || s == 300 || s == 301 || s == 308 || s == 404 || s == 405 || s == 410 || s == 414 || s == 501;
}
}  // namespace

double HttpCache::now() const { return clock_ ? clock_() : wallClockNow(); }
size_t HttpCache::size() const {
  size_t n = 0;
  for (auto& [k, v] : entries_) n += v.size();
  return n;
}

double HttpCache::freshnessLifetimeMs(const StoredResponse& r) {
  CacheControl cc = parseCacheControl(r.headers.get("cache-control").value_or(""));
  if (cc.maxAge) return *cc.maxAge * 1000.0;
  double date = parseHttpDate(r.headers.get("date").value_or("")).value_or(r.responseTime);
  if (auto exp = r.headers.get("expires")) {
    auto e = parseHttpDate(*exp);
    return e ? std::max(0.0, *e - date) : 0.0;  // an invalid Expires means already expired (RFC 9111 §5.3)
  }
  if (!heuristicallyCacheable(r.status)) return 0;
  if (auto lm = r.headers.get("last-modified")) {
    auto l = parseHttpDate(*lm);
    if (l && *l < date) return (date - *l) * 0.1;  // §4.2.2 heuristic; Chrome uses the same 10% rule
  }
  return 0;
}

double HttpCache::currentAgeMs(const StoredResponse& r, double now) {
  double date = parseHttpDate(r.headers.get("date").value_or("")).value_or(r.responseTime);
  double apparent = std::max(0.0, r.responseTime - date);
  double ageValue = 0;
  if (auto a = r.headers.get("age"))
    if (auto n = parseInteger(*a); n && *n >= 0) ageValue = static_cast<double>(*n) * 1000.0;
  double corrected = ageValue + std::max(0.0, r.responseTime - r.requestTime);
  return std::max(apparent, corrected) + std::max(0.0, now - r.responseTime);
}

bool HttpCache::isFresh(const StoredResponse& r) const {
  if (parseCacheControl(r.headers.get("cache-control").value_or("")).noCache) return false;
  return freshnessLifetimeMs(r) > currentAgeMs(r, now());
}

bool HttpCache::requiresRevalidation(const StoredResponse& r) {
  CacheControl cc = parseCacheControl(r.headers.get("cache-control").value_or(""));
  return cc.noCache || cc.mustRevalidate;
}

std::vector<std::pair<std::string, std::string>> HttpCache::validators(const StoredResponse& r) {
  std::vector<std::pair<std::string, std::string>> v;
  if (auto e = r.headers.get("etag")) v.emplace_back("if-none-match", *e);
  if (auto lm = r.headers.get("last-modified"); lm && parseHttpDate(*lm)) v.emplace_back("if-modified-since", *lm);
  return v;
}

const StoredResponse* HttpCache::find(const url::URL& url, const HttpHeaders& req) {
  auto it = entries_.find(key(url));
  if (it == entries_.end()) return nullptr;
  for (StoredResponse& r : it->second)
    if (varyMatches(r, req)) {
      r.lastUsed = now();
      return &r;
    }
  return nullptr;
}

bool HttpCache::store(const url::URL& url, const std::string& method, const HttpHeaders& req, int status, const std::string& statusText,
                      const HttpHeaders& resp, RefPtr<SharedBuffer> body, int64_t encodedSize, double requestTime, double responseTime) {
  if (method != "GET" || !body) return false;                              // only GET responses are stored
  if (status == 206 || status == 304 || status < 200 || status >= 600) return false;
  CacheControl cc = parseCacheControl(resp.get("cache-control").value_or(""));
  if (cc.noStore || parseCacheControl(req.get("cache-control").value_or("")).noStore) return false;  // §3 step 3-4
  bool explicitFreshness = cc.maxAge || resp.has("expires");
  if (!heuristicallyCacheable(status) && !explicitFreshness) return false;  // §3 step 6
  if (body->size() > capacity_ / 4) return false;
  StoredResponse r;
  r.url = url;
  r.status = status;
  r.statusText = statusText;
  r.headers = resp;
  r.body = std::move(body);
  r.encodedBodySize = encodedSize;
  r.requestTime = requestTime;
  r.responseTime = r.lastUsed = responseTime;
  for (const std::string& name : splitCommaList(resp.get("vary").value_or(""))) {  // §4.1
    if (name == "*") return false;
    std::string n = toASCIILowerString(name);
    r.vary.emplace_back(n, req.get(n).value_or(""));
  }
  auto& variants = entries_[key(url)];
  for (auto it = variants.begin(); it != variants.end();)  // replace the variant with identical Vary values
    if (varyMatches(*it, req) && it->vary.size() == r.vary.size()) {
      bytes_ -= it->body->size();
      it = variants.erase(it);
    } else ++it;
  while (variants.size() >= kMaxVariantsPerUrl) {
    bytes_ -= variants.front().body->size();
    variants.erase(variants.begin());
  }
  bytes_ += r.body->size();
  variants.push_back(std::move(r));
  evictIfNeeded();
  return true;
}

const StoredResponse* HttpCache::refresh(const url::URL& url, const HttpHeaders& req, const HttpHeaders& r304, double requestTime,
                                         double responseTime) {
  auto it = entries_.find(key(url));
  if (it == entries_.end()) return nullptr;
  static const char* kKeep[] = {"content-length", "content-encoding", "content-range", "connection", "keep-alive", "transfer-encoding", "te", "upgrade"};
  auto skip = [&](const std::string& n) { return std::find_if(std::begin(kKeep), std::end(kKeep), [&](const char* k) { return n == k; }) != std::end(kKeep); };
  for (StoredResponse& r : it->second) {
    if (!varyMatches(r, req)) continue;
    for (const auto& [name, value] : r304.list)
      if (!skip(name)) r.headers.remove(name);
    for (const auto& [name, value] : r304.list)
      if (!skip(name)) r.headers.append(name, value);
    r.requestTime = requestTime;
    r.responseTime = r.lastUsed = responseTime;
    return &r;
  }
  return nullptr;
}

void HttpCache::invalidate(const url::URL& url) {
  auto it = entries_.find(key(url));
  if (it == entries_.end()) return;
  for (auto& r : it->second) bytes_ -= r.body->size();
  entries_.erase(it);
}

void HttpCache::evictIfNeeded() {
  while (bytes_ > capacity_ && !entries_.empty()) {  // least recently used variant first
    auto victimMap = entries_.begin();
    size_t victimIdx = 0;
    double oldest = 1e300;
    for (auto m = entries_.begin(); m != entries_.end(); ++m)
      for (size_t i = 0; i < m->second.size(); ++i)
        if (m->second[i].lastUsed < oldest) oldest = m->second[i].lastUsed, victimMap = m, victimIdx = i;
    bytes_ -= victimMap->second[victimIdx].body->size();
    victimMap->second.erase(victimMap->second.begin() + static_cast<long>(victimIdx));
    if (victimMap->second.empty()) entries_.erase(victimMap);
  }
}

}  // namespace web::loader
