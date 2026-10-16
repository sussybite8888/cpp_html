// Owner: loader-core. MemoryCache.
// Split out of loader_stub.cpp by w0-lower-modules (moved verbatim).
#include "loader/memory_cache.h"

namespace web::loader {

RefPtr<Resource> MemoryCache::lookup(const url::URL& url, CacheMode mode, bool& needsRevalidation) {
  needsRevalidation = false;
  if (mode == CacheMode::NoStore || mode == CacheMode::Reload) return nullptr;
  auto it = entries_.find(url.withoutFragment().serialize());
  if (it == entries_.end()) return nullptr;
  return it->second.resource;
}
void MemoryCache::store(const url::URL& url, RefPtr<Resource> resource, double now) {
  Entry e;
  e.resource = std::move(resource);
  e.storedAt = now;
  bytes_ += e.resource->dataSpan().size();
  entries_[url.withoutFragment().serialize()] = std::move(e);
  evictIfNeeded();
}
void MemoryCache::remove(const url::URL& url) { entries_.erase(url.withoutFragment().serialize()); }
void MemoryCache::clear() {
  entries_.clear();
  bytes_ = 0;
}
void MemoryCache::evictIfNeeded() {
  while (bytes_ > capacity_ && !entries_.empty()) {
    auto it = entries_.begin();
    bytes_ -= it->second.resource->dataSpan().size();
    entries_.erase(it);
  }
}

}  // namespace web::loader
