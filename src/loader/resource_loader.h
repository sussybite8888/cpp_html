// Resource loading: the engine's single entry point for fetching bytes.
//
// ResourceFetcher implements the parts of Fetch the renderer needs:
//  * schemes: file: (relative to the local filesystem, sandboxed to readable
//    files), data: (url::processDataURL), blob: (BlobRegistry), about: (blank,
//    srcdoc), http(s): via libcurl when CPP_HTML_ENABLE_CURL, otherwise a
//    network error.
//  * HTTP: redirects (up to 20, method/body rules), gzip/deflate/br content
//    decoding, cookies (CookieJar, RFC 6265bis, SameSite), caching
//    (MemoryCache per fetcher honouring Cache-Control/Expires/ETag with
//    revalidation), Referer per referrer policy, User-Agent matching Chrome
//    macOS, CORS (mode cors/no-cors/same-origin, preflight, credentials),
//    mixed content and CSP hooks (ContentSecurityPolicy callback).
//  * MIME sniffing (WHATWG MIME Sniffing) and charset extraction.
//  * Priorities and limits: 6 connections per host, resource type priority.
//
// Threading: the public API is main-thread only. libcurl runs curl_multi on
// a dedicated network thread; completions are posted back through the
// EventLoop (EventLoop::postCrossThread) so client callbacks always run on
// the main thread. Clients receive headers, then body chunks (streaming,
// used by the HTML parser and progressive images), then finish/fail.
//
// Ownership: a Resource is shared by all clients requesting the same URL
// (RefPtr); cancelling removes the client only.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/bytes.h"
#include "base/event_loop.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "url/url.h"

namespace web::loader {

enum class ResourceType : uint8_t {
  MainDocument, Frame, Script, Module, Stylesheet, Image, Font, Fetch, XHR, EventSource, Media, Track,
  Manifest, Beacon, Favicon, Other
};

enum class RequestMode : uint8_t { SameOrigin, NoCors, Cors, Navigate };
enum class CredentialsMode : uint8_t { Omit, SameOrigin, Include };
enum class RedirectMode : uint8_t { Follow, Error, Manual };
enum class CacheMode : uint8_t { Default, NoStore, Reload, NoCache, ForceCache, OnlyIfCached };
enum class ReferrerPolicy : uint8_t {
  Default, NoReferrer, NoReferrerWhenDowngrade, Origin, OriginWhenCrossOrigin, SameOrigin, StrictOrigin,
  StrictOriginWhenCrossOrigin, UnsafeUrl
};
enum class Priority : uint8_t { VeryLow, Low, Medium, High, VeryHigh };

struct HttpHeaders {
  std::vector<std::pair<std::string, std::string>> list;  // name lowercase, in order
  std::optional<std::string> get(std::string_view name) const;  // combined with ", "
  std::vector<std::string> getAll(std::string_view name) const;
  void set(std::string name, std::string value);
  void append(std::string name, std::string value);
  void remove(std::string_view name);
  bool has(std::string_view name) const;
};

struct ResourceRequest {
  url::URL url;
  std::string method = "GET";
  HttpHeaders headers;
  RefPtr<SharedBuffer> body;
  std::string bodyContentType;
  ResourceType type = ResourceType::Other;
  RequestMode mode = RequestMode::NoCors;
  CredentialsMode credentials = CredentialsMode::SameOrigin;
  RedirectMode redirect = RedirectMode::Follow;
  CacheMode cache = CacheMode::Default;
  ReferrerPolicy referrerPolicy = ReferrerPolicy::Default;
  url::URL referrer;      // computed by the caller (document URL) unless noReferrer
  std::string origin;     // ASCII origin of the requester
  Priority priority = Priority::Medium;
  double timeoutSeconds = 0;  // 0 = none
  bool isTopLevelNavigation = false;
  bool keepalive = false;
  std::string integrity;  // Subresource Integrity metadata
};

struct ResourceResponse {
  url::URL url;             // final URL after redirects
  int status = 0;           // 0 for non-HTTP schemes (treated as 200 OK)
  std::string statusText;
  HttpHeaders headers;
  std::string mimeType;     // sniffed/essence, lowercase
  std::string charset;      // from Content-Type, may be empty
  bool fromCache = false;
  bool wasRedirected = false;
  bool corsAllowed = true;  // false => opaque response (no-cors cross-origin)
  std::vector<url::URL> redirectChain;
  double startTime = 0, responseStartTime = 0, endTime = 0;  // for Resource Timing
  int64_t encodedBodySize = 0;
};

enum class LoadError : uint8_t {
  None, NetworkError, NotFound, Timeout, Cancelled, Blocked /* CSP/mixed content */, CorsError, TooManyRedirects,
  InvalidURL, IntegrityMismatch, DecodingError
};

class Resource;

class ResourceClient {
 public:
  virtual ~ResourceClient() = default;
  virtual void responseReceived(Resource&, const ResourceResponse&) {}
  virtual void dataReceived(Resource&, ByteSpan chunk) {}
  virtual void loadFinished(Resource&) = 0;
  virtual void loadFailed(Resource&, LoadError) = 0;
  // Redirect notification; return false to cancel (used for manual mode).
  virtual bool willFollowRedirect(Resource&, const url::URL& newUrl, const ResourceResponse&) { return true; }
};

class Resource : public RefCounted<Resource> {
 public:
  enum class Status { Pending, Loading, Finished, Failed };
  const ResourceRequest& request() const { return request_; }
  const ResourceResponse& response() const { return response_; }
  Status status() const { return status_; }
  LoadError error() const { return error_; }
  // Full body (buffered while loading; always complete when Finished).
  RefPtr<SharedBuffer> data() const;
  ByteSpan dataSpan() const;
  void addClient(ResourceClient* client);
  void removeClient(ResourceClient* client);
  void cancel();
  bool isLoaded() const { return status_ == Status::Finished; }
  // Text decoding helper honouring BOM, charset, and a fallback.
  String decodedText(const std::string& fallbackCharset = "utf-8") const;

 private:
  friend class ResourceFetcher;
  friend class LoaderBackend;
  friend void loadLocalResource(Resource&);
  ResourceRequest request_;
  ResourceResponse response_;
  Status status_ = Status::Pending;
  LoadError error_ = LoadError::None;
  Bytes buffer_;
  std::vector<ResourceClient*> clients_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// file:, data:, about: and blob: loading (local_schemes.cpp); other schemes go
// to LoaderBackend::loadHttp (http/curl_backend.h). Used by ResourceFetcher.
void loadLocalResource(Resource& resource);

class CookieJar;
class MemoryCache;

// Policy hooks the browser installs (CSP, mixed content, sandbox).
class FetchPolicy {
 public:
  virtual ~FetchPolicy() = default;
  virtual bool allowRequest(const ResourceRequest&) { return true; }
  virtual std::string userAgent() const;  // Chrome macOS UA string
};

class ResourceFetcher {
 public:
  explicit ResourceFetcher(EventLoop& loop);
  ~ResourceFetcher();
  // Starts (or joins an in-flight/cached) load. Never returns null; failures
  // are delivered asynchronously via loadFailed (even for invalid URLs), so
  // callers have one code path.
  RefPtr<Resource> fetch(const ResourceRequest& request, ResourceClient* client);
  // Synchronous fetch for file:/data:/about: and (if allowed) sync XHR.
  RefPtr<Resource> fetchSync(const ResourceRequest& request);
  void cancelAll();
  CookieJar& cookieJar();
  MemoryCache& cache();
  void setPolicy(std::unique_ptr<FetchPolicy> policy);
  FetchPolicy& policy();
  // Loads started and not yet finished, failed or cancelled. browser::Page's
  // virtual-time pauser (ARCHITECTURE.md §8.3) reads it: virtual time does not
  // advance while it is non-zero.
  size_t inFlightCount() const;
  size_t inflightCount() const { return inFlightCount(); }  // older spelling
  // Idle when no loads are pending (used by headless "wait for load").
  bool isIdle() const { return inFlightCount() == 0; }
  EventLoop& eventLoop() { return loop_; }

 private:
  struct Impl;
  EventLoop& loop_;
  std::unique_ptr<Impl> impl_;
};

// WHATWG MIME Sniffing §7-§8 for the resource types the engine handles.
std::string sniffMimeType(ByteSpan header, const std::string& contentTypeHeader, const url::URL& url, bool noSniff);
// Parses a Content-Type into essence and charset (MIME Sniffing §4.4).
void parseContentType(const std::string& contentType, std::string& essence, std::string& charset);

}  // namespace web::loader
