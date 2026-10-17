// Owner: loader-core. file:, data:, about: and blob: loading (loadLocalResource).
// Fetch §4.? "scheme fetch": file (implementation-defined, Chrome rules below), about, blob (File API §8), data.
#include "base/file.h"
#include "loader/blob_registry.h"
#include "loader/http/curl_backend.h"
#include "loader/resource_loader.h"

namespace web::loader {

namespace {

void fail(Resource& res, Resource::Status& status, LoadError& error, LoadError e) {
  (void)res;
  status = Resource::Status::Failed;
  error = e;
}

// A decoded file path is acceptable when it is absolute, has no NUL and no ".." segment. The URL parser already
// removed dot segments, but "..%2f" decodes to a separator after parsing, so the check runs on the decoded path.
bool isSafeFilePath(const std::string& path) {
  if (path.empty() || path[0] != '/' || path.find('\0') != std::string::npos) return false;
  size_t pos = 0;
  while (pos <= path.size()) {
    size_t next = path.find('/', pos);
    std::string seg = path.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
    if (seg == "..") return false;
    if (next == std::string::npos) break;
    pos = next + 1;
  }
  return true;
}

}  // namespace

void loadLocalResource(Resource& res) {
  const url::URL& url = res.request_.url;
  res.response_.url = url;
  res.response_.status = 200;
  res.response_.statusText = "OK";
  auto failWith = [&](LoadError e) { fail(res, res.status_, res.error_, e); };
  if (!url.isValid()) return failWith(LoadError::InvalidURL);
  const std::string& method = res.request_.method;
  std::string mime;  // full Content-Type value
  bool headOnly = method == "HEAD";

  if (url.isHttpFamily()) {
    // The loader-http backend (a network error when libcurl is not built in).
    LoaderBackend::loadHttp(res);
    return;
  }
  if (method != "GET" && !headOnly) return failWith(LoadError::NetworkError);  // local schemes only answer GET/HEAD

  if (url.isFileURL()) {
    // Chrome: only local (empty or "localhost") hosts; directory listings are not supported.
    const auto& host = url.host();
    if (host && host->kind != url::Host::Kind::Empty && !(host->kind == url::Host::Kind::Domain && host->domainOrOpaque == "localhost"))
      return failWith(LoadError::NotFound);
    auto path = url.toFilePath();
    if (!path || !isSafeFilePath(*path)) return failWith(LoadError::NotFound);
    if (isDirectory(*path)) return failWith(LoadError::NetworkError);
    auto bytes = readFile(*path);
    if (!bytes) return failWith(fileExists(*path) ? LoadError::NetworkError : LoadError::NotFound);
    res.buffer_ = std::move(*bytes);
    mime = sniffMimeType(res.buffer_, "", url, false);
    res.response_.headers.set("content-type", mime);
  } else if (url.isDataURL()) {
    auto data = url::processDataURL(url);
    if (!data) return failWith(LoadError::InvalidURL);
    res.buffer_ = std::move(data->body);
    mime = data->mimeType;
    res.response_.headers.set("content-type", mime);
  } else if (url.scheme() == "about") {
    // about:blank and about:srcdoc are empty HTML documents (srcdoc content is supplied by the frame loader).
    if (url.opaquePath() != "blank" && url.opaquePath() != "srcdoc") return failWith(LoadError::InvalidURL);
    mime = "text/html";
    res.response_.headers.set("content-type", mime);
  } else if (url.isBlobURL()) {
    // File API §8.3: blob URLs resolve through the registry (fragment ignored); the requester's origin must match.
    auto blob = BlobRegistry::instance().lookup(url.serialize(true), res.request_.origin);
    if (!blob) return failWith(LoadError::NotFound);
    if (blob->bytes) res.buffer_.assign(blob->bytes->span().begin(), blob->bytes->span().end());
    mime = blob->mimeType;
    if (mime.empty()) mime = sniffMimeType(res.buffer_, "", url, false);
    res.response_.headers.set("content-type", mime);
  } else {
    return failWith(LoadError::NetworkError);  // javascript: and unknown schemes are not loadable
  }

  parseContentType(mime, res.response_.mimeType, res.response_.charset);
  res.response_.headers.set("content-length", std::to_string(res.buffer_.size()));
  res.response_.encodedBodySize = static_cast<int64_t>(res.buffer_.size());
  if (headOnly) res.buffer_.clear();
  res.status_ = Resource::Status::Finished;
}

}  // namespace web::loader
