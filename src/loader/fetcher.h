// Resource Timing hook of the ResourceFetcher (Resource Timing 2 §4: "mark resource timing" at the end of a fetch). The
// page installs one sink per fetcher; it is called once for each fetch that was not cancelled, with the loop-clock stamps
// of that fetch (seconds), and for a response replayed from the memory cache with the moment of the replay.
// Owner: webapi-observers-perf.
#pragma once

#include <functional>

#include "loader/resource_loader.h"

namespace web::loader {

struct ResourceTimingEvent {
  RefPtr<Resource> resource;
  double startTime = 0, responseStartTime = 0, endTime = 0;  // EventLoop::now() seconds
  bool fromCache = false;
};
using ResourceTimingSink = std::function<void(const ResourceTimingEvent&)>;

// Installs (or, with a null sink, removes) the sink of `fetcher`; it is dropped when the fetcher is destroyed.
void setResourceTimingSink(ResourceFetcher& fetcher, ResourceTimingSink sink);

}  // namespace web::loader
