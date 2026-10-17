// Owner: loader-core. ResourceFetcher, Resource, HttpHeaders and FetchPolicy.
// Split out of loader_stub.cpp by w0-lower-modules (moved verbatim).
#include <algorithm>
#include "base/string_utils.h"
#include "encoding/encoding.h"
#include "loader/cookie_jar.h"
#include "loader/memory_cache.h"
#include "loader/resource_loader.h"

namespace web::loader {

// --- HttpHeaders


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


// --- Resource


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


// --- FetchPolicy


std::string FetchPolicy::userAgent() const {
  return "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/155.0.0.0 Safari/537.36";
}


// --- ResourceFetcher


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
// Cancelled loads stay in the list until their posted task runs (it returns before touching the fetcher), but they
// are excluded here as resource_loader.h says: browser::Page's virtual-time pauser reads this count.
size_t ResourceFetcher::inFlightCount() const {
  return static_cast<size_t>(std::count_if(impl_->inflight.begin(), impl_->inflight.end(),
                                           [](const RefPtr<Resource>& r) { return !r->impl_->cancelled; }));
}

void ResourceFetcher::cancelAll() {
  for (auto& r : impl_->inflight) r->cancel();
  impl_->inflight.clear();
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

}  // namespace web::loader
