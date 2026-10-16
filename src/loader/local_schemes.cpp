// Owner: loader-core. file:, data:, about: and blob: loading (loadLocalResource).
// Split out of loader_stub.cpp by w0-lower-modules (moved verbatim).
#include "base/file.h"
#include "loader/blob_registry.h"
#include "loader/http/curl_backend.h"
#include "loader/resource_loader.h"

namespace web::loader {

void loadLocalResource(Resource& res) {
  const url::URL& url = res.request_.url;
  res.response_.url = url;
  res.response_.status = 200;
  res.response_.statusText = "OK";
  if (!url.isValid()) {
    res.status_ = Resource::Status::Failed;
    res.error_ = LoadError::InvalidURL;
    return;
  }
  if (url.isFileURL()) {
    auto path = url.toFilePath();
    auto bytes = path ? readFile(*path) : std::nullopt;
    if (!bytes) {
      res.status_ = Resource::Status::Failed;
      res.error_ = LoadError::NotFound;
      return;
    }
    res.buffer_ = std::move(*bytes);
    res.response_.mimeType = sniffMimeType(res.buffer_, "", url, false);
  } else if (url.isDataURL()) {
    auto data = url::processDataURL(url);
    if (!data) {
      res.status_ = Resource::Status::Failed;
      res.error_ = LoadError::InvalidURL;
      return;
    }
    res.buffer_ = std::move(data->body);
    std::string essence, charset;
    parseContentType(data->mimeType, essence, charset);
    res.response_.mimeType = essence;
    res.response_.charset = charset;
    res.response_.headers.set("content-type", data->mimeType);
  } else if (url.scheme() == "about") {
    res.response_.mimeType = "text/html";
  } else if (url.isBlobURL()) {
    auto blob = BlobRegistry::instance().lookup(url.serialize());
    if (!blob) {
      res.status_ = Resource::Status::Failed;
      res.error_ = LoadError::NotFound;
      return;
    }
    res.buffer_.assign(blob->bytes->span().begin(), blob->bytes->span().end());
    std::string essence, charset;
    parseContentType(blob->mimeType, essence, charset);
    res.response_.mimeType = essence;
    res.response_.charset = charset;
  } else {
    // http(s) and everything else: the loader-http backend.
    LoaderBackend::loadHttp(res);
    return;
  }
  res.response_.encodedBodySize = static_cast<int64_t>(res.buffer_.size());
  res.status_ = Resource::Status::Finished;
}

}  // namespace web::loader
