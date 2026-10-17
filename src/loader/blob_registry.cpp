// Owner: loader-core. BlobRegistry (File API §8.3 blob URL store).
#include "loader/blob_registry.h"

#include <cstdio>
#include <random>

namespace web::loader {

BlobRegistry& BlobRegistry::instance() {
  static BlobRegistry* r = new BlobRegistry();
  return *r;
}

namespace {
// RFC 4122 version 4 UUID.
std::string makeUuid() {
  static std::mt19937_64 rng{std::random_device{}()};
  uint64_t a = rng(), b = rng();
  a = (a & 0xFFFFFFFFFFFF0FFFull) | 0x4000;                 // version 4
  b = (b & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull;  // variant 10
  char buf[40];
  std::snprintf(buf, sizeof buf, "%08x-%04x-%04x-%04x-%012llx", static_cast<unsigned>(a >> 32), static_cast<unsigned>((a >> 16) & 0xFFFF),
                static_cast<unsigned>(a & 0xFFFF), static_cast<unsigned>(b >> 48), static_cast<unsigned long long>(b & 0xFFFFFFFFFFFFull));
  return buf;
}
}  // namespace

std::string BlobRegistry::key(const std::string& blobUrl) {
  size_t hash = blobUrl.find('#');
  return hash == std::string::npos ? blobUrl : blobUrl.substr(0, hash);
}

std::string BlobRegistry::registerBlob(BlobData data) {
  if (data.origin.empty()) data.origin = "null";
  std::lock_guard<std::mutex> lock(mutex_);
  std::string url;
  do url = "blob:" + data.origin + "/" + makeUuid();
  while (blobs_.count(url));
  blobs_[url] = std::move(data);
  return url;
}

void BlobRegistry::revoke(const std::string& blobUrl) {
  std::lock_guard<std::mutex> lock(mutex_);
  blobs_.erase(key(blobUrl));
}

std::optional<BlobData> BlobRegistry::lookup(const std::string& blobUrl, const std::string& requesterOrigin) const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = blobs_.find(key(blobUrl));
  if (it == blobs_.end()) return std::nullopt;
  if (!requesterOrigin.empty() && requesterOrigin != it->second.origin) return std::nullopt;
  return it->second;
}

void BlobRegistry::revokeAllForOrigin(const std::string& origin) {
  std::lock_guard<std::mutex> lock(mutex_);
  for (auto it = blobs_.begin(); it != blobs_.end();) it = it->second.origin == origin ? blobs_.erase(it) : std::next(it);
}

size_t BlobRegistry::size() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return blobs_.size();
}

}  // namespace web::loader
