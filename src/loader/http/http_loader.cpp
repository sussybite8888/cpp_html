#include "loader/http/http_loader.h"

#include <algorithm>

#include "base/base64.h"
#include "base/string_utils.h"
#include "base/time.h"
#include "loader/http/http_util.h"

namespace web::loader {
namespace {

struct DefaultStores {
  CookieJar cookies;
  HttpCache cache;
  PreflightCache preflight;
  FetchPolicy policy;
};
thread_local HttpContext* gCurrent = nullptr;

bool isSafeMethod(const std::string& m) { return m == "GET" || m == "HEAD" || m == "OPTIONS" || m == "TRACE"; }

// "name" on the wire: User-Agent, Accept-Language... (HTTP/2 lowercases them again).
std::string canonicalName(const std::string& n) {
  std::string out = n;
  bool up = true;
  for (char& c : out) {
    if (up && isASCIILower(static_cast<unsigned char>(c))) c = static_cast<char>(c - 32);
    up = c == '-';
  }
  return out;
}

// The URL as sent: no fragment, no userinfo (credentials travel as Authorization).
std::string requestUrl(const url::URL& u) {
  return u.scheme() + "://" + u.serializeHost() + u.serializePath() + (u.query() ? "?" + *u.query() : "");
}

double ms() { return wallClockNow(); }

}  // namespace

HttpContext& HttpContext::processDefault() {
  static DefaultStores stores;
  static HttpContext ctx{&stores.cookies, &stores.cache, &stores.preflight, &stores.policy};
  return ctx;
}
HttpContext& HttpContext::current() { return gCurrent ? *gCurrent : processDefault(); }
HttpContext::Scope::Scope(HttpContext& ctx) : previous_(gCurrent) { gCurrent = &ctx; }
HttpContext::Scope::~Scope() { gCurrent = previous_; }

// --- lifecycle -------------------------------------------------------------------------------------------------

void HttpLoad::postTo(const std::shared_ptr<Shared>& shared, std::function<void()> task) {
  std::lock_guard<std::mutex> lock(shared->mutex);
  if (!shared->dead && shared->dispatch) shared->dispatch(std::move(task));
}
void HttpLoad::post(std::function<void()> task) { postTo(shared_, std::move(task)); }

std::shared_ptr<HttpLoad> HttpLoad::start(ResourceRequest request, HttpContext ctx, HttpDispatcher dispatch, HttpLoadEvents events) {
  std::shared_ptr<HttpLoad> load(new HttpLoad());
  HttpContext& def = HttpContext::processDefault();
  load->req_ = std::move(request);
  load->ctx_ = ctx;
  if (!load->ctx_.cookies) load->ctx_.cookies = def.cookies;
  if (!load->ctx_.cache) load->ctx_.cache = def.cache;
  if (!load->ctx_.preflight) load->ctx_.preflight = def.preflight;
  if (!load->ctx_.policy) load->ctx_.policy = def.policy;
  load->shared_->dispatch = std::move(dispatch);
  load->ev_ = std::move(events);
  load->post([load] { load->begin(); });
  return load;
}

HttpLoad::~HttpLoad() { cancel(); }

void HttpLoad::cancel() {
  if (cancelled_) return;
  cancelled_ = true;
  {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    shared_->dead = true;
  }
  if (netId_) NetworkThread::instance().cancel(netId_);
}

void HttpLoad::fail(LoadError error) {
  if (done_ || cancelled_) return;
  done_ = true;
  if (netId_) NetworkThread::instance().cancel(netId_);
  netId_ = 0;
  if (ev_.onFail) ev_.onFail(error);
}

// --- Fetch main fetch / HTTP fetch -----------------------------------------------------------------------------

void HttpLoad::begin() {
  if (cancelled_) return;
  auto self = shared_from_this();
  startTime_ = monotonicNow();
  resp_.startTime = startTime_;
  if (!req_.url.isValid()) return fail(LoadError::InvalidURL);
  if (!req_.url.isHttpFamily() || !req_.url.host()) return fail(LoadError::NetworkError);  // unknown scheme
  // Fetch §2.2.1 "normalize a method": the six well-known methods are uppercased; CONNECT/TRACE/TRACK are forbidden.
  std::string up = toASCIIUpperString(req_.method);
  for (const char* m : {"DELETE", "GET", "HEAD", "OPTIONS", "POST", "PUT"})
    if (up == m) req_.method = up;
  if (!isHttpToken(req_.method) || up == "CONNECT" || up == "TRACE" || up == "TRACK") return fail(LoadError::NetworkError);
  if (req_.method == "GET" || req_.method == "HEAD") req_.body = nullptr;
  if (req_.priority == Priority::Medium) req_.priority = defaultPriority(req_.type);
  // Fetch §4.6 step: author conditional headers disable the HTTP cache for the default cache mode.
  if (req_.cache == CacheMode::Default)
    for (const char* h : {"if-modified-since", "if-none-match", "if-unmodified-since", "if-match", "if-range"})
      if (req_.headers.has(h)) req_.cache = CacheMode::NoStore;
  hop();
}

// Mixed Content §5.3 (+ Chrome's auto-upgrade of images, audio and video): http subresources of an https page.
bool HttpLoad::applyMixedContent() {
  if (req_.origin.rfind("https://", 0) != 0 || req_.url.scheme() != "http" || navigation_ || isPotentiallyTrustworthy(req_.url)) return true;
  if (req_.type == ResourceType::Image || req_.type == ResourceType::Media || req_.type == ResourceType::Favicon) {
    url::URL upgraded = url::URL::parse(std::string_view("https" + req_.url.serialize().substr(4)));
    if (upgraded.isValid()) {
      req_.url = upgraded;
      return true;
    }
  }
  fail(LoadError::Blocked);
  return false;
}

// Request mode, response tainting (Fetch §4.1 main fetch step 12), credentials (§4.6 step 8) and the cookie site context.
void HttpLoad::classify() {
  navigation_ = req_.isTopLevelNavigation || req_.type == ResourceType::MainDocument;
  initiator_ = (req_.origin.empty() || req_.origin == "null") ? url::URL() : url::URL::parse(std::string_view(req_.origin));
  sameOrigin_ = navigation_ || req_.origin.empty() || req_.url.origin() == req_.origin;
  tainting_ = Tainting::Basic;
  if (!sameOrigin_ && req_.mode != RequestMode::Navigate) tainting_ = req_.mode == RequestMode::Cors ? Tainting::Cors : Tainting::Opaque;
  includeCreds_ = req_.credentials == CredentialsMode::Include || (req_.credentials == CredentialsMode::SameOrigin && tainting_ == Tainting::Basic);
  // RFC 6265bis §5.2: a request is same-site when every URL in its chain is same-site with the initiator.
  bool cross = !req_.origin.empty() && (!initiator_.isValid() || !isSameSite(initiator_, req_.url));
  crossSiteChain_ = crossSiteChain_ || cross;
  if (!crossSiteChain_) siteContext_ = SiteContext::SameSite;
  else if (navigation_) siteContext_ = isSafeMethod(req_.method) ? SiteContext::CrossSiteSafeTopLevel : SiteContext::CrossSiteUnsafeTopLevel;
  else siteContext_ = SiteContext::CrossSite;
}

std::string HttpLoad::serializedOrigin() const { return (tainted_ || req_.origin.empty()) ? "null" : req_.origin; }

void HttpLoad::buildHeaders() {
  HttpHeaders& h = sent_;
  h = req_.headers;
  auto def = [&](const char* name, const std::string& value) {
    if (!h.has(name) && !value.empty()) h.set(name, value);
  };
  def("user-agent", ctx_.policy->userAgent());
  def("accept", defaultAccept(req_.type));
  def("accept-language", "en-US,en;q=0.9");
  def("accept-encoding", "gzip, deflate, br");
  if (req_.body && !req_.bodyContentType.empty()) def("content-type", req_.bodyContentType);
  def("referer", computeReferer(req_.referrer, req_.url, req_.referrerPolicy));
  if (navigation_) def("upgrade-insecure-requests", "1");
  // Origin header (Fetch §3.1.? "append a request Origin header").
  std::string origin = serializedOrigin();
  bool addOrigin = tainting_ == Tainting::Cors;
  if (!addOrigin && req_.method != "GET" && req_.method != "HEAD" && !req_.origin.empty()) {
    addOrigin = true;
    if (req_.mode != RequestMode::Cors) {
      bool downgrade = req_.origin.rfind("https://", 0) == 0 && req_.url.scheme() != "https";
      switch (req_.referrerPolicy) {
        case ReferrerPolicy::NoReferrer: origin = "null"; break;
        case ReferrerPolicy::NoReferrerWhenDowngrade:
        case ReferrerPolicy::StrictOrigin:
        case ReferrerPolicy::Default:
        case ReferrerPolicy::StrictOriginWhenCrossOrigin: if (downgrade) origin = "null"; break;
        case ReferrerPolicy::SameOrigin: if (!sameOrigin_) origin = "null"; break;
        default: break;
      }
    }
  }
  if (addOrigin) def("origin", origin);
  // Fetch Metadata (only to potentially trustworthy URLs, as Chrome).
  if (isPotentiallyTrustworthy(req_.url)) {
    const char* site = (!initiator_.isValid() && req_.origin.empty()) ? "none" : sameOrigin_ ? "same-origin" : (initiator_.isValid() && isSameSite(initiator_, req_.url)) ? "same-site" : "cross-site";
    def("sec-fetch-site", site);
    def("sec-fetch-mode", navigation_ ? "navigate" : req_.mode == RequestMode::Cors ? "cors" : req_.mode == RequestMode::SameOrigin ? "same-origin" : "no-cors");
    def("sec-fetch-dest", secFetchDest(req_.type));
  }
  if (includeCreds_ && ctx_.cookies && !h.has("cookie")) def("cookie", ctx_.cookies->cookieHeader(req_.url, siteContext_, true));
  if (includeCreds_ && req_.url.includesCredentials() && !h.has("authorization"))
    def("authorization", "Basic " + base64Encode(asBytes(url::percentDecode(req_.url.username()) + ":" + url::percentDecode(req_.url.password()))));
  // Fetch §4.6 step 18: cache-mode request directives.
  if (req_.cache == CacheMode::NoCache && !h.has("cache-control")) h.set("cache-control", "max-age=0");
  if ((req_.cache == CacheMode::NoStore || req_.cache == CacheMode::Reload) && !h.has("cache-control")) {
    h.set("cache-control", "no-cache");
    if (!h.has("pragma")) h.set("pragma", "no-cache");
  }
}

void HttpLoad::hop() {
  if (cancelled_ || done_) return;
  navigation_ = req_.isTopLevelNavigation || req_.type == ResourceType::MainDocument;
  if (!applyMixedContent()) return;
  if (!ctx_.policy->allowRequest(req_)) return fail(LoadError::Blocked);
  classify();
  if (!sameOrigin_ && req_.mode == RequestMode::SameOrigin) return fail(LoadError::CorsError);
  if (tainting_ == Tainting::Opaque && !isCorsSafelistedMethod(req_.method)) return fail(LoadError::NetworkError);  // no-cors needs a safelisted method
  buildHeaders();
  phase_ = Phase::None;
  redirectPending_ = dropBody_ = responseSent_ = false;
  decoder_.reset();
  encodedBytes_ = decodedBytes_ = 0;
  collect_ = false;
  collected_.clear();
  stale_.reset();
  pendingStored_.reset();
  // HTTP cache (RFC 9111, Fetch §4.6 step 21): only GET, never with Range.
  HttpCache* cache = ctx_.cache;
  if (cache && req_.method == "GET" && req_.cache != CacheMode::NoStore && !sent_.has("range")) {
    const StoredResponse* e = req_.cache == CacheMode::Reload ? nullptr : cache->find(req_.url, sent_);
    if (e) {
      bool serve = req_.cache == CacheMode::ForceCache || req_.cache == CacheMode::OnlyIfCached ||
                   (req_.cache == CacheMode::Default && cache->isFresh(*e));
      if (serve) {
        StoredResponse copy = *e;
        return serveStored(copy);
      }
      if (!HttpCache::validators(*e).empty() && req_.cache != CacheMode::OnlyIfCached) {
        stale_ = *e;
        for (auto& [n, v] : HttpCache::validators(*e)) sent_.set(n, v);
      }
    }
    if (!e && req_.cache == CacheMode::OnlyIfCached) return fail(LoadError::NetworkError);
  } else if (req_.cache == CacheMode::OnlyIfCached) {
    return fail(LoadError::NetworkError);
  }
  // CORS-preflight (Fetch §4.8): author headers + method decide.
  if (tainting_ == Tainting::Cors) {
    HttpHeaders author = req_.headers;
    if (req_.body && !req_.bodyContentType.empty() && !author.has("content-type")) author.set("content-type", req_.bodyContentType);
    if (needsCorsPreflight(req_.method, author)) {
      std::vector<std::string> unsafe = corsUnsafeRequestHeaderNames(author);
      if (!ctx_.preflight->allows(serializedOrigin(), req_.url, includeCreds_, req_.method, unsafe, ms())) return sendPreflight(unsafe);
    }
  }
  sendMain();
}

void HttpLoad::submit(NetRequest request, Phase phase) {
  phase_ = phase;
  uint64_t serial = ++serial_;
  respHeaders_.list.clear();
  status_ = 0;
  std::weak_ptr<HttpLoad> weak = weak_from_this();
  std::shared_ptr<Shared> shared = shared_;
  netId_ = NetworkThread::instance().submit(std::move(request), [weak, shared, serial](NetEvent&& ev) {
    auto pe = std::make_shared<NetEvent>(std::move(ev));
    postTo(shared, [weak, serial, pe] {
      if (auto self = weak.lock()) self->onNet(serial, *pe);
    });
  });
}

void HttpLoad::sendPreflight(const std::vector<std::string>& unsafe) {
  preflightUnsafe_ = unsafe;
  NetRequest n;
  n.url = requestUrl(req_.url);
  n.method = "OPTIONS";
  auto add = [&](const char* name, const std::string& v) { if (!v.empty()) n.headers.emplace_back(canonicalName(name), v); };
  add("accept", "*/*");
  add("access-control-request-method", req_.method);
  std::string list;
  for (const std::string& u : unsafe) list += (list.empty() ? "" : ",") + u;
  add("access-control-request-headers", list);
  add("origin", serializedOrigin());
  add("referer", computeReferer(req_.referrer, req_.url, req_.referrerPolicy));
  add("user-agent", ctx_.policy->userAgent());
  add("accept-language", "en-US,en;q=0.9");
  add("sec-fetch-mode", "cors");
  add("sec-fetch-dest", "empty");
  if (const auto* site = sent_.list.empty() ? nullptr : &sent_) add("sec-fetch-site", site->get("sec-fetch-site").value_or(""));
  n.priority = req_.priority;
  if (req_.timeoutSeconds > 0) {
    n.timeoutSeconds = req_.timeoutSeconds - (monotonicNow() - startTime_);
    if (n.timeoutSeconds <= 0) return fail(LoadError::Timeout);
  }
  submit(std::move(n), Phase::Preflight);
}

void HttpLoad::sendMain() {
  NetRequest n;
  n.url = requestUrl(req_.url);
  n.method = req_.method;
  for (const auto& [name, value] : sent_.list) n.headers.emplace_back(canonicalName(name), value);
  if (req_.body) {
    n.body.assign(req_.body->span().begin(), req_.body->span().end());
    n.hasBody = true;
  }
  n.priority = req_.priority;
  if (req_.timeoutSeconds > 0) {
    n.timeoutSeconds = req_.timeoutSeconds - (monotonicNow() - startTime_);
    if (n.timeoutSeconds <= 0) return fail(LoadError::Timeout);
  }
  reqTime_ = ms();
  submit(std::move(n), Phase::Main);
}

// --- network events --------------------------------------------------------------------------------------------

void HttpLoad::onNet(uint64_t serial, NetEvent& ev) {
  if (cancelled_ || done_ || serial != serial_) return;
  auto self = shared_from_this();
  switch (ev.kind) {
    case NetEvent::Kind::Headers: onHeaders(ev); break;
    case NetEvent::Kind::Data: onData(ev); break;
    case NetEvent::Kind::Done: onDone(ev); break;
  }
}

void HttpLoad::onHeaders(const NetEvent& ev) {
  if (!parseResponseHeaderBlock(ev.text, status_, statusText_, respHeaders_)) return fail(LoadError::NetworkError);
  respTime_ = ms();
  resp_.responseStartTime = monotonicNow();
  if (phase_ == Phase::Preflight) return;
  // Fetch §4.6 step 14: Set-Cookie goes to the jar when credentials are included; the stored header stays visible.
  if (includeCreds_ && ctx_.cookies)
    for (const std::string& v : respHeaders_.getAll("set-cookie")) ctx_.cookies->setCookieFromHeader(req_.url, v, true, siteContext_);
  if (auto rp = respHeaders_.get("referrer-policy"))
    if (ReferrerPolicy p = parseReferrerPolicy(*rp); p != ReferrerPolicy::Default) req_.referrerPolicy = p;
  if (status_ == 304 && stale_) {  // §4.3.3 / RFC 9111 §4.3.4: reuse the stored body with the refreshed headers
    if (const StoredResponse* merged = ctx_.cache->refresh(req_.url, sent_, respHeaders_, reqTime_, respTime_)) {
      pendingStored_ = *merged;
      return;
    }
  }
  stale_.reset();
  if (tainting_ == Tainting::Cors && !corsCheck(respHeaders_, serializedOrigin(), includeCreds_)) return fail(LoadError::CorsError);
  if (isRedirectStatus(status_) && respHeaders_.has("location")) {
    if (req_.redirect == RedirectMode::Error) return fail(LoadError::NetworkError);
    if (req_.redirect == RedirectMode::Follow) {
      redirectPending_ = true;
      return;
    }
    dropBody_ = true;  // manual: the 3xx response itself is the result, without its body
  }
  beginResponse(false);
}

void HttpLoad::onData(const NetEvent& ev) {
  if (phase_ == Phase::Preflight || redirectPending_ || dropBody_ || pendingStored_) return;
  encodedBytes_ += static_cast<int64_t>(ev.data.size());
  if (encodedBytes_ > kMaxBodyBytes) return fail(LoadError::NetworkError);
  ByteSpan in = asBytes(ev.data);
  if (!decoder_) return emitDecoded(in);
  Bytes out;
  if (!decoder_->feed(in, out)) return fail(LoadError::DecodingError);
  if (!out.empty()) emitDecoded(out);
}

void HttpLoad::onDone(const NetEvent& ev) {
  if (ev.curlCode != 0) return fail(ev.curlCode == 28 ? LoadError::Timeout : LoadError::NetworkError);  // CURLE_OPERATION_TIMEDOUT
  if (phase_ == Phase::Preflight) {
    PreflightOutcome o = evaluatePreflight(status_, respHeaders_, serializedOrigin(), includeCreds_, req_.method, preflightUnsafe_);
    if (!o.ok) return fail(LoadError::CorsError);
    ctx_.preflight->store(serializedOrigin(), req_.url, includeCreds_, o, ms());
    return sendMain();
  }
  if (redirectPending_) return followRedirect();
  if (pendingStored_) {
    StoredResponse e = std::move(*pendingStored_);
    pendingStored_.reset();
    return serveStored(e);
  }
  if (!responseSent_ && status_ == 0) return fail(LoadError::NetworkError);
  if (decoder_) {
    Bytes out;
    if (!decoder_->finish(out)) return fail(LoadError::DecodingError);
    if (!out.empty()) emitDecoded(out);
  }
  if (req_.method != "GET" && req_.method != "HEAD" && req_.method != "OPTIONS" && status_ < 400 && ctx_.cache) ctx_.cache->invalidate(req_.url);  // RFC 9111 §4.4
  finalize();
}

// --- response delivery -----------------------------------------------------------------------------------------

void HttpLoad::beginResponse(bool fromCache) {
  resp_.url = req_.url;
  resp_.status = status_;
  resp_.statusText = statusText_;
  resp_.headers = respHeaders_;
  resp_.fromCache = fromCache;
  resp_.corsAllowed = tainting_ != Tainting::Opaque;
  resp_.mimeType.clear();
  resp_.charset.clear();
  parseContentType(respHeaders_.get("content-type").value_or(""), resp_.mimeType, resp_.charset);
  std::string nosniff = respHeaders_.get("x-content-type-options").value_or("");
  noSniff_ = equalIgnoringASCIICase(splitCommaList(nosniff).empty() ? std::string_view() : std::string_view(splitCommaList(nosniff)[0]), "nosniff");
  bool bodyless = req_.method == "HEAD" || status_ == 204 || status_ == 205 || status_ == 304 || dropBody_;
  if (!fromCache && !bodyless) {
    if (auto ce = respHeaders_.get("content-encoding")) {
      decoder_ = std::make_unique<ContentDecoder>(*ce);
      if (!decoder_->active()) decoder_.reset();
    }
    collect_ = ctx_.cache && req_.method == "GET" && req_.cache != CacheMode::NoStore && status_ != 206;
  }
  if (!resp_.mimeType.empty() || bodyless) sendResponse();  // otherwise wait for the first bytes to sniff
}

void HttpLoad::sendResponse() {
  if (responseSent_) return;
  responseSent_ = true;
  if (ev_.onResponse) ev_.onResponse(resp_);
}

void HttpLoad::emitDecoded(ByteSpan data) {
  decodedBytes_ += static_cast<int64_t>(data.size());
  if (decodedBytes_ > kMaxBodyBytes) return fail(LoadError::DecodingError);
  if (collect_) {
    if (collected_.size() + data.size() > 16u * 1024 * 1024) {  // too big to cache: stop collecting
      collect_ = false;
      collected_ = Bytes();
    } else {
      collected_.insert(collected_.end(), data.begin(), data.end());
    }
  }
  if (!responseSent_) {
    resp_.mimeType = sniffMimeType(data.subspan(0, std::min<size_t>(data.size(), 1445)), "", req_.url, noSniff_);
    sendResponse();
  }
  if (!cancelled_ && !done_ && ev_.onData) ev_.onData(data);
}

void HttpLoad::finalize() {
  if (done_ || cancelled_) return;
  if (!responseSent_) {
    resp_.mimeType = sniffMimeType(ByteSpan(), "", req_.url, noSniff_);
    sendResponse();
  }
  resp_.endTime = monotonicNow();
  resp_.encodedBodySize = encodedBytes_;
  if (collect_ && ctx_.cache && !redirectPending_ && !dropBody_)
    ctx_.cache->store(req_.url, req_.method, sent_, status_, statusText_, respHeaders_, SharedBuffer::create(std::move(collected_)), encodedBytes_, reqTime_, respTime_);
  done_ = true;
  netId_ = 0;
  if (ev_.onFinish) ev_.onFinish(resp_);
}

// A stored (or revalidated) response delivered as if it had come from the network.
void HttpLoad::serveStored(const StoredResponse& e) {
  status_ = e.status;
  statusText_ = e.statusText;
  respHeaders_ = e.headers;
  if (tainting_ == Tainting::Cors && !corsCheck(respHeaders_, serializedOrigin(), includeCreds_)) return fail(LoadError::CorsError);
  if (isRedirectStatus(status_) && respHeaders_.has("location")) {
    if (req_.redirect == RedirectMode::Error) return fail(LoadError::NetworkError);
    if (req_.redirect == RedirectMode::Follow) return followRedirect();
    dropBody_ = true;
  }
  beginResponse(true);
  if (!dropBody_ && e.body && e.body->size() > 0) emitDecoded(e.body->span());
  if (cancelled_ || done_) return;
  encodedBytes_ = e.encodedBodySize;
  collect_ = false;
  finalize();
}

// --- Fetch §4.4 HTTP-redirect fetch ----------------------------------------------------------------------------

void HttpLoad::followRedirect() {
  std::vector<std::string> locations = respHeaders_.getAll("location");
  if (locations.empty() || std::any_of(locations.begin(), locations.end(), [&](const std::string& l) { return l != locations[0]; })) return fail(LoadError::NetworkError);
  std::string loc = locations[0];
  if (loc.find('#') == std::string::npos && req_.url.fragment()) loc += "#" + *req_.url.fragment();  // step 8: inherit the fragment
  url::URL next = url::URL::parse(std::string_view(loc), &req_.url);
  if (!next.isValid() || !next.isHttpFamily()) return fail(LoadError::NetworkError);
  if (redirectCount_ >= kMaxRedirects) return fail(LoadError::TooManyRedirects);
  if (tainting_ == Tainting::Cors && next.includesCredentials()) return fail(LoadError::NetworkError);  // step 10
  if (ev_.onRedirect) {
    ResourceResponse r;
    r.url = req_.url;
    r.status = status_;
    r.statusText = statusText_;
    r.headers = respHeaders_;
    r.wasRedirected = true;
    if (!ev_.onRedirect(next, r)) return fail(LoadError::Cancelled);
  }
  // Step 12-14: switch to GET and drop the body for 301/302 + POST and 303 + anything but GET/HEAD.
  if (((status_ == 301 || status_ == 302) && req_.method == "POST") || (status_ == 303 && req_.method != "GET" && req_.method != "HEAD")) {
    req_.method = "GET";
    req_.body = nullptr;
    req_.bodyContentType.clear();
    for (const char* h : {"content-encoding", "content-language", "content-location", "content-type"}) req_.headers.remove(h);
  }
  // Step 13: a hop that leaves a cross-origin URL taints the origin; Authorization never crosses origins (step 14.2).
  if (next.origin() != req_.url.origin()) {
    if (!req_.origin.empty() && req_.url.origin() != req_.origin) tainted_ = true;
    req_.headers.remove("authorization");
  }
  resp_.redirectChain.push_back(req_.url);
  resp_.wasRedirected = true;
  ++redirectCount_;
  req_.url = next;
  hop();
}

}  // namespace web::loader
