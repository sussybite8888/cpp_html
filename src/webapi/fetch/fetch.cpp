// Fetch Standard §5.6 fetch() and Beacon §3.1 sendBeacon over loader::ResourceFetcher. Owner: webapi-fetch-xhr.
//
// The loader performs main fetch, HTTP fetch, redirects, the CORS check and preflight (loader-http). This file adds
// what belongs to the API layer: request validation, abort handling, the response filters of Fetch §3.1.4 (basic /
// cors / opaque / opaque-redirect), Subresource Integrity and the keepalive quota.
#include <algorithm>

#include "dom/execution_context.h"
#include "js/script/integrity.h"
#include "loader/http/cors.h"
#include "loader/http/http_util.h"
#include "webapi/fetch/fetch.h"

namespace web::webapi {

namespace {

constexpr size_t kKeepaliveQuota = 64 * 1024;  // Fetch §4.1 "keepalive" in-flight quota; Beacon §3.1 limit
size_t gKeepaliveInFlight = 0;                 // main thread only

PromiseRejection typeError(const char* message) {
  PromiseRejection r;
  r.kind = ExceptionState::Kind::TypeError;
  r.message = String::fromUtf8(message);
  return r;
}

// DOM §3.1 "abort reason": the signal's reason when script supplied one, else the DOMException the bindings would
// materialize (AbortError / TimeoutError).
PromiseRejection abortRejection(const dom::AbortSignal& signal) {
  PromiseRejection r;
  if (!signal.reason().isEmpty()) {
    r.kind = ExceptionState::Kind::JSException;
    r.reason = signal.reason();
  } else {
    r.kind = ExceptionState::Kind::DOMException;
    r.code = signal.defaultReasonCode();
    r.message = String(signal.defaultReasonCode() == DOMExceptionCode::TimeoutError ? "signal timed out" : "signal is aborted without reason");
  }
  return r;
}

// Fetch §4.1 main fetch "scheme fetch" support: http(s) plus data: and blob:. file: and about: are network errors as
// Chrome ("URL scheme "file" is not supported").
bool isFetchableScheme(const url::URL& url) {
  return url.isHttpFamily() || url.isDataURL() || url.isBlobURL();
}

// One fetch in flight: a ResourceClient that keeps itself alive until the promise settles. Aborting (the request's
// signal) rejects the promise and cancels the load; destroying the context drops it silently.
class FetchController final : public RefCounted<FetchController>, public loader::ResourceClient, public dom::ContextDestroyedObserver {
 public:
  FetchController(dom::ExecutionContext& context, RefPtr<Request> request, RefPtr<Promise> promise, size_t keepaliveBytes,
                  JSValueSlot pin)
      : context_(&context), request_(std::move(request)), promise_(std::move(promise)), pin_(std::move(pin)), keepaliveBytes_(keepaliveBytes) {}
  ~FetchController() override {
    if (resource_) resource_->removeClient(this);
    detach();
  }

  void start() {
    self_ = RefPtr<FetchController>(this);  // released by settle()
    context_->addContextDestroyedObserver(this);
    observing_ = true;
    if (dom::AbortSignal* signal = request_->signal()) {
      signal_ = RefPtr<dom::AbortSignal>(signal);
      abortHandle_ = signal->addAlgorithm([this] { onAbort(); });
    }
    gKeepaliveInFlight += keepaliveBytes_;
    resource_ = context_->fetcher().fetch(request_->resourceRequest(), this);
  }

  // loader::ResourceClient
  void responseReceived(loader::Resource&, const loader::ResourceResponse& response) override { response_ = response; }
  void dataReceived(loader::Resource&, ByteSpan chunk) override { if (!settled_) body_.insert(body_.end(), chunk.begin(), chunk.end()); }
  void loadFinished(loader::Resource& resource) override {
    if (settled_) {
      if (!context_) finishDetached();
      return;
    }
    complete(resource);
  }
  void loadFailed(loader::Resource&, loader::LoadError) override {
    if (settled_) {
      if (!context_) finishDetached();
      return;
    }
    settle(false, typeError("Failed to fetch"));
  }
  // dom::ContextDestroyedObserver
  void contextDestroyed(dom::ExecutionContext&) override {
    observing_ = false;  // the context drops its observer list itself
    context_ = nullptr;
    pin_ = JSValueSlot();
    // Fetch §4.1 "terminate the ongoing fetch" for a fetch group spares keepalive requests: the load runs on (the
    // fetcher belongs to the page), the promise is dropped and nothing of the context is touched again.
    if (!settled_ && request_->resourceRequest().keepalive && resource_) {
      settled_ = true;
      detach();  // the abort algorithm goes; the signal is the context's
      promise_ = nullptr;
      signal_ = nullptr;
      return;  // stays registered (self_) until loadFinished / loadFailed
    }
    if (!settled_) cancelLoad();
    settled_ = true;
    release();
  }

 private:
  // Fetch §3.1.4 filtered responses, then Subresource Integrity, then the Response object.
  void complete(loader::Resource& resource) {
    const loader::ResourceRequest& request = request_->resourceRequest();
    loader::ResourceResponse response = response_;
    if (response.url.isValid() == false) response.url = resource.response().url;
    ResponseType type = ResponseType::Basic;
    const bool http = response.url.isHttpFamily();
    const bool redirectStatus = loader::isRedirectStatus(response.status);
    Bytes body = std::move(body_);
    if (request.redirect == loader::RedirectMode::Manual && http && redirectStatus && response.headers.has("location")) {
      type = ResponseType::OpaqueRedirect;  // §4.4 step 5: a manual redirect is an opaque-redirect filtered response
      response.redirectChain.clear();
      response.url = request.url;
    } else if (!response.corsAllowed) {
      type = ResponseType::Opaque;
    } else if (http && request.mode == loader::RequestMode::Cors && isCrossOriginResponse(request, response)) {
      type = ResponseType::Cors;
      response.headers = loader::corsFilteredHeaders(response.headers, request.credentials == loader::CredentialsMode::Include);
    }
    if (type == ResponseType::Basic || type == ResponseType::Cors) {  // §3.1.4: neither filter exposes Set-Cookie
      loader::HttpHeaders filtered;
      for (const auto& [name, value] : response.headers.list)
        if (!Headers::isForbiddenResponseHeaderName(name)) filtered.list.emplace_back(name, value);
      response.headers = filtered;
    }
    // Fetch §4.1 main fetch step 21 (SRI): only CORS-same-origin responses can match; a mismatch is a network error.
    if (!request.integrity.empty()) {
      if (type == ResponseType::Opaque || type == ResponseType::OpaqueRedirect || !js::integrityMatches(request.integrity, body)) {
        settle(false, typeError("Failed to fetch"));
        return;
      }
    }
    RefPtr<Response> result = Response::fromResource(*context_, response, std::move(body), type);
    settle(true, PromiseRejection(), result);
  }

  void onAbort() {
    if (settled_) return;
    cancelLoad();
    settle(false, abortRejection(*signal_));
  }

  void cancelLoad() {
    if (!resource_) return;
    RefPtr<loader::Resource> resource = std::move(resource_);
    resource->removeClient(this);
    if (resource->clientCount() == 0) resource->cancel();
  }

  void settle(bool ok, PromiseRejection rejection, RefPtr<Response> response = nullptr) {
    if (settled_) return;
    settled_ = true;
    RefPtr<Promise> promise = promise_;
    if (resource_) resource_->removeClient(this);  // the loader keeps a raw pointer to its clients
    resource_ = nullptr;
    if (ok)
      promise->resolve(PromiseValue(WrappableRef::of(response.get())));
    else
      promise->reject(std::move(rejection));
    release();
  }

  void detach() {
    if (signal_ && abortHandle_) signal_->removeAlgorithm(abortHandle_);
    abortHandle_ = 0;
    if (observing_ && context_) context_->removeContextDestroyedObserver(this);
    observing_ = false;
  }
  // A keepalive load that outlived its context has finished: only the quota and the self reference remain.
  void finishDetached() {
    if (resource_) resource_->removeClient(this);
    resource_ = nullptr;
    release();
  }
  void release() {
    detach();
    pin_ = JSValueSlot();
    gKeepaliveInFlight -= std::min(gKeepaliveInFlight, keepaliveBytes_);
    keepaliveBytes_ = 0;
    RefPtr<FetchController> self = std::move(self_);  // may destroy this
  }

  dom::ExecutionContext* context_;
  RefPtr<Request> request_;
  RefPtr<Promise> promise_;
  JSValueSlot pin_;  // counted root of the bridged JS promise while pending
  RefPtr<dom::AbortSignal> signal_;
  size_t abortHandle_ = 0;
  size_t keepaliveBytes_;
  RefPtr<loader::Resource> resource_;
  loader::ResourceResponse response_;
  Bytes body_;
  bool settled_ = false, observing_ = false;
  RefPtr<FetchController> self_;
};

// A beacon in flight: a keepalive POST whose response is discarded; its payload counts against the quota until done.
class BeaconSender final : public RefCounted<BeaconSender>, public loader::ResourceClient {
 public:
  BeaconSender(size_t bytes) : bytes_(bytes) {}
  void send(dom::ExecutionContext& context, const loader::ResourceRequest& request) {
    self_ = RefPtr<BeaconSender>(this);
    gKeepaliveInFlight += bytes_;
    resource_ = context.fetcher().fetch(request, this);
  }
  void loadFinished(loader::Resource&) override { done(); }
  void loadFailed(loader::Resource&, loader::LoadError) override { done(); }

 private:
  void done() {
    gKeepaliveInFlight -= std::min(gKeepaliveInFlight, bytes_);
    bytes_ = 0;
    RefPtr<BeaconSender> self = std::move(self_);
    if (resource_) resource_->removeClient(this);
    resource_ = nullptr;
  }
  size_t bytes_;
  RefPtr<loader::Resource> resource_;
  RefPtr<BeaconSender> self_;
};

}  // namespace

// Fetch §5.6 fetch(input, init): every failure, including an invalid Request, is a rejection (WebIDL §3.6.9).
RefPtr<Promise> fetch(dom::ExecutionContext& context, const RequestInfo& input, const RequestInit& init, ExceptionState&,
                      const PromisePinner& pin) {
  if (context.isContextDestroyed()) return Promise::rejected(typeError("Failed to fetch"));
  ExceptionState local;
  RefPtr<Request> request = Request::create(context, input, init, local);
  if (!request) return Promise::rejected(PromiseRejection::from(local));
  // 5. An already aborted signal rejects with its reason without touching the network.
  if (request->signal() && request->signal()->aborted()) return Promise::rejected(abortRejection(*request->signal()));
  const loader::ResourceRequest& rr = request->resourceRequest();
  // Fetch §4.1 main fetch scheme check; ReadableStream request bodies need webapi-streams (streams seam).
  if (!isFetchableScheme(rr.url)) return Promise::rejected(typeError("Failed to fetch"));
  if (request->bodyBuffer().isStream()) return Promise::rejected(typeError("Failed to execute 'fetch' on 'Window': ReadableStream request bodies are not supported"));
  size_t keepaliveBytes = 0;
  if (rr.keepalive) {  // Fetch §4.1 step "keepalive": the body length counts against the 64 KiB in-flight quota
    keepaliveBytes = request->bodyBuffer().length();
    if (keepaliveBytes > kKeepaliveQuota || gKeepaliveInFlight + keepaliveBytes > kKeepaliveQuota)
      return Promise::rejected(typeError("Failed to execute 'fetch' on 'Window': Request body size exceeds the keepalive quota"));
  }
  RefPtr<Promise> promise = Promise::create();
  RefPtr<FetchController> controller =
      adoptRef(new FetchController(context, request, promise, keepaliveBytes, pin ? pin(*promise) : JSValueSlot()));
  controller->start();
  return promise;
}

// Beacon §3.1 sendBeacon(url, data): validates the URL (http / https only), extracts the body, refuses payloads above
// the 64 KiB quota (false) and otherwise queues a credentialed keepalive POST whose response is ignored.
bool sendBeacon(dom::ExecutionContext& context, const String& u, const std::optional<BodyInit>& data, ExceptionState& es) {
  url::URL parsed = url::URL::parse(u.toWellFormed().view(), &context.baseURL());
  if (!parsed.isValid()) {
    es.throwTypeError(String::fromUtf8("Failed to execute 'sendBeacon' on 'Navigator': Invalid URL '" + u.toUtf8() + "'."));
    return false;
  }
  if (!parsed.isHttpFamily()) {
    es.throwTypeError(String("Failed to execute 'sendBeacon' on 'Navigator': Beacons are only supported over HTTP(S)."));
    return false;
  }
  loader::ResourceRequest request;
  request.url = parsed;
  request.method = "POST";
  request.type = loader::ResourceType::Beacon;
  request.mode = loader::RequestMode::Cors;
  request.credentials = loader::CredentialsMode::Include;
  request.keepalive = true;
  request.origin = context.origin();
  request.referrer = context.url();
  size_t length = 0;
  if (data && !std::holds_alternative<std::monostate>(*data)) {
    String contentType;
    BodyBuffer body = extractBody(*data, &contentType, &es);
    if (es.hadException()) return false;
    if (body.isStream()) {
      es.throwTypeError(String("Failed to execute 'sendBeacon' on 'Navigator': ReadableStream bodies are not supported"));
      return false;
    }
    length = body.length();
    if (length > kKeepaliveQuota || gKeepaliveInFlight + length > kKeepaliveQuota) return false;  // §3.1 step 6: over quota
    request.body = body.sharedBytes();
    if (!contentType.isNull() && !contentType.isEmpty()) {
      request.bodyContentType = contentType.toUtf8();
      request.headers.set("content-type", request.bodyContentType);
    }
  }
  RefPtr<BeaconSender> sender = adoptRef(new BeaconSender(length));
  sender->send(context, request);
  return true;
}

}  // namespace web::webapi
