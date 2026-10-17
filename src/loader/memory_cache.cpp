// Owner: loader-core. MemoryCache (see memory_cache.h).
#include "loader/memory_cache.h"

#include <algorithm>

namespace web::loader {

std::string MemoryCache::keyFor(const url::URL& url) { return url.serialize(true); }

RefPtr<Resource> MemoryCache::lookup(const url::URL& url, CacheMode mode, bool& needsRevalidation, double now) {
  needsRevalidation = false;
  if (mode == CacheMode::NoStore || mode == CacheMode::Reload) return nullptr;
  auto it = entries_.find(keyFor(url));
  if (it == entries_.end()) return nullptr;
  lru_.splice(lru_.begin(), lru_, it->second.lruPos);
  const Entry& e = it->second;
  if (mode == CacheMode::NoCache) needsRevalidation = true;
  else if (mode == CacheMode::Default && (e.freshUntil == 0 || (now >= 0 && e.freshUntil < now))) needsRevalidation = true;
  return e.resource;
}

RefPtr<Resource> MemoryCache::lookup(const url::URL& url, CacheMode mode, bool& needsRevalidation) {
  return lookup(url, mode, needsRevalidation, -1);
}

void MemoryCache::store(const url::URL& url, RefPtr<Resource> resource, double now, double freshUntil) {
  if (!resource) return;
  std::string key = keyFor(url);
  if (auto old = entries_.find(key); old != entries_.end()) erase(old);
  Entry e;
  e.storedAt = now;
  e.freshUntil = freshUntil;
  if (auto v = resource->response().headers.get("etag")) e.etag = *v;
  if (auto v = resource->response().headers.get("last-modified")) e.lastModified = *v;
  bytes_ += resource->dataSpan().size();
  e.resource = std::move(resource);
  lru_.push_front(key);
  e.lruPos = lru_.begin();
  entries_.emplace(std::move(key), std::move(e));
  evictIfNeeded();
}

bool MemoryCache::contains(const url::URL& url) const { return entries_.count(keyFor(url)) != 0; }

void MemoryCache::remove(const url::URL& url) {
  if (auto it = entries_.find(keyFor(url)); it != entries_.end()) erase(it);
}

void MemoryCache::clear() {
  entries_.clear();
  lru_.clear();
  bytes_ = 0;
}

void MemoryCache::setCapacityBytes(size_t bytes) {
  capacity_ = bytes;
  evictIfNeeded();
}

void MemoryCache::erase(std::map<std::string, Entry>::iterator it) {
  bytes_ -= std::min(bytes_, it->second.resource->dataSpan().size());
  lru_.erase(it->second.lruPos);
  entries_.erase(it);
}

void MemoryCache::evictIfNeeded() {
  while (bytes_ > capacity_ && !lru_.empty()) {
    auto it = entries_.find(lru_.back());
    if (it == entries_.end()) {
      lru_.pop_back();
      continue;
    }
    erase(it);
  }
}

}  // namespace web::loader
