// HTTP cache (RFC 9111 subset) keyed by URL without fragment (+ Vary on
// Accept/Origin). Stores complete responses; freshness from Cache-Control
// max-age / Expires / heuristic (10% of Last-Modified age); conditional
// revalidation with ETag/Last-Modified; bypass per CacheMode. Also acts as
// the per-page "list of available images" and decoded-image cache holder.
#pragma once

#include <map>
#include <memory>
#include <string>

#include "base/ref_counted.h"
#include "loader/resource_loader.h"

namespace web::loader {

class MemoryCache {
 public:
  struct Entry {
    RefPtr<Resource> resource;
    double storedAt = 0;      // loop time
    double freshUntil = 0;    // loop time; 0 = must revalidate
    std::string etag, lastModified;
  };
  RefPtr<Resource> lookup(const url::URL& url, CacheMode mode, bool& needsRevalidation);
  void store(const url::URL& url, RefPtr<Resource> resource, double now);
  void remove(const url::URL& url);
  void clear();
  void setCapacityBytes(size_t bytes) { capacity_ = bytes; }
  size_t size() const { return entries_.size(); }

 private:
  void evictIfNeeded();
  std::map<std::string, Entry> entries_;
  size_t capacity_ = 64 * 1024 * 1024;
  size_t bytes_ = 0;
};

}  // namespace web::loader
