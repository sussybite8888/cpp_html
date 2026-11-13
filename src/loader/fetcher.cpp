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
#include "loader/fetcher.h"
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
  // What each client has been told so far: an incremental load delivers the response and every body chunk to the
  // clients that exist at that moment, and a client that joins later is caught up from the buffered bytes.
  struct Cursor {
    ResourceClient* client;
    bool gotResponse = false;
    size_t offset = 0;
    bool done = false;
  };
  std::vector<Cursor> cursors;
  std::function<void()> abort;               // stops an in-flight HttpLoad (set while an asynchronous load runs)
  std::function<void(double)> armTimeout;    // Resource::setTimeout
  bool responseReady = false;                // headers received (an asynchronous load)
  Cursor& cursorFor(ResourceClient* c) {
    for (Cursor& cur : cursors)
      if (cur.client == c) return cur;
    cursors.push_back(Cursor{c});
    return cursors.back();
  }
};

RefPtr<SharedBuffer> Resource::data() const { return SharedBuffer::create(buffer_); }
ByteSpan Resource::dataSpan() const { return buffer_; }

void Resource::addClient(ResourceClient* client) {
  if (client && !hasClient(client)) clients_.push_back(client);
}

bool Resource::hasClient(ResourceClient* client) const { return std::find(clients_.begin(), clients_.end(), client) != clients_.end(); }

void Resource::removeClient(ResourceClient* client) {
  clients_.erase(std::remove(clients_.begin(), clients_.end(), client), clients_.end());
  if (impl_)
    impl_->cursors.erase(std::remove_if(impl_->cursors.begin(), impl_->cursors.end(),
                                        [&](const Impl::Cursor& c) { return c.client == client; }),
                         impl_->cursors.end());
}

// Fetch §4.? "timeout" (XHR §4.5.4): fails a load still in flight with LoadError::Timeout once `seconds` have passed since
// it started; a value already past fails it now. Ignored for finished loads and for those that are not asynchronous HTTP.
void Resource::setTimeout(double seconds) {
  if (status_ != Status::Loading && status_ != Status::Pending) return;
  if (impl_ && impl_->armTimeout) impl_->armTimeout(seconds);
}

void Resource::cancel() {
  if (status_ != Status::Pending && status_ != Status::Loading) return;
  RefPtr<Resource> keepAlive(this);
  status_ = Status::Failed;
  error_ = LoadError::Cancelled;
  if (impl_) {
    impl_->cancelled = true;
    if (impl_->detach) impl_->detach(*this);
    if (impl_->abort) {
      std::function<void()> abort = std::move(impl_->abort);
      impl_->abort = nullptr;
      abort();  // the network load stops here: no event reaches the resource afterwards
    }
    impl_->armTimeout = nullptr;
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

// Same-URL requests share a Resource when they are GETs without a body that would send the same request: the same URL,
// CORS mode, credentials, redirect mode, integrity metadata, referrer policy, timeout and headers (ARCHITECTURE.md
// section 12 "Cache"). Reload-style cache modes always start a new load. Script-initiated fetch() and XMLHttpRequest
// never share: each has its own abort signal, timeout and CORS-exposed view of the response, and two fetches of one URL
// with different headers (Accept, Range, Authorization) are different requests.
std::string shareKey(const ResourceRequest& r) {
  if (r.method != "GET" || r.body || !r.url.isValid()) return {};
  if (r.cache == CacheMode::NoStore || r.cache == CacheMode::Reload || r.cache == CacheMode::NoCache) return {};
  if (r.type == ResourceType::Fetch || r.type == ResourceType::XHR || r.type == ResourceType::EventSource ||
      r.type == ResourceType::Beacon || r.keepalive)
    return {};
  std::string key = r.url.serialize(true);
  key += '|' + std::to_string(static_cast<int>(r.mode)) + '|' + std::to_string(static_cast<int>(r.credentials)) + '|' +
         std::to_string(static_cast<int>(r.redirect)) + '|' + std::to_string(static_cast<int>(r.referrerPolicy)) + '|' + r.origin +
         '|' + std::to_string(r.timeoutSeconds) + '|' + r.integrity + '|';
  for (const auto& [name, value] : r.headers.list) key += name + ':' + value + '\n';
  return key;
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

// The Resource Timing sinks, by fetcher (main thread only).
namespace {
std::map<const ResourceFetcher*, ResourceTimingSink>& timingSinks() {
  static auto* sinks = new std::map<const ResourceFetcher*, ResourceTimingSink>();
  return *sinks;
}
void reportTiming(const ResourceFetcher* fetcher, const RefPtr<Resource>& resource, double start, double responseStart, double end,
                  bool fromCache) {
  auto it = timingSinks().find(fetcher);
  if (it == timingSinks().end()) return;
  ResourceTimingSink sink = it->second;  // the sink may remove itself
  sink(ResourceTimingEvent{resource, start, responseStart, end, fromCache});
}
}  // namespace

void setResourceTimingSink(ResourceFetcher& fetcher, ResourceTimingSink sink) {
  if (sink) timingSinks()[&fetcher] = std::move(sink);
  else timingSinks().erase(&fetcher);
}

ResourceFetcher::~ResourceFetcher() {
  timingSinks().erase(this);
  // Silent teardown: clients may already be gone.
  *impl_->alive = false;
  impl_->tasks.cancelAll();
  for (auto& r : impl_->inflight) {
    r->impl_->cancelled = true;
    r->impl_->detach = nullptr;
    r->impl_->armTimeout = nullptr;
    if (r->impl_->abort) {
      std::function<void()> abort = std::move(r->impl_->abort);
      r->impl_->abort = nullptr;
      abort();
    }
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

// Incremental delivery (Fetch §4.? "process response" / "process response body chunk" / "end-of-body"): the client gets
// the response once, every byte of the body exactly once in order, then the end. A request with integrity metadata is
// delivered only after the whole body matched (SRI §3.3.5), so a mismatching response never reaches the client.
void ResourceFetcher::pump(const RefPtr<Resource>& res, ResourceClient* c) {
  if (!res->impl_ || !c || !res->hasClient(c)) return;
  RefPtr<Resource> keep(res);
  Resource::Impl& im = *res->impl_;
  bool finished = res->status_ == Resource::Status::Finished;
  bool failed = res->status_ == Resource::Status::Failed;
  bool loading = !finished && !failed;
  bool buffered = !res->request_.integrity.empty() && loading;
  if (loading && (!im.responseReady || buffered)) return;
  if (im.cursorFor(c).done) return;
  if (failed && !im.responseReady) {
    im.cursorFor(c).done = true;
    c->loadFailed(*res, res->error_);
    return;
  }
  if (!im.cursorFor(c).gotResponse) {
    im.cursorFor(c).gotResponse = true;
    c->responseReceived(*res, res->response_);
    if (!res->hasClient(c)) return;
  }
  while (res->hasClient(c)) {
    Resource::Impl::Cursor& cur = im.cursorFor(c);
    if (cur.offset >= res->buffer_.size()) break;
    size_t from = cur.offset;
    cur.offset = res->buffer_.size();
    c->dataReceived(*res, ByteSpan(res->buffer_.data() + from, res->buffer_.size() - from));
  }
  if (!res->hasClient(c)) return;
  if (finished) {
    im.cursorFor(c).done = true;
    c->loadFinished(*res);
  } else if (failed) {
    im.cursorFor(c).done = true;
    c->loadFailed(*res, res->error_);
  }
}

void ResourceFetcher::pumpAll(const RefPtr<Resource>& res) {
  std::vector<ResourceClient*> clients = res->clients_;
  for (ResourceClient* c : clients) pump(res, c);
}

RefPtr<Resource> ResourceFetcher::fetch(const ResourceRequest& request, ResourceClient* client) {
  Impl& st = *impl_;
  std::string key = shareKey(request);

  // 1. Join an in-flight load of the same request.
  if (!key.empty())
    if (auto it = st.joinable.find(key); it != st.joinable.end()) {
      RefPtr<Resource> res(it->second);
      res->addClient(client);
      // A load that already received its response (or part of the body) catches the late client up from the buffer.
      if (client && res->impl_->responseReady) {
        auto alive = st.alive;
        loop_.postTask(
            TaskSource::Networking,
            [alive, res, client] {
              if (*alive && !res->impl_->cancelled) pump(res, client);
            },
            &st.tasks);
      }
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
              const double now = loop_.now();
              reportTiming(this, cached, now, now, now, true);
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
        // http(s) loads run on the network thread and reach the resource as events of later tasks, so the page keeps
        // scrolling and taking input while anything loads; the local schemes finish inside this task.
        if (res->status_ == Resource::Status::Loading && res->request_.url.isHttpFamily() && res->request_.url.isValid()) {
          startHttpLoad(res, key);
          return;
        }
        if (res->status_ == Resource::Status::Loading) loadWithOwnCookies(*res);
        finishLoad(res, key);
      },
      &st.tasks);
  return res;
}

// The end of a load, however it ran: stamps the timing, leaves the in-flight set, caches local results and tells the
// clients.
void ResourceFetcher::finishLoad(const RefPtr<Resource>& res, const std::string& key) {
  if (res->status_ == Resource::Status::Loading || res->status_ == Resource::Status::Pending) {
    res->status_ = Resource::Status::Failed;  // a backend that left the load unfinished
    res->error_ = LoadError::NetworkError;
  }
  res->response_.endTime = loop_.now();
  res->impl_->armTimeout = nullptr;  // it names this fetcher; a finished resource outlives it in its clients' hands
  if (res->response_.responseStartTime == 0) res->response_.responseStartTime = res->response_.endTime;
  if (res->error_ != LoadError::Cancelled)
    reportTiming(this, res, res->response_.startTime, res->response_.responseStartTime, res->response_.endTime, false);
  Impl& st = *impl_;
  st.inflight.erase(std::remove(st.inflight.begin(), st.inflight.end(), res), st.inflight.end());
  if (!key.empty()) st.joinable.erase(key);
  if (res->status_ == Resource::Status::Finished) res->impl_->responseReady = true;
  if (res->status_ == Resource::Status::Finished && res->request_.cache != CacheMode::NoStore &&
      res->request_.method == "GET" && isLocallyCacheable(res->request_.url))
    st.cache.store(res->request_.url, res, loop_.now());
  pumpAll(res);
}

namespace {
// HttpLoads that were stopped or finished while one of their own callbacks was running stay alive here until the loop is
// back at top level (destroying an HttpLoad inside its event would destroy the running lambda).
std::vector<std::shared_ptr<HttpLoad>>& retiredLoads() {
  static thread_local auto* loads = new std::vector<std::shared_ptr<HttpLoad>>();  // never destroyed: no exit-order hazard
  return *loads;
}

// Stops `load` (no event is delivered afterwards) and frees it from a later task of the loop.
void retire(EventLoop* loop, const std::shared_ptr<HttpLoad>& load) {
  load->cancel();
  retiredLoads().push_back(load);
  loop->postTask(TaskSource::Networking, [] { retiredLoads().clear(); });
}
}  // namespace

void ResourceFetcher::retireLoad(const RefPtr<Resource>& res) {
  if (!res->impl_ || !res->impl_->abort) return;
  std::function<void()> abort = std::move(res->impl_->abort);
  res->impl_->abort = nullptr;
  abort();
}

// Fetch §4.6 HTTP-network-or-cache fetch, driven through the event loop: HttpLoad::start returns at once and its
// events (response, body chunks, end) arrive as main-thread tasks of this loop. The Resource buffers the body and
// pumps each client as bytes arrive. Cancelling the resource, a timeout or the fetcher's destruction stop the load.
void ResourceFetcher::startHttpLoad(const RefPtr<Resource>& res, const std::string& key) {
  Impl& st = *impl_;
  std::shared_ptr<bool> alive = st.alive;
  EventLoop* loop = &loop_;
  HttpContext ctx = HttpContext::processDefault();
  ctx.cookies = &st.cookies;  // Set-Cookie responses and document.cookie share this fetcher's jar
  const double startTime = res->response_.startTime;
  res->response_.url = res->request_.url;

  auto guarded = [alive, res](auto&& fn) {
    return [alive, res, fn = std::forward<decltype(fn)>(fn)](auto&&... args) {
      if (!*alive || res->impl_->cancelled || res->status_ != Resource::Status::Loading) return;
      fn(std::forward<decltype(args)>(args)...);
    };
  };
  HttpLoadEvents events;
  events.onResponse = guarded([this, res, startTime](const ResourceResponse& r) {
    res->response_ = r;
    res->response_.startTime = startTime;
    res->response_.responseStartTime = loop_.now();
    res->impl_->responseReady = true;
    pumpAll(res);
  });
  events.onData = guarded([res](ByteSpan chunk) {
    res->buffer_.insert(res->buffer_.end(), chunk.begin(), chunk.end());
    pumpAll(res);
  });
  events.onFinish = guarded([this, res, key, startTime](const ResourceResponse& r) {
    double responseStart = res->response_.responseStartTime;
    res->response_ = r;
    res->response_.startTime = startTime;
    res->response_.responseStartTime = responseStart;
    // Fetch §4.1 main fetch: integrity metadata must match the whole body (SRI §3.3.5); a mismatch is a network error.
    if (!res->request_.integrity.empty() && !integrityMatches(res->request_.integrity, res->dataSpan())) {
      res->status_ = Resource::Status::Failed;
      res->error_ = LoadError::IntegrityMismatch;
      res->buffer_.clear();
    } else {
      res->status_ = Resource::Status::Finished;
    }
    retireLoad(res);
    finishLoad(res, key);
  });
  events.onFail = guarded([this, res, key](LoadError e) {
    res->status_ = Resource::Status::Failed;
    res->error_ = e;
    retireLoad(res);
    finishLoad(res, key);
  });

  HttpDispatcher dispatcher = [loop, alive](std::function<void()> task) {
    loop->postCrossThread([alive, task = std::move(task)] {
      if (*alive) task();
    });
  };
  std::shared_ptr<HttpLoad> load = HttpLoad::start(res->request_, ctx, std::move(dispatcher), std::move(events));
  if (res->status_ != Resource::Status::Loading) {  // finished before start() returned
    retire(loop, load);
    return;
  }
  res->impl_->abort = [loop, load] { retire(loop, load); };
  // XHR §4.5.4 timeout: counted from the start of the load, may be armed after it began (Resource::setTimeout).
  Resource* raw = res.get();
  res->impl_->armTimeout = [this, alive, raw, key, startTime](double seconds) {
    if (seconds <= 0) return;
    RefPtr<Resource> self(raw);
    double remaining = seconds - (loop_.now() - startTime);
    loop_.postDelayedTask(
        TaskSource::Networking, remaining > 0 ? remaining : 0,
        [this, alive, self, key] {
          if (!*alive || self->impl_->cancelled || self->status_ != Resource::Status::Loading) return;
          retireLoad(self);
          self->status_ = Resource::Status::Failed;
          self->error_ = LoadError::Timeout;
          finishLoad(self, key);
        },
        &impl_->tasks);
  };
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
  const double syncStart = loop_.now();
  loadWithOwnCookies(*res);
  if (res->status_ == Resource::Status::Loading) {
    res->status_ = Resource::Status::Failed;
    res->error_ = LoadError::NetworkError;
  }
  reportTiming(this, res, syncStart, syncStart, loop_.now(), false);
  if (res->status_ == Resource::Status::Finished && request.cache != CacheMode::NoStore && request.method == "GET" &&
      isLocallyCacheable(request.url))
    impl_->cache.store(request.url, res, loop_.now());
  return res;
}

}  // namespace web::loader
