// Blob URL store (File API §9): maps "blob:<origin>/<uuid>" to byte buffers
// with a MIME type. Entries live until revoked or their Window unloads.
#pragma once

#include <map>
#include <optional>
#include <string>

#include "base/bytes.h"
#include "base/ref_counted.h"

namespace web::loader {

struct BlobData {
  RefPtr<SharedBuffer> bytes;
  std::string mimeType;
  std::string origin;  // ASCII origin that created it
};

class BlobRegistry {
 public:
  static BlobRegistry& instance();
  // Returns the full blob: URL string.
  std::string registerBlob(BlobData data);
  void revoke(const std::string& blobUrl);
  std::optional<BlobData> lookup(const std::string& blobUrl) const;
  void revokeAllForOrigin(const std::string& origin);

 private:
  std::map<std::string, BlobData> blobs_;
  uint64_t counter_ = 0;
};

}  // namespace web::loader
