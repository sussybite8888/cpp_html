// Owner: loader-core. BlobRegistry.
// Split out of loader_stub.cpp by w0-lower-modules (moved verbatim).
#include <cstdio>
#include "loader/blob_registry.h"

namespace web::loader {

BlobRegistry& BlobRegistry::instance() {
  static BlobRegistry* r = new BlobRegistry();
  return *r;
}
std::string BlobRegistry::registerBlob(BlobData data) {
  ++counter_;
  char buf[64];
  std::snprintf(buf, sizeof buf, "%08llx-0000-4000-8000-%012llx", static_cast<unsigned long long>(counter_ * 2654435761ull),
                static_cast<unsigned long long>(counter_));
  std::string url = "blob:" + (data.origin.empty() || data.origin == "null" ? std::string("null") : data.origin) + "/" + buf;
  blobs_[url] = std::move(data);
  return url;
}
void BlobRegistry::revoke(const std::string& blobUrl) { blobs_.erase(blobUrl); }
std::optional<BlobData> BlobRegistry::lookup(const std::string& blobUrl) const {
  auto it = blobs_.find(blobUrl);
  if (it == blobs_.end()) return std::nullopt;
  return it->second;
}
void BlobRegistry::revokeAllForOrigin(const std::string& origin) {
  for (auto it = blobs_.begin(); it != blobs_.end();)
    it = it->second.origin == origin ? blobs_.erase(it) : std::next(it);
}

}  // namespace web::loader
