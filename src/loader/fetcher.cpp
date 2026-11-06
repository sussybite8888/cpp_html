// Owner: loader-core. ResourceFetcher, Resource, HttpHeaders and FetchPolicy.
// Split out of loader_stub.cpp by w0-lower-modules (moved verbatim).
#include <algorithm>
#include <functional>
#include "base/string_utils.h"
#include "encoding/encoding.h"
#include "loader/cookie_jar.h"
#include "loader/http/http_loader.h"
#include "loader/integrity.h"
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
  std::function<void(Resource&)> detach;  // removes the resource from its fetcher's in-flight bookkeeping
};

RefPtr<SharedBuffer> Resource::data() const { return SharedBuffer::create(buffer_); }
ByteSpan Resource::dataSpan() const { return buffer_; }

void Resource::addClient(ResourceClient* client) {
  if (client && !hasClient(client)) clients_.push_back(client);
}

bool Resource::hasClient(ResourceClient* client) const { return std::find(clients_.begin(), clients_.end(), client) != clients_.end(); }

void Resource::removeClient(ResourceClient* client) {
  clients_.erase(std::remove(clients_.begin(), clients_.end(), client), clients_.end());
}

void Resource::cancel() {
  if (status_ != Status::Pending && status_ != Status::Loading) return;
  RefPtr<Resource> keepAlive(this);
  status_ = Status::Failed;
  error_ = LoadError::Cancelled;
  if (impl_) {
    impl_->cancelled = true;
    if (impl_->detach) impl_->detach(*this);
  }
  std::vector<ResourceClient*> clients = clients_;
  for (ResourceClient* c : clients)
    if (hasClient(c)) c->loadFailed(*this, LoadError::Cancelled);
}

String Resource::decodedText(const std::string& fallbackCharset) const {
  // Encoding Standard "decode": a BOM overrides the label, the label overrides the fallback.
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
  TaskGroup tasks;                                // dropping it cancels every posted delivery
  std::vector<RefPtr<Resource>> inflight;         // loading, not yet delivered; one entry per shared Resource
  std::map<std::string, Resource*> joinable;      // share key -> in-flight resource
  size_t pendingReplays = 0;                      // deliveries of already-finished resources to late clients
  std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};

namespace {

// Same-URL requests share a Resource when they are GETs without a body and use the same CORS mode and credentials
// (ARCHITECTURE.md section 12 "Cache"). Reload-style cache modes always start a new load.
std::string shareKey(const ResourceRequest& r) {
  if (r.method != "GET" || r.body || !r.url.isValid()) return {};
  if (r.cache == CacheMode::NoStore || r.cache == CacheMode::Reload || r.cache == CacheMode::NoCache) return {};
  return r.url.serialize(true) + "|" + std::to_string(static_cast<int>(r.mode)) + "|" + std::to_string(static_cast<int>(r.credentials));
}

// file:, data: and about: results may be kept for the fetcher's lifetime; blob: depends on the registry (revocation)
// and http(s) caching belongs to loader-http.
bool isLocallyCacheable(const url::URL& u) { return u.isFileURL() || u.isDataURL() || u.scheme() == "about"; }

}  // namespace

// SRI §3.3.5 against a cached response: a cache entry that does not match the request's integrity metadata is not served
// (the request loads again and fails the same check).
bool ResourceFetcher::integrityHolds(const ResourceRequest& request, const Resource& cached) {
  return request.integrity.empty() || integrityMatches(request.integrity, cached.dataSpan());
}

// The http(s) load reads and stores cookies in this fetcher's jar, the one Document::cookie reads (the process-wide default
// jar of HttpContext is for loads outside any fetcher), so Set-Cookie responses and document.cookie share one store.
void ResourceFetcher::loadWithOwnCookies(Resource& res) {
  HttpContext ctx = HttpContext::processDefault();
  ctx.cookies = &impl_->cookies;
  HttpContext::Scope scope(ctx);
  loadLocalResource(res);
  // Fetch §4.1 main fetch: "if request's integrity metadata is not the empty string, the response's body must match it"
  // (SRI §3.3.5); a mismatch is a network error and the body is dropped.
  if (res.status_ == Resource::Status::Finished && !res.request_.integrity.empty() &&
      !integrityMatches(res.request_.integrity, res.dataSpan())) {
    res.status_ = Resource::Status::Failed;
    res.error_ = LoadError::IntegrityMismatch;
    res.buffer_.clear();
  }
}

RefPtr<Resource> ResourceFetcher::makeResource(const ResourceRequest& request) {
  auto res = adoptRef(new Resource());
  res->request_ = request;
  res->impl_ = std::make_unique<Resource::Impl>();
  res->status_ = Resource::Status::Loading;
  return res;
}

ResourceFetcher::ResourceFetcher(EventLoop& loop) : loop_(loop), impl_(std::make_unique<Impl>()) {}

ResourceFetcher::~ResourceFetcher() {
  // Silent teardown: clients may already be gone.
  *impl_->alive = false;
  impl_->tasks.cancelAll();
  for (auto& r : impl_->inflight) {
    r->impl_->cancelled = true;
    r->impl_->detach = nullptr;
    r->status_ = Resource::Status::Failed;
    r->error_ = LoadError::Cancelled;
  }
}

CookieJar& ResourceFetcher::cookieJar() { return impl_->cookies; }
MemoryCache& ResourceFetcher::cache() { return impl_->cache; }
void ResourceFetcher::setPolicy(std::unique_ptr<FetchPolicy> policy) {
  impl_->policy = policy ? std::move(policy) : std::make_unique<FetchPolicy>();
}
FetchPolicy& ResourceFetcher::policy() { return *impl_->policy; }

// A cancelled load leaves the in-flight set at once (browser::Page's virtual-time pauser reads this count).
size_t ResourceFetcher::inFlightCount() const { return impl_->inflight.size() + impl_->pendingReplays; }

void ResourceFetcher::cancelAll() {
  impl_->tasks.cancelAll();
  impl_->pendingReplays = 0;
  std::vector<RefPtr<Resource>> loads = impl_->inflight;  // Resource::cancel edits the list through detach
  for (auto& r : loads) r->cancel();
  impl_->inflight.clear();
  impl_->joinable.clear();
}

// Delivers a finished or failed resource to one client (response, the body in one chunk, then finish/fail). Each
// step re-checks that the client is still registered, since callbacks may remove clients.
void ResourceFetcher::deliverTo(const RefPtr<Resource>& res, ResourceClient* c) {
  if (res->status_ == Resource::Status::Finished) {
    if (res->hasClient(c)) c->responseReceived(*res, res->response_);
    if (res->hasClient(c) && !res->buffer_.empty()) c->dataReceived(*res, res->buffer_);
    if (res->hasClient(c)) c->loadFinished(*res);
  } else if (res->hasClient(c)) {
    c->loadFailed(*res, res->error_);
  }
}

RefPtr<Resource> ResourceFetcher::fetch(const ResourceRequest& request, ResourceClient* client) {
  Impl& st = *impl_;
  std::string key = shareKey(request);

  // 1. Join an in-flight load of the same request.
  if (!key.empty())
    if (auto it = st.joinable.find(key); it != st.joinable.end()) {
      RefPtr<Resource> res(it->second);
      res->addClient(client);
      return res;
    }

  // 2. Replay a cached resource asynchronously (even for local schemes: callers have one code path).
  if (request.url.isValid() && request.method == "GET" && !request.body) {
    bool revalidate = false;
    RefPtr<Resource> cached = st.cache.lookup(request.url, request.cache, revalidate, loop_.now());
    if (cached && !revalidate && cached->status() == Resource::Status::Finished && integrityHolds(request, *cached)) {
      cached->addClient(client);
      if (client) {
        ++st.pendingReplays;
        auto alive = st.alive;
        loop_.postTask(
            TaskSource::Networking,
            [this, alive, cached, client] {
              if (!*alive) return;
              --impl_->pendingReplays;
              deliverTo(cached, client);
            },
            &st.tasks);
      }
      return cached;
    }
  }

  // 3. A new load.
  RefPtr<Resource> res = makeResource(request);
  res->addClient(client);
  res->response_.startTime = loop_.now();
  st.inflight.push_back(res);
  if (!key.empty()) st.joinable[key] = res.get();
  {
    std::weak_ptr<bool> weakAlive = st.alive;
    Impl* impl = impl_.get();
    res->impl_->detach = [impl, weakAlive, key](Resource& r) {
      auto life = weakAlive.lock();
      if (!life || !*life) return;
      impl->inflight.erase(std::remove_if(impl->inflight.begin(), impl->inflight.end(), [&](const RefPtr<Resource>& p) { return p.get() == &r; }),
                           impl->inflight.end());
      if (!key.empty()) impl->joinable.erase(key);
    };
  }
  if (!st.policy->allowRequest(request)) {
    res->status_ = Resource::Status::Failed;
    res->error_ = LoadError::Blocked;
  } else if (request.cache == CacheMode::OnlyIfCached) {
    res->status_ = Resource::Status::Failed;  // Fetch: only-if-cached with no cache entry is a network error
    res->error_ = LoadError::NetworkError;
  }
  auto alive = st.alive;
  loop_.postTask(
      TaskSource::Networking,
      [this, alive, res, key] {
        if (!*alive || res->impl_->cancelled) return;
        if (res->status_ == Resource::Status::Loading) loadWithOwnCookies(*res);
        if (res->status_ == Resource::Status::Loading || res->status_ == Resource::Status::Pending) {
          res->status_ = Resource::Status::Failed;  // a backend that left the load unfinished
          res->error_ = LoadError::NetworkError;
        }
        res->response_.responseStartTime = res->response_.endTime = loop_.now();
        Impl& st = *impl_;
        st.inflight.erase(std::remove(st.inflight.begin(), st.inflight.end(), res), st.inflight.end());
        if (!key.empty()) st.joinable.erase(key);
        if (res->status_ == Resource::Status::Finished && res->request_.cache != CacheMode::NoStore &&
            res->request_.method == "GET" && isLocallyCacheable(res->request_.url))
          st.cache.store(res->request_.url, res, loop_.now());
        std::vector<ResourceClient*> clients = res->clients_;
        for (ResourceClient* c : clients) deliverTo(res, c);
      },
      &st.tasks);
  return res;
}

RefPtr<Resource> ResourceFetcher::fetchSync(const ResourceRequest& request) {
  RefPtr<Resource> res = makeResource(request);
  if (!impl_->policy->allowRequest(request)) {
    res->status_ = Resource::Status::Failed;
    res->error_ = LoadError::Blocked;
    return res;
  }
  bool revalidate = false;
  if (request.method == "GET" && !request.body && request.url.isValid()) {
    RefPtr<Resource> cached = impl_->cache.lookup(request.url, request.cache, revalidate, loop_.now());
    if (cached && !revalidate && cached->status() == Resource::Status::Finished && integrityHolds(request, *cached)) return cached;
  }
  loadWithOwnCookies(*res);
  if (res->status_ == Resource::Status::Loading) {
    res->status_ = Resource::Status::Failed;
    res->error_ = LoadError::NetworkError;
  }
  if (res->status_ == Resource::Status::Finished && request.cache != CacheMode::NoStore && request.method == "GET" &&
      isLocallyCacheable(request.url))
    impl_->cache.store(request.url, res, loop_.now());
  return res;
}

}  // namespace web::loader
