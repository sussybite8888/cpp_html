// Blob URL store (File API §8.3): maps "blob:<origin>/<uuid>" to byte buffers with a MIME type. Entries live until
// revoked or their creator's origin is torn down (revokeAllForOrigin). Thread-safe (workers create blobs too).
#pragma once

#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "base/bytes.h"
#include "base/ref_counted.h"

namespace web::loader {

struct BlobData {
  RefPtr<SharedBuffer> bytes;
  std::string mimeType;
  std::string origin;  // ASCII origin that created it ("null" for opaque origins)
};

class BlobRegistry {
 public:
  static BlobRegistry& instance();
  // Returns the full blob: URL string "blob:<origin>/<random uuid v4>".
  std::string registerBlob(BlobData data);
  // URL.revokeObjectURL: parses the URL (fragment ignored); unknown URLs are ignored.
  void revoke(const std::string& blobUrl);
  // Looks up an entry. With a non-empty `requesterOrigin` the entry is returned only to the same origin (opaque
  // "null" origins match each other, as Chrome's blob:null/ URLs for file: pages); empty = unrestricted.
  std::optional<BlobData> lookup(const std::string& blobUrl, const std::string& requesterOrigin = "") const;
  bool contains(const std::string& blobUrl) const { return lookup(blobUrl).has_value(); }
  void revokeAllForOrigin(const std::string& origin);
  size_t size() const;

 private:
  static std::string key(const std::string& blobUrl);
  mutable std::mutex mutex_;
  std::map<std::string, BlobData> blobs_;
};

}  // namespace web::loader
