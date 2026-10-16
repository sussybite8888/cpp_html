// Loader skeleton: file:, data:, about: and blob: loads work synchronously
// (delivered asynchronously through the event loop); http(s) fails with
// NetworkError until the loader-http package wires libcurl. MIME sniffing is
// minimal (Content-Type essence or extension-based for file:).
#include <algorithm>
#include <thread>

#include "base/file.h"
#include "base/log.h"
#include "base/string_utils.h"
#include "encoding/encoding.h"
#include "loader/blob_registry.h"
#include "loader/cookie_jar.h"
#include "loader/memory_cache.h"
#include "loader/resource_loader.h"

namespace web::loader {

// --- HttpHeaders --------------------------------------------------------------------

std::optional<std::string> HttpHeaders::get(std::string_view name) const {
  std::string out;
  bool found = false;
  for (const auto& [n, v] : list)
    if (equalIgnoringASCIICase(n, name)) {
      if (found) out += ", ";
      out += v;
      found = true;
    }
  if (!found) return std::nullopt;
  return out;
}

std::vector<std::string> HttpHeaders::getAll(std::string_view name) const {
  std::vector<std::string> out;
  for (const auto& [n, v] : list)
    if (equalIgnoringASCIICase(n, name)) out.push_back(v);
  return out;
}

void HttpHeaders::set(std::string name, std::string value) {
  remove(name);
  append(std::move(name), std::move(value));
}

void HttpHeaders::append(std::string name, std::string value) { list.emplace_back(toASCIILowerString(name), std::move(value)); }

void HttpHeaders::remove(std::string_view name) {
  list.erase(std::remove_if(list.begin(), list.end(), [&](const auto& kv) { return equalIgnoringASCIICase(kv.first, name); }), list.end());
}

bool HttpHeaders::has(std::string_view name) const { return get(name).has_value(); }

// --- Resource ---------------------------------------------------------------------

struct Resource::Impl {
  bool cancelled = false;
};

RefPtr<SharedBuffer> Resource::data() const { return SharedBuffer::create(buffer_); }
ByteSpan Resource::dataSpan() const { return buffer_; }

void Resource::addClient(ResourceClient* client) {
  if (std::find(clients_.begin(), clients_.end(), client) == clients_.end()) clients_.push_back(client);
}

void Resource::removeClient(ResourceClient* client) {
  clients_.erase(std::remove(clients_.begin(), clients_.end(), client), clients_.end());
}

void Resource::cancel() {
  if (impl_) impl_->cancelled = true;
  clients_.clear();
}

String Resource::decodedText(const std::string& fallbackCharset) const {
  std::string charset = response_.charset.empty() ? fallbackCharset : response_.charset;
  auto enc = encoding::encodingForLabel(std::string_view(charset));
  return encoding::decode(buffer_, enc.value_or(encoding::EncodingId::Utf8));
}

// --- FetchPolicy ------------------------------------------------------------------

std::string FetchPolicy::userAgent() const {
  return "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/155.0.0.0 Safari/537.36";
}

// --- MIME -------------------------------------------------------------------------

void parseContentType(const std::string& contentType, std::string& essence, std::string& charset) {
  essence.clear();
  charset.clear();
  size_t semi = contentType.find(';');
  essence = toASCIILowerString(stripASCIIWhitespace(contentType.substr(0, semi)));
  if (semi == std::string::npos) return;
  std::string params = contentType.substr(semi + 1);
  size_t pos = 0;
  while (pos < params.size()) {
    size_t next = params.find(';', pos);
    std::string param = stripASCIIWhitespace(params.substr(pos, next == std::string::npos ? std::string::npos : next - pos));
    size_t eq = param.find('=');
    if (eq != std::string::npos) {
      std::string name = toASCIILowerString(stripASCIIWhitespace(param.substr(0, eq)));
      std::string value = stripASCIIWhitespace(param.substr(eq + 1));
      if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
      if (name == "charset" && charset.empty()) charset = toASCIILowerString(value);
    }
    if (next == std::string::npos) break;
    pos = next + 1;
  }
}

std::string sniffMimeType(ByteSpan header, const std::string& contentTypeHeader, const url::URL& url, bool noSniff) {
  std::string essence, charset;
  parseContentType(contentTypeHeader, essence, charset);
  if (!essence.empty() && essence != "unknown/unknown" && essence != "application/unknown" && essence != "*/*") {
    if (noSniff) return essence;
    // text/plain upgrade rules etc. are the loader-http package's job.
    return essence;
  }
  // File extension fallback for file: URLs.
  std::string ext = pathExtension(url.pathname());
  static const std::pair<const char*, const char*> kExt[] = {
      {"html", "text/html"}, {"htm", "text/html"}, {"xhtml", "application/xhtml+xml"}, {"css", "text/css"},
      {"js", "text/javascript"}, {"mjs", "text/javascript"}, {"json", "application/json"}, {"svg", "image/svg+xml"},
      {"png", "image/png"}, {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"gif", "image/gif"}, {"webp", "image/webp"},
      {"ico", "image/x-icon"}, {"bmp", "image/bmp"}, {"txt", "text/plain"}, {"xml", "text/xml"}, {"woff", "font/woff"},
      {"woff2", "font/woff2"}, {"ttf", "font/ttf"}, {"otf", "font/otf"}, {"mp4", "video/mp4"}, {"webm", "video/webm"},
      {"mp3", "audio/mpeg"}, {"wasm", "application/wasm"}, {"pdf", "application/pdf"}, {"md", "text/markdown"}};
  for (const auto& [e, mime] : kExt)
    if (ext == e) return mime;
  // Pattern sniffing for images.
  if (header.size() >= 8 && header[0] == 0x89 && header[1] == 'P') return "image/png";
  if (header.size() >= 3 && header[0] == 0xFF && header[1] == 0xD8) return "image/jpeg";
  if (header.size() >= 6 && asStringView(header.subspan(0, 3)) == "GIF") return "image/gif";
  std::string_view text = asStringView(header.subspan(0, std::min<size_t>(header.size(), 512)));
  if (text.find("<html") != std::string_view::npos || text.find("<!DOCTYPE") != std::string_view::npos ||
      text.find("<!doctype") != std::string_view::npos)
    return "text/html";
  return "text/plain";
}

// --- ResourceFetcher ------------------------------------------------------------

struct ResourceFetcher::Impl {
  CookieJar cookies;
  MemoryCache cache;
  std::unique_ptr<FetchPolicy> policy = std::make_unique<FetchPolicy>();
  std::vector<RefPtr<Resource>> inflight;
};

ResourceFetcher::ResourceFetcher(EventLoop& loop) : loop_(loop), impl_(std::make_unique<Impl>()) {}
ResourceFetcher::~ResourceFetcher() { cancelAll(); }

CookieJar& ResourceFetcher::cookieJar() { return impl_->cookies; }
MemoryCache& ResourceFetcher::cache() { return impl_->cache; }
void ResourceFetcher::setPolicy(std::unique_ptr<FetchPolicy> policy) { impl_->policy = std::move(policy); }
FetchPolicy& ResourceFetcher::policy() { return *impl_->policy; }
size_t ResourceFetcher::inflightCount() const { return impl_->inflight.size(); }

void ResourceFetcher::cancelAll() {
  for (auto& r : impl_->inflight) r->cancel();
  impl_->inflight.clear();
}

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
    // http(s) and everything else: loader-http package.
    res.status_ = Resource::Status::Failed;
    res.error_ = LoadError::NetworkError;
    return;
  }
  res.response_.encodedBodySize = static_cast<int64_t>(res.buffer_.size());
  res.status_ = Resource::Status::Finished;
}

RefPtr<Resource> ResourceFetcher::fetch(const ResourceRequest& request, ResourceClient* client) {
  auto res = adoptRef(new Resource());
  res->request_ = request;
  res->impl_ = std::make_unique<Resource::Impl>();
  if (client) res->addClient(client);
  res->status_ = Resource::Status::Loading;
  impl_->inflight.push_back(res);
  if (!impl_->policy->allowRequest(request)) {
    res->status_ = Resource::Status::Failed;
    res->error_ = LoadError::Blocked;
  }
  loop_.postTask(TaskSource::Networking, [this, res] {
    if (res->impl_->cancelled) return;
    if (res->status_ == Resource::Status::Loading) loadLocalResource(*res);
    impl_->inflight.erase(std::remove(impl_->inflight.begin(), impl_->inflight.end(), res), impl_->inflight.end());
    std::vector<ResourceClient*> clients = res->clients_;
    if (res->status_ == Resource::Status::Finished) {
      for (auto* c : clients) c->responseReceived(*res, res->response_);
      for (auto* c : clients) c->dataReceived(*res, res->buffer_);
      for (auto* c : clients) c->loadFinished(*res);
    } else {
      for (auto* c : clients) c->loadFailed(*res, res->error_);
    }
  });
  return res;
}

RefPtr<Resource> ResourceFetcher::fetchSync(const ResourceRequest& request) {
  auto res = adoptRef(new Resource());
  res->request_ = request;
  res->impl_ = std::make_unique<Resource::Impl>();
  res->status_ = Resource::Status::Loading;
  loadLocalResource(*res);
  return res;
}

// --- CookieJar / MemoryCache / BlobRegistry (skeleton) ----------------------------

bool CookieJar::setCookieFromHeader(const url::URL&, const std::string&, bool) { return false; }
std::string CookieJar::cookieHeader(const url::URL&, bool, bool) const { return ""; }
std::string CookieJar::documentCookie(const url::URL&) const { return ""; }
bool CookieJar::setDocumentCookie(const url::URL&, const std::string&) { return false; }
void CookieJar::clear() { cookies_.clear(); }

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
