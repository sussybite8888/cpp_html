// HTTP cache semantics (RFC 9111) for the network loader: storability (§3), freshness lifetime (§4.2.1), age
// (§4.2.3), Vary matching (§4.1), validators (§4.3: ETag / Last-Modified revalidation, 304 updates §3.2) and
// invalidation by unsafe methods (§4.4). Private cache (s-maxage and the shared-cache rules do not apply), memory
// only (ARCHITECTURE.md §12: no disk cache), LRU by bytes. Times are wall-clock milliseconds.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "loader/resource_loader.h"

namespace web::loader {

struct StoredResponse {
  url::URL url;
  int status = 200;
  std::string statusText;
  HttpHeaders headers;
  RefPtr<SharedBuffer> body;  // decoded body
  int64_t encodedBodySize = 0;
  double requestTime = 0, responseTime = 0, lastUsed = 0;
  std::vector<std::pair<std::string, std::string>> vary;  // request header (lowercase) -> value when stored
};

class HttpCache {
 public:
  // Looks up the stored response for a GET to `url` whose request headers match the entry's Vary. nullptr if none.
  const StoredResponse* find(const url::URL& url, const HttpHeaders& requestHeaders);
  // Stores a complete 200-class response if RFC 9111 §3 allows it. Returns whether it was stored.
  bool store(const url::URL& url, const std::string& method, const HttpHeaders& requestHeaders, int status,
             const std::string& statusText, const HttpHeaders& responseHeaders, RefPtr<SharedBuffer> body,
             int64_t encodedSize, double requestTime, double responseTime);
  // §3.2: merges the headers of a 304 into `entry` and restarts its freshness clock.
  // Returns the updated entry (nullptr if it vanished).
  const StoredResponse* refresh(const url::URL& url, const HttpHeaders& requestHeaders, const HttpHeaders& response304, double requestTime,
                                double responseTime);
  void invalidate(const url::URL& url);  // §4.4
  void clear() { entries_.clear(); bytes_ = 0; }
  size_t size() const;
  size_t bytes() const { return bytes_; }
  void setCapacityBytes(size_t b) { capacity_ = b; }
  void setClock(std::function<double()> clock) { clock_ = std::move(clock); }
  double now() const;

  // §4.2.1: explicit (max-age, Expires) then heuristic (10% of Last-Modified age); ms.
  static double freshnessLifetimeMs(const StoredResponse& r);
  // §4.2.3 current age in ms at `now`.
  static double currentAgeMs(const StoredResponse& r, double now);
  bool isFresh(const StoredResponse& r) const;
  // The response requires revalidation on every use (no-cache) or once stale (must-revalidate): informational.
  static bool requiresRevalidation(const StoredResponse& r);
  // Conditional request headers for revalidation (If-None-Match, If-Modified-Since); empty if no validators.
  static std::vector<std::pair<std::string, std::string>> validators(const StoredResponse& r);

 private:
  void evictIfNeeded();
  std::map<std::string, std::vector<StoredResponse>> entries_;  // by URL without fragment
  size_t bytes_ = 0, capacity_ = 64u * 1024 * 1024;
  std::function<double()> clock_;
};

}  // namespace web::loader
