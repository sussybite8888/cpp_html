// MemoryCache: the per-fetcher store of complete Resources keyed by URL without fragment. Local schemes (file:,
// data:, about:) are stored as immutable for the fetcher's lifetime, as Chrome's MemoryCache holds them for the
// document's lifetime; HTTP freshness (Cache-Control / Expires / heuristic, ETag / Last-Modified revalidation) is
// layered on by the entry's freshUntil and validators. Capacity-bounded with least-recently-used eviction.
#pragma once

#include <limits>
#include <list>
#include <map>
#include <memory>
#include <string>

#include "base/ref_counted.h"
#include "loader/resource_loader.h"

namespace web::loader {

class MemoryCache {
 public:
  static constexpr double kImmutable = std::numeric_limits<double>::infinity();
  struct Entry {
    RefPtr<Resource> resource;
    double storedAt = 0;      // loop time
    double freshUntil = 0;    // loop time; 0 = must revalidate; kImmutable = never stale
    std::string etag, lastModified;
    std::list<std::string>::iterator lruPos;
  };
  // Fetch cache modes (Fetch §4.? "HTTP-network-or-cache fetch"): NoStore/Reload bypass; NoCache returns the entry
  // but flags revalidation; ForceCache/OnlyIfCached return any entry; Default returns it, flagging revalidation when
  // stale at `now` (the 3-argument form treats every entry with freshUntil != 0 as fresh).
  RefPtr<Resource> lookup(const url::URL& url, CacheMode mode, bool& needsRevalidation, double now);
  RefPtr<Resource> lookup(const url::URL& url, CacheMode mode, bool& needsRevalidation);
  // Stores a finished resource (replacing any previous entry); validators come from the response headers.
  void store(const url::URL& url, RefPtr<Resource> resource, double now, double freshUntil = kImmutable);
  bool contains(const url::URL& url) const;
  void remove(const url::URL& url);
  void clear();
  void setCapacityBytes(size_t bytes);
  size_t capacityBytes() const { return capacity_; }
  size_t size() const { return entries_.size(); }
  size_t totalBytes() const { return bytes_; }

 private:
  static std::string keyFor(const url::URL& url);
  void evictIfNeeded();
  void erase(std::map<std::string, Entry>::iterator it);
  std::map<std::string, Entry> entries_;
  std::list<std::string> lru_;  // front = most recently used
  size_t capacity_ = 64 * 1024 * 1024;
  size_t bytes_ = 0;
};

}  // namespace web::loader
