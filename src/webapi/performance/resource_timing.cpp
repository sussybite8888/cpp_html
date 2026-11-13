// Resource Timing 2 / Navigation Timing 2 records from loader::Resource. Owner: webapi-observers-perf.
#include "webapi/performance/resource_timing.h"

#include <algorithm>

#include "base/string_utils.h"
#include "dom/document.h"

namespace web::webapi {

namespace {

// Resource Timing 2 §4.2 "initiatorType": the element or API that started the fetch. The loader only knows the kind of
// resource, so a stylesheet is a "link" and anything started by CSS properties (images, fonts) cannot be told from
// markup-started ones.
const char* initiatorTypeOf(loader::ResourceType type) {
  using T = loader::ResourceType;
  switch (type) {
    case T::Script:
    case T::Module: return "script";
    case T::Stylesheet:
    case T::Manifest:
    case T::Favicon: return "link";
    case T::Image: return "img";
    case T::Font: return "css";
    case T::Fetch: return "fetch";
    case T::XHR: return "xmlhttprequest";
    case T::Frame: return "iframe";
    case T::Beacon: return "beacon";
    case T::Track: return "track";
    case T::Media: return "video";
    default: return "other";
  }
}

// §4.5 "timing allow check": the response's origin is the document's, or its Timing-Allow-Origin list has `*` or it.
bool timingAllowed(const loader::Resource& resource, const std::string& documentOrigin) {
  const std::string origin = resource.response().url.isValid() ? resource.response().url.origin() : resource.request().url.origin();
  if (origin == documentOrigin) return true;
  std::optional<std::string> header = resource.response().headers.get("timing-allow-origin");
  if (!header) return false;
  size_t start = 0;
  while (start <= header->size()) {
    size_t comma = header->find(',', start);
    std::string item = header->substr(start, comma == std::string::npos ? std::string::npos : comma - start);
    while (!item.empty() && (item.front() == ' ' || item.front() == '\t')) item.erase(item.begin());
    while (!item.empty() && (item.back() == ' ' || item.back() == '\t')) item.pop_back();
    if (item == "*" || item == documentOrigin) return true;
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  return false;
}

// The size of a response's header block on the wire, estimated like Chrome's "header size" (status line + fields).
uint64_t headerBytes(const loader::Resource& resource) {
  uint64_t n = 15 + resource.response().statusText.size();  // "HTTP/1.1 200 " + CRLF
  for (const auto& [name, value] : resource.response().headers.list) n += name.size() + value.size() + 4;
  return n + 2;
}

}  // namespace

bool reportsResourceTiming(const loader::Resource& resource) {
  const loader::ResourceRequest& request = resource.request();
  if (request.type == loader::ResourceType::MainDocument || request.type == loader::ResourceType::Favicon) return false;
  const url::URL& url = request.url;
  if (!url.isValid() || url.isDataURL() || url.isBlobURL()) return false;
  const std::string& scheme = url.scheme();
  if (scheme == "about" || scheme == "javascript") return false;
  const loader::LoadError error = resource.error();
  return error != loader::LoadError::Cancelled && error != loader::LoadError::Blocked && error != loader::LoadError::InvalidURL;
}

// Fields shared by resource and navigation entries. Times are milliseconds on the document's timeline (never negative);
// phases the loader does not measure (DNS, TCP, TLS) are those of a reused connection: they equal fetchStart.
static ResourceTimingInfo infoFor(const PerformanceTimeline& timeline, const loader::Resource& resource, double start,
                                  double responseStart, double end, bool fromCache, bool allowed) {
  ResourceTimingInfo info;
  const loader::ResourceResponse& response = resource.response();
  info.initiatorType = initiatorTypeOf(resource.request().type);
  info.fetchStart = timeline.toRelativeMs(start);
  info.responseEnd = timeline.toRelativeMs(end);
  if (!allowed) return info;
  const bool network = resource.request().url.isHttpFamily() && !fromCache;
  const double fetchStart = info.fetchStart;
  if (response.wasRedirected && !response.redirectChain.empty()) {
    info.redirectStart = fetchStart;
    info.redirectEnd = fetchStart;
  }
  info.domainLookupStart = info.domainLookupEnd = info.connectStart = info.connectEnd = fetchStart;
  info.requestStart = fetchStart;
  info.responseStart = std::max(fetchStart, timeline.toRelativeMs(responseStart));
  info.responseStatus = static_cast<uint16_t>(std::max(0, response.status));
  info.contentType = String::fromUtf8(response.mimeType);
  if (std::optional<std::string> encoding = response.headers.get("content-encoding"))
    if (*encoding != "identity") info.contentEncoding = String::fromUtf8(*encoding);
  info.encodedBodySize = static_cast<uint64_t>(std::max<int64_t>(0, response.encodedBodySize));
  info.decodedBodySize = resource.dataSpan().size();
  if (network) info.transferSize = info.encodedBodySize + headerBytes(resource);
  info.deliveryType = fromCache ? "cache" : "";
  if (resource.request().type == loader::ResourceType::Stylesheet) info.renderBlockingStatus = RenderBlockingStatusType::Blocking;
  return info;
}

RefPtr<PerformanceResourceTiming> makeResourceTimingEntry(const PerformanceTimeline& timeline, const loader::ResourceTimingEvent& event,
                                                          const std::string& documentOrigin) {
  const loader::Resource& resource = *event.resource;
  const bool allowed = timingAllowed(resource, documentOrigin);
  ResourceTimingInfo info = infoFor(timeline, resource, event.startTime, event.responseStartTime, event.endTime, event.fromCache, allowed);
  // §4.1 name: the URL requested, whatever it redirected to. startTime is the start of the first request.
  const double startTime = info.redirectStart > 0 ? info.redirectStart : info.fetchStart;
  const double duration = std::max(0.0, info.responseEnd - startTime);
  RefPtr<PerformanceResourceTiming> entry =
      adoptRef(new PerformanceResourceTiming(String::fromUtf8(resource.request().url.serialize()), "resource", startTime, duration, std::move(info)));
  entry->setNavigationId(timeline.navigationId());
  return entry;
}

ResourceTimingInfo makeNavigationTimingInfo(const PerformanceTimeline& timeline, const loader::Resource& resource,
                                            const loader::ResourceTimingEvent* event) {
  const loader::ResourceResponse& response = resource.response();
  const double end = resource.status() == loader::Resource::Status::Finished || resource.status() == loader::Resource::Status::Failed
                         ? response.endTime
                         : 0;
  ResourceTimingInfo info = infoFor(timeline, resource, event ? event->startTime : response.startTime,
                                    event ? event->responseStartTime : response.responseStartTime, end, false, true);
  if (end == 0) info.responseEnd = 0;  // the document is still arriving
  info.initiatorType = "navigation";
  return info;
}

void recordNavigationFetch(dom::Document& document, const loader::Resource& resource, NavigationTimingType type) {
  PerformanceTimeline& timeline = PerformanceTimeline::of(document);
  const ResourceTimingInfo info = makeNavigationTimingInfo(timeline, resource, nullptr);
  const unsigned redirects = resource.response().wasRedirected ? static_cast<unsigned>(resource.response().redirectChain.size()) : 0;
  timeline.setNavigationInfo(info, type, redirects);
}

}  // namespace web::webapi
